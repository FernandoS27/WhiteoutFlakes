#include "sc2_corn_writer.h"

#include "cfx_program.h"
#include "corn_root.h"
#include "m2_corn_writer.h"
#include "sc2_corn_reads.h"

#include "sc2_birth_cfx.h"
#include "sc2_emitter_cfx.h"
#include "sc2_force_cfx.h"
#include "sc2_look_cfx.h"
#include "sc2_motion_cfx.h"
#include "sc2_noise_cfx.h"
#include "sc2_ribbon_cfx.h"
#include "sc2_root_cfx.h"
#include "sc2_space_cfx.h"

#include "renderer/particle/base/emitter_desc.h"
#include "renderer/particle/sc2/sc2_emitter_desc.h"
#include "renderer/particle/sc2/sc2_kernel_math.h"
#include "renderer/particle/sc2/sc2_kernels_model.h"
#include "renderer/sc2/sc2_constants.h"
#include "renderer/sc2/sc2_force_field.h"

#include <whiteout/models/m3/structures/base.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <set>
#include <tuple>

namespace whiteout::flakes {

namespace {

namespace psc2 = ::whiteout::flakes::renderer::particle::sc2;
namespace wem = ::whiteout::models::wem;
using cfx::AppendPayload;
using cfx::Layer;
using cfx::Lines;
using cfx::Payload;
using cfx::Program;
using cfx::Sc2AlphaMap;
using cfx::Sc2Leaves;
using cfx::Sc2Remaps;
using cfx::Sc2MapOf;
using cfx::Sc2Shown;
using cfx::WriteLayer;
using P = wem::Sc2ParticleProperty;
using PF = ::whiteout::m3::ParticleFlag;
using AF = ::whiteout::m3::ParticleAdditionalFlag;
using RF = ::whiteout::m3::ParticleRotationFlag;
using psc2::InstanceType;

template <std::size_t N>
std::string_view Text(const uint8_t (&bytes)[N]) {
    return std::string_view(reinterpret_cast<const char*>(bytes), N);
}

std::string F(f32 v) {
    return CfxFloat(v);
}

std::string V3(f32 x, f32 y, f32 z) {
    return CfxVec3(x, y, z);
}

/// A fixed direction of StarCraft II's world, as `sc2.scene_way` turns one.
std::string SceneWay(const Vector3f& v, f32 scale = 1.0f) {
    return CfxVec3(-v.y * scale, v.x * scale, v.z * scale);
}

u32 Sub(P p, u32 element = 0) {
    return wem::EmitterPropertySub(static_cast<u32>(p), element);
}

/// The nine wave groups' amplitude and frequency properties, in the runtime's
/// order: group 0 is the record's `pitch*` and drives YAW (RE §11.5).
struct WaveGroup {
    P amplitude;
    P frequency;
};
constexpr WaveGroup kWaves[9] = {
    {P::PitchAmplitude, P::PitchFrequency},           {P::YawAmplitude, P::YawFrequency},
    {P::SpeedAmplitude, P::SpeedFrequency},           {P::SizeAmplitude, P::SizeFrequency},
    {P::AlphaAmplitude, P::AlphaFrequency},           {P::ColorAmplitude, P::ColorFrequency},
    {P::RotationAmplitude, P::RotationFrequency},     {P::HorizontalAmplitude, P::HorizontalFrequency},
    {P::VerticalAmplitude, P::VerticalFrequency},
};
namespace group = ::whiteout::flakes::renderer::sc2::OverlayGroup;
namespace mid = ::whiteout::flakes::renderer::sc2::MidChannel;

/// The shortest life the engine is told, in seconds: a first step of up to this
/// long still leaves a particle its one draw.
constexpr f32 kShortestLife = 0.1f;

/// The batches a full pool is counted by, each of a sixth of a life's deaths:
/// room for those under way and for one that begins (`sc2.pool_left`).
constexpr u32 kPoolSlots = 8;

/// `InterpolateValue`'s function for @p mode, scalar or colour.
std::string Keys(i32 mode, bool vector) {
    static constexpr const char* kScalar[] = {"sc2.keys_linear", "sc2.keys_smooth", "sc2.keys_bezier",
                                              "sc2.keys_hold", "sc2.keys_bezhold"};
    static constexpr const char* kVector[] = {"sc2.keys_linear3", "sc2.keys_smooth3", "sc2.keys_bezier3",
                                              "sc2.keys_hold3", "sc2.keys_bezhold3"};
    return (vector ? kVector : kScalar)[std::clamp(mode, 0, 4)];
}

class Writer {
public:
    explicit Writer(const Sc2CornEmitter& e) : e_(e), d_(Drawn(e)) {}

    Sc2CornBundleText Write() {
        WriteEmitter();
        WritePart();
        Adopt();
        Sc2CornBundleText out;
        out.files.emplace_back("effect.cfx", EffectText());
        out.files.emplace_back("functions.cfx", FunctionsText());
        out.files.emplace_back("samplers.cfx", samplers_.Text());
        out.files.emplace_back("renderers.cfx", renderers_.Text());
        out.files.emplace_back("code.cfx", CodeText());
        out.notes = notes_;
        out.generated = generated_;
        out.team = attributes_.count("Game.TeamColor") != 0;
        return out;
    }

private:
    /// Child @p k of @p parent: only a Part, in the parent's bundle.
    Writer(Writer& parent, std::size_t k)
        : e_(*parent.e_.children[k].emitter), d_(Drawn(e_)), link_(&parent.e_.children[k]), parent_(&parent),
          tag_(parent.tag_ + "c" + std::to_string(k) + "_"), samplers_(parent.samplers_),
          reads_(e_.lanes, parent.samplers_, &parent.reads_), renderers_(parent.renderers_) {}

    /// A model without `ElementKeys` is drawn by the emitter's own keys, which
    /// no particle's draw or wave has touched (`ModelParticlePose`).
    static bool EmitterKeys(const Sc2CornEmitter& e) {
        return !e.models.empty() && !e.desc->sc2.Has(psc2::RotationBit::ElementKeys);
    }

    static psc2::EmitterDesc Drawn(const Sc2CornEmitter& e) {
        psc2::EmitterDesc d = e.desc->sc2;
        if (!EmitterKeys(e))
            return d;
        d.emit.sizeRandom = d.emit.rotationRandom = d.emit.colorRandom = false;
        for (const i32 g : {group::Size, group::Alpha, group::Rotation})
            d.emit.overlayType[g] = 0;
        d.rotationFlags = static_cast<RF>(static_cast<u32>(d.rotationFlags) & ~static_cast<u32>(RF::Relative));
        return d;
    }

    /// Takes in what its children's Parts need of the bundle.
    void Adopt() {
        attributes_ = part_.attributes;
        attributes_.insert(emit_.attributes.begin(), emit_.attributes.end());
        attributes_.insert(root_.attributes.begin(), root_.attributes.end());
        attributes_.emplace(kCornToldAttribute);
        for (const auto& child : children_) {
            if (!child)
                continue;
            child->Adopt();
            attributes_.insert(child->attributes_.begin(), child->attributes_.end());
            for (const CornGeneratedTexture g : child->generated_)
                Generated(g);
            for (const std::string& note : child->notes_)
                Note((child->link_->trail ? "its trail '" : "its impact effect '") + child->link_->name + "': " + note);
        }
    }

    std::string PartLayer() const {
        return "w_" + tag_ + "part";
    }

    void Note(const std::string& note) {
        if (std::find(notes_.begin(), notes_.end(), note) == notes_.end())
            notes_.push_back(note);
    }

    bool Has(PF bit) const {
        return d_.Has(bit);
    }
    bool Has(AF bit) const {
        return d_.Has(bit);
    }
    bool Has(RF bit) const {
        return d_.Has(bit);
    }
    InstanceType Type() const {
        return psc2::InstanceTypeOf(d_.look.instanceType);
    }

    // --- reading a property ----------------------------------------------

    std::string Comp(Layer& L, Program& p, u32 property, u32 c = 0) {
        return reads_.Comp(L, p, property, c);
    }

    std::string Comp(Layer& L, Program& p, P property, u32 c = 0) {
        return reads_.Comp(L, p, Sub(property), c);
    }

    std::string Vec3(Layer& L, Program& p, P property) {
        return reads_.Vec3(L, p, Sub(property));
    }

    /// A colour key as the element keeps it: bytes, f32x4 (r, g, b, a).
    std::string Bytes(Layer& L, Program& p, P property) {
        const Sc2CornRead* read = e_.lanes.find(Sub(property));
        if (read == nullptr || !read->animated) {
            std::array<f32, 4> v{1, 1, 1, 1};
            if (read != nullptr)
                v = read->value;
            const auto b = [](f32 x) { return F(static_cast<f32>(std::lround(std::clamp(x, 0.0f, 1.0f) * 255.0f))); };
            return "#f32x4(" + b(v[0]) + ", " + b(v[1]) + ", " + b(v[2]) + ", " + b(v[3]) + ")";
        }
        std::string parts[4];
        for (u32 c = 0; c < 4; ++c)
            parts[c] = "floor(clamp(" + Comp(L, p, Sub(property), c) + ", 0.0, 1.0) * 255.0 + 0.5)";
        return "#f32x4(" + parts[0] + ", " + parts[1] + ", " + parts[2] + ", " + parts[3] + ")";
    }

    // --- the waves --------------------------------------------------------

    /// Group @p g's wave at the spawn, or empty for an unarmed one.
    std::string Wave(Layer& L, Program& p, i32 g, const std::string& vt) {
        const u32 type = d_.emit.overlayType[g];
        if (type == 0)
            return {};
        const std::string amp = Comp(L, p, kWaves[g].amplitude);
        if (type == 5) {
            const std::string w = "w_wv" + std::to_string(g);
            p.Let(w, "f32", "sc2.wave_rand(" + amp + ")");
            return w;
        }
        if (type > 6)
            return {};
        const std::string phase = "w_wp" + std::to_string(g);
        p.Let(phase, "f32", Comp(L, p, kWaves[g].frequency) + " * " + vt + " + " + Comp(L, p, P::PhaseShift));
        static constexpr const char* kFn[] = {"", "sc2.wave_sin", "sc2.wave_cos", "sc2.wave_saw", "sc2.wave_square"};
        const std::string w = "w_wv" + std::to_string(g);
        if (type == 6) {
            reads_.Noise(L, 1);
            p.Let(w, "f32", "sc2.noise_1d(" + phase + ") * " + amp);
            return w;
        }
        p.Let(w, "f32", std::string(kFn[type]) + "(" + phase + ", " + amp + ")");
        return w;
    }

    static std::string Plus(const std::string& base, const std::string& wave) {
        return wave.empty() ? base : "(" + base + " + " + wave + ")";
    }

    // --- the Emitter ------------------------------------------------------

    void WriteEmitter() {
        Layer& L = emit_;
        L.properties = {"Events = [];"};
        Program& in = L.init;
        Program& ev = L.evolve;
        const bool world = d_.emit.worldSpace;
        const bool squirt = e_.lanes.find(Sub(P::SquirtAmount)) != nullptr &&
                            e_.lanes.find(Sub(P::SquirtAmount))->animated;
        const bool preRoll = e_.preRoll > 0.0f && Has(PF::SimulateInit);
        inherit_ = world && Has(PF::InheritParentVelocity);
        const Sc2CornRead* rate = e_.lanes.find(Sub(P::EmissionRate));
        keyedRoot_ = squirt || !e_.lanes.gates.empty() || (rate != nullptr && rate->animated);
        const auto rateOf = [&](Layer& layer, Program& p) {
            return reads_.Gated(layer, p, Comp(layer, p, P::EmissionRate), e_.lanes.gates);
        };
        if (keyedRoot_) {
            // What the update before owes, which ran on the defaults (`sc2.RootKeyed`):
            // the rate itself, for the frame's length is the `Emitter`'s to
            // read. Under a pre-roll that share is the blocks'.
            Program& first = root_.evolve;
            first.Let("w_first", "f32", preRoll ? std::string("0.0") : rateOf(root_, first));
            first.Let("w_squirt", "f32", squirt ? Comp(root_, first, P::SquirtAmount) : std::string("0.0"));
            for (const std::string& need : CornRootNeeds())
                first.needs.push_back(need);
            for (const std::string& line :
                 CornRootLines(std::array{CornRootSignal{"Signal", "", "", {"w_first", "w_squirt"}}}))
                first.Line(line);
        }

        in.Line("self.invLife = 0.0;");
        in.Store("w_eacc", "i32x2", "#i32x2(0, 0)");
        in.Let("w_o0", "f32x3", "sc2.origin_now()");
        in.Store("w_eprev", "f32x3", "w_o0");
        in.Store("w_evt", "f32", "0.0");
        if (keyedRoot_) {
            in.Let("w_sg0", "f32", "extractPayloadElementF1(0)");
            in.Store("w_eow", "f32", "w_sg0");
        }
        if (squirt) {
            in.Let("w_sg1", "f32", "extractPayloadElementF1(1)");
            in.Store("w_esq", "f32", "w_sg1");
            in.Store("w_eowb", "f32", "sc2.squirt_start(w_sg1)");
        }
        if (preRoll || inherit_)
            in.Store("w_efirst", "f32", "1.0");
        if (inherit_)
            RingInit(in);

        ev.Let("w_running", "bool", "effect.isRunning()");
        ev.Line("self.kill(lnot(w_running));");
        ev.Let("w_dt", "f32", "scene.dt");
        ev.Let("w_now", "f32x3", "sc2.origin_now()");
        const std::string last = ev.Read("w_eprev", "f32x3");
        if (preRoll || inherit_) {
            ev.Let("w_first", "bool", ev.Read("w_efirst", "f32") + " > 0.5");
            ev.Store("w_efirst", "f32", "0.0");
        }
        // `SimulateInit` (§5.1): 33 ms blocks over the largest lifetime peak,
        // which the emitter's clock runs through before its first frame.
        const u32 blocks = preRoll ? static_cast<u32>(std::ceil(std::floor(e_.preRoll * 1000.0f) / 33.0f)) : 0u;
        const f32 budget = static_cast<f32>(blocks) * 0.033f;
        ev.Let("w_vt", "f32",
               ev.Read("w_evt", "f32") + (preRoll ? " + select(w_first, " + F(budget) + ", w_dt)" : " + w_dt"));
        ev.Store("w_evt", "f32", "w_vt");

        // The count (`ComputeEmitCount`): the rate over the frame and what the
        // crossed squirt keys owe, never below zero.
        ev.Let("w_rate", "f32", rateOf(L, ev));
        std::string burst = "0.0";
        if (squirt) {
            ev.Let("w_sq", "f32", Comp(L, ev, P::SquirtAmount));
            const std::string owed = ev.Read("w_eowb", "f32");
            const std::string crossed = "(sc2.squirt_burst(w_sq, " + ev.Read("w_esq", "f32") + ") + " + owed + ")";
            ev.Let("w_burst", "f32", reads_.Gated(L, ev, crossed, e_.lanes.burstGates));
            ev.Store("w_esq", "f32", "w_sq");
            ev.Store("w_eowb", "f32", "0.0");
            burst = "w_burst";
        }
        std::string stream = "w_rate";
        if (keyedRoot_) {
            stream += " + " + ev.Read("w_eow", "f32");
            ev.Store("w_eow", "f32", "0.0");
        }
        std::string amount = "sc2.emit_amount(" + stream + ", " + burst + ")";
        if (e_.pool > 0.0f)
            amount = PoolRoom(L, ev, amount);
        std::string age = "0.0";
        if (preRoll) {
            // Each block emits the rate's share and the squirt that started the
            // play, laid out across the budget as pre-aged newborns; the frame
            // itself then emits nothing.
            ev.Let("w_pre", "f32", "max(w_rate * 0.033 + " + burst + ", 0.0) * " + F(static_cast<f32>(blocks)) +
                                       (e_.pool > 0.0f ? " * " + PoolShare(ev, burst) : std::string()));
            amount = "select(w_first, w_pre, " + amount + ")";
            ev.Let("w_pra", "f32", "select(w_first, " + F(budget) + ", 0.0)");
            age = "w_pra";
        }
        if (e_.surface && e_.surface->share < 1.0f) {
            // One of several that share the emission: its part of it, out of
            // step with the others by a fraction of a particle.
            in.Let("w_phu", "f32", "rand(0.0, 1.0)");
            in.Store("w_ephase", "f32", "w_phu");
            amount = "(" + amount + ") * " + F(e_.surface->share) + " + " + ev.Read("w_ephase", "f32");
            ev.Store("w_ephase", "f32", "0.0");
        }
        ev.Let("w_amount", "f32", amount);
        const std::string acc = ev.Read("w_eacc", "i32x2");
        ev.Let("w_gen", "i32x3", "generate(" + acc + ", w_amount, 1.0, 0.0, 1.0)");
        if (e_.pool > 0.0f)
            PoolTake(in, ev, acc, preRoll);

        if (inherit_) {
            Ring(ev, last);
            Note(cfx::kSc2RingNote);
        }

        // What each newborn is handed: where on the frame's sweep it is born
        // (`SpawnSweep`), its pre-age, the wave clock as it was then.
        Payload birth;
        std::vector<std::tuple<std::string, std::string, int>> elements;
        birth.Add("w_po", "f32x3");
        if (world)
            elements.emplace_back(last, "w_now", 1);
        else
            elements.emplace_back("w_now", "w_now", 0);
        birth.Add("w_pa", "f32");
        elements.emplace_back(age, "0.0", age == "0.0" ? 0 : 1);
        birth.Add("w_pvt", "f32");
        if (preRoll)
            elements.emplace_back("w_vt - w_pra", "w_vt", 1);
        else
            elements.emplace_back("w_vt", "w_vt", 0);
        if (inherit_) {
            birth.Add("w_ppv", "f32x3");
            elements.emplace_back("w_pvel", "w_pvel", 0);
        }
        const std::string key = AppendPayload(ev, "__e_P", 0, "w_gen", "p", elements);
        ev.Line("__e_P.kick(" + key + ");");
        ev.Store("w_eacc", "i32x2", "w_gen.xy");
        ev.Store("w_eprev", "f32x3", "w_now");
        Payload signal;
        if (keyedRoot_) {
            signal.Add("w_first", "f32");
            signal.Add("w_squirt", "f32");
        }
        L.events = signal.Root() + birth.Event("__e_P");
        payload_ = birth;
    }

    /// @p amount, down to the room its pool has left (`PlanSpawnBatch`): a full
    /// one makes nothing, and what it owed is never made up. The living are
    /// counted by when they will die, eight batches of a sixth of a life.
    std::string PoolRoom(Layer& L, Program& ev, const std::string& amount) {
        std::string life = Comp(L, ev, P::Lifetime);
        if (Has(AF::LifespanRandomize))
            life = "(" + life + " + " + Comp(L, ev, P::LifetimeRandom) + ") * 0.5";
        ev.Let("w_plf", "f32", "clamp(" + life + ", 0.0001, " + F(e_.poolLife) + ")");
        const std::string w = F(PoolWidth());
        ev.Let("w_pool", "f32",
               "sc2.pool_left(" + ev.Read("w_epn0", "f32x4") + ", " + ev.Read("w_epe0", "f32x4") + ", w_vt, " + w +
                   ") + sc2.pool_left(" + ev.Read("w_epn1", "f32x4") + ", " + ev.Read("w_epe1", "f32x4") +
                   ", w_vt, " + w + ")");
        return "min(" + amount + ", max(" + F(e_.pool) + " - w_pool, 0.0))";
    }

    f32 PoolWidth() const {
        return e_.poolLife / static_cast<f32>(kPoolSlots - 2);
    }

    /// What of a pre-roll a pool lets through: it runs full from its first life
    /// on, so the blocks made what died and no more.
    std::string PoolShare(Program& ev, const std::string& burst) {
        ev.Let("w_pfull", "f32", "max(w_rate + " + burst + " * 30.30303, 0.0) * w_plf");
        ev.Let("w_pshr", "f32", "min(" + F(e_.pool) + " / max(w_pfull, 0.0001), 1.0)");
        return "w_pshr";
    }

    /// The frame's newborns into the batch their deaths fall in; a pre-roll's
    /// living, spread over a whole life.
    void PoolTake(Program& in, Program& ev, const std::string& acc, bool preRoll) {
        static constexpr const char* kLane[] = {"x", "y", "z", "w"};
        const std::string w = F(PoolWidth());
        for (const char* field : {"w_epn0", "w_epn1", "w_epe0", "w_epe1"})
            in.Store(field, "f32x4", "#f32x4(0.0, 0.0, 0.0, 0.0)");
        ev.Let("w_pborn", "f32", "(w_gen.y - " + acc + ".y) as f32");
        ev.Let("w_pid", "f32", "floor((w_vt + w_plf) / " + w + ")");
        ev.Let("w_psl", "f32", "w_pid - floor(w_pid * 0.125) * 8.0");
        ev.Let("w_pend", "f32", "(w_pid + 1.0) * " + w);
        if (preRoll) {
            ev.Let("w_pnow", "f32", "floor(w_vt / " + w + ")");
            ev.Let("w_pper", "f32", "min(w_pfull, " + F(e_.pool) + ") * " + w + " / w_plf");
        }
        std::array<std::string, kPoolSlots> count;
        std::array<std::string, kPoolSlots> end;
        for (u32 s = 0; s < kPoolSlots; ++s) {
            const std::string i = std::to_string(s);
            const std::string half = std::to_string(s / 4);
            const std::string n = ev.Read("w_epn" + half, "f32x4") + "." + kLane[s % 4];
            const std::string e = ev.Read("w_epe" + half, "f32x4") + "." + kLane[s % 4];
            ev.Let("w_pin" + i, "bool", "abs(w_psl - " + i + ".0) < 0.5");
            // A batch of a lap ago is dead: its count goes with it.
            ev.Let("w_pkp" + i, "f32", "select(abs(" + e + " - w_pend) < " + F(PoolWidth() * 0.5f) + ", " + n + ", 0.0)");
            count[s] = "select(w_pin" + i + ", w_pkp" + i + " + w_pborn, " + n + ")";
            end[s] = "select(w_pin" + i + ", w_pend, " + e + ")";
            if (preRoll) {
                ev.Let("w_pat" + i, "f32", i + ".0 - floor((" + i + ".0 - w_pnow) * 0.125) * 8.0");
                ev.Let("w_pfc" + i, "f32", "w_pper * saturate((w_vt + w_plf) / " + w + " - w_pat" + i + ")");
                count[s] = "select(w_first, w_pfc" + i + ", " + count[s] + ")";
                end[s] = "select(w_first, (w_pat" + i + " + 1.0) * " + w + ", " + end[s] + ")";
            }
        }
        for (u32 h = 0; h < 2; ++h) {
            const auto four = [&](const std::array<std::string, kPoolSlots>& of) {
                return "#f32x4(" + of[h * 4] + ", " + of[h * 4 + 1] + ", " + of[h * 4 + 2] + ", " + of[h * 4 + 3] + ")";
            };
            ev.Store("w_epn" + std::to_string(h), "f32x4", four(count));
            ev.Store("w_epe" + std::to_string(h), "f32x4", four(end));
        }
    }

    // --- the Part ---------------------------------------------------------

    /// The shape's sample (`SampleSpawnPosition`), in the emitter's frame.
    std::string WriteShape(Layer& L, Program& in) {
        const auto shape = static_cast<psc2::SpawnShape>(d_.emit.shape);
        const bool cutout = Has(PF::EmitShapeCutout);
        const auto radius = [&]() {
            const std::string outer = Comp(L, in, P::OuterRadius);
            in.Let("w_sr", "f32", cutout ? "sc2.radius_shell(" + Comp(L, in, P::InnerRadius) + ", " + outer + ")"
                                         : "sc2.radius_full(" + outer + ")");
            return std::string("w_sr");
        };
        switch (shape) {
        case psc2::SpawnShape::Plane:
            in.Let("w_so", "f32x3", Vec3(L, in, P::ShapeOuter));
            in.Let("w_sl", "f32x3", "sc2.plane(w_so.x, w_so.y)");
            return "w_sl";
        case psc2::SpawnShape::Sphere:
            in.Let("w_sl", "f32x3", "sc2.sphere(" + radius() + ")");
            return "w_sl";
        case psc2::SpawnShape::Box:
            in.Let("w_so", "f32x3", Vec3(L, in, P::ShapeOuter));
            if (cutout) {
                in.Let("w_si", "f32x3", Vec3(L, in, P::ShapeInner));
                in.Let("w_sk", "f32", "sc2.box_pick()");
                in.Let("w_sl", "f32x3",
                       "#f32x3(sc2.box_axis(w_so.x, w_si.x, w_sk < 0.5), sc2.box_axis(w_so.y, w_si.y, "
                       "(w_sk > 0.5) & (w_sk < 1.5)), sc2.box_axis(w_so.z, w_si.z, w_sk > 1.5))");
            } else {
                in.Let("w_sl", "f32x3", "sc2.box(w_so.x, w_so.y, w_so.z)");
            }
            return "w_sl";
        case psc2::SpawnShape::Cylinder:
            in.Let("w_so", "f32x3", Vec3(L, in, P::ShapeOuter));
            in.Let("w_sl", "f32x3", "sc2.cylinder(" + radius() + ", w_so.z)");
            return "w_sl";
        case psc2::SpawnShape::Disc:
            in.Let("w_sl", "f32x3", "sc2.disc(" + radius() + ")");
            return "w_sl";
        case psc2::SpawnShape::Spline:
            return WriteSpline(L, in, radius);
        case psc2::SpawnShape::Mesh:
            return WriteSurface(L, in);
        default:
            return {};
        }
    }

    /// @p rows of three floats as a curve of @p L, read a row at a time.
    void Table(Layer& L, Program& p, const std::string& sampler, const std::vector<Vector3f>& rows) {
        const std::string handle = "w_h" + tag_ + sampler.substr(2);
        std::vector<CfxCurveKey> keys;
        for (std::size_t k = 0; k < rows.size(); ++k)
            keys.push_back({rows.size() > 1 ? static_cast<f32>(k) / static_cast<f32>(rows.size() - 1) : 0.0f,
                            {rows[k].x, rows[k].y, rows[k].z}});
        if (keys.size() == 1) {
            keys.push_back(keys.front());
            keys.back().time = 1.0f;
        }
        samplers_.Blank();
        for (const std::string& line : Lines(CfxCurve(handle, 3, keys)))
            samplers_.Line(line);
        L.samplers.emplace_back(sampler, handle);
        p.Need(sampler, "samplerCurve3C");
    }

    /// The Mesh shape (`SampleMeshSurface`): a triangle of the table, a point
    /// of it, and the way it faces for a launch along the normal.
    std::string WriteSurface(Layer& L, Program& in) {
        if (!e_.surface || e_.surface->triangles.empty()) {
            const Vector3f o = e_.surface ? e_.surface->modelOrigin : Vector3f{0, 0, 0};
            if (o.length() == 0.0f)
                return {};
            in.Let("w_sl", "f32x3", V3(o.x, o.y, o.z));
            return "w_sl";
        }
        std::vector<Vector3f> corners;
        std::vector<Vector3f> first;
        std::vector<Vector3f> second;
        for (const Sc2SurfaceTriangle& t : e_.surface->triangles) {
            corners.push_back(t.corner);
            first.push_back(t.edge1);
            second.push_back(t.edge2);
        }
        Table(L, in, "w_stc", corners);
        Table(L, in, "w_ste", first);
        Table(L, in, "w_stf", second);
        in.Let("w_str", "f32", "sc2.table_row(" + F(static_cast<f32>(corners.size())) + ")");
        if (e_.surface->told) {
            // Where its bone holds the triangle as the particle is born.
            const auto row = [&](u32 r) { return reads_.Vec3(L, in, Sc2CornMadeProperty(kSc2CornSurfaceMade + r)); };
            in.Let("w_sbx", "f32x3", row(0));
            in.Let("w_sby", "f32x3", row(1));
            in.Let("w_sbz", "f32x3", row(2));
            in.Let("w_sbo", "f32x3", row(3));
            const auto held = [](const std::string& v) { return "sc2.along(" + v + ".sample(w_str), w_sbx, w_sby, w_sbz)"; };
            in.Let("w_sc", "f32x3", held("w_stc") + " + w_sbo");
            in.Let("w_se1", "f32x3", held("w_ste"));
            in.Let("w_se2", "f32x3", held("w_stf"));
        } else {
            in.Let("w_sc", "f32x3", "w_stc.sample(w_str)");
            in.Let("w_se1", "f32x3", "w_ste.sample(w_str)");
            in.Let("w_se2", "f32x3", "w_stf.sample(w_str)");
        }
        in.Let("w_sl", "f32x3", "sc2.on_triangle(w_sc, w_se1, w_se2)");
        if (static_cast<psc2::VelocityType>(d_.emit.velocityType) == psc2::VelocityType::MeshNormal)
            in.Let("w_sn", "f32x3", "sc2.face_normal(w_se1, w_se2)");
        if (Moving())
            Note("it emits from a moving bone's part of the mesh: its particles fly in that bone's frame, not the "
                 "model's");
        return "w_sl";
    }

    /// The Spline shape: four points a segment, the segment `floor(n · t)`.
    template <class Radius>
    std::string WriteSpline(Layer& L, Program& in, const Radius& radius) {
        std::vector<Vector3f> still;
        bool moves = false;
        for (u32 k = 0;; ++k) {
            const Sc2CornRead* read = e_.lanes.find(Sub(P::SplinePoint, k));
            if (read == nullptr)
                break;
            moves = moves || read->animated;
            still.push_back({read->value[0], read->value[1], read->value[2]});
        }
        const std::size_t segments = still.size() / 4;
        if (segments == 0)
            return {};
        in.Let("w_spt", "f32", "sc2.span(" + Comp(L, in, P::LowerBound) + ", " + Comp(L, in, P::UpperBound) + ")");
        std::string t = "w_spt";
        std::string points[4];
        if (segments == 1) {
            for (u32 i = 0; i < 4; ++i)
                points[i] = reads_.Vec3(L, in, Sub(P::SplinePoint, i));
        } else {
            const std::string n = F(static_cast<f32>(segments));
            const std::string last = F(static_cast<f32>(segments - 1));
            in.Let("w_spk", "f32", "clamp(floor(w_spt * " + n + "), 0.0, " + last + ")");
            in.Let("w_spu", "f32", "w_spt * " + n + " - w_spk");
            t = "w_spu";
            for (u32 i = 0; i < 4; ++i) {
                const std::string name = "w_sp" + std::to_string(i);
                std::string value;
                if (moves) {
                    // The last segment, and each one before it over that.
                    value = reads_.Vec3(L, in, Sub(P::SplinePoint, static_cast<u32>(4 * (segments - 1)) + i));
                    for (std::size_t k = segments - 1; k-- > 0;)
                        value = "select(w_spk < " + F(static_cast<f32>(k) + 0.5f) + ", " +
                                reads_.Vec3(L, in, Sub(P::SplinePoint, static_cast<u32>(4 * k) + i)) + ", " + value +
                                ")";
                } else {
                    std::vector<Vector3f> rows;
                    for (std::size_t k = 0; k < segments; ++k)
                        rows.push_back(still[4 * k + i]);
                    Table(L, in, "w_stp" + std::to_string(i), rows);
                    value = "w_stp" + std::to_string(i) + ".sample(w_spk / " + last + ")";
                }
                in.Let(name, "f32x3", value);
                points[i] = name;
            }
        }
        in.Let("w_sl", "f32x3", "sc2.on_spline(" + points[0] + ", " + points[1] + ", " + points[2] + ", " +
                                    points[3] + ", " + t + ", " + radius() + ")");
        return "w_sl";
    }

    /// It emits from a surface whose bone moves in the model.
    bool Moving() const {
        return e_.surface && !e_.surface->still;
    }

    /// A launch that StarCraft II lays in the model's frame and the bone it is
    /// born on would turn: up, or any way, whatever the model faces.
    bool Upright() const {
        if (!Moving())
            return false;
        const auto level = [&](P property) {
            const Sc2CornRead* read = e_.lanes.find(Sub(property));
            return read == nullptr || (!read->animated && std::abs(read->value[0]) < 1.0f);
        };
        switch (static_cast<psc2::VelocityType>(d_.emit.velocityType)) {
        case psc2::VelocityType::Cone:
            return level(P::InitialYaw) && level(P::InitialPitch);
        case psc2::VelocityType::Axis:
        case psc2::VelocityType::Random:
            return true;
        default:
            return false;
        }
    }

    /// The velocity (`SampleSpawnVelocity`), in the emitter's frame.
    void WriteVelocity(Layer& L, Program& in, const std::string& local, const std::string& vt) {
        const std::string speedWave = Wave(L, in, group::Speed, vt);
        const bool endpoint = Has(AF::EmitSpeedRandomize);
        const std::string speed = endpoint ? "sc2.span(" + Comp(L, in, P::InitialSpeed) + ", " +
                                                 Comp(L, in, P::InitialSpeedRandom) + ")"
                                           : Plus(Comp(L, in, P::InitialSpeed), speedWave);
        std::string pos = local.empty() ? std::string("(w_o - w_o)") : local;
        if (e_.surface && e_.surface->modelOrigin.length() != 0.0f && !local.empty()) {
            const Vector3f o = e_.surface->modelOrigin;
            pos = "(" + pos + " - " + V3(o.x, o.y, o.z) + ")";
        }
        switch (static_cast<psc2::VelocityType>(d_.emit.velocityType)) {
        case psc2::VelocityType::Cone: {
            const std::string yaw = Plus(Comp(L, in, P::InitialYaw), Wave(L, in, group::Yaw, vt));
            const std::string pitch = Plus(Comp(L, in, P::InitialPitch), Wave(L, in, group::Pitch, vt));
            const std::string h = Plus(Comp(L, in, P::InitialHorizontal), Wave(L, in, group::Horizontal, vt));
            const std::string v = Plus(Comp(L, in, P::InitialVertical), Wave(L, in, group::Vertical, vt));
            in.Let("w_vd", "f32x3", "sc2.cone(" + yaw + ", " + pitch + ", " + h + ", " + v + ")");
            break;
        }
        case psc2::VelocityType::Radial:
            in.Let("w_vd", "f32x3", "sc2.radial(" + pos + ")");
            break;
        case psc2::VelocityType::Axis:
            in.Let("w_vd", "f32x3", "sc2.axis(" + pos + ")");
            break;
        case psc2::VelocityType::Random:
            in.Let("w_vd", "f32x3", "sc2.random_dir()");
            break;
        case psc2::VelocityType::MeshNormal:
            // Zeroed for any shape but the Mesh one.
            in.Let("w_vd", "f32x3",
                   e_.surface && !e_.surface->triangles.empty() ? std::string("w_sn") : std::string("w_o - w_o"));
            break;
        default:
            in.Let("w_vd", "f32x3", "w_o - w_o");
            break;
        }
        in.Let("w_vs", "f32", speed);
        in.Let("w_vl0", "f32x3", "w_vd * w_vs.xxx");
        in.Let("w_vl", "f32x3", Has(RF::FlattenVelocityXY) ? std::string("sc2.flatten(w_vl0)") : "w_vl0");
    }

    /// The Bezier mid key's control point (`ConvertBezierKeys`): through-point
    /// to control point at the SIZE mid time, for every channel.
    std::string BezierMid(Program& in, const std::string& k0, const std::string& k1, const std::string& k2,
                          const std::string& tag) {
        const f32 t = d_.look.midTime[mid::Size];
        const f32 inv = 1.0f - t;
        in.Let("w_bz" + tag, "f32",
               "(" + k1 + " - (" + F(t * t) + " * " + k2 + " + " + F(inv * inv) + " * " + k0 + ")) / " + F((inv + inv) * t));
        return "w_bz" + tag;
    }

    /// The three keys of size, rotation and colour (`SampleSize`,
    /// `SampleRotation`, `SampleColor`), stored for the evolve.
    void WriteKeys(Layer& L, Program& in, const std::string& vt) {
        constexpr i32 kBezier = renderer::sc2::SmoothingMode::Bezier;
        // Colour: one t per node toward the random endpoint, the mid collapse
        // with randomness on, the alpha wave on the byte.
        const std::string alphaWave = Wave(L, in, group::Alpha, vt);
        const P nodes[3] = {P::ColorStart, P::ColorMid, P::ColorEnd};
        const P randoms[3] = {P::ColorStartRandom, P::ColorMidRandom, P::ColorEndRandom};
        std::string c[3];
        std::string cr[3];
        for (int n = 0; n < 3; ++n) {
            c[n] = "w_c" + std::to_string(n);
            in.Let(c[n], "f32x4", Bytes(L, in, nodes[n]));
            if (d_.emit.colorRandom) {
                cr[n] = "w_cr" + std::to_string(n);
                in.Let(cr[n], "f32x4", Bytes(L, in, randoms[n]));
            }
        }
        if (d_.look.colorSmoothing == kBezier) {
            ColourBezier(in, c, "");
            if (d_.emit.colorRandom)
                ColourBezier(in, cr, "r");
        }
        for (int n = 0; n < 3; ++n) {
            if (d_.emit.colorRandom) {
                in.Let(c[n] + "t", "f32x4", "sc2.color_toward(" + c[n] + ", " + cr[n] + ")");
                c[n] += "t";
            }
        }
        if (d_.emit.colorRandom) {
            const f32 kCollapse = renderer::sc2::kMidTimeCollapse;
            if (d_.look.midTime[mid::Color] > kCollapse) {
                in.Let("w_c1m", "f32x4", "#f32x4(" + c[2] + ".x, " + c[2] + ".y, " + c[2] + ".z, " + c[1] + ".w)");
                c[1] = "w_c1m";
            }
            if (d_.look.midTime[mid::Alpha] > kCollapse) {
                in.Let("w_c1a", "f32x4", "#f32x4(" + c[1] + ".x, " + c[1] + ".y, " + c[1] + ".z, " + c[2] + ".w)");
                c[1] = "w_c1a";
            }
        }
        for (int n = 0; n < 3; ++n)
            in.Store("w_qc" + std::to_string(n), "f32x4",
                     alphaWave.empty() ? c[n] : "sc2.color_alpha(" + c[n] + ", " + alphaWave + ")");

        // Size: one draw lerps all three keys, then halved with the wave.
        const std::string sizeWave = Wave(L, in, group::Size, vt);
        in.Let("w_sk0", "f32x3", Vec3(L, in, P::SizeAnimation));
        std::string sizes = "w_sk0";
        if (d_.look.sizeSmoothing == kBezier) {
            const std::string m = BezierMid(in, sizes + ".x", sizes + ".y", sizes + ".z", "s");
            in.Let("w_sk1", "f32x3", "#f32x3(" + sizes + ".x, " + m + ", " + sizes + ".z)");
            sizes = "w_sk1";
        }
        if (d_.emit.sizeRandom) {
            in.Let("w_skr", "f32x3", Vec3(L, in, P::SizeRandomAnimation));
            std::string random = "w_skr";
            if (d_.look.sizeSmoothing == kBezier) {
                const std::string m = BezierMid(in, random + ".x", random + ".y", random + ".z", "sr");
                in.Let("w_skr1", "f32x3", "#f32x3(" + random + ".x, " + m + ", " + random + ".z)");
                random = "w_skr1";
            }
            in.Let("w_sk2", "f32x3", "sc2.size_toward(" + sizes + ", " + random + ")");
            sizes = "w_sk2";
        }
        in.Store("w_qsz", "f32x3",
                 EmitterKeys(e_) ? sizes
                                 : "sc2.size_half(" + sizes + ", " + (sizeWave.empty() ? "0.0" : sizeWave) + ")");

        // Rotation: radians, a draw per key, deltas under Relative.
        const std::string rotWave = Wave(L, in, group::Rotation, vt);
        in.Let("w_rk0", "f32x3", Vec3(L, in, P::RotationAnimation));
        std::string rot = "w_rk0";
        if (d_.look.rotationSmoothing == kBezier) {
            const std::string m = BezierMid(in, rot + ".x", rot + ".y", rot + ".z", "r");
            in.Let("w_rk1", "f32x3", "#f32x3(" + rot + ".x, " + m + ", " + rot + ".z)");
            rot = "w_rk1";
        }
        if (d_.emit.rotationRandom) {
            in.Let("w_rkr", "f32x3", Vec3(L, in, P::RotationRandomAnimation));
            std::string random = "w_rkr";
            if (d_.look.rotationSmoothing == kBezier) {
                const std::string m = BezierMid(in, random + ".x", random + ".y", random + ".z", "rr");
                in.Let("w_rkr1", "f32x3", "#f32x3(" + random + ".x, " + m + ", " + random + ".z)");
                random = "w_rkr1";
            }
            in.Let("w_rk2", "f32x3", "sc2.rotation_toward(" + rot + ", " + random + ")");
            rot = "w_rk2";
        }
        const std::string ov = rotWave.empty() ? "0.0" : rotWave;
        in.Let("w_ra", "f32", rot + ".x + " + ov);
        if (Has(RF::Relative)) {
            in.Let("w_rb", "f32", rot + ".y + w_ra");
            in.Let("w_rc", "f32", rot + ".z + w_rb");
        } else {
            in.Let("w_rb", "f32", rot + ".y + " + ov);
            in.Let("w_rc", "f32", rot + ".z + " + ov);
        }
        std::string rb = "w_rb";
        if (d_.emit.rotationRandom && d_.look.midTime[mid::Rotation] > renderer::sc2::kMidTimeCollapse)
            rb = "w_rc";
        in.Store("w_qrot", "f32x3",
                 "#f32x3(sc2.quant(w_ra, 32.0), sc2.quant(" + rb + ", 32.0), sc2.quant(w_rc, 32.0))");
    }

    /// `ConvertColorNode3` on the three byte nodes: the mid's control point
    /// per channel, floored at 0 and wrapped into its byte.
    void ColourBezier(Program& in, std::string (&c)[3], const std::string& tag) {
        const f32 t = d_.look.midTime[mid::Size];
        const f32 inv = 1.0f - t;
        const std::string name = "w_cb" + tag;
        in.Let(name + "v", "f32x4",
               "(" + c[1] + " - " + c[0] + " * " + Scale4(inv * inv) + " - " + c[2] + " * " + Scale4(t * t) + ") * " +
                   Scale4(renderer::sc2::kInv255 / ((inv + inv) * t)));
        in.Let(name + "c", "f32x4", "max(" + name + "v, #f32x4(0.0, 0.0, 0.0, 0.0) + " + name + "v - " + name + "v)");
        in.Let(name + "i", "i32x4", "(" + name + "c * " + Scale4(255.0f) + " + " + Scale4(0.5f) + ") as i32x4");
        in.Let(name, "f32x4", "(" + name + "i & #i32x4(255, 255, 255, 255)) as f32x4");
        c[1] = name;
    }

    static std::string Scale4(f32 k) {
        return "#f32x4(" + F(k) + ", " + F(k) + ", " + F(k) + ", " + F(k) + ")";
    }

    void WritePart() {
        Layer& L = part_;
        Program& in = L.init;
        Program& ev = L.evolve;
        const bool world = d_.emit.worldSpace;
        const InstanceType type = Type();
        const bool analytic = d_.motion.analytic;
        L.attributes.insert("Game.Scale");

        // --- init: the birth (`InitSpawned`) ---------------------------------
        in.Let("w_o", "f32x3", "extractPayloadElementF3(0)");
        in.Let("w_a0", "f32", "extractPayloadElementF1(1)");
        in.Let("w_vt", "f32", "extractPayloadElementF1(2)");
        in.Let("w_scale", "f32", "Wc3.Attributes.Scale");
        const std::string local = WriteShape(L, in);
        WriteVelocity(L, in, local, "w_vt");
        std::string flight = "w_vl";
        if (link_ != nullptr) {
            // A request scales the launch per axis: a trail's by a direction
            // of its own, an impact's by its energy (`QueueTrails`,
            // `CollideElement`).
            const f32 energy = parent_->d_.children.collisionSpawnEnergy;
            in.Let("w_rq", "f32x3", link_->trail ? std::string("sc2.random_dir()") : V3(energy, energy, energy));
            in.Let("w_vlq", "f32x3", "w_vl * w_rq");
            flight = "w_vlq";
        }

        // The life: the two keys as ENDPOINTS under LifespanRandomize.
        const std::string life = Has(AF::LifespanRandomize)
                                     ? "sc2.span(" + Comp(L, in, P::Lifetime) + ", " + Comp(L, in, P::LifetimeRandom) + ")"
                                     : Comp(L, in, P::Lifetime);
        in.Let("w_life", "f32", life);
        if (type == InstanceType::TerrainDirOriented) {
            // Too slow at birth to point anywhere, it is never drawn; and the
            // way it points stands once it slows down (`StepAnalytic`).
            in.Let("w_vq", "f32", "dot(" + flight + ", " + flight + ")");
            in.Store("w_qlife", "f32", "select(w_vq < " + F(renderer::sc2::kStillSpeedSq) + ", -1.0, w_life)");
            in.Store("w_qslow", "f32", "0.0");
            in.Store("w_qway", "f32x3", flight);
        } else {
            in.Store("w_qlife", "f32", "w_life");
        }
        WriteKeys(L, in, "w_vt");

        // Placed in the world at birth, through the emitter's frame and its
        // scale; or kept in the emitter's frame, drawn through it.
        const std::string launch = Upright() ? "w_vl" : "sc2.dir_birth(w_vl)";
        if (link_ != nullptr) {
            // At the request's point, unturned: a request is placed in its
            // parent's frame, not in the child's (`InitSpawned`).
            const std::string offset = local.empty() ? std::string() : " + " + local;
            if (world) {
                in.Let("w_bp", "f32x3", local.empty() ? std::string("w_o") : "w_o + " + local + " * w_scale.xxx");
                in.Store("w_qv0", "f32x3", flight + " * w_scale.xxx");
            } else {
                in.Let("w_bp", "f32x3", "sc2.point_into(w_o) / max(w_scale, 0.000001).xxx" + offset);
                in.Store("w_qv0", "f32x3", flight);
            }
        } else if (world) {
            in.Let("w_bp", "f32x3",
                   local.empty() ? std::string("w_o") : "w_o + sc2.dir_birth(" + local + ") * w_scale.xxx");
            if (inherit_) {
                // The normalised basis, plus the parent's velocity.
                in.Let("w_ppv", "f32x3", "extractPayloadElementF3(3)");
                in.Store("w_qv0", "f32x3", launch + " + w_ppv * (" + Comp(L, in, P::ParticleVelocity) + ").xxx");
            } else {
                in.Store("w_qv0", "f32x3", launch + " * w_scale.xxx");
            }
        } else {
            in.Let("w_bp", "f32x3", local.empty() ? std::string("w_o - w_o") : local);
            in.Store("w_qv0", "f32x3", Upright() ? "sc2.dir_into(w_vl)" : "w_vl");
            if (Moving())
                in.Store("w_qup", "f32x3", "sc2.dir_into(#f32x3(0.0, 0.0, 1.0))");
            if (Has(PF::InheritParentVelocity))
                Note("its inherited velocity does nothing in local space, as in StarCraft II");
        }
        in.Store("w_qp0", "f32x3", "w_bp");
        if (type == InstanceType::TerrainOriented || type == InstanceType::TerrainDirOriented) {
            // The ground it lies on, asked once: SC2 reads it at every step.
            in.Let("w_bw", "f32x3", world ? std::string("w_bp") : "sc2.point_now(w_bp * w_scale.xxx)");
            in.Let("w_gh", "f32x4",
                   "scene.intersect(w_bw + #f32x3(0.0, 0.0, 1.0), #f32x3(0.0, 0.0, -1.0), 8.0, true, 0)");
            in.Store("w_qgn", "f32x3", "sc2.ground_normal(w_gh)");
        }
        if (Turned())
            in.Store("w_qon", "f32x3", "extractPayloadElementF3(3)");

        // The drag constant: floored at 0.01 on the analytic path, raw on the
        // Euler one (§5.3).
        if (Noisy())
            in.Store("w_qnp", "f32", "rand(0.0, " + F(d_.motion.noiseCoherence) + ")");
        const f32 drag = d_.motion.drag;
        const std::string mass = Has(AF::MassRandomize) ? "sc2.span(" + F(d_.motion.mass) + ", " + F(d_.motion.massRandom) + ")"
                                                        : F(d_.motion.mass);
        in.Let("w_mass", "f32", mass);
        if (!e_.fields.empty())
            in.Store("w_qim", "f32", "rcp(w_mass)");
        in.Store("w_qk", "f32", analytic ? "sc2.drag_floored(" + F(drag) + ", rcp(w_mass))"
                                         : F(drag) + " * rcp(w_mass)");
        WriteMotionNotes();

        // The flip-book's random start and the random-offset variant.
        const bool randomStart = Has(PF::RandomFlipbookStart) && d_.look.flipbookColumns != 0 && d_.look.flipbookRows != 0;
        if (randomStart && std::any_of(looks_.begin(), looks_.end(), [](const auto* l) { return l->sheet.frames > 1; })) {
            const f32 cells = static_cast<f32>(d_.look.flipbookColumns) * static_cast<f32>(d_.look.flipbookRows);
            in.Let("w_fu", "f32", "rand(0.0, 1.0)");
            in.Store("w_qfs", "f32", "floor(w_fu * " + F(cells) + ")");
        }
        for (std::size_t k = 0; k < looks_.size(); ++k) {
            const u32 variants = looks_[k]->sheet.variants;
            if (variants <= 1)
                continue;
            in.Let("w_vu" + Tail(k), "f32", "rand(0.0, 1.0)");
            in.Store("w_qvar" + Tail(k), "f32",
                     "min(floor(w_vu" + Tail(k) + " * " + F(static_cast<f32>(variants)) + "), " +
                         F(static_cast<f32>(variants - 1)) + ")");
        }
        if (e_.models.size() > 1) {
            const f32 count = static_cast<f32>(e_.models.size());
            in.Let("w_mu", "f32", "rand(0.0, 1.0)");
            in.Store("w_qmdl", "f32", "min(floor(w_mu * " + F(count) + "), " + F(count - 1.0f) + ")");
        }
        if (!e_.models.empty() && TumblesAtRandom())
            in.Store("w_qmax", "f32x3", "sc2.random_dir()");
        // Type 7 in the world keeps its birth frame's rows.
        if (type == InstanceType::EmitterOriented && world) {
            in.Store("w_qex", "f32x3", "sc2.unit_or(sc2.dir_birth(#f32x3(1.0, 0.0, 0.0)), #f32x3(1.0, 0.0, 0.0))");
            in.Store("w_qey", "f32x3", "sc2.unit_or(sc2.dir_birth(#f32x3(0.0, 1.0, 0.0)), #f32x3(0.0, 1.0, 0.0))");
        }
        in.Store("w_qage", "f32", "w_a0");
        // The engine's own field says how long it lives, for whatever reads the
        // effect; the evolve is what ends it.
        in.Line("self.invLife = rcp(max(w_life, " + F(kShortestLife) + "));");
        in.Store("Enabled", "bool", "true");

        // --- evolve: where it is now, then how it looks ----------------------
        ev.Let("w_dt", "f32", "scene.dt");
        const std::string was = ev.Read("w_qage", "f32");
        ev.Let("w_age", "f32", was + " + w_dt");
        ev.Store("w_qage", "f32", "w_age");
        const std::string lf = ev.Read("w_qlife", "f32");
        ev.Let("w_t", "f32", "saturate(w_age / max(" + lf + ", 0.0001))");
        // StarCraft II retires a particle at the start of the step after its
        // death: it is drawn once more, at the end of its keys.
        // The complement as its own comparison: `lnot` is a bitwise not.
        ev.Let("w_live", "bool", was + " < " + lf);
        // The engine adds the next step to the ratio and drops what reaches 1
        // unseen, so a living one stays a step and a half short of it.
        ev.Let("w_short", "f32", "max(w_dt * 1.5, 0.02) * rcp(max(" + lf + ", " + F(kShortestLife) + "))");
        ev.Line("self.lifeRatio = select(w_live, min(w_t, max(1.0 - w_short, 0.0)), 1.0);");
        ev.Line("self.kill(" + was + " >= " + lf + ");");
        ev.Let("w_scale", "f32", "Wc3.Attributes.Scale");

        // The flight, in the particle's own space: gravity along its z.
        const Vector3f g = d_.motion.gravity3;
        const f32 gz = g.z;
        std::string ax = analytic ? "0.0" : F(g.x);
        std::string ay = analytic ? "0.0" : F(g.y);
        std::string az = F(gz);
        if (!world && Moving() && ax == "0.0" && ay == "0.0" && gz != 0.0f) {
            // Down for the model, as its bone stood at the birth.
            const std::string up = ev.Read("w_qup", "f32x3");
            ax = "(" + up + ".x * " + F(gz) + ")";
            ay = "(" + up + ".y * " + F(gz) + ")";
            az = "(" + up + ".z * " + F(gz) + ")";
        }
        const std::string k = ev.Read("w_qk", "f32");
        if (Stepped()) {
            WriteStep(L, ax, ay, az, k);
        } else {
            const std::string p0 = ev.Read("w_qp0", "f32x3");
            const std::string v0 = ev.Read("w_qv0", "f32x3");
            const std::string args = v0 + ", " + ax + ", " + ay + ", " + az + ", " + k + ", w_age";
            ev.Let("w_disp", "f32x3", "sc2.drift(" + args + ")");
            ev.Let("w_vel", "f32x3", "sc2.drift_vel(" + args + ")");
            ev.Let("w_p", "f32x3", p0 + " + w_disp");
        }
        ev.Let("w_pw", "f32x3", world ? std::string("w_p") : "sc2.point_now(w_p * w_scale.xxx)");
        if (!analytic && d_.motion.killRadius > 0.0f) {
            // The radius as authored, against the SQUARED distance (RE §17.7).
            const Vector3f o = e_.surface ? e_.surface->modelOrigin : Vector3f{0, 0, 0};
            const std::string origin = !world                ? V3(o.x, o.y, o.z)
                                       : o.length() == 0.0f ? std::string("sc2.origin_now()")
                                                            : "sc2.point_now(" + V3(o.x, o.y, o.z) + " * w_scale.xxx)";
            ev.Let("w_kr", "f32x3", "w_p - " + origin);
            ev.Line("self.kill(dot(w_kr, w_kr) > " + F(d_.motion.killRadius) + ");");
            ev.Let("w_inkr", "bool", "dot(w_kr, w_kr) <= " + F(d_.motion.killRadius));
            alive_ += " & w_inkr";
        }
        WriteChildren(L);
        if (Noisy()) {
            // Over the flight, which never knows of it (`CpuVertexBody`), in
            // the world's axes, growing up to its edge.
            reads_.Noise(L, 2);
            ev.Let("w_na", "f32", "w_age / max(" + lf + ", 0.0001)");
            const f32 edge = d_.motion.noiseEdge;
            const std::string ramp = edge > 0.0f ? " * min(w_na / " + F(edge) + ", 1.0)" : std::string();
            ev.Let("w_nk", "f32", F(d_.motion.noiseAmplitude) + ramp);
            ev.Let("w_nv", "f32x3", "sc2.noise_drift(w_age * " + F(d_.motion.noiseFrequency) + ", w_na * " +
                                        F(d_.motion.noiseCoherence) + " + " + ev.Read("w_qnp", "f32") +
                                        ") * w_nk.xxx");
            ev.Let("w_nw", "f32x3", "#f32x3(0.0 - w_nv.y, w_nv.x, w_nv.z)");
            ev.Let("w_pn", "f32x3", "w_pw + w_nw");
            drawn_ = "w_pn";
        }

        WriteLook(L, ev);
        WriteOrder(ev);
        WriteRenderer(L);
    }

    /// Its flight is no closed form: each step starts from the last.
    bool Stepped() const {
        return Collides() || !e_.fields.empty();
    }

    /// It is drawn off its path (`kEmitNoise`).
    bool Noisy() const {
        return d_.motion.noiseAmplitude > renderer::sc2::kNoiseThreshold;
    }

    /// Its steps end on the ground.
    bool Collides() const {
        return Has(PF::CollideTerrain) && !d_.motion.analytic;
    }

    /// It faces along the contact it was asked for at (`SpawnRequest`).
    bool Turned() const {
        return link_ != nullptr && !link_->trail && Type() == InstanceType::PhysicsOriented;
    }

    const Sc2CornChild* Child(bool trail) const {
        for (const Sc2CornChild& child : e_.children)
            if (child.trail == trail)
                return &child;
        return nullptr;
    }

    /// The velocity and the acceleration a step starts with.
    struct Push {
        std::string velocity;
        std::string acceleration;
    };

    /// What the fields make of @p push at @p p, each of what the one before it
    /// left (`ApplyForceFields`).
    Push WriteFields(Layer& L, const std::string& p, Push push) {
        using renderer::sc2::ForceKind;
        using renderer::sc2::ForceVolume;
        Program& ev = L.evolve;
        const bool world = d_.emit.worldSpace;
        const std::string im = ev.Read("w_qim", "f32");
        for (std::size_t k = 0; k < e_.fields.size(); ++k) {
            const Sc2CornField& f = e_.fields[k];
            const std::string n = "w_f" + std::to_string(k);
            const auto kind = static_cast<ForceKind>(f.kind);
            const auto volume = static_cast<ForceVolume>(f.volume);
            const auto value = [&](u32 of) { return Comp(L, ev, Sc2CornFieldValue(f, of)); };
            const std::string open = f.unbounded ? "true" : "false";
            const std::string grad = f.heightGradient ? "true" : "false";
            const std::string bounds = ", " + open + ", " + grad + ")";
            const std::string width = value(kSc2FieldWidth);
            const std::string height = value(kSc2FieldHeight);

            // One of its axes. Held against a local emitter's offsets it is
            // still the world's, but for the way a push goes
            // (`MoveFieldsToEmitterSpace`).
            const auto axis = [&](u32 row, bool way = false) {
                const std::string own = reads_.Vec3(L, ev, Sc2CornFieldValue(f, row));
                if (!world && way)
                    return own;
                const std::string at = n + "w" + std::to_string(row);
                if (ev.read.insert({at, at}).second)
                    ev.Let(at, "f32x3", "sc2.dir_now(" + own + ") * w_scale.xxx");
                return world ? at : "#f32x3(" + at + ".y, 0.0 - " + at + ".x, " + at + ".z)";
            };
            const bool ball = volume == ForceVolume::Sphere || volume == ForceVolume::Box;
            const std::string unit = n + "u";
            ev.Let(unit, "f32x3", "sc2.norm3(" + axis(kSc2FieldAxisZ, kind == ForceKind::Directional) + ")");
            std::string middle = reads_.Vec3(L, ev, Sc2CornFieldValue(f, kSc2FieldOrigin));
            if (world)
                middle = "sc2.point_now(" + middle + " * w_scale.xxx)";
            if (volume == ForceVolume::Cylinder) {
                // Its base, below it along its own axis.
                std::string down = unit;
                if (!world) {
                    ev.Let(n + "b", "f32x3",
                           "sc2.norm3(" + reads_.Vec3(L, ev, Sc2CornFieldValue(f, kSc2FieldAxisZ)) + ")");
                    down = n + "b";
                }
                middle += " - " + down + " * (" + height + ").xxx";
            }
            ev.Let(n + "d", "f32x3", p + " - (" + middle + ")");
            const std::string d = n + "d";
            const std::string z = ball ? n + "z" : unit;
            if (ball)
                ev.Let(z, "f32x3", axis(kSc2FieldAxisZ));
            std::string in;
            switch (volume) {
            case ForceVolume::Cylinder:
                in = "sc2.force_cylinder(" + d + ", " + z + ", " + width + ", " + height + bounds;
                break;
            case ForceVolume::Box:
                in = "sc2.force_box(" + d + ", " + axis(kSc2FieldAxisX) + ", " + axis(kSc2FieldAxisY) + ", " + z +
                     ", " + width + ", " + height + ", " + value(kSc2FieldLength) + bounds;
                break;
            case ForceVolume::Hemisphere:
                in = "sc2.force_dome(" + d + ", " + z + ", " + width + bounds;
                break;
            case ForceVolume::Cone:
                in = "sc2.force_cone(" + d + ", " + z + ", " + width + ", " + height + bounds;
                break;
            default:
                in = "sc2.force_ball(" + d + ", " + z + ", " + width + bounds;
                break;
            }
            ev.Let(n + "i", "f32x2", in);
            ev.Let(n + "s", "f32", value(kSc2FieldStrength));
            ev.Let(n + "o", "bool",
                   "(" + n + "i.x > 0.5) & (abs(" + n + "s) > 0.0000001192) & (w_dt > 0.00001)");
            const bool turns = kind == ForceKind::Vortex && volume != ForceVolume::Box;
            if (kind == ForceKind::Drag) {
                ev.Let(n + "k", "f32", "select(" + n + "o, " + n + "i.y * (1.0 - " + im + " * w_dt * " + n +
                                           "s), 1.0)");
                ev.Let(n + "v", "f32x3", push.velocity + " * " + n + "k.xxx");
                push.velocity = n + "v";
                continue;
            }
            if (turns) {
                const std::string way =
                    volume == ForceVolume::Cone
                        ? "sc2.force_screw(" + d + ", " + push.velocity + ", " + z + ", " + n + "s * " + im + " * " +
                              n + "i.y, w_dt)"
                    : volume == ForceVolume::Cylinder
                        ? "sc2.force_spin(" + d + " - " + z + " * (dot(" + z + ", " + d + ")).xxx, " + z + ", " + n +
                              "s, w_dt)"
                        : "sc2.force_spin(" + d + ", " + z + ", " + n + "s, w_dt)";
                ev.Let(n + "t", "f32x3", way);
                ev.Let(n + "v", "f32x3", "select(" + n + "o, " + n + "t, " + push.velocity + ")");
                push.velocity = n + "v";
                if (volume == ForceVolume::Sphere) {
                    ev.Let(n + "g", "f32", "select(" + n + "o, 0.0, 1.0)");
                    ev.Let(n + "a", "f32x3", push.acceleration + " * " + n + "g.xxx");
                    push.acceleration = n + "a";
                }
                continue;
            }
            ev.Let(n + "k", "f32", "select(" + n + "o, " + n + "s * " + im + " * " + n + "i.y, 0.0)");
            std::string along = "sc2.force_out(" + d + ", " + width + ", " + (f.falloff ? "true" : "false") + ", " +
                                (volume == ForceVolume::Box ? "true" : "false") + ")";
            if (kind == ForceKind::Directional)
                along = world ? unit : unit + " / max(w_scale, 0.000001).xxx";
            ev.Let(n + "a", "f32x3", push.acceleration + " + " + along + " * " + n + "k.xxx");
            push.acceleration = n + "a";
        }
        return push;
    }

    /// One step from where the last one left it (`StepEuler`), and what the
    /// ground makes of it (`CollideElement`).
    void WriteStep(Layer& L, const std::string& ax, const std::string& ay, const std::string& az,
                   const std::string& k) {
        Program& in = L.init;
        Program& ev = L.evolve;
        const bool world = d_.emit.worldSpace;
        in.Store("w_qp", "f32x3", "w_bp");
        in.Store("w_qv", "f32x3", world || !Upright() ? VelocityAtBirth() : std::string("sc2.dir_into(w_vl)"));
        std::string p = ev.Read("w_qp", "f32x3");
        std::string v = ev.Read("w_qv", "f32x3");
        // The life it came to rest at, whose angle it keeps; -1 on the move.
        std::string rest;
        std::string pull = ax + ", " + ay + ", " + az;
        if (Collides()) {
            in.Store("w_qrest", "f32", "-1.0");
            rest = ev.Read("w_qrest", "f32");
            ev.Let("w_go", "f32", "select(" + rest + " < 0.0, 1.0, 0.0)");
            pull = ax + " * w_go, " + ay + " * w_go, " + az + " * w_go";
        }
        std::string step = "w_dt";
        if (e_.preRoll > 0.0f && Has(PF::SimulateInit)) {
            in.Store("w_qlag", "f32", "w_a0");
            step = "w_dt + " + ev.Read("w_qlag", "f32");
            ev.Store("w_qlag", "f32", "0.0");
        }
        if (e_.fields.empty()) {
            const std::string args = v + ", " + pull + ", " + k + ", " + step;
            ev.Let("w_v1", "f32x3", "sc2.drift_vel(" + args + ")");
            ev.Let("w_p1", "f32x3", p + " + sc2.drift(" + args + ")");
        } else {
            if (step != "w_dt") {
                const std::string args = v + ", " + pull + ", " + k + ", " + ev.Read("w_qlag", "f32");
                ev.Let("w_v0", "f32x3", "sc2.drift_vel(" + args + ")");
                ev.Let("w_p0", "f32x3", p + " + sc2.drift(" + args + ")");
                p = "w_p0";
                v = "w_v0";
                Note("its force fields do not reach the flight before the effect starts");
            }
            ev.Let("w_fa", "f32x3", "#f32x3(" + pull + ")");
            const Push push = WriteFields(L, p, {v, "w_fa"});
            ev.Let("w_v1", "f32x3",
                   "sc2.euler_vel(" + push.velocity + ", " + push.acceleration + ", " + k + ", w_dt)");
            ev.Let("w_p1", "f32x3", p + " + w_v1 * w_dt.xxx");
        }
        if (!Collides()) {
            ev.Let("w_vel", "f32x3", "w_v1");
            ev.Let("w_p", "f32x3", "w_p1");
            ev.Store("w_qp", "f32x3", "w_p");
            ev.Store("w_qv", "f32x3", "w_vel");
            if (NeedsTravel())
                ev.Let("w_disp", "f32x3", "w_p - " + ev.Read("w_qp0", "f32x3"));
            return;
        }

        // The step as a ray, in the world.
        ev.Let("w_ca", "f32x3", world ? p : "sc2.point_now(" + p + " * w_scale.xxx)");
        ev.Let("w_cb", "f32x3", world ? std::string("w_p1") : "sc2.point_now(w_p1 * w_scale.xxx)");
        ev.Let("w_cs", "f32x3", "w_cb - w_ca");
        ev.Let("w_cl", "f32", "sqrt(dot(w_cs, w_cs))");
        ev.Let("w_cd", "f32x3", "sc2.unit_or(w_cs, #f32x3(0.0, 0.0, 1.0))");
        ev.Let("w_ch", "f32x4", "scene.intersect(w_ca, w_cd, sc2.contact_reach(w_cl, w_scale), w_live, 0)");
        ev.Let("w_cn", "f32x3", "#f32x3(w_ch.x, w_ch.y, w_ch.z)");
        ev.Let("w_ct", "f32", "sc2.contact_time(w_cd, w_cn, w_ch.w, w_cl, w_scale)");
        ev.Let("w_hit", "bool", "w_ct < 1.5");
        ev.Let("w_cw", "f32x3", "sc2.contact_point(w_ca, w_cd, w_cn, w_ch.w, w_cl, w_ct, w_scale)");
        if (!world) {
            ev.Let("w_cwl", "f32x3", "sc2.point_into(w_cw) / max(w_scale, 0.000001).xxx");
            ev.Let("w_cnl", "f32x3", "sc2.dir_into(w_cn)");
        }
        ev.Let("w_vr", "f32x3", std::string("sc2.bounce(w_v1, ") + (world ? "w_cn" : "w_cnl") + ", " +
                                    F(d_.motion.bounce) + ", " + F(d_.motion.friction) + ")");
        // Too slow to leave again, it lies where it fell.
        ev.Let("w_lay", "bool", "w_hit & (dot(w_vr, w_vr) < " + F(renderer::sc2::kRestPerDt) + " * w_dt)");
        ev.Let("w_vel", "f32x3", "select(w_hit, select(w_lay, w_vr - w_vr, w_vr), w_v1)");
        ev.Let("w_p", "f32x3", std::string("select(w_hit, ") + (world ? "w_cw" : "w_cwl") + ", w_p1)");
        ev.Let("w_rs", "f32", "select(w_lay & (" + rest + " < 0.0), w_t, " + rest + ")");
        ev.Store("w_qp", "f32x3", "w_p");
        ev.Store("w_qv", "f32x3", "w_vel");
        ev.Store("w_qrest", "f32", "w_rs");
        if (NeedsTravel())
            ev.Let("w_disp", "f32x3", "w_p - " + ev.Read("w_qp0", "f32x3"));

        // What ends it: its last bounce, or what it leaves at the contact.
        std::string die;
        const auto also = [&](const std::string& condition) {
            die += (die.empty() ? "" : " | ") + condition;
        };
        if (d_.motion.collisionDieBounce != 0) {
            in.Store("w_qbn", "f32", "0.0");
            ev.Let("w_bn", "f32", ev.Read("w_qbn", "f32") + " + select(w_hit, 1.0, 0.0)");
            ev.Store("w_qbn", "f32", "w_bn");
            also("(w_hit & (w_bn > " + F(static_cast<f32>(d_.motion.collisionDieBounce) - 0.5f) + "))");
        }
        if (Child(false) != nullptr) {
            ev.Let("w_cu", "f32", "rand(0.0, 1.0)");
            ev.Let("w_ask", "bool", "w_hit & (w_cu <= " + F(d_.children.collisionSpawnChance) + ")");
            also("w_ask");
        }
        if (d_.children.splatProjectorIndex >= 0 && d_.children.splatChance > 0.0f) {
            ev.Let("w_su", "f32", "rand(0.0, 1.0)");
            also("(w_hit & (w_su <= " + F(d_.children.splatChance) + "))");
            Note("its splats are not drawn");
        }
        if (!die.empty()) {
            ev.Let("w_die", "bool", die);
            ev.Let("w_stay", "bool", "select(w_die, 0.0, 1.0) > 0.5");
            ev.Line("self.kill(w_die);");
            alive_ += " & w_stay";
        }
    }

    /// The launch as `w_qv0` keeps it, for a second field.
    std::string VelocityAtBirth() const {
        for (auto it = part_.init.lines.rbegin(); it != part_.init.lines.rend(); ++it)
            if (it->rfind("w_qv0 = ", 0) == 0)
                return it->substr(8, it->size() - 9);
        return "w_vl";
    }

    /// The look reads how far it has come.
    bool NeedsTravel() const {
        const InstanceType type = Type();
        return (type == InstanceType::Tail || type == InstanceType::Trail) && Has(PF::ClampTailLength);
    }

    /// The children's births: a request each for a contact, and along the way
    /// at the trail's rate, one always held back (`QueueTrails`).
    void WriteChildren(Layer& L) {
        Program& in = L.init;
        Program& ev = L.evolve;
        for (std::size_t c = 0; c < e_.children.size(); ++c) {
            const Sc2CornChild& child = e_.children[c];
            children_.push_back(nullptr);
            if (child.emitter == nullptr || (!child.trail && !Collides()))
                continue;
            const std::string n = std::to_string(c);
            std::string count;
            if (child.trail) {
                in.Let("w_tfu", "f32", "rand(0.0, 1.0)");
                in.Store("w_qtf", "f32", "select(w_tfu <= " + F(d_.children.trailChance) + ", 1.0, 0.0)");
                in.Store("w_qta", "f32", "0.0");
                ev.Let("w_tsum", "f32", ev.Read("w_qta", "f32") + " + " + Comp(L, ev, P::TrailEmissionRate) + " * w_dt");
                ev.Let("w_tlay", "bool", alive_ + " & (" + ev.Read("w_qtf", "f32") + " > 0.5)");
                ev.Let("w_tn", "f32", "select(w_tlay, sc2.trail_count(w_tsum), 0.0)");
                ev.Store("w_qta", "f32", "w_tsum - w_tn");
                count = "w_tn";
            } else {
                // `RangeInt`, whose end is never reached.
                const u32 lo = d_.children.collisionSpawnMin;
                const u32 hi = d_.children.collisionSpawnMax;
                std::string many = F(static_cast<f32>(lo));
                if (hi > lo) {
                    ev.Let("w_nu", "f32", "rand(0.0, 1.0)");
                    many = "min(" + F(static_cast<f32>(lo)) + " + floor(w_nu * " + F(static_cast<f32>(hi - lo)) + "), " +
                           F(static_cast<f32>(hi - 1)) + ")";
                }
                ev.Let("w_an", "f32", "select(w_ask, " + many + ", 0.0)");
                count = "w_an";
            }
            auto writer = std::unique_ptr<Writer>(new Writer(*this, c));
            const std::string gen = "w_cg" + n;
            const std::string event = "__e_C" + n;
            in.Store("w_qcg" + n, "i32x2", "#i32x2(0, 0)");
            in.Store("w_qvt", "f32", "w_vt - w_a0");
            ev.Let(gen, "i32x3", "generate(" + ev.Read("w_qcg" + n, "i32x2") + ", " + count + ", 1.0, 0.0, 1.0)");
            ev.Let("w_cvt" + n, "f32", ev.Read("w_qvt", "f32") + " + w_age");
            std::vector<std::tuple<std::string, std::string, int>> elements;
            writer->payload_.Add("w_po", "f32x3");
            elements.emplace_back("w_pw", "w_pw", 0);
            writer->payload_.Add("w_pa", "f32");
            elements.emplace_back("0.0", "0.0", 0);
            writer->payload_.Add("w_pvt", "f32");
            elements.emplace_back("w_cvt" + n, "w_cvt" + n, 0);
            if (writer->Turned()) {
                writer->payload_.Add("w_pn", "f32x3");
                elements.emplace_back("w_cn", "w_cn", 0);
            }
            ev.Line(event + ".kick(" + AppendPayload(ev, event, events_, gen, "c" + n, elements) + ");");
            ++events_;
            ev.Store("w_qcg" + n, "i32x2", gen + ".xy");
            writer->WritePart();
            childEvents_ += writer->payload_.Event(event);
            children_.back() = std::move(writer);
        }
    }

    void WriteMotionNotes() {
        if (d_.motion.analytic)
            return;
        const u32 flags = static_cast<u32>(d_.flags);
        const u32 demote = flags & ~static_cast<u32>(PF::Sort);
        const bool sortOnly = (demote & 0x10480002u) == 0 && d_.motion.forcesFallback == 0 &&
                              d_.motion.windMultiplier < renderer::sc2::kGpuMotionGate &&
                              d_.motion.killRadius < renderer::sc2::kGpuMotionGate &&
                              d_.motion.noiseAmplitude < renderer::sc2::kGpuMotionGate &&
                              !d_.Has(psc2::ParBit::CpuBounds) && Type() != InstanceType::TerrainOriented &&
                              Type() != InstanceType::TerrainDirOriented;
        if (sortOnly)
            Note("its step-by-step motion is written in closed form (no step error)");
        if (Has(PF::CollideObjects))
            Note("it collides with the ground alone, not with objects");
    }

    /// Size, angle, colour and cell from the age (`Sc2ResolveElement`), and the
    /// quad's frame per instance type (`ExpandQuad`).
    void WriteLook(Layer& L, Program& ev) {
        const InstanceType type = Type();
        const std::string sz = ev.Read("w_qsz", "f32x3");
        const auto keys = [&](i32 mode, i32 channel, const std::string& a, const std::string& b, const std::string& c,
                              bool vector, const std::string& when = "w_t") {
            const f32 m = d_.look.midTime[channel];
            const f32 h = d_.look.midHold[channel];
            if (mode < 0 || mode > 4)
                return a;
            std::string call = Keys(mode, vector) + "(" + when + ", " + a + ", " + b + ", " + c + ", " + F(m);
            if (mode >= 3)
                call += ", " + F(h);
            return call + ")";
        };
        ev.Let("w_size", "f32", keys(d_.look.sizeSmoothing, mid::Size, sz + ".x", sz + ".y", sz + ".z", false));
        const std::string rot = ev.Read("w_qrot", "f32x3");
        std::string turning = "w_t";
        if (Collides() && type != InstanceType::TerrainDirOriented) {
            // One that came to rest keeps the angle it landed on.
            ev.Let("w_tr", "f32", "select(w_rs < 0.0, w_t, w_rs)");
            turning = "w_tr";
        }
        ev.Let("w_ang", "f32",
               keys(d_.look.rotationSmoothing, mid::Rotation, rot + ".x", rot + ".y", rot + ".z", false, turning));
        const std::string c0 = ev.Read("w_qc0", "f32x4");
        const std::string c1 = ev.Read("w_qc1", "f32x4");
        const std::string c2 = ev.Read("w_qc2", "f32x4");
        ev.Let("w_c0", "f32x3", "#f32x3(" + c0 + ".x, " + c0 + ".y, " + c0 + ".z)");
        ev.Let("w_c1", "f32x3", "#f32x3(" + c1 + ".x, " + c1 + ".y, " + c1 + ".z)");
        ev.Let("w_c2", "f32x3", "#f32x3(" + c2 + ".x, " + c2 + ".y, " + c2 + ".z)");
        ev.Let("w_rgb", "f32x3",
               keys(d_.look.colorSmoothing, mid::Color, "w_c0", "w_c1", "w_c2", true) + " * " +
                   V3(renderer::sc2::kInv255, renderer::sc2::kInv255, renderer::sc2::kInv255));
        ev.Let("w_alpha", "f32",
               keys(d_.look.colorSmoothing, mid::Alpha, c0 + ".w", c1 + ".w", c2 + ".w", false) + " * " +
                   F(renderer::sc2::kInv255));

        // The colour: the material takes the particle's colour and alpha only
        // where it says so; SC2 saturates the colour before it multiplies, and
        // the sheet's gain rides it (§7.3), what of the material moves (§7.7),
        // and the player's colour where it takes part (§7.6).
        if (std::any_of(looks_.begin(), looks_.end(), [](const auto* l) {
                return Team(*l, 0) != Sc2CornTeam::None || Team(*l, 1) != Sc2CornTeam::None;
            })) {
            L.attributes.insert("Game.TeamColor");
            ev.Let("w_team", "f32x4", "Wc3.Attributes.TeamColor");
            ev.Let("w_tc", "f32x3", "#f32x3(w_team.x, w_team.y, w_team.z)");
        }
        for (std::size_t k = 0; k < looks_.size(); ++k)
            Look(L, ev, k);

        // Hidden by its size once dead, outside its kill radius, or past the
        // eleven types the shader has; Enabled stays constant.
        ev.Let("w_show", "bool", alive_);
        if (!e_.models.empty()) {
            ModelLook(ev);
            return;
        }
        std::string position = drawn_;
        switch (type) {
        case InstanceType::Billboard:
        default:
            if (static_cast<u32>(type) > static_cast<u32>(InstanceType::Trail))
                Note("its instance type " + std::to_string(static_cast<u32>(type)) + " draws as a billboard");
            ev.Let("w_hx", "f32", "select(w_show, w_size * w_scale, 0.0)");
            ev.Store("w_size2", "f32x2", "#f32x2(w_hx, w_hx)");
            ev.Store("Rotation", "f32", StandsAsScreen() ? "0.0" : "w_ang");
            mode_ = "ScreenAligned";
            break;
        case InstanceType::Tail:
        case InstanceType::Trail: {
            // Along the velocity, the width the size and the length the tail
            // times it (`ExpandQuad`); the clamp shortens a young tail to the
            // distance it has moved (`StepAnalytic`).
            const f32 tail = d_.look.tailLength;
            const bool fixed = Has(PF::FixTailLengthOnCreation);
            std::string tl = F(tail);
            if (Has(PF::ClampTailLength)) {
                ev.Let("w_tl0", "f32", "sc2.tail_clamp(" + F(tail) + ", w_vel, w_disp, w_size, " +
                                           F(fixed ? 1.0f : 0.0f) + ")");
                tl = "w_tl0";
            }
            // The noise counts as velocity here (`ExpandQuad`).
            std::string way = "w_vel";
            if (Noisy()) {
                ev.Let("w_vn", "f32x3", d_.emit.worldSpace ? "w_vel + w_nw" : "w_vel + w_nv");
                way = "w_vn";
            }
            ev.Let("w_vm", "f32", "sqrt(dot(" + way + ", " + way + "))");
            ev.Let("w_tl", "f32", fixed ? tl : "max(" + tl + ", w_vm * " + tl + ")");
            const std::string dir = d_.emit.worldSpace ? way : "sc2.dir_now(" + way + ")";
            ev.Let("w_tdir", "f32x3", "sc2.unit_or(" + dir + ", #f32x3(0.0, 0.0, 1.0))");
            // One that stands still has no direction, and draws nothing.
            ev.Let("w_tsh", "bool", "w_show & (w_vm > 0.0000001)");
            ev.Let("w_th", "f32", "select(w_tsh, w_size * w_scale, 0.0)");
            ev.Let("w_tlen", "f32", "w_th * w_tl");
            ev.Store("w_ax0", "f32x3", "w_tdir * (w_tlen * 2.0).xxx");
            ev.Store("w_size2", "f32x2", "#f32x2(w_th, w_th)");
            if (type == InstanceType::Trail)
                position = drawn_ + " - w_tdir * w_tlen.xxx";
            mode_ = "AxisAligned";
            break;
        }
        case InstanceType::Pinned: {
            // From where it was born to where it is, its width the mean of the
            // two ends' (SC2's trapezoid loses its taper, §6), no scale.
            const std::string p0 = ev.Read("w_qp0", "f32x3");
            const std::string origin = d_.emit.worldSpace ? p0 : "sc2.point_now(" + p0 + " * w_scale.xxx)";
            ev.Let("w_pin", "f32x3", drawn_ + " - " + origin);
            position = "(" + drawn_ + " + " + origin + ") * #f32x3(0.5, 0.5, 0.5)";
            ev.Store("w_ax0", "f32x3", "w_pin");
            const f32 w = std::clamp(std::trunc(d_.look.instanceDistance * 256.0f) / 256.0f, 0.0f, 1.0f);
            ev.Let("w_pwid", "f32", "select(w_show, w_size * " + F(0.5f * (1.0f + w)) + ", 0.0)");
            ev.Store("w_size2", "f32x2", "#f32x2(w_pwid, w_pwid)");
            if (w != 1.0f)
                Note("its pinned quad's taper is drawn as its mean width");
            mode_ = "AxisAligned";
            break;
        }
        case InstanceType::SingleAxis: {
            ev.Let("w_th", "f32", "select(w_show, w_size * w_scale, 0.0)");
            ev.Store("w_ax0", "f32x3", SceneWay(d_.look.instanceAngle, 2.0f) + " * w_th.xxx");
            ev.Store("w_size2", "f32x2", "#f32x2(w_th, w_th)");
            Note("its single-axis quad keeps no turn about its normal and is mirrored across its axis");
            mode_ = "AxisAligned";
            break;
        }
        case InstanceType::FaceTravelDir:
        case InstanceType::FaceWorldDir:
        case InstanceType::PhysicsOriented:
        case InstanceType::EmitterOriented: {
            std::string right;
            std::string forward;
            if (type == InstanceType::EmitterOriented) {
                // The emitter's own rows: now in local space, at birth in the
                // world (`UnpackNormals`).
                if (d_.emit.worldSpace) {
                    right = ev.Read("w_qex", "f32x3");
                    ev.Let("w_fy", "f32x3", ev.Read("w_qey", "f32x3"));
                } else {
                    ev.Let("w_fx0", "f32x3", "sc2.norm3(sc2.dir_now(#f32x3(1.0, 0.0, 0.0)))");
                    right = "w_fx0";
                    ev.Let("w_fy", "f32x3", "sc2.norm3(sc2.dir_now(#f32x3(0.0, 1.0, 0.0)))");
                }
                ev.Let("w_ff", "f32x3", "sc2.norm3(cross(" + right + ", w_fy))");
                forward = "w_ff";
                ev.Let("w_fu", "f32x3", "w_fy");
            } else {
                std::string v;
                if (type == InstanceType::FaceTravelDir) {
                    v = FacedWay();
                } else if (type == InstanceType::FaceWorldDir) {
                    v = SceneWay(d_.look.instanceAngle);
                } else {
                    // Along the contact that asked for it; +Y for any other,
                    // which has no direction of its own.
                    v = Turned() ? ev.Read("w_qon", "f32x3") : V3(0, 0, 0);
                }
                ev.Let("w_ff", "f32x3", "sc2.face_forward(" + v + ")");
                forward = "w_ff";
                ev.Let("w_fr", "f32x3", "sc2.face_right(w_ff)");
                right = "w_fr";
                ev.Let("w_fu", "f32x3", "sc2.norm3(cross(w_ff, w_fr))");
            }
            ev.Store("w_ax0", "f32x3",
                     StandsAsScreen() ? "sc2.screen_up(" + forward + ")" : "sc2.turn_up(w_fu, " + right + ", w_ang)");
            ev.Store("w_ax1", "f32x3", forward);
            ev.Let("w_th", "f32", "select(w_show, w_size * w_scale, 0.0)");
            ev.Store("w_size2", "f32x2", "#f32x2(w_th, w_th)");
            mode_ = "PlaneAligned";
            break;
        }
        case InstanceType::TerrainOriented:
        case InstanceType::TerrainDirOriented: {
            // On the plane of the ground it was born over (§6).
            const std::string ground = ev.Read("w_qgn", "f32x3");
            if (type == InstanceType::TerrainOriented) {
                ev.Let("w_gu", "f32x3", "sc2.on_ground(" + SceneWay(d_.look.instanceAngle) + ", " + ground + ")");
                ev.Let("w_gr", "f32x3", "cross(w_gu, " + ground + ")");
                ev.Store("w_ax0", "f32x3",
                         StandsAsScreen() ? "sc2.screen_up(" + ground + ")" : "sc2.turn_up(w_gu, w_gr, w_ang)");
                ev.Let("w_th", "f32", "select(w_show, w_size * w_scale, 0.0)");
                ev.Store("w_size2", "f32x2", "#f32x2(w_th, w_th)");
            } else {
                // Stretched along the velocity's shadow by the tail length.
                const f32 tl = std::trunc(d_.look.tailLength * 32.0f) / 32.0f;
                const std::string way = ev.Read("w_qway", "f32x3");
                ev.Let("w_slow", "f32", "max(" + ev.Read("w_qslow", "f32") + ", select(dot(w_vel, w_vel) < " +
                                            F(renderer::particle::detail::kFreezeSpeedSq) + ", 1.0, 0.0))");
                ev.Store("w_qslow", "f32", "w_slow");
                ev.Let("w_way", "f32x3",
                       "select(w_slow > 0.5, sc2.unit_or(" + way + ", #f32x3(0.0, 1.0, 0.0)), w_vel)");
                ev.Store("w_qway", "f32x3", "w_way");
                ev.Let("w_gd", "f32", "dot(w_way, " + ground + ")");
                ev.Let("w_gv", "f32x3", "w_way - " + ground + " * w_gd.xxx");
                ev.Store("w_ax0", "f32x3", "sc2.unit_or(w_gv, #f32x3(0.0, 1.0, 0.0))");
                ev.Let("w_vm", "f32", "sqrt(dot(w_way, w_way))");
                ev.Let("w_th", "f32", "select(w_show, w_size * w_scale, 0.0)");
                ev.Store("w_size2", "f32x2", "#f32x2(w_th, w_th * max(" + F(tl) + ", w_vm * " + F(tl) + "))");
            }
            ev.Store("w_ax1", "f32x3", ground);
            mode_ = "PlaneAligned";
            break;
        }
        }
        ev.Store("Position", "f32x3", position);
    }

    /// It bends the scene in a shape: its quads stand as the screen does.
    bool StandsAsScreen() const {
        return std::any_of(looks_.begin(), looks_.end(),
                           [](const Sc2CornLook* look) { return look->sheet.distorts && look->sheet.upright; });
    }

    /// The velocity a facing particle faces along: StarCraft II takes a
    /// model-space one for the world's as it is (`UnpackNormals`).
    std::string FacedWay() const {
        return d_.emit.worldSpace ? "w_vel" : "sc2.scene_way(w_vel)";
    }

    /// A model that faces a fixed way turns about an axis of its own instead.
    bool TumblesAtRandom() const {
        return Type() == InstanceType::FaceWorldDir && d_.Has(psc2::RotationBit::RandomDirection);
    }

    /// Where StarCraft II turns a model's x, y and z for a particle that has not
    /// turned yet, in an unturned emitter; with @p preset, as its record turns
    /// the model before that.
    std::array<Vector3f, 3> StillPose(bool preset) const {
        psc2::ModelPoseInputs in;
        in.deathTime = 1.0f;
        in.velocity = {1.0f, 0.0f, 0.0f};
        in.instanceType = d_.look.instanceType;
        in.instanceAngle = d_.look.instanceAngle;
        if (preset) {
            in.parFlags = static_cast<u32>(PF::SwapYZOnModelParticles) & static_cast<u32>(d_.flags);
            in.legacyOrient = d_.children.modelOrientLegacy;
            in.orientVariant = d_.children.modelOrientVariant;
        }
        return psc2::QuatRows(psc2::ModelParticlePose(in).rotation);
    }

    /// A particle that is a model (`ModelParticlePose`): where it is, how large
    /// and how it is turned. The game draws a mesh without the particle's
    /// colour, so a fade shrinks it to the area it still covers.
    void ModelLook(Program& ev) {
        const InstanceType type = Type();
        // What StarCraft II turns the model's x, y and z to, in the world, and
        // what the particle's own turn goes about.
        std::array<std::string, 3> rows;
        std::string about;
        const std::array<Vector3f, 3> basis = StillPose(false);
        if (type == InstanceType::FaceWorldDir) {
            rows = {SceneWay(basis[0]), SceneWay(basis[1]), SceneWay(basis[2])};
            about = TumblesAtRandom() ? ev.Read("w_qmax", "f32x3") : rows[1];
        } else if (type == InstanceType::TerrainOriented) {
            const std::string ground = ev.Read("w_qgn", "f32x3");
            ev.Let("w_mz", "f32x3", "sc2.on_ground(" + SceneWay(d_.look.instanceAngle) + ", " + ground + ")");
            ev.Let("w_mx", "f32x3", "cross(w_mz, " + ground + ")");
            rows = {"w_mx", "cross(w_mz, w_mx)", "w_mz"};
            about = ground + " * #f32x3(-1.0, -1.0, -1.0)";
        } else if (type == InstanceType::EmitterOriented || type == InstanceType::PhysicsOriented) {
            if (type == InstanceType::EmitterOriented && d_.emit.worldSpace) {
                ev.Let("w_mx", "f32x3", ev.Read("w_qex", "f32x3"));
                ev.Let("w_mz", "f32x3", ev.Read("w_qey", "f32x3"));
            } else {
                ev.Let("w_mx", "f32x3", "sc2.norm3(sc2.dir_now(#f32x3(1.0, 0.0, 0.0)))");
                ev.Let("w_mz", "f32x3", "sc2.norm3(sc2.dir_now(#f32x3(0.0, 1.0, 0.0)))");
            }
            rows = {"w_mx", "cross(w_mz, w_mx)", "w_mz"};
            about = rows[1];
        } else {
            if (type == InstanceType::Billboard) {
                ev.Let("w_my", "f32x3", "sc2.camera_forward()");
                about = "w_my * #f32x3(-1.0, -1.0, -1.0)";
            } else {
                if (type != InstanceType::FaceTravelDir)
                    Note("its models face the way they fly, without the stretch of instance type " +
                         std::to_string(static_cast<u32>(type)));
                ev.Let("w_my", "f32x3", "sc2.face_forward(" + FacedWay() + ") * #f32x3(-1.0, -1.0, -1.0)");
                about = "w_my";
            }
            ev.Let("w_mx", "f32x3", "sc2.unit_or(cross(w_my, #f32x3(0.0, 0.0, 1.0)), #f32x3(0.0, 1.0, 0.0))");
            rows = {"w_mx", "w_my", "cross(w_mx, w_my)"};
        }
        // The `.mdx` lies a quarter turn from StarCraft II's model, and that
        // one may be turned before the basis takes it: each axis of the file
        // is one of the basis's, or its opposite.
        const std::array<Vector3f, 3> turned = StillPose(true);
        const auto axis = [&](std::size_t from, f32 sign) {
            for (std::size_t k = 0; k < 3; ++k) {
                const f32 part = sign * turned[from].dot(basis[k]);
                if (part > 0.5f)
                    return rows[k];
                if (part < -0.5f)
                    return rows[k] + " * #f32x3(-1.0, -1.0, -1.0)";
            }
            return rows[from];
        };
        ev.Let("w_mq", "f32x4",
               "sc2.quat_from_axes(" + axis(1, -1.0f) + ", " + axis(0, 1.0f) + ", " + axis(2, 1.0f) + ")");
        ev.Store("w_morient", "orientation", "transmute::<orientation>(sc2.qmul(sc2.qaxis(" + about + ", w_ang), w_mq))");

        // The emitter's scale reaches a size drawn with the particle alone.
        const std::string size =
            "max(w_size" + std::string(d_.Has(psc2::RotationBit::ElementKeys) ? " * w_scale" : "") + ", " + F(renderer::sc2::kModelScaleFloor) + ")";
        ev.Let("w_msz", "f32", size + " * sqrt(saturate(w_alpha))");
        Note("its particles are models, which the game neither tints nor fades: their opacity scales them");
        for (std::size_t k = 0; k < e_.models.size(); ++k) {
            std::string shown = "w_show";
            if (e_.models.size() > 1)
                shown += " & (abs(" + ev.Read("w_qmdl", "f32") + " - " + F(static_cast<f32>(k)) + ") < 0.5)";
            ev.Let("w_mon" + std::to_string(k), "bool", shown);
            ev.Let("w_msw" + std::to_string(k), "f32", "select(w_mon" + std::to_string(k) + ", w_msz, 0.0)");
            ev.Store("w_msize" + std::to_string(k), "f32x3", "w_msw" + std::to_string(k) + ".xxx");
        }
        ev.Store("Position", "f32x3", drawn_);
    }

    /// The names of look @p k's own fields and locals end in this.
    static std::string Tail(std::size_t k) {
        return k == 0 ? std::string() : "l" + std::to_string(k);
    }

    /// The colour of look @p k's sheet (0), its team sheet (1), the added
    /// sheet (2) and its team's (3).
    static std::string Field(std::size_t k, u32 which) {
        return k == 0 && which == 0 ? std::string("Color") : "w_color" + std::to_string(which) + Tail(k);
    }

    /// What look @p k takes of the particle: its colours, its alpha cursor and
    /// its cell.
    void Look(Layer& L, Program& ev, std::size_t k) {
        const Sc2CornLook& look = *looks_[k];
        const Sc2CornSheet& s = look.sheet;
        const std::string n = Tail(k);
        std::string fade = reads_.Times(L, ev, s.vertexAlpha ? "saturate(w_alpha)" : "1.0", look.gains.fade);
        if (look.gains.fadeScale != 1.0f)
            fade += " * " + F(look.gains.fadeScale);
        ev.Let("w_ca" + n, "f32", reads_.Times(L, ev, fade, look.gains.alpha));
        // Blend 7 fades its colour by the particle's alpha, never by the masks.
        const std::string vc = s.vertexColour ? std::string("saturate(w_rgb)") : V3(1, 1, 1);
        const auto store = [&](const Sc2CornSheet& of, const std::string& field, const std::string& local, f32 gain,
                               f32 level, const std::vector<Sc2CornProperty>& gains, bool team, bool folds) {
            std::string rgb = vc;
            if (gain != 1.0f)
                rgb += " * " + V3(gain, gain, gain);
            if (!gains.empty())
                rgb += " * (" + reads_.Times(L, ev, "1.0", gains) + ").xxx";
            if (team)
                rgb += " * w_tc";
            if (of.multiplies()) {
                ev.Let(local, "f32", Sc2Leaves(rgb) + (of.blend == 6 ? " * w_ca" + n : ""));
                ev.Store(field, "f32x4", "#f32x4(0.0, 0.0, 0.0, " + local + ")");
                return;
            }
            if (folds)
                rgb += " * w_ca" + n + ".xxx";
            if (!of.distorts)
                rgb = Sc2Shown(rgb, level);
            if (s.premultiplied && fade != "1.0")
                rgb += " * (" + fade + ").xxx";
            ev.Let(local, "f32x3", rgb);
            ev.Store(field, "f32x4", "#f32x4(" + local + ".x, " + local + ".y, " + local + ".z, " +
                                         (folds ? "1.0" : "w_ca" + n) + ")");
        };
        store(s, Field(k, 0), "w_crgb" + n, s.gain, s.level, look.gains.colour, Team(look, 0) == Sc2CornTeam::Whole,
              s.alphaInColour);
        if (Team(look, 0) == Sc2CornTeam::Added)
            store(s, Field(k, 1), "w_trgb" + n, s.teamGain, s.teamLevel, look.gains.colour, true,
                  s.teamAlphaInColour);
        if (look.add) {
            store(*look.add, Field(k, 2), "w_argb" + n, look.add->gain, look.add->level, look.gains.add,
                  Team(look, 1) == Sc2CornTeam::Whole, look.add->alphaInColour);
            if (Team(look, 1) == Sc2CornTeam::Added)
                store(*look.add, Field(k, 3), "w_atrgb" + n, look.add->teamGain, look.add->teamLevel, look.gains.add,
                      true, look.add->teamAlphaInColour);
        }
        if (Remaps(s) || (look.add && Remaps(*look.add)))
            ev.Store("w_cursor" + n, "f32",
                     F(Sc2AlphaLutCursor(std::max(s.alphaTest, look.add ? look.add->alphaTest : 0.0f))));

        // The cell: the flip-book's walk and random start, wrapped onto the
        // grid, then the variant.
        if (s.columns * s.rows > 1) {
            std::string cell = "0.0";
            if (s.frames > 1) {
                const bool grid = d_.look.flipbookColumns != 0 && d_.look.flipbookRows != 0;
                const f32 fmid = grid ? d_.look.flipbookMidTime : 1.0f;
                ev.Let("w_fc0" + n, "f32", "sc2.flip_cell(w_t, " + F(d_.look.flipbookStartInit) + ", " +
                                           F(d_.look.flipbookStartStop) + ", " + F(d_.look.flipbookEndInit) + ", " +
                                           F(fmid) + ")");
                std::string f = "w_fc0" + n;
                if (Has(PF::RandomFlipbookStart) && grid) {
                    ev.Let("w_fc1" + n, "f32", f + " + " + ev.Read("w_qfs", "f32"));
                    f = "w_fc1" + n;
                }
                ev.Let("w_fc2" + n, "f32", "sc2.wrap_cell(" + f + ", " + F(static_cast<f32>(s.gridCells)) + ")");
                f = "w_fc2" + n;
                if (s.frameStep > 1) {
                    ev.Let("w_fc3" + n, "f32", "floor(" + f + " / " + F(static_cast<f32>(s.frameStep)) + ")");
                    f = "w_fc3" + n;
                }
                cell = f;
            }
            if (s.variants > 1)
                cell = "(" + cell + " * " + F(static_cast<f32>(s.variants)) + " + " + ev.Read("w_qvar" + n, "f32") + ")";
            if (s.phases > 1 && !look.gains.phase.empty()) {
                std::string at = reads_.Comp(L, ev, look.gains.phase.front());
                if (s.lap != 0)
                    at = "sc2.wrap_cell(" + at + ", " + F(static_cast<f32>(s.lap)) + ")";
                cell = "(" + cell + " * " + F(static_cast<f32>(s.phases)) + " + " + at + ")";
            }
            ev.Store("w_cell" + n, "f32", cell);
        }
    }

    /// How the team colour takes part in the sheet of @p l (0) or its added one
    /// (1): in none where it was not written.
    static Sc2CornTeam Team(const Sc2CornLook& l, int which) {
        const Sc2CornSheet* sheet = which == 0 ? &l.sheet : l.add ? &*l.add : nullptr;
        if (sheet == nullptr || (which == 0 ? l.texturePath : l.addTexturePath).empty())
            return Sc2CornTeam::None;
        const std::string& team = which == 0 ? l.teamTexturePath : l.addTeamTexturePath;
        return sheet->team == Sc2CornTeam::Added && team.empty() ? Sc2CornTeam::None : sheet->team;
    }

    bool Remaps(const Sc2CornSheet& s) const {
        return Sc2Remaps(s) && !e_.generatedFolder.empty();
    }

    /// What orders the particles where it is not their depth, which the game
    /// sorts by itself (`DrawOrder`, sc2_compose.cpp): the height or, unsorted,
    /// the birth, and any of them the other way round. The lowest key is drawn
    /// first; what adds takes any order.
    void WriteOrder(Program& ev) {
        const bool reverse = Has(PF::SortReverse);
        if (!e_.models.empty() || (Has(PF::Sort) && !Has(PF::SortHeight) && !reverse))
            return;
        const auto ordered = [](const std::string& blend) {
            return blend == "AlphaBlend" || blend == "PremultipliedAlpha";
        };
        if (looks_.front()->sheet.distorts)
            return;
        if (std::none_of(looks_.begin(), looks_.end(), [&](const Sc2CornLook* look) {
                return ordered(look->sheet.transparentType) || (look->add && ordered(look->add->transparentType));
            }))
            return;
        std::string key = "w_age";
        if (Has(PF::Sort))
            key = Has(PF::SortHeight) ? "w_p.z" : "dot(w_pw, sc2.camera_forward())";
        ev.Store("w_sort", "f32", reverse ? key : "0.0 - " + key);
        ordered_ = true;
    }

    void WriteRenderer(Layer& L) {
        for (const Sc2CornLook* look : looks_) {
            if (look->sheet.lit && e_.generatedFolder.empty())
                Note("it is lit in StarCraft II; unlit here, the export writes no textures");
            if (look->sheet.alphaTest > 0.0f && e_.generatedFolder.empty())
                Note("its alpha test is not written: the export writes no textures");
        }
        L.events = payload_.Root() + childEvents_;
        if (e_.unseen) {
            L.properties.insert(L.properties.begin(), "Renderers = [];");
            return;
        }
        std::string list;
        // The game makes a model for each particle (`pkMeshPolicy::ProcessDrawCall`).
        for (std::size_t k = 0; k < e_.models.size(); ++k) {
            const std::string name = "w_" + tag_ + "m" + std::to_string(k);
            renderers_.Open("renderer " + name + " : Mesh");
            renderers_.Line("EnableRendering = true;");
            renderers_.Line("path = \"" + e_.models[k] + "\";");
            renderers_.Close();
            L.bind += "bind " + name + " {\n    \"Position\" -> Position;\n    \"w_msize" + std::to_string(k) +
                      "\" -> SizeScale;\n    \"w_morient\" -> Orientation;\n    \"Enabled\" -> Enabled;\n}\n";
            list += (list.empty() ? "&" : ", &") + name;
        }
        for (std::size_t k = 0; k < looks_.size(); ++k) {
            const Sc2CornLook& look = *looks_[k];
            const u32 order = e_.drawOrder + 2 * static_cast<u32>(k);
            const auto draw = [&](u32 which, const std::string& texture, const Sc2CornSheet& sheet,
                                  const std::string& blend) {
                const std::string name = "w_" + tag_ + "r" + std::to_string(which) + Tail(k);
                // What is added over the sheet draws at the next DrawOrder.
                WriteRenderer(L, name, texture, sheet, blend, Field(k, which), look.normalPath, Tail(k),
                              order + (which == 0 ? 0 : 1));
                list += (list.empty() ? "&" : ", &") + name;
            };
            draw(0, look.texturePath, look.sheet, look.sheet.transparentType);
            if (Team(look, 0) == Sc2CornTeam::Added)
                draw(1, look.teamTexturePath, look.sheet, look.sheet.teamType);
            if (look.add) {
                draw(2, look.addTexturePath, *look.add, look.add->transparentType);
                if (Team(look, 1) == Sc2CornTeam::Added)
                    draw(3, look.addTeamTexturePath, *look.add, look.add->teamType);
            }
        }
        L.properties.insert(L.properties.begin(), "Renderers = [" + list + "];");
    }

    void WriteRenderer(Layer& L, const std::string& name, const std::string& texture, const Sc2CornSheet& s,
                       const std::string& blend, const std::string& colour, const std::string& normal,
                       const std::string& tail, u32 drawOrder) {
        const bool atlas = s.columns * s.rows > 1;
        const bool lit = s.lit && !e_.generatedFolder.empty();
        const bool remap = Remaps(s) && blend != "AdditiveNoAlpha";
        if (s.distorts && texture.empty())
            Note("it bends the scene by a map, and the export writes no textures");
        if (s.distorts && s.upright)
            Note(mode_ == "AxisAligned" ? "what it bends keeps to the screen while its quads turn"
                                        : "what it bends keeps to the screen, so its quads do not turn");
        renderers_.Open("renderer " + name + " : Billboard");
        CfxOpenLook(renderers_, "Billboard", s.distorts);
        renderers_.Line("EnableRendering = true;");
        if (atlas)
            renderers_.Line("Atlas = true;");
        renderers_.Line("EnableSize2D = true;");
        if (lit)
            renderers_.Line("Lit = true;");
        if (s.softness > 0.0f)
            renderers_.Line("SoftParticles = true;");
        if (remap)
            renderers_.Line("AlphaRemap = true;");
        renderers_.Line("BillboardingMode = " + mode_ + ";");
        const bool sorted = ordered_ && !s.distorts;
        CfxBlend(renderers_, blend, sorted, s.distorts);
        if (!texture.empty())
            renderers_.Line(Sc2MapOf(s) + " = \"" + texture + "\";");
        if (atlas) {
            renderers_.Line("Atlas.Source = 1;");
            renderers_.Line("Atlas.SubDiv = (" + std::to_string(s.columns) + ", " + std::to_string(s.rows) + ");");
        }
        if (lit) {
            renderers_.Line("Lit.NormalMap = \"" + (normal.empty() ? kWc3LitNormalMap : normal) + "\";");
            renderers_.Line(std::string("Lit.SpecularMap = \"") + kWc3LitOrmMap + "\";");
        }
        if (s.softness > 0.0f)
            renderers_.Line("SoftParticles.SoftnessDistance = " + F(s.softness) + ";");
        if (remap) {
            const CornGeneratedTexture map = Sc2AlphaMap(s);
            Generated(map);
            renderers_.Line("AlphaRemap.AlphaMap = \"" + e_.generatedFolder + "/" + CornGeneratedName(map) + "\";");
        }
        if (drawOrder != 0)
            renderers_.Line("DrawOrder = " + std::to_string(drawOrder) + ";");
        renderers_.Close();

        std::string bind = "bind " + name + " {\n";
        bind += "    \"Position\" -> Position;\n";
        bind += "    \"w_size2\" -> SizeScale2;\n";
        bind += "    \"" + colour + "\" -> Color;\n";
        if (mode_ == "ScreenAligned") {
            bind += "    \"Rotation\" -> Rotation;\n";
        } else {
            bind += "    \"w_ax0\" -> Axis0;\n";
            if (mode_ == "PlaneAligned")
                bind += "    \"w_ax1\" -> Axis1;\n";
        }
        if (atlas)
            bind += "    \"w_cell" + tail + "\" -> TextureID;\n";
        if (remap)
            bind += "    \"w_cursor" + tail + "\" -> Cursor;\n";
        if (sorted)
            bind += "    \"w_sort\" -> SortKey;\n";
        bind += "    \"Enabled\" -> Enabled;\n";
        L.bind += bind + "}\n";
    }

    void Generated(CornGeneratedTexture texture) {
        if (std::find(generated_.begin(), generated_.end(), texture) == generated_.end())
            generated_.push_back(texture);
    }

    // --- the files ------------------------------------------------------------

    std::string EffectText() const {
        CfxWriter w;
        w.Line("// Generated by WhiteoutFlakes from a StarCraft II particle system");
        w.Line("// (SC2_CORN_EXPORT_DESIGN.md). Rebuild with: cornsyrup build <this>.cfxb <out>.pkb");
        w.Open("header");
        w.Line("format = \"cfx/1\";");
        w.Line("cfx_version = 100;");
        w.Line("family = Warcraft3;");
        w.Line("LayerGraphCompileCache = &graph;");
        w.Line("AttributeFlatList = &attrs;");
        w.Close();
        w.Open("attributes");
        const auto rest = [&](CornLane lane) { return e_.lanes.rest[static_cast<std::size_t>(lane)]; };
        for (const std::string& a : attributes_) {
            std::string type = "f32";
            std::string value;
            if (a == "Game.ColorMultiplier") {
                type = "f32x4";
                value = "(" + F(rest(CornLane::ColorX)) + ", " + F(rest(CornLane::ColorY)) + ", " +
                        F(rest(CornLane::ColorZ)) + ", " + F(rest(CornLane::Alpha)) + ")";
            } else if (a == "Game.LifespanMultiplier") {
                value = "(" + F(rest(CornLane::Lifespan)) + ", 0, 0, 0)";
            } else if (a == "Game.EmissionRateMultiplier") {
                value = "(" + F(rest(CornLane::EmissionRate)) + ", 0, 0, 0)";
            } else if (a == "Game.SpeedMultiplier") {
                value = "(" + F(rest(CornLane::Speed)) + ", 0, 0, 0)";
            } else if (a == "Game.TeamColor") {
                type = "f32x4";
                value = kSc2CornTeamDefault;
            } else if (a == kCornToldAttribute) {
                value = kCornToldDefault;
            } else {
                value = "(1, 0, 0, 0)";
            }
            w.Open("\"" + a + "\" : " + type);
            w.Line("default = " + value + ";");
            w.Close();
        }
        w.Close();
        w.Open("graph");
        w.Line("coordsys = (1, 5, 3, 1);");
        w.Line("spawn &w_root;");
        w.Line("&w_root emits \"Signal\" -> &w_emit;");
        w.Line("&w_emit emits \"__e_P\" -> &w_part;");
        WriteEdges(w);
        w.Line("entry;");
        w.Line("entry \"Root\" fires &w_root.\"Signal\";");
        w.Close();
        return w.Text();
    }

    void WriteEdges(CfxWriter& w) const {
        for (std::size_t c = 0; c < children_.size(); ++c) {
            if (!children_[c])
                continue;
            w.Line("&" + PartLayer() + " emits \"__e_C" + std::to_string(c) + "\" -> &" + children_[c]->PartLayer() + ";");
            children_[c]->WriteEdges(w);
        }
    }

    void WriteChildLayers(CfxWriter& w) const {
        for (const auto& child : children_) {
            if (!child)
                continue;
            w.Blank();
            WriteLayer(w, child->PartLayer(), child->part_);
            child->WriteChildLayers(w);
        }
    }

    static std::string FunctionsText() {
        return "// The `sc2` library, beside the bundle: cornsyrup.exe resolves it from here.\n"
               "import \"../cfxlib/sc2/root.cfx\";\n"
               "import \"../cfxlib/sc2/space.cfx\";\n"
               "import \"../cfxlib/sc2/emitter.cfx\";\n"
               "import \"../cfxlib/sc2/birth.cfx\";\n"
               "import \"../cfxlib/sc2/motion.cfx\";\n"
               "import \"../cfxlib/sc2/force.cfx\";\n"
               "import \"../cfxlib/sc2/noise.cfx\";\n"
               "import \"../cfxlib/sc2/look.cfx\";\n";
    }

    std::string CodeText() const {
        CfxWriter w;
        w.Open(keyedRoot_ ? "layer w_root extends sc2.RootKeyed" : "layer w_root extends sc2.Root");
        w.Line("using { \"_sd_eventStream\" = w_sd0; }");
        if (keyedRoot_) {
            w.Open("properties");
            cfx::WriteBindings(w, root_);
            w.Close();
            root_.evolve.Write(w, "evolve");
        }
        w.Close();
        w.Blank();
        WriteLayer(w, "w_emit", emit_);
        w.Blank();
        WriteLayer(w, "w_part", part_);
        WriteChildLayers(w);
        return w.Text();
    }

    const Sc2CornEmitter& e_;
    const psc2::EmitterDesc d_;
    /// The emitter's look, then a composite's further ones; none for models,
    /// which wear their own.
    std::vector<const Sc2CornLook*> looks_ = [this] {
        if (!e_.models.empty())
            return std::vector<const Sc2CornLook*>{};
        std::vector<const Sc2CornLook*> looks{&e_};
        for (const Sc2CornLook& look : e_.over)
            looks.push_back(&look);
        return looks;
    }();
    /// A child's: how it is asked for, and by which.
    const Sc2CornChild* link_ = nullptr;
    const Writer* parent_ = nullptr;
    /// Sets its layer, renderers and tables apart in the bundle.
    std::string tag_;
    std::vector<std::unique_ptr<Writer>> children_;
    std::string childEvents_;
    u32 events_ = 0;
    /// The condition a particle is drawn under, and lays its trail.
    std::string alive_ = "w_live";
    /// Where it is drawn: where it is, off its path by its noise.
    std::string drawn_ = "w_pw";
    /// Its particles are drawn by a key of their own (@ref WriteOrder).
    bool ordered_ = false;
    std::set<std::string> attributes_;
    /// What a keyed root's `evolve` adds to `sc2.RootKeyed`.
    bool keyedRoot_ = false;
    Layer root_;
    Layer emit_;
    Layer part_;
    Payload payload_;
    bool inherit_ = false;
    std::string mode_ = "ScreenAligned";
    CfxWriter ownSamplers_ = [] {
        CfxWriter w;
        w.Open("sampler w_sd0 : EventStream");
        w.Line("Times = [0];");
        w.Close();
        return w;
    }();
    CfxWriter& samplers_ = ownSamplers_;
    cfx::Sc2Reads reads_{e_.lanes, samplers_};
    CfxWriter ownRenderers_;
    CfxWriter& renderers_ = ownRenderers_;
    std::vector<std::string> notes_;
    std::vector<CornGeneratedTexture> generated_;
};

} // namespace

std::span<const CfxLibraryFile> Sc2CfxLibrary() {
    static const std::array<CfxLibraryFile, 9> kFiles = {{
        {"sc2/root.cfx", Text(cfxlib::kSc2_root_Cfx)},
        {"sc2/space.cfx", Text(cfxlib::kSc2_space_Cfx)},
        {"sc2/emitter.cfx", Text(cfxlib::kSc2_emitter_Cfx)},
        {"sc2/birth.cfx", Text(cfxlib::kSc2_birth_Cfx)},
        {"sc2/motion.cfx", Text(cfxlib::kSc2_motion_Cfx)},
        {"sc2/force.cfx", Text(cfxlib::kSc2_force_Cfx)},
        {"sc2/look.cfx", Text(cfxlib::kSc2_look_Cfx)},
        {"sc2/ribbon.cfx", Text(cfxlib::kSc2_ribbon_Cfx)},
        {"sc2/noise.cfx", Text(cfxlib::kSc2_noise_Cfx)},
    }};
    return kFiles;
}

std::string Sc2CornRefusal(const Sc2CornEmitter& emitter) {
    const psc2::EmitterDesc& d = emitter.desc->sc2;
    if (!emitter.sheet.refusal.empty())
        return emitter.sheet.refusal;
    const auto multiplies = [](const Sc2CornLook& l) { return l.sheet.multiplies(); };
    if (emitter.generatedFolder.empty() &&
        (multiplies(emitter) || std::any_of(emitter.over.begin(), emitter.over.end(), multiplies)))
        return "it multiplies the scene, which takes an alpha map, and the export writes no textures";
    if (d.Has(PF::ModelParticles) && emitter.models.empty())
        return "its particles are models, which are not written beside this export";
    if (emitter.lanes.overflow)
        return "more animated properties than lanes";
    return {};
}

Sc2CornBundleText WriteSc2CornBundle(const Sc2CornEmitter& emitter) {
    return Writer(emitter).Write();
}

} // namespace whiteout::flakes

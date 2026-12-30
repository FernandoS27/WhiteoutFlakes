#include "m2_corn_writer.h"

#include "corn_root.h"
#include "linear_light.h"
#include "multitex_particle_bake.h"
#include "refraction_particle_bake.h"
#include "restated_particle_bake.h"
#include "sc2_corn_reads.h"

#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include "renderer/particle/output/particle_geometry.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <tuple>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
namespace cross = ::whiteout::models::cross;
using PF = ::whiteout::m2::ParticleFlag;

namespace {

/// Staged (Warcraft III) units per sim unit (§5).
constexpr f32 kSimUnit = 100.0f;

/// Below this (yards) zSource is off (`kMinZSource`).
constexpr f32 kMinZSource = 0.001f;

/// A tail shorter than this (yards) on the camera's plane is drawn as a plain
/// screen quad (`kTailMinPlaneLength`).
constexpr f32 kTailMinPlane = 1.0f / 36.0f;

bool Has(u32 flags, PF bit) {
    return (flags & static_cast<u32>(bit)) != 0;
}

/// The model's 12.1 header flags (`m2::GlobalFlag`), kept on its WoW set.
u32 WowGlobalFlags(const wem::Document& doc, u32 model) {
    const wem::ProfileMaterialSet* set = doc.models[model].setFor(wem::ProfileId::Wow);
    return set != nullptr ? static_cast<u32>(set->native.value("globalFlags", 0)) : 0u;
}

/// `m2::GlobalFlag::SoftParticles`: the model's particles fade into the scene.
constexpr u32 kM2SoftParticles = 0x1000;

/// 12.1's soft-fade length, one per renderer here where the client draws one per
/// particle: the half-extents' geometric mean in yards, clamped to [0.01, 2.5]
/// (M2_FLAGS_RE.md §3.9), at the scale curve's mean over the life.
f32 SoftnessDistance(const wem::M2ParticleEmitterPayload& e, f32 simUnit) {
    std::vector<std::vector<f32>> values;
    for (const Vector2f& s : e.scales) {
        values.push_back({std::sqrt(std::fabs(s.x * s.y)) / simUnit});
    }
    const std::vector<CfxCurveKey> keys = CfxLifetimeKeys(e.scaleTimes, values);
    f64 sum = 0.0;
    constexpr u32 kSteps = 32;
    for (u32 k = 0; k <= kSteps; ++k) {
        const f32 t = static_cast<f32>(k) / static_cast<f32>(kSteps);
        f32 v = keys.empty() ? 0.0f : keys.front().values[0];
        for (std::size_t i = 1; i < keys.size(); ++i) {
            if (t <= keys[i].time) {
                const f32 span = keys[i].time - keys[i - 1].time;
                const f32 u = span > 0.0f ? (t - keys[i - 1].time) / span : 1.0f;
                v = keys[i - 1].values[0] + (keys[i].values[0] - keys[i - 1].values[0]) * std::clamp(u, 0.0f, 1.0f);
                break;
            }
            v = keys[i].values[0];
        }
        sum += v;
    }
    const f32 mean = static_cast<f32>(sum / (kSteps + 1)) * 0.5f * (e.twinkleScale.x + e.twinkleScale.y);
    return std::min(mean > 0.01f ? mean : 0.01f, 2.5f);
}

/// Whether 12.1 lights it (`CParticleEmitter2_SetupMaterial`, M2_FLAGS_RE.md
/// §5.1d): not under flag 0x1 (which the multi-texture bake sets), as a
/// refraction particle, or with blend 5 or 6.
bool LitByWow(const wem::M2ParticleEmitterPayload& e) {
    return !Has(e.flags, PF::Unlit) && !Has(e.flags, PF::Refraction) && e.blend != 5 && e.blend != 6;
}

/// The `DrawOrder` of emitter @p node's renderers. The game sorts draw calls,
/// not particles: billboards with one texture, blend and inputs share a call,
/// placed by the depth of its box's centre, so a model's calls swap as their
/// centres pass. DrawOrder leads that key, the higher drawing later
/// (`SortViewDrawCalls` 0x140305b20), so each group of emitters that would
/// share a call takes a place in 12.1's order: priority plane, then its first
/// emitter (for the emitter's own depth, which no call follows). Inside a group
/// the game still sorts the particles together.
u32 DrawOrderOf(const wem::Document& doc, u32 model, u32 node) {
    const auto& nodes = doc.models[model].nodes.nodes;
    using Key = std::tuple<i32, u32, u32, bool>;
    const auto keyOf = [&](std::size_t j) {
        const auto& e = std::get<wem::M2ParticleEmitterPayload>(nodes[j].payload);
        return Key{e.priorityPlane, e.texture, e.blend, LitByWow(e)};
    };
    // Each group's place: its plane and its first emitter.
    std::map<Key, std::pair<i32, std::size_t>> groups;
    for (std::size_t j = 0; j < nodes.size(); ++j) {
        if (nodes[j].kind == wem::NodeKind::M2ParticleEmitter && !nodes[j].removed) {
            groups.try_emplace(keyOf(j), std::get<0>(keyOf(j)), j);
        }
    }
    const auto mine = groups.find(keyOf(node));
    if (mine == groups.end()) {
        return 0;
    }
    u32 order = 0;
    for (const auto& [key, place] : groups) {
        order += place < mine->second ? 1u : 0u;
    }
    return order;
}

// ---------------------------------------------------------------------------
// Cells
// ---------------------------------------------------------------------------

/// Every f32 in (lo, hi] where the cell differs from the one before it, in order.
template <class Cell>
void Transitions(f32 lo, f32 hi, i32 cellLo, i32 cellHi, const Cell& cell,
                 std::vector<std::pair<f32, i32>>& out) {
    if (cellLo == cellHi) {
        return;
    }
    const u32 a = std::bit_cast<u32>(lo);
    const u32 b = std::bit_cast<u32>(hi);
    if (b - a <= 1) {
        out.emplace_back(hi, cellHi);
        return;
    }
    const f32 mid = std::bit_cast<f32>(a + (b - a) / 2);
    const i32 cellMid = cell(mid);
    Transitions(lo, mid, cellLo, cellMid, cell, out);
    Transitions(mid, hi, cellMid, cellHi, cell, out);
}

} // namespace

std::vector<CfxCurveKey> M2CornCellCurve(const cross::M2CellReader& reader) {
    std::vector<CfxCurveKey> keys;
    const auto cell = [&reader](f32 t) { return reader.at(t); };
    std::vector<std::pair<f32, i32>> changes;
    constexpr u32 kGrid = 65536;
    i32 prev = cell(0.0f);
    const i32 first = prev;
    for (u32 k = 1; k <= kGrid; ++k) {
        const f32 t = static_cast<f32>(k) / static_cast<f32>(kGrid);
        const i32 c = cell(t);
        if (c == prev) {
            continue;
        }
        if (reader.simple()) {
            // The simple path reads t in 16.16 steps, and the effect samples
            // on those steps: the change is at this grid point.
            changes.emplace_back(t, c);
        } else {
            Transitions(static_cast<f32>(k - 1) / static_cast<f32>(kGrid), t, prev, c, cell, changes);
        }
        prev = c;
    }
    keys.push_back({0.0f, {static_cast<f32>(first)}});
    i32 held = first;
    for (const auto& [at, to] : changes) {
        // The key before the change, one step (or ulp) down, holds what was.
        const f32 before = reader.simple() ? at - 1.0f / static_cast<f32>(kGrid)
                                           : std::nextafter(at, -1.0f);
        if (before > keys.back().time) {
            keys.push_back({before, {static_cast<f32>(held)}});
        }
        keys.push_back({at, {static_cast<f32>(to)}});
        held = to;
    }
    if (keys.back().time < 1.0f) {
        keys.push_back({1.0f, {static_cast<f32>(held)}});
    }
    return keys;
}

const char* CornGeneratedName(CornGeneratedTexture texture) {
    static constexpr const char* kD3Alpha[] = {"d3_alpha.dds",     "d3_alpha_x2.dds",  "d3_alpha_x4.dds",
                                               "d3_alpha_x8.dds",  "d3_alpha_x16.dds", "d3_alpha_x32.dds",
                                               "d3_alpha_x64.dds", "d3_alpha_x128.dds", "d3_alpha_x256.dds"};
    static_assert(std::size(kD3Alpha) == static_cast<usize>(CornGeneratedTexture::D3AlphaLutLast) -
                                             static_cast<usize>(CornGeneratedTexture::D3AlphaLut) + 1);
    if (texture >= CornGeneratedTexture::D3AlphaLut && texture <= CornGeneratedTexture::D3AlphaLutLast)
        return kD3Alpha[static_cast<usize>(texture) - static_cast<usize>(CornGeneratedTexture::D3AlphaLut)];
    static constexpr const char* kSc2Alpha[] = {
        "sc2_alpha.dds",          "sc2_alpha_x2.dds",        "sc2_alpha_x4.dds",
        "sc2_alpha_x8.dds",       "sc2_alpha_x16.dds",       "sc2_alpha_x32.dds",
        "sc2_alpha_x64.dds",      "sc2_alpha_x128.dds",      "sc2_alpha_x256.dds",
        "sc2_alpha_test.dds",     "sc2_alpha_test_x2.dds",   "sc2_alpha_test_x4.dds",
        "sc2_alpha_test_x8.dds",  "sc2_alpha_test_x16.dds",  "sc2_alpha_test_x32.dds",
        "sc2_alpha_test_x64.dds", "sc2_alpha_test_x128.dds", "sc2_alpha_test_x256.dds"};
    static_assert(std::size(kSc2Alpha) == static_cast<usize>(CornGeneratedTexture::Sc2AlphaLutLast) -
                                              static_cast<usize>(CornGeneratedTexture::Sc2AlphaLut) + 1);
    if (texture >= CornGeneratedTexture::Sc2AlphaLut && texture <= CornGeneratedTexture::Sc2AlphaLutLast)
        return kSc2Alpha[static_cast<usize>(texture) - static_cast<usize>(CornGeneratedTexture::Sc2AlphaLut)];
    switch (texture) {
    case CornGeneratedTexture::CutoffLut:
        return "wow_alpha_cutoff.dds";
    case CornGeneratedTexture::Sc2MultiplyLut:
        return "sc2_multiply.dds";
    case CornGeneratedTexture::Sc2MultiplyLut2x:
        return "sc2_multiply_x2.dds";
    default:
        break;
    }
    return "";
}

CornGeneratedTexture D3AlphaLutFor(f32 gain) {
    const i32 k = std::clamp(static_cast<i32>(std::lround(std::log2(std::max(gain, 1.0f)))), 0,
                             static_cast<i32>(CornGeneratedTexture::D3AlphaLutLast) -
                                 static_cast<i32>(CornGeneratedTexture::D3AlphaLut));
    return static_cast<CornGeneratedTexture>(static_cast<i32>(CornGeneratedTexture::D3AlphaLut) + k);
}

f32 D3AlphaLutGain(CornGeneratedTexture texture) {
    if (texture < CornGeneratedTexture::D3AlphaLut || texture > CornGeneratedTexture::D3AlphaLutLast)
        return 0.0f;
    return std::exp2(static_cast<f32>(static_cast<i32>(texture) - static_cast<i32>(CornGeneratedTexture::D3AlphaLut)));
}

CornGeneratedTexture Sc2AlphaLutFor(u32 steps, bool tested) {
    const u32 last = static_cast<u32>(CornGeneratedTexture::Sc2AlphaLutLast) -
                     static_cast<u32>(CornGeneratedTexture::Sc2AlphaTestLut);
    const CornGeneratedTexture first =
        tested ? CornGeneratedTexture::Sc2AlphaTestLut : CornGeneratedTexture::Sc2AlphaLut;
    return static_cast<CornGeneratedTexture>(static_cast<u32>(first) + std::min(steps, last));
}

f32 Sc2AlphaLutGain(CornGeneratedTexture texture) {
    if (texture < CornGeneratedTexture::Sc2AlphaLut || texture > CornGeneratedTexture::Sc2AlphaLutLast)
        return 0.0f;
    const CornGeneratedTexture first = texture >= CornGeneratedTexture::Sc2AlphaTestLut
                                           ? CornGeneratedTexture::Sc2AlphaTestLut
                                           : CornGeneratedTexture::Sc2AlphaLut;
    return std::exp2(static_cast<f32>(static_cast<i32>(texture) - static_cast<i32>(first)));
}

f32 Sc2AlphaLutCursor(f32 test) {
    return (std::round(std::clamp(test, 0.0f, 1.0f) * 255.0f) + 0.5f) / 256.0f;
}

std::string M2CornRefusal(const wem::M2ParticleEmitterPayload& e, bool bends) {
    if (e.emitterType == 4) {
        return "a bone emitter";
    }
    if (e.emitterType < 1 || e.emitterType > 3) {
        return "an emitter of unknown type " + std::to_string(e.emitterType);
    }
    if (Has(e.flags, PF::Refraction) && !bends) {
        return "a distortion particle without a baked bend map";
    }
    if (Has(e.flags, PF::MultiTexture)) {
        return "a multi-texture particle the bake did not flatten (not written yet: P3)";
    }
    return {};
}

namespace {

/// The largest value @p read's track takes: @p rest and every key.
f32 TrackMax(const wem::Document& staged, u32 model, const M2CornTrackRead& read, f32 rest) {
    f32 top = rest;
    if (!read.animated) {
        return top;
    }
    for (const wem::Clip& clip : staged.clips) {
        if (clip.model != model) {
            continue;
        }
        for (const wem::SubTrackContainer& container : clip.containers) {
            if (const wem::SubTrack* sub = container.find(read.channel)) {
                // A key's first value; a Hermite key's tangents follow it.
                const std::size_t count = sub->values.size() / sizeof(f32);
                const std::size_t stride = read.components * wem::ValuesPerKey(sub->interp);
                for (std::size_t k = 0; k < count; k += stride) {
                    f32 v = 0.0f;
                    std::memcpy(&v, sub->values.data() + k * sizeof(f32), sizeof(f32));
                    top = std::max(top, v);
                }
            }
        }
    }
    return top;
}

} // namespace

u32 M2CornClientPool(const wem::Document& staged, u32 model, u32 node, const M2CornLanePlan& lanes) {
    const auto& e = std::get<wem::M2ParticleEmitterPayload>(staged.models[model].nodes.nodes[node].payload);
    const auto& rate = lanes.tracks[static_cast<std::size_t>(M2CornTrack::EmissionRate)];
    const auto& life = lanes.tracks[static_cast<std::size_t>(M2CornTrack::Lifespan)];
    const f32 r = std::max(TrackMax(staged, model, rate, e.emissionRate), 0.0f) + std::fabs(e.emissionRateVariation);
    const f32 l = std::max(TrackMax(staged, model, life, e.lifespan), 0.0f) + std::fabs(e.lifespanVariation);
    return static_cast<u32>(std::min(std::floor(r * 1.15f * l), 4.0e9f));
}

namespace {

/// One program's text: its `needs` and its statements, and what the layer
/// must declare for them.
struct Program {
    std::vector<std::string> needs;
    std::vector<std::string> lines;

    void Need(const std::string& name, const std::string& type) {
        const std::string line = "\"" + name + "\" : " + type + ";";
        if (std::find(needs.begin(), needs.end(), line) == needs.end()) {
            needs.push_back(line);
        }
    }
    void Let(const std::string& name, const std::string& type, const std::string& expr) {
        lines.push_back("let " + name + " : " + type + " = " + expr + ";");
    }
    void Store(const std::string& name, const std::string& expr) {
        lines.push_back(name + " = " + expr + ";");
    }
    void Write(CfxWriter& w, const std::string& head) const {
        w.Open(head);
        if (!needs.empty()) {
            w.Open("needs");
            for (const std::string& n : needs) {
                w.Line(n);
            }
            w.Close();
        }
        for (const std::string& l : lines) {
            w.Line(l);
        }
        w.Close();
    }
};

struct Layer {
    std::vector<std::string> properties;
    std::set<std::string> attributes;
    std::vector<std::pair<std::string, std::string>> samplers; ///< name, handle
    Program init;
    Program evolve;
};

const char* kTrackNames[kM2CornTrackCount] = {"speed",  "speedvar", "vrange", "hrange",
                                              "gravity", "life",    "rate",   "width",
                                              "length", "zsource",  "enabled"};

class Writer {
public:
    Writer(const wem::Document& doc, u32 model, u32 node, const M2CornLanePlan& lanes,
           const M2CornOptions& options)
        : doc_(doc), model_(model), node_(node), lanes_(lanes), options_(options),
          e_(std::get<wem::M2ParticleEmitterPayload>(doc.models[model].nodes.nodes[node].payload)),
          native_(&doc.models[model].nodes.nodes[node].native), samplers_(&ownSamplers_),
          drawOrder_(DrawOrderOf(doc, model, node)) {
        const auto found = options.foreign.find({model, node});
        if (found != options.foreign.end()) {
            foreign_ = &found->second;
            particleModel_ = found->second.particleModelPath;
        }
        if (const auto* bend = native_->find(kM2CornBendNative); bend != nullptr && particleModel_.empty()) {
            distorts_ = true;
            bendGain_ = std::bit_cast<f32>(static_cast<u32>(bend->value));
            stance_ = M2BendStance(e_);
        }
    }

    /// A trail emitter of @p parent's (M2_TRAIL_EMITTER_DESIGN.md): its own
    /// Particles layer `w_trail<index>`, its samplers and renderers named apart
    /// and written into the parent's files.
    Writer(Writer& parent, const M2CornForeign::Trail& trail, const M2CornLanePlan& lanes,
           u32 index)
        : doc_(parent.doc_), model_(parent.model_), node_(parent.node_), lanes_(lanes),
          options_(parent.options_), e_(trail.emitter), native_(nullptr),
          samplers_(parent.samplers_), drawOrder_(parent.drawOrder_),
          prefix_("w_t" + std::to_string(index) + "_"), trail_(true),
          trailTexture_(trail.texturePath), trailLight_(trail.light) {}

    M2CornBundleText Write() {
        const u32 cells = std::max<u32>(e_.rows, 1) * std::max<u32>(e_.columns, 1);
        const bool randomBase = Has(e_.flags, PF::RandFlipbookStart) && cells > 1;

        WriteEmitter(cells, randomBase);
        WriteParticles(cells);
        // The trails the record names, each driven by every live particle: the
        // client adopts at most four, and none that is itself a model particle,
        // a trail of trails or a bone emitter (`AttachTrailEmitters`).
        if (foreign_ != nullptr) {
            for (const std::string& note : foreign_->notes) {
                notes_.push_back(note);
            }
            for (const M2CornForeign::Trail& trail : foreign_->trails) {
                const u32 k = static_cast<u32>(trails_.size());
                if (k >= 4) {
                    break;
                }
                if (!M2CornRefusal(trail.emitter).empty() || !trail.emitter.particleModel.empty() ||
                    !trail.emitter.trailModel.empty()) {
                    notes_.push_back("its trail emitter " + std::to_string(k) + " is not written: " +
                                     (M2CornRefusal(trail.emitter).empty() ? std::string("its shape")
                                                                           : M2CornRefusal(trail.emitter)));
                    continue;
                }
                trailPlans_.push_back(std::make_unique<M2CornLanePlan>(M2CornStaticLanes(trail.emitter)));
                auto writer = std::make_unique<Writer>(*this, trail, *trailPlans_.back(), k);
                writer->WriteTrail();
                WriteTrailDrive(*writer, k);
                for (const std::string& note : writer->notes_) {
                    notes_.push_back("its trail " + std::to_string(k) + ": " + note);
                }
                trails_.push_back(std::move(writer));
            }
        }
        particles_.properties.insert(particles_.properties.begin(), RendererList());
        // Without the list cornsyrup drops the layer's `event` blocks, and a
        // trail reads its payload as zeros: born on the world's origin.
        if (!trails_.empty()) {
            particles_.properties.insert(particles_.properties.begin(), "Events = [];");
        }

        M2CornBundleText out;
        out.files.emplace_back("effect.cfx", EffectText());
        out.files.emplace_back("functions.cfx", FunctionsText());
        out.files.emplace_back("samplers.cfx", samplers_->Text());
        out.files.emplace_back("renderers.cfx", RenderersText());
        out.files.emplace_back("code.cfx", CodeText());
        out.textures = textures_;
        out.generated = generated_;
        for (const auto& trail : trails_) {
            for (const CornGeneratedTexture g : trail->generated_) {
                if (std::find(out.generated.begin(), out.generated.end(), g) == out.generated.end()) {
                    out.generated.push_back(g);
                }
            }
        }
        out.notes = notes_;
        return out;
    }

private:
    /// A trail's Particles layer, as a parent drives it: born where the
    /// parent's particle is, in the world.
    void WriteTrail() {
        const u32 cells = std::max<u32>(e_.rows, 1) * std::max<u32>(e_.columns, 1);
        payload_ = {{"w_origin", "f32x3"}, {"w_basecell", "f32"}};
        if (Has(e_.flags, PF::WorldSpace)) {
            notes_.push_back("it rides its emitter's frame in the client, and is written in the world's");
        }
        if (Has(e_.flags, PF::InheritVelocity)) {
            notes_.push_back("its inherited velocity (its parent particle's) is not written");
        }
        WriteParticles(cells);
        particles_.properties.insert(particles_.properties.begin(), RendererList());
    }

    std::string RendererList() const {
        std::string list;
        for (const Renderer& r : renderers_) {
            list += (list.empty() ? "&" : ", &") + prefix_ + r.name;
        }
        return "Renderers = [" + list + "];";
    }

    /// The node native @p key, or @p fallback for a trail (no node of its own).
    i64 Native(const char* key, i64 fallback) const {
        return native_ != nullptr ? native_->value(key, fallback) : fallback;
    }

    /// A global sampler handle, named apart per trail.
    std::string Handle(const std::string& name) const {
        return prefix_ + name;
    }
    const M2CornTrackRead& Track(M2CornTrack t) const {
        return lanes_.tracks[static_cast<std::size_t>(t)];
    }

    /// The expression that reads component @p c of @p track in @p layer.
    std::string Read(Layer& layer, Program& program, M2CornTrack track, u32 c = 0) {
        const M2CornTrackRead& read = Track(track);
        if (!read.animated) {
            return CfxFloat(read.value[c]);
        }
        if (!read.clocked) {
            const CornLane lane = read.lanes[c];
            layer.attributes.insert(CornLaneAttribute(lane));
            return CornLaneRead(lane);
        }
        // Through the clock: the track's curve over the lane that carries it.
        const std::string name = std::string("w_k_") + kTrackNames[static_cast<std::size_t>(track)];
        const std::string value = name + "_v";
        const u32 comps = read.components;
        const std::string ctype = comps == 3 ? "samplerCurve3C" : "samplerCurve1C";
        if (clockCurves_.insert(track).second) {
            std::vector<CfxCurveKey> keys = M2CornClockedCurve(doc_, model_, lanes_, track);
            if (keys.empty()) {
                keys.push_back({0.0f, std::vector<f32>(comps, M2CornFillValue(track))});
            }
            samplers_->Blank();
            for (const std::string& line : Split(CfxCurve(Handle(name + "_curve"), comps, keys))) {
                samplers_->Line(line);
            }
        }
        if (std::find_if(layer.samplers.begin(), layer.samplers.end(),
                         [&](const auto& s) { return s.first == name; }) == layer.samplers.end()) {
            layer.samplers.emplace_back(name, Handle(name + "_curve"));
        }
        program.Need(name, ctype);
        const std::string clock = "w_clock";
        if (std::find(programClocks_.begin(), programClocks_.end(), &program) == programClocks_.end()) {
            layer.attributes.insert(CornLaneAttribute(lanes_.clock.lane));
            program.Let(clock, "f32", CornLaneRead(lanes_.clock.lane));
            programClocks_.push_back(&program);
        }
        if (programValues_.insert({&program, value}).second) {
            program.Let(value, comps == 3 ? "f32x3" : "f32", name + ".sample(" + clock + ")");
        }
        static const char* kSwizzle[3] = {".x", ".y", ".z"};
        return comps == 3 ? value + kSwizzle[c] : value;
    }

    static std::vector<std::string> Split(const std::string& text) {
        std::vector<std::string> out;
        std::size_t at = 0;
        while (at < text.size()) {
            const std::size_t end = text.find('\n', at);
            out.push_back(text.substr(at, end == std::string::npos ? std::string::npos : end - at));
            if (end == std::string::npos) {
                break;
            }
            at = end + 1;
        }
        return out;
    }

    // --- the Emitter layer ---------------------------------------------------

    void WriteEmitter(u32 cells, bool randomBase) {
        Layer& L = emitter_;
        L.properties = {"Events = [];"};
        const bool squirt = Has(e_.flags, PF::Squirt);
        const bool inheritVelocity = Has(e_.flags, PF::InheritVelocity);
        const bool lod = !Has(e_.flags, PF::LodIgnoreDistance);
        // A pool small enough to bind is a ring (§6.3); a spawn it has no
        // slot for is dropped.
        const u32 cap = M2CornClientPool(doc_, model_, node_, lanes_);
        ring_ = cap <= kM2CornRingSlots;
        inheritVelocity_ = inheritVelocity;
        if (cap == 0) {
            notes_.push_back("the client's pool for it holds no particle, so it never draws");
        }

        Program& in = L.init;
        in.Need("w_acc", "i32x2");
        in.Need("w_prev", "f32x3");
        in.Need("w_basecell", "f32");
        if (squirt) {
            in.Need("w_sqlast", "f32");
        }
        if (inheritVelocity) {
            in.Need("w_vt", "f32");
            in.Need("w_ev", "f32x3");
        }
        if (ring_) {
            in.Need("w_clk", "f32");
            in.Need("w_ra", "f32x4");
            in.Need("w_rb", "f32x4");
        }
        in.lines.push_back("self.invLife = 0.0;");
        in.Store("w_acc", "#i32x2(0, 0)");
        in.Let("w_o", "f32x3", "wow.origin()");
        in.Store("w_prev", "w_o");
        if (randomBase) {
            // RandFlipbookStart: one cell for the whole emitter.
            in.Let("w_r", "f32", "rand(0.0, 1.0)");
            in.Store("w_basecell", "min(floor(w_r * " + CfxFloat(static_cast<f32>(cells)) + "), " +
                                       CfxFloat(static_cast<f32>(cells - 1)) + ")");
        } else {
            in.Store("w_basecell", "0.0");
        }
        if (squirt) {
            in.Store("w_sqlast", "0.0");
        }
        const bool varies = e_.emissionRateVariation != 0.0f;
        const auto rateOf = [&](const std::string& key) {
            return varies ? "wow.rate(" + key + ", " + CfxFloat(e_.emissionRateVariation) + ")" : "max(" + key + ", 0.0)";
        };
        const auto squirtKey = [](const std::string& enabled, const std::string& key) {
            return "select(" + enabled + " > 0.5, max(" + key + ", 0.0), 0.0)";
        };
        keyedRoot_ = Track(M2CornTrack::EmissionRate).animated || Track(M2CornTrack::Enabled).animated;
        if (keyedRoot_) {
            // The share of the update before, which ran on the defaults, at the
            // rate of this one (`wow.RootKeyed`): a stream's rate, a squirt's
            // whole burst.
            Program& first = root_.evolve;
            const std::string key = Read(root_, first, M2CornTrack::EmissionRate);
            const std::string on = Read(root_, first, M2CornTrack::Enabled);
            first.Let("w_frate", "f32", rateOf(key));
            if (squirt) {
                first.Let("w_fkey", "f32", squirtKey(on, key));
                first.Let("w_first", "f32", "wow.squirt_amount(w_frate, w_fkey, 0.0)");
            } else {
                first.Let("w_first", "f32", "select(" + on + " > 0.5, w_frate, 0.0)");
            }
            for (const std::string& need : CornRootNeeds()) {
                first.needs.push_back(need);
            }
            for (const std::string& line : CornRootLines(std::array{CornRootSignal{"Signal", "", "", {"w_first"}}})) {
                first.lines.push_back(line);
            }
            in.Need("w_owed", "f32");
            in.Let("w_sig", "f32", "extractPayloadElementF1(0)");
            in.Store("w_owed", "w_sig");
        }
        if (inheritVelocity) {
            in.Store("w_vt", "0.0");
            in.Store("w_ev", "w_o - w_o");
        }
        if (ring_) {
            // Death times; one in the past is a free slot.
            in.Store("w_clk", "0.0");
            in.Store("w_ra", "#f32x4(-1.0, -1.0, -1.0, -1.0)");
            in.Store("w_rb", "#f32x4(-1.0, -1.0, -1.0, -1.0)");
        }

        Program& ev = L.evolve;
        ev.Need("w_acc", "i32x2");
        ev.Need("w_prev", "f32x3");
        ev.Need("w_basecell", "f32");
        if (squirt) {
            ev.Need("w_sqlast", "f32");
        }
        if (inheritVelocity) {
            ev.Need("w_vt", "f32");
            ev.Need("w_ev", "f32x3");
        }
        if (ring_) {
            ev.Need("w_clk", "f32");
            ev.Need("w_ra", "f32x4");
            ev.Need("w_rb", "f32x4");
        }
        ev.Let("w_running", "bool", "effect.isRunning()");
        ev.lines.push_back("self.kill(lnot(w_running));");
        if (ring_ || inheritVelocity) {
            ev.Let("w_dt", "f32", "scene.dt");
        }
        ev.Let("w_last", "f32x3", "w_prev");
        ev.Let("w_now", "f32x3", "wow.origin()");
        ev.Let("w_accum", "i32x2", "w_acc");
        ev.Let("w_base", "f32", "w_basecell");
        const std::string rateKey = Read(L, ev, M2CornTrack::EmissionRate);
        const std::string enabled = Read(L, ev, M2CornTrack::Enabled);
        std::string rate = rateOf(rateKey);
        if (lod) {
            // The client's distance fade, after the variation draw.
            ev.Let("w_lod", "f32", "wow.lod(w_now)");
            rate += " * w_lod";
        }
        ev.Let("w_rate", "f32", rate);
        if (keyedRoot_) {
            // What update 1 left owing, paid on the emitter's first frame.
            ev.Need("w_owed", "f32");
            ev.Let("w_ow", "f32", lod ? "w_owed * w_lod" : "w_owed");
            ev.Store("w_owed", "0.0");
        }
        if (squirt) {
            // A burst on the enabled key's rising edge, and no stream.
            ev.Let("w_sl", "f32", "w_sqlast");
            ev.Let("w_keye", "f32", squirtKey(enabled, rateKey));
            // A key still up is the same burst, not a second one.
            const std::string burst = keyedRoot_ ? "max(wow.squirt_amount(w_rate, w_keye, w_sl), floor(w_ow))"
                                                 : "wow.squirt_amount(w_rate, w_keye, w_sl)";
            // No more than the client's pool holds: a burst stops when it runs
            // out of slots (`Emitter2::EmitStep`), which a short-lived one
            // does — `(int)(1.15 · rate · life)` under `(int)rate`.
            ev.Let("w_amount", "f32",
                   ring_ ? burst
                         : "min(" + burst + ", " + CfxFloat(static_cast<f32>(std::min<u32>(cap, 1u << 20))) + ")");
            ev.Store("w_sqlast", "w_keye");
        } else {
            const std::string amount = "wow.emit_amount(w_rate, " + enabled + ")" +
                                       (keyedRoot_ ? " + wow.emit_amount(w_ow, 1.0)" : "");
            if (varies) {
                ev.Let("w_amt", "f32", amount);
                ev.Let("w_amount", "f32", PayDebt(L, ev, "w_debt", "w_amt", "w_db"));
            } else {
                ev.Let("w_amount", "f32", amount);
            }
        }
        ev.Let("w_gen0", "i32x3", "generate(w_accum, w_amount, 1.0, 0.0, 1.0)");
        if (ring_) {
            WriteRing(L, ev, cap);
        } else {
            ev.Let("w_gen", "i32x3", "w_gen0");
        }
        if (inheritVelocity) {
            // The emitter's travel, resampled every 1/30 s; the client keeps
            // it only while its pool is empty, which CORN cannot see (§6.2).
            ev.Let("w_vt0", "f32", "w_vt + w_dt");
            ev.Let("w_ev0", "f32x3", "w_ev");
            ev.Let("w_smp", "bool", "w_vt0 > 0.033333335");
            ev.Let("w_evs", "f32", "0.033333335 / max(w_vt0, 0.000001) * " + CfxFloat(e_.inheritVelocityScale));
            ev.Let("w_ev1", "f32x3", "select(w_smp, (w_now - w_last) * w_evs.xxx, w_ev0)");
            ev.Store("w_ev", "w_ev1");
            ev.Store("w_vt", "select(w_smp, 0.0, w_vt0)");
        }

        // What each newborn is handed: where it starts (along the emitter's
        // path over the frame, lerped, or where the emitter stands under
        // InheritPosition), the base cell, and what the options need.
        ev.Let("w_key", "i32", "__e_Child.initPayload(0, w_gen)");
        const bool inherit = Has(e_.flags, PF::InheritPosition);
        std::string chain = "w_key";
        payload_.clear();
        const auto append = [&](const std::string& name, const std::string& type, const std::string& from,
                                const std::string& to, int lerp) {
            const u32 element = static_cast<u32>(payload_.size());
            const std::string e = "w_e" + std::to_string(element);
            const std::string k = "w_k" + std::to_string(element);
            ev.Let(e, "i32", "buildPayloadElement(w_gen, " + from + ", " + to + ", " + std::to_string(lerp) + ")");
            ev.Let(k, "i32", "__e_Child.appendPayload(" + chain + ", " + std::to_string(element) + ", " + e + ")");
            chain = k;
            payload_.emplace_back(name, type);
            return element;
        };
        if (inherit) {
            append("w_origin", "f32x3", "w_now", "w_now", 0);
        } else {
            append("w_origin", "f32x3", "w_last", "w_now", 1);
        }
        append("w_basecell", "f32", "w_base", "w_base", 0);
        if (inheritVelocity) {
            evElement_ = append("w_pev", "f32x3", "w_ev1", "w_ev1", 0);
        }
        if (ring_) {
            if (LifeVaries()) {
                varqElement_ = append("w_pq", "f32", "w_pq", "w_pq", 0);
            }
            ageElement_ = append("w_pa", "f32", "w_pa", "w_pa", 0);
        }
        ev.lines.push_back("__e_Child.kick(" + chain + ");");
        // The planned spawns drain the accumulator whether the pool served
        // them or not: an unserved one is dropped, not deferred.
        ev.Store("w_acc", "w_gen0.xy");
        ev.Store("w_prev", "w_now");
        notes_.push_back("its rate is written at full particle density");
    }

    /// What `generate` may take of @p amount. The client's accumulator is
    /// signed, so a variation draw below zero drains it, but the game's
    /// `generate` clamps its own at zero (`_BuildOutputGeneratorKeys`): the
    /// part below zero waits in the field @p debt until later amounts pay it.
    static std::string PayDebt(Layer& L, Program& ev, const std::string& debt, const std::string& amount,
                               const std::string& tag) {
        L.init.Need(debt, "f32");
        L.init.Store(debt, "0.0");
        ev.Need(debt, "f32");
        ev.Let(tag + "r", "f32", debt);
        ev.Let(tag + "s", "f32", tag + "r + " + amount);
        ev.Store(debt, "min(" + tag + "s, 0.0)");
        return "max(" + tag + "s, 0.0)";
    }

    /// The client's pool of @p cap slots as a ring of death times: the frame's
    /// newborns take free slots and the rest are dropped. The newborns of one
    /// frame share one variance draw and one birth age, so their deaths are
    /// known here.
    ///
    /// `generate` answers (carry, running total, the batch's key), and the
    /// batch's count lives behind the key, so a smaller batch is a second call:
    /// the first is the client's count, and its carry is kept, the second
    /// spawns what the pool serves. Where nothing is dropped the two are the
    /// same call.
    void WriteRing(Layer& L, Program& ev, u32 cap) {
        static const char* kLane[4] = {".x", ".y", ".z", ".w"};
        const auto slot = [](u32 k) {
            return std::string(k < 4 ? "w_ra0" : "w_rb0") + kLane[k % 4];
        };
        ev.Let("w_ck", "f32", "w_clk + w_dt");
        ev.Let("w_ra0", "f32x4", "w_ra");
        ev.Let("w_rb0", "f32x4", "w_rb");
        std::string alive = "0.0";
        for (u32 k = 0; k < cap; ++k) {
            alive += " + select(w_ck < " + slot(k) + " - 0.00001, 1.0, 0.0)";
        }
        ev.Let("w_alive", "f32", alive);
        ev.Let("w_free", "f32", CfxFloat(static_cast<f32>(cap)) + " - w_alive");
        ev.Let("w_cnt", "f32", "(w_gen0.y - w_accum.y) as f32");
        ev.Let("w_n", "f32", "min(w_cnt, w_free)");
        ev.Let("w_gen", "i32x3", "generate(w_accum, w_amount - (w_cnt - w_n), 1.0, 0.0, 1.0)");
        // What the second call spawned, which its rounding decides.
        ev.Let("w_got", "f32", "(w_gen.y - w_accum.y) as f32");
        ev.Let("w_pr", "f32", "rand(-1.0, 1.0)");
        if (LifeVaries()) {
            ev.Let("w_pq", "f32", "rand(-1.0, 1.0)");
        }
        ev.Let("w_pa", "f32", "w_pr * w_dt");
        const std::string life = Read(L, ev, M2CornTrack::Lifespan);
        ev.Let("w_death", "f32",
               "w_ck + wow.life(" + std::string(LifeVaries() ? "w_pq" : "0.0") + ", " +
                   CfxFloat(e_.lifespanVariation) + ", " + life + ") - w_pa");
        std::string rem = "w_got";
        std::array<std::string, kM2CornRingSlots> next;
        for (u32 k = 0; k < kM2CornRingSlots; ++k) {
            if (k >= cap) {
                next[k] = "-1.0";
                continue;
            }
            const std::string put = "w_put" + std::to_string(k);
            ev.Let(put, "bool", "(w_ck >= " + slot(k) + " - 0.00001) & (" + rem + " > 0.5)");
            ev.Let("w_s" + std::to_string(k), "f32", "select(" + put + ", w_death, " + slot(k) + ")");
            ev.Let("w_rem" + std::to_string(k), "f32", rem + " - select(" + put + ", 1.0, 0.0)");
            rem = "w_rem" + std::to_string(k);
            next[k] = "w_s" + std::to_string(k);
        }
        ev.Store("w_ra", "#f32x4(" + next[0] + ", " + next[1] + ", " + next[2] + ", " + next[3] + ")");
        ev.Store("w_rb", "#f32x4(" + next[4] + ", " + next[5] + ", " + next[6] + ", " + next[7] + ")");
        ev.Store("w_clk", "w_ck");
    }

    // --- the Particles layer -------------------------------------------------

    void WriteParticles(u32 cells) {
        Layer& L = particles_;
        L.attributes.insert("Game.Scale");

        // 0x10 set: the emitter's frame. A trail is born in the world wherever
        // its parent's particle is, and stays there.
        const bool modelSpace = !trail_ && Has(e_.flags, PF::WorldSpace);
        const bool sphere = e_.emitterType == 2;
        const bool inheritBoneScale = Has(e_.flags, PF::InheritBoneScale);
        const bool unscaledVary = Has(e_.flags, PF::UnscaledSizeVariation);
        const bool spins = e_.spin != 0.0f || e_.spinVariation != 0.0f;
        const bool negate = spins && Has(e_.flags, PF::NegateSpinRandom);
        const bool follow = Has(e_.flags, PF::FollowPosition);
        // Retail's rule (`CM2Model_InitializeLoaded`, 0x1418B9272, and 6.0.1's
        // 0x100F5789E alike): a sphere with the record's 0x80.
        const bool implode = sphere && Has(e_.flags, PF::ImplosionFilter);
        twinkles_ = e_.twinklePercent < 1.0f || e_.twinkleScale.x != e_.twinkleScale.y;

        // HeadStyle and TailStyle; a record with neither draws a head, as our
        // renderer does (`M2ModelAdapter`).
        const bool tails = Has(e_.flags, PF::TailStyle);
        const bool heads = Has(e_.flags, PF::HeadStyle) || !tails;

        const cross::M2CellReader head = cross::M2CellReader::Head(e_);
        const cross::M2CellReader tailCells = cross::M2CellReader::Tail(e_);
        const bool atlas = cells > 1;
        const bool randomCell = atlas && head.empty() && Has(e_.flags, PF::ChooseRandomTexture);
        const bool keyedCell = atlas && !head.empty();
        // A multi-texture particle's baked sheet may hold variants of its
        // layers, one after another (§7): each particle draws one at birth, into
        // its base cell.
        const i64 variants = atlas ? Native(kM2CornVariantsNative, 1) : 1;
        const i64 stride = Native(kM2CornVariantStrideNative, 0);
        const bool varies = variants > 1 && stride > 0 && keyedCell;
        // The base cell rides with the particle for whichever track is keyed.
        const bool needBase = keyedCell || (tails && atlas && !tailCells.empty());

        // Sizes: a quad the two half-extents of which can differ draws 2D.
        bool square = true;
        for (const Vector2f& s : e_.scales) {
            square = square && s.x == s.y;
        }
        const bool size2d = !square || (unscaledVary && (e_.scaleVariation.x != 0.0f ||
                                                         e_.scaleVariation.y != 0.0f));
        size2d_ = size2d;
        atlas_ = atlas;

        // The per-particle draws: [cell] then size jitter, and the spin's own
        // stream from the same start, as the client reads its seed. None past
        // the last a variation reads.
        const u32 drawsForSize = randomCell ? 1u : 0u;
        const bool jitterX = e_.scaleVariation.x != 0.0f;
        const bool jitterY = unscaledVary && e_.scaleVariation.y != 0.0f;
        const u32 spinDraws = (e_.baseSpinVariation != 0.0f ? 1u : 0u) + (e_.spinVariation != 0.0f ? 1u : 0u);
        const u32 draws = std::max<u32>(drawsForSize + (jitterY ? 2u : jitterX ? 1u : 0u), spinDraws);

        Program& in = L.init;
        in.Need("w_pos", "f32x3");
        in.Need("w_vel", "f32x3");
        in.Need("w_age", "f32");
        if (LifeVaries()) {
            in.Need("w_varq", "f32");
        }
        for (u32 d = 0; d < draws; ++d) {
            in.Need("w_r" + std::to_string(d), "f32");
        }
        if (needBase) {
            in.Need("w_base", "f32");
        }
        if (randomCell) {
            in.Need("w_rcell", "f32");
        }
        if (negate) {
            in.Need("w_neg", "f32");
        }
        if (follow) {
            in.Need("w_lo", "f32x3");
        }
        if (twinkles_) {
            in.Need("w_tseed", "f32");
        }
        in.Need("Enabled", "bool");

        in.Let("w_origin", "f32x3", "extractPayloadElementF3(0)");
        in.Let("w_basecell", "f32", "extractPayloadElementF1(1)");
        in.Let("w_scale", "f32", "Wc3.Attributes.Scale");
        const std::string width = Read(L, in, M2CornTrack::Width);
        const std::string length = Read(L, in, M2CornTrack::Length);
        const std::string vrange = Read(L, in, M2CornTrack::VerticalRange);
        const std::string hrange = Read(L, in, M2CornTrack::HorizontalRange);
        const std::string speed = Read(L, in, M2CornTrack::Speed);
        const std::string speedVar = Read(L, in, M2CornTrack::SpeedVariation);
        // zSource aims the velocity from a point on the emitter's axis
        // instead of the angles, wherever it is above the floor.
        const M2CornTrackRead& zs = Track(M2CornTrack::ZSource);
        const bool aims = zs.animated || zs.value[0] > kMinZSource;
        const std::string dirName = aims ? "w_dir1" : "w_dir";
        if (sphere) {
            // Radius, then the direction, then the speed.
            in.Let("w_radius", "f32", "wow.sphere_radius(" + width + ", " + length + ")");
            in.Let("w_dir0", "f32x3", "wow.sphere_dir(" + vrange + ", " + hrange + ")");
            in.Let("w_local", "f32x3", "w_dir0 * w_radius.xxx");
            in.Let(dirName, "f32x3",
                   Has(e_.flags, PF::HemisphereUpDirection) ? "#f32x3(0.0, 0.0, 1.0)" : "w_dir0");
            in.Let("w_speed", "f32", "wow.speed(" + speed + ", " + speedVar + ")");
        } else if (e_.emitterType == 3) {
            // A point on the polyline between the two area tracks' values,
            // then the speed, then the cone about its segment.
            WriteSpline(L, in, width, length);
            in.Let("w_speed", "f32", "wow.speed(" + speed + ", " + speedVar + ")");
            in.Let(dirName, "f32x3", "wow.spline_dir(w_tan, " + vrange + ", " + hrange + ")");
        } else {
            // Position, then the speed, then the two angles.
            in.Let("w_local", "f32x3", "wow.spawn_plane(" + width + ", " + length + ")");
            in.Let("w_speed", "f32", "wow.speed(" + speed + ", " + speedVar + ")");
            in.Let(dirName, "f32x3", "wow.cone_dir(" + vrange + ", " + hrange + ")");
        }
        if (aims) {
            in.Let("w_zs", "f32", Read(L, in, M2CornTrack::ZSource));
            in.Let("w_dir", "f32x3",
                   "select(w_zs > " + CfxFloat(kMinZSource) + ", wow.aim_from(w_local, w_zs), w_dir1)");
        }
        if (modelSpace) {
            // Lives in the emitter's frame, which the node's scale scales.
            in.Store("w_pos", "w_local * w_scale.xxx");
            in.Let("w_vb", "f32x3", "w_dir * (w_speed * w_scale).xxx");
        } else {
            // Stamped into the world at birth, from where the emitter was at
            // the particle's moment in the frame.
            in.Let("w_off", "f32x3", "wow.birth_dir_to_world(w_local)");
            if (Has(e_.flags, PF::ProjectParticle) && !Has(e_.flags, PF::WorldSpace)) {
                WriteProjection(in, "w_origin + w_off * w_scale.xxx");
            } else {
                in.Store("w_pos", "w_origin + w_off * w_scale.xxx");
            }
            in.Let("w_vb", "f32x3", "wow.birth_dir_to_world(w_dir * (w_speed * w_scale).xxx)");
        }
        if (inheritVelocity_) {
            // The emitter's sampled travel, scaled by `1 + frand * scale`.
            in.Let("w_pev", "f32x3", "extractPayloadElementF3(" + std::to_string(evElement_) + ")");
            in.Let("w_ivr", "f32", "rand(-1.0, 1.0)");
            in.Store("w_vel", "w_vb + w_pev * (w_ivr * " + CfxFloat(e_.inheritVelocityScale) + " + 1.0).xxx");
        } else {
            in.Store("w_vel", "w_vb");
        }
        if (ring_) {
            // The Emitter drew them, to know when this particle frees its slot.
            in.Let("w_a", "f32", "extractPayloadElementF1(" + std::to_string(ageElement_) + ")");
            in.Store("w_age", "w_a");
            if (LifeVaries()) {
                in.Let("w_q", "f32", "extractPayloadElementF1(" + std::to_string(varqElement_) + ")");
            }
        } else {
            // 12.1 draws a newborn's age within a frame either side of zero; the
            // game reads `scene.dt` as 0 in init, and steps each newborn by what
            // is left of its frame instead.
            in.Store("w_age", "0.0");
            if (LifeVaries()) {
                in.Let("w_q", "f32", "rand(-1.0, 1.0)");
            }
        }
        if (LifeVaries()) {
            in.Store("w_varq", "w_q");
        }
        if (follow) {
            in.Let("w_lo0", "f32x3", "wow.origin()");
            in.Store("w_lo", "w_lo0");
        }
        if (twinkles_) {
            in.Let("w_ts", "f32", "rand(0.0, 1.0)");
            in.Store("w_tseed", "min(floor(w_ts * 256.0), 255.0)");
        }
        for (u32 d = 0; d < draws; ++d) {
            in.Let("w_d" + std::to_string(d), "f32", "rand(-1.0, 1.0)");
            in.Store("w_r" + std::to_string(d), "w_d" + std::to_string(d));
        }
        const bool turnsAtBirth = varies && distorts_ && stance_.turn == BendTurn::AtBirth;
        const bool turnsLive = varies && distorts_ && stance_.turn == BendTurn::Live;
        if (turnsLive) {
            in.Store("w_base", "w_basecell");
        } else if (varies && !turnsAtBirth) {
            const std::string count = CfxFloat(static_cast<f32>(variants));
            in.Let("w_vd", "f32", "rand(0.0, 1.0)");
            in.Store("w_base", "w_basecell + min(floor(w_vd * " + count + "), " +
                                   CfxFloat(static_cast<f32>(variants - 1)) + ") * " +
                                   CfxFloat(static_cast<f32>(stride)));
            if (!distorts_) {
                notes_.push_back("its baked layers are drawn in " + std::to_string(variants) + " variants");
            }
        } else if (needBase && !turnsAtBirth) {
            in.Store("w_base", "w_basecell");
        }
        if (randomCell) {
            in.Store("w_rcell", "wow.random_cell(w_d0, " + CfxFloat(static_cast<f32>(cells)) + ")");
        }
        if (negate) {
            in.Let("w_n", "f32", "rand(0.0, 1.0)");
            in.Store("w_neg", "select(w_n < 0.5, 1.0, 0.0)");
        }
        const std::string lifeAtBirth = Read(L, in, M2CornTrack::Lifespan);
        in.lines.push_back("self.invLife = rcp(wow.life(" + std::string(LifeVaries() ? "w_q" : "0.0") + ", " +
                           CfxFloat(e_.lifespanVariation) + ", " + lifeAtBirth + "));");
        if (turnsAtBirth) {
            // The variant turned as the particle will be halfway through its life.
            const auto [base, rate] = SpinReads("w_d");
            in.Let("w_bang", "f32", "wow.spin(0.5 * wow.life(" + std::string(LifeVaries() ? "w_q" : "0.0") + ", " +
                                        CfxFloat(e_.lifespanVariation) + ", " + lifeAtBirth + "), " + base + ", " +
                                        rate + ", " + (negate ? "select(w_n < 0.5, 1.0, 0.0)" : "0.0") + ")");
            in.Store("w_base", "w_basecell + wow.turn_index(w_bang, " + CfxFloat(static_cast<f32>(variants)) + ") * " +
                                   CfxFloat(static_cast<f32>(stride)));
        }
        in.Store("Enabled", "true");

        // --- evolve: one WoW step, then what the particle looks like.
        Program& ev = L.evolve;
        ev.Need("w_pos", "f32x3");
        ev.Need("w_vel", "f32x3");
        ev.Need("w_age", "f32");
        if (LifeVaries()) {
            ev.Need("w_varq", "f32");
        }
        for (u32 d = 0; d < draws; ++d) {
            ev.Need("w_r" + std::to_string(d), "f32");
        }
        if (needBase) {
            ev.Need("w_base", "f32");
        }
        if (randomCell) {
            ev.Need("w_rcell", "f32");
        }
        if (negate) {
            ev.Need("w_neg", "f32");
        }
        if (follow) {
            ev.Need("w_lo", "f32x3");
        }
        if (twinkles_) {
            ev.Need("w_tseed", "f32");
        }
        ev.Need("Position", "f32x3");
        ev.Need("Color", "f32x4");
        if (atlas) {
            ev.Need("w_cell", "f32");
        }
        if (atlas && tails) {
            ev.Need("w_tcell", "f32");
        }

        // Each field once, into a typed local (§1.1).
        ev.Let("w_p", "f32x3", "w_pos");
        ev.Let("w_v", "f32x3", "w_vel");
        ev.Let("w_ag", "f32", "w_age");
        if (LifeVaries()) {
            ev.Let("w_vq", "f32", "w_varq");
        }
        for (u32 d = 0; d < draws; ++d) {
            ev.Let("w_x" + std::to_string(d), "f32", "w_r" + std::to_string(d));
        }
        ev.Let("w_dt", "f32", "scene.dt");
        ev.Let("w_age1", "f32", "w_ag + w_dt");

        // Gravity and wind as components (see wow/motion.cfx).
        std::string gravity;
        const M2CornTrackRead& g = Track(M2CornTrack::Gravity);
        if (g.components == 3) {
            gravity = Read(L, ev, M2CornTrack::Gravity, 0) + ", " + Read(L, ev, M2CornTrack::Gravity, 1) +
                      ", " + Read(L, ev, M2CornTrack::Gravity, 2);
        } else {
            gravity = "0.0, 0.0, " + Read(L, ev, M2CornTrack::Gravity, 0);
        }
        const std::string wind = CfxFloat(e_.wind.x / kSimUnit) + ", " + CfxFloat(e_.wind.y / kSimUnit) +
                                 ", " + CfxFloat(e_.wind.z / kSimUnit);
        std::string from = "w_p";
        if (follow) {
            // FollowPosition: the emitter's travel this frame, by a clamped
            // line in its speed, before the move, once the particle is older
            // than two frames. The line is the record's two samples.
            const f32 s1 = e_.followSpeed1 / kSimUnit;
            const f32 s2 = e_.followSpeed2 / kSimUnit;
            f32 slope = 0.0f;
            f32 bias = 0.0f;
            if (std::fabs(s2 - s1) >= 0.0001f) {
                slope = (e_.followScale2 - e_.followScale1) / (s2 - s1);
                bias = e_.followScale1 - slope * s1;
            }
            ev.Let("w_lo1", "f32x3", "w_lo");
            ev.Let("w_on", "f32x3", "wow.origin()");
            ev.Let("w_tr", "f32x3", "w_on - w_lo1");
            ev.Let("w_ff", "f32", "wow.follow_factor(w_tr, " + CfxFloat(slope) + ", " + CfxFloat(bias) + ")");
            ev.Let("w_fs", "f32", "select(w_dt + w_dt < w_age1, w_ff, 0.0)");
            ev.Let("w_pf", "f32x3", "w_p + w_tr * w_fs.xxx");
            ev.Store("w_lo", "w_on");
            from = "w_pf";
        }
        ev.Let("w_p1", "f32x3", "wow.step_pos(" + from + ", w_v, " + gravity + ", " + wind + ")");
        ev.Let("w_v1", "f32x3", "wow.step_vel(w_v, " + gravity + ", " + wind + ", " + CfxFloat(e_.drag) + ")");
        if (implode) {
            // Killed when the step carried it away from the emitter's pivot.
            ev.Let("w_disp", "f32x3", "wow.step_disp(w_v, " + wind + ")");
            ev.Let("w_rel", "f32x3", modelSpace ? std::string("w_p1") : std::string("w_p1 - wow.origin()"));
            ev.lines.push_back("self.kill(dot(w_disp, w_rel) > 0.0);");
        }
        const std::string life = Read(L, ev, M2CornTrack::Lifespan);
        ev.Let("w_life", "f32", "wow.life(" + std::string(LifeVaries() ? "w_vq" : "0.0") + ", " +
                                    CfxFloat(e_.lifespanVariation) + ", " + life + ")");
        ev.Let("w_t", "f32", "w_age1 / w_life");
        ev.lines.push_back("self.lifeRatio = w_t;");
        ev.Store("w_pos", "w_p1");
        ev.Store("w_vel", "w_v1");
        ev.Store("w_age", "w_age1");
        ev.Let("w_tc", "f32", "clamp(w_t, 0.0, 1.0)");

        // Colour and alpha.
        const std::string rgb = LifetimeCurve(L, ev, "w_color", 3, e_.colorTimes, ColourValues());
        std::vector<std::vector<f32>> alphas;
        for (const f32 a : e_.alphas) {
            alphas.push_back({a});
        }
        ev.Let("w_rgb", "f32x3", rgb);
        // The colour is stored where the draw point is known, under the
        // camera fade (`WriteColour`).
        // An alpha-keyed quad is unblended in the client: its alpha curve
        // draws nothing.
        keyedOpaque_ = e_.blend == 1 && AlphaKeyed();
        if (!keyedOpaque_) {
            const std::string alpha = LifetimeCurve(L, ev, "w_alpha", 1, e_.alphaTimes, alphas);
            ev.Let("w_al", "f32", alpha);
        }
        // The EXP2 cutoff: 12.1 masks where the texture's alpha is under it
        // (`particle_mod`). A multi-texture effect's reaches it through its
        // sheet, which the bake cuts frame by frame and then clears; one left
        // here is a single-texture emitter's, drawn by AlphaRemap (`WriteColour`).
        if (std::any_of(e_.alphaCutoffs.begin(), e_.alphaCutoffs.end(),
                        [](const f32 c) { return c > 0.0f; })) {
            std::vector<std::vector<f32>> cutoffs;
            for (const f32 c : e_.alphaCutoffs) {
                cutoffs.push_back({c});
            }
            ev.Let("w_cut", "f32", LifetimeCurve(L, ev, "w_cutoff", 1, e_.alphaCutoffTimes, cutoffs));
            cutoff_ = true;
        }

        // Size: the scale curve, the jitter, the twinkle's constant, the bone.
        std::vector<std::vector<f32>> scales;
        for (const Vector2f& s : e_.scales) {
            scales.push_back(size2d ? std::vector<f32>{s.x / kSimUnit, s.y / kSimUnit, 0.0f}
                                    : std::vector<f32>{s.x / kSimUnit});
        }
        std::string factor = CfxFloat(e_.twinkleScale.x);
        if (twinkles_) {
            // The client's table (ours, seeded as the renderer seeds it), read
            // at the particle's seed byte plus its age in twinkle steps: the
            // size between the record's two scales, and the particle hidden
            // where the entry is above the percent (`TwinkleIndex`).
            std::vector<CfxCurveKey> table;
            const f32* entries = renderer::particle::TwinkleTable();
            for (u32 k = 0; k < 128; ++k) {
                table.push_back({static_cast<f32>(k) / 127.0f, {entries[k]}});
            }
            samplers_->Blank();
            for (const std::string& line : Split(CfxCurve(Handle("w_twinkleCurve"), 1, table))) {
                samplers_->Line(line);
            }
            L.samplers.emplace_back("w_twinkle", Handle("w_twinkleCurve"));
            ev.Need("w_twinkle", "samplerCurve1C");
            ev.Let("w_tsd", "f32", "w_tseed");
            ev.Let("w_tt", "f32", "wow.twinkle_time(w_tsd, w_age1, " + CfxFloat(e_.twinkleSpeed) + ")");
            ev.Let("w_tv", "f32", "w_twinkle.sample(w_tt)");
            ev.Let("w_shown", "bool", CfxFloat(e_.twinklePercent) + " >= w_tv");
            factor ="(" + CfxFloat(e_.twinkleScale.x) + " + " +
                     CfxFloat(e_.twinkleScale.y - e_.twinkleScale.x) + " * w_tv)";
        }
        if (inheritBoneScale) {
            ev.Let("w_bone", "f32", "Wc3.Attributes.Scale");
            L.attributes.insert("Game.Scale");
            factor += " * sqrt(w_bone)";
        }
        // The half-extents; each quad takes them into its own size field
        // (`WriteDraw`).
        const std::string jx = jitterX ? "wow.size_jitter(w_x" + std::to_string(drawsForSize) + ", " +
                                             CfxFloat(e_.scaleVariation.x) + ")"
                                       : std::string("1.0");
        if (size2d) {
            ev.Let("w_sz", "f32x3", LifetimeCurve(L, ev, "w_scale", 3, e_.scaleTimes, scales));
            ev.Let("w_jx", "f32", jx);
            ev.Let("w_jy", "f32",
                   !unscaledVary ? std::string("w_jx")
                   : jitterY     ? "wow.size_jitter(w_x" + std::to_string(drawsForSize + 1) + ", " +
                                       CfxFloat(e_.scaleVariation.y) + ")"
                                 : std::string("1.0"));
            ev.Let("w_f", "f32", factor);
            ev.Let("w_hx", "f32", "w_sz.x * w_jx * w_f");
            ev.Let("w_hy", "f32", "w_sz.y * w_jy * w_f");
        } else {
            ev.Let("w_sz", "f32", LifetimeCurve(L, ev, "w_scale", 1, e_.scaleTimes, scales));
            ev.Let("w_j", "f32", jx);
            ev.Let("w_f", "f32", factor);
            ev.Let("w_hx", "f32", "w_sz * w_j * w_f");
        }

        // Spin: the base and rate draws come off the seed's own stream, from
        // its start — the base spin's shares the size jitter's draw.
        if (spins) {
            const auto [base, rate] = SpinReads("w_x");
            ev.Let("w_ang", "f32", "wow.spin(w_age1, " + base + ", " + rate + ", " +
                                       (negate ? std::string("w_neg") : std::string("0.0")) + ")");
            if (negate) {
                ev.Need("w_neg", "f32");
            }
        }

        // Cells: the head's, and the tail's from its own track.
        if (turnsLive) {
            // After the quad, which says how the particle is turned.
        } else if (keyedCell) {
            WriteCells(L, ev, head, "w_cell", "", cells);
        } else if (randomCell) {
            ev.Let("w_rc", "f32", "w_rcell");
            ev.Store("w_cell", "w_rc");
        } else if (atlas) {
            // The client shows the sheet's first cell, and no base, when the
            // head track is empty.
            ev.Store("w_cell", "0.0");
        }
        if (tails && atlas) {
            if (!tailCells.empty()) {
                WriteCells(L, ev, tailCells, "w_tcell", "t", cells);
            } else {
                ev.Store("w_tcell", "0.0");
            }
        }

        WriteDraw(ev, modelSpace, spins, heads, tails);
        if (turnsLive) {
            WriteCells(L, ev, head, "w_cell", "", cells,
                       " + wow.turn_index(w_turn, " + CfxFloat(static_cast<f32>(variants)) + ") * " +
                           CfxFloat(static_cast<f32>(stride)));
        }
    }

    /// The spin's angle at birth and its rate, off the particle's draws, which
    /// are the locals @p draw and a number.
    std::pair<std::string, std::string> SpinReads(const std::string& draw) const {
        u32 d = 0;
        std::string base = CfxFloat(e_.baseSpin);
        std::string rate = CfxFloat(e_.spin);
        if (e_.baseSpinVariation != 0.0f) {
            base = "(" + draw + std::to_string(d++) + " * " + CfxFloat(e_.baseSpinVariation) + " + " + base + ")";
        }
        if (e_.spinVariation != 0.0f) {
            rate = "(" + draw + std::to_string(d++) + " * " + CfxFloat(e_.spinVariation) + " + " + rate + ")";
        }
        return {base, rate};
    }

    /// ProjectParticle (`CreateParticle` 0x141962630): the newborn at @p born
    /// drops onto the ground up to 20 yards below, a flat quad 0.05 above it
    /// and an upright one by its first size, so that it stands on it. Neither
    /// takes the node's scale, as no size here does. The client's ray starts at
    /// the particle; this one a little higher, since an emitter at a unit's
    /// feet starts on the ground itself. Warcraft III traces the ground one
    /// length of the ray's direction, which therefore carries the reach.
    void WriteProjection(Program& in, const std::string& born) {
        constexpr f32 kReach = 20.0f;
        constexpr f32 kRaise = 0.25f;
        f32 lift = 0.05f;
        if (!Has(e_.flags, PF::XYQuad)) {
            lift = e_.scales.empty() ? 0.0f : std::max(e_.scales[0].x, e_.scales[0].y) / kSimUnit;
        }
        in.Let("w_bp", "f32x3", born);
        const std::string reach = CfxFloat(kReach + kRaise);
        in.Let("w_gh", "f32x4",
               "scene.intersect(w_bp + #f32x3(0.0, 0.0, " + CfxFloat(kRaise) + "), #f32x3(0.0, 0.0, " + CfxFloat(-kReach - kRaise) +
                   "), 2.0, true, 0)");
        in.Store("w_pos", "wow.on_ground(w_bp, w_gh, " + reach + ", " + CfxFloat(kRaise) + ", " + CfxFloat(lift) + ")");
    }

    /// A spline emitter's birth point `w_local` and its segment's tangent
    /// `w_tan` (`WowSplineShape`): the polyline's parameter drawn between the
    /// width and length tracks' values, clamped to [0, 1]; the points as a
    /// curve keyed at `i / (n - 1)`, the tangents as a stepped one.
    void WriteSpline(Layer& L, Program& in, const std::string& width, const std::string& length) {
        const std::vector<Vector3f>& pts = e_.splinePoints;
        in.Let("w_st0", "f32", "clamp(" + width + ", 0.0, 1.0)");
        in.Let("w_st1", "f32", "clamp(" + length + ", 0.0, 1.0)");
        in.Let("w_su", "f32", "rand(0.0, 1.0)");
        in.Let("w_st", "f32", "w_st0 + w_su * (w_st1 - w_st0)");
        if (pts.size() < 2) {
            // One point or none: there, straight up.
            in.Let("w_local", "f32x3", pts.empty() ? std::string("w_origin - w_origin")
                                                   : CfxVec3(pts[0].x / kSimUnit, pts[0].y / kSimUnit,
                                                             pts[0].z / kSimUnit));
            in.Let("w_tan", "f32x3", "#f32x3(0.0, 0.0, 1.0)");
            return;
        }
        const f32 spans = static_cast<f32>(pts.size() - 1);
        std::vector<CfxCurveKey> points;
        std::vector<CfxCurveKey> tangents;
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const f32 t = i + 1 == pts.size() ? 1.0f : static_cast<f32>(i) / spans;
            points.push_back({t, {pts[i].x / kSimUnit, pts[i].y / kSimUnit, pts[i].z / kSimUnit}});
            if (i + 1 == pts.size()) {
                break;
            }
            const std::vector<f32> d{(pts[i + 1].x - pts[i].x) / kSimUnit, (pts[i + 1].y - pts[i].y) / kSimUnit,
                                     (pts[i + 1].z - pts[i].z) / kSimUnit};
            const f32 next = i + 2 == pts.size() ? 1.0f : static_cast<f32>(i + 1) / spans;
            tangents.push_back({t, d});
            // Held to the next point, which starts the next segment.
            tangents.push_back({i + 2 == pts.size() ? next : std::nextafter(next, 0.0f), d});
        }
        for (const auto& [name, keys] : {std::pair{std::string("w_spline"), points},
                                         std::pair{std::string("w_tangent"), tangents}}) {
            samplers_->Blank();
            for (const std::string& line : Split(CfxCurve(Handle(name + "Curve"), 3, keys))) {
                samplers_->Line(line);
            }
            L.samplers.emplace_back(name, Handle(name + "Curve"));
            in.Need(name, "samplerCurve3C");
        }
        in.Let("w_local", "f32x3", "w_spline.sample(w_st)");
        in.Let("w_tan", "f32x3", "w_tangent.sample(w_st)");
    }

    /// A cell track through its curve into @p field: the value, the base cell
    /// and what @p variant adds to it, masked into the sheet.
    void WriteCells(Layer& L, Program& ev, const cross::M2CellReader& reader, const std::string& field,
                    const std::string& tag, u32 cells, const std::string& variant = {}) {
        const std::string curve = Handle("w_" + tag + "cellCurve");
        const std::string sampler = "w_" + tag + "cells";
        samplers_->Blank();
        for (const std::string& line : Split(CfxCurve(curve, 1, M2CornCellCurve(reader)))) {
            samplers_->Line(line);
        }
        L.samplers.emplace_back(sampler, curve);
        ev.Need(sampler, "samplerCurve1C");
        const std::string b = "w_" + tag + "b";
        const std::string ct = "w_" + tag + "ct";
        const std::string cv = "w_" + tag + "cv";
        ev.Let(b, "f32", "w_base" + variant);
        ev.Let(ct, "f32", "wow.cell_time(w_t, " + std::string(reader.simple() ? "1.0" : "0.0") + ")");
        ev.Let(cv, "f32", sampler + ".sample(" + ct + ")");
        ev.Store(field, "wow.cell_index(" + cv + ", " + b + " as i32, " + std::to_string(cells - 1) + ")");
    }

    /// Where the head sits and how it faces, and the tail behind it, in the
    /// client's order (`IBuildVertices`, our `BuildWowGeometry`): a
    /// velocity-oriented quad, else a flat XY quad, else the screen quad —
    /// spun, and moved along its spun up axis under OffsetHeadBySpin. A
    /// velocity under the client's floor cannot orient, and that particle
    /// takes the next case, so a velocity-oriented head has a second renderer
    /// for it. The tail runs back along the velocity from the head's centre,
    /// and one too short on the camera's plane is drawn as a plain screen
    /// quad (the stub).
    void WriteDraw(Program& ev, bool modelSpace, bool spins, bool heads, bool tails) {
        const bool velocity = Has(e_.flags, PF::VelocityOrient);
        const bool xy = Has(e_.flags, PF::XYQuad);
        const bool offset = spins && !xy && Has(e_.flags, PF::OffsetHeadBySpin);

        ev.Let("w_cp", "f32x3", modelSpace ? "wow.now_to_world(w_p1)" : "w_p1");
        if (!particleModel_.empty()) {
            // A model particle draws its model and no quad.
            ev.Store("Position", "w_cp");
            WriteColour(ev, "w_cp");
            WriteModel(ev, modelSpace);
            return;
        }
        if (velocity || tails) {
            ev.Let("w_vw", "f32x3", modelSpace ? "wow.now_dir_to_world(w_v1)" : "w_v1");
        }
        if (velocity) {
            // Each side its own comparison: `lnot` of one is `~1` in our
            // runtime.
            ev.Let("w_vl2", "f32", "dot(w_vw, w_vw)");
            ev.Let("w_still", "bool", "w_vl2 <= 0.00000023841858");
            ev.Let("w_moving", "bool", "w_vl2 > 0.00000023841858");
        }
        std::string centre = "w_cp";
        if (offset) {
            ev.Let("w_off", "f32x3", "wow.spin_offset(w_ang, " + HalfY() + ")");
            // Only a quad that did not orient on its velocity is spun.
            ev.Let("w_c", "f32x3", velocity ? "w_cp + select(w_still, w_off, w_off - w_off)" : "w_cp + w_off");
            centre = "w_c";
        }
        ev.Store("Position", centre);
        if (distorts_) {
            WriteBentQuad(ev, centre, modelSpace, velocity, xy, spins);
            if (tails) {
                notes_.push_back("its tails bend nothing: only its heads do");
            }
            return;
        }
        WriteColour(ev, centre);
        if (xy) {
            WriteXyPlane(ev, modelSpace, velocity, spins);
        }

        // The plain quad's half-extents.
        const std::string headSize = size2d_ ? "w_size2" : "Size";
        std::vector<std::string> head{HalfX()};
        if (size2d_) {
            head.push_back(HalfY());
        }

        // The head: one renderer, or two for a velocity-oriented one.
        const auto flat = [&](const std::string& name, bool rotates) {
            Renderer r{name, "ScreenAligned", size2d_, {}};
            r.binds.emplace_back("Position", "Position");
            if (xy && velocity) {
                r.size2d = true;
                r.binds.emplace_back("w_xysize", "SizeScale2");
            } else {
                r.binds.emplace_back(headSize, size2d_ ? "SizeScale2" : "SizeScale");
            }
            r.binds.emplace_back("Color", "Color");
            if (xy) {
                r.mode = "PlaneAligned";
                r.binds.emplace_back("w_xyaxis", "Axis0");
                r.binds.emplace_back("w_xynormal", "Axis1");
            } else if (rotates) {
                ev.Need("Rotation", "f32");
                ev.Store("Rotation", "w_ang");
                r.binds.emplace_back("Rotation", "Rotation");
            }
            if (atlas_) {
                r.binds.emplace_back("w_cell", "TextureID");
            }
            r.binds.emplace_back("Enabled", "Enabled");
            renderers_.push_back(std::move(r));
        };
        if (heads && velocity && !xy) {
            // On the camera's plane, along where the velocity points there,
            // its x extent foreshortened by how much of it points at the
            // viewer — the client's own construction.
            Renderer r{"w_head", "PlaneAligned", true, {}};
            ev.Need("w_vup", "f32x3");
            ev.Need("w_vnormal", "f32x3");
            ev.Store("w_vup", "wow.velocity_up(w_vw)");
            ev.Store("w_vnormal", "wow.view_normal()");
            ev.Let("w_valong", "f32", "wow.velocity_along(w_vw, " + HalfX() + ")");
            StoreSize(ev, "w_vsize", Shown(ev, "w_vshow", "w_moving"), {"w_valong", HalfY()});
            r.binds.emplace_back("Position", "Position");
            r.binds.emplace_back("w_vsize", "SizeScale2");
            r.binds.emplace_back("w_vup", "Axis0");
            r.binds.emplace_back("w_vnormal", "Axis1");
            r.binds.emplace_back("Color", "Color");
            if (atlas_) {
                r.binds.emplace_back("w_cell", "TextureID");
            }
            r.binds.emplace_back("Enabled", "Enabled");
            renderers_.push_back(std::move(r));
            StoreSize(ev, headSize, Shown(ev, "w_sshow", "w_still"), head);
            flat("w_still", spins);
        } else if (heads) {
            if (!(xy && velocity)) {
                StoreSize(ev, headSize, Shown(ev, "", "true"), head);
            }
            flat("w_head", spins);
        }

        if (tails) {
            // Back along the velocity for tailLength seconds (no longer than
            // the particle has lived under ClampTailToAge), from the head.
            ev.Let("w_tlen", "f32", Has(e_.flags, PF::ClampTailToAge)
                                        ? "min(" + CfxFloat(e_.tailLength) + ", w_age1)"
                                        : CfxFloat(e_.tailLength));
            ev.Need("w_tpos", "f32x3");
            ev.Need("w_tup", "f32x3");
            ev.Need("w_tnormal", "f32x3");
            ev.Let("w_tneg", "f32", "0.0 - w_tlen");
            ev.Let("w_tail", "f32x3", "w_vw * w_tneg.xxx");
            ev.Let("w_thalf", "f32", "0.5");
            ev.Store("w_tpos", centre + " + w_tail * w_thalf.xxx");
            // A rectangle along the tail, as wide as the client's `w`, which
            // is up: u = 0 at the head and v = 0 on `+w`, as its strip is.
            ev.Let("w_tl", "f32", "sqrt(dot(w_tail, w_tail))");
            ev.Let("w_tlg", "f32", "max(w_tl, 0.000001)");
            ev.Let("w_tdir", "f32x3", "w_tail / w_tlg.xxx");
            ev.Let("w_tw", "f32x3", "wow.tail_width(w_tail, " + HalfX() + ", " + HalfY() + ")");
            ev.Let("w_twl", "f32", "sqrt(dot(w_tw, w_tw))");
            ev.Let("w_twg", "f32", "max(w_twl, 0.000001)");
            ev.Let("w_tu", "f32x3", "w_tw / w_twg.xxx");
            ev.Let("w_tn", "f32x3", "cross(w_tdir, w_tu)");
            ev.Let("w_tng", "f32", "max(sqrt(dot(w_tn, w_tn)), 0.000001)");
            ev.Store("w_tup", "w_tu");
            ev.Store("w_tnormal", "w_tn / w_tng.xxx");
            // (1/36)²: under a thirty-sixth of a yard on the camera's plane.
            const std::string least = CfxFloat(kTailMinPlane * kTailMinPlane);
            ev.Let("w_tpl2", "f32", "wow.plane_len2(w_tail)");
            ev.Let("w_tlong", "bool", "w_tpl2 >= " + least);
            ev.Let("w_tshort", "bool", "w_tpl2 < " + least);
            StoreSize(ev, "w_tsize", Shown(ev, "w_tshow", "w_tlong"), {"w_tl * w_thalf", "w_twl"});
            Renderer tail{"w_tail", "PlaneAligned", true, {}};
            tail.binds.emplace_back("w_tpos", "Position");
            tail.binds.emplace_back("w_tsize", "SizeScale2");
            tail.binds.emplace_back("w_tup", "Axis0");
            tail.binds.emplace_back("w_tnormal", "Axis1");
            tail.binds.emplace_back("Color", "Color");
            if (atlas_) {
                tail.binds.emplace_back("w_tcell", "TextureID");
            }
            tail.binds.emplace_back("Enabled", "Enabled");
            renderers_.push_back(std::move(tail));
            // The stub: the head's plain screen quad, unspun, in the tail's cell.
            StoreSize(ev, "w_stsize", Shown(ev, "w_stshow", "w_tshort"), head);
            Renderer stub{"w_stub", "ScreenAligned", size2d_, {}};
            stub.binds.emplace_back("Position", "Position");
            stub.binds.emplace_back("w_stsize", size2d_ ? "SizeScale2" : "SizeScale");
            stub.binds.emplace_back("Color", "Color");
            if (atlas_) {
                stub.binds.emplace_back("w_tcell", "TextureID");
            }
            stub.binds.emplace_back("Enabled", "Enabled");
            renderers_.push_back(std::move(stub));
        }
    }

    /// A distortion's quad (refraction_particle_bake.h): its map says which way
    /// the scene bends on the screen, so it stands as the screen does, or as the
    /// screen runs over its plane, and `w_turn` is how the client has it turned.
    void WriteBentQuad(Program& ev, const std::string& centre, bool modelSpace, bool velocity, bool xy, bool spins) {
        const bool square = stance_.turned() || !size2d_;
        ev.Let("w_bh", "f32", !size2d_ ? HalfX() : square ? "max(w_hx, w_hy)" : "sqrt(w_hx * w_hy)");
        Renderer r{"w_head", "ScreenAligned", !square, {}};
        r.binds.emplace_back("Position", "Position");
        const std::string size = square ? "Size" : "w_size2";
        StoreSize(ev, size, Shown(ev, "", "true"),
                  square ? std::vector<std::string>{"w_bh"} : std::vector<std::string>{"w_hx", "w_hy"});
        r.binds.emplace_back(size, square ? "SizeScale" : "SizeScale2");
        r.binds.emplace_back("Color", "Color");
        std::string turn = spins ? "w_ang" : "0.0";
        std::string tall = "1.0";
        if (xy) {
            const std::string up = XyUp(ev, modelSpace, velocity, spins);
            ev.Need("w_xyaxis", "f32x3");
            ev.Need("w_xynormal", "f32x3");
            ev.Let("w_bn", "f32x3", "wow.seen_side(w_qn)");
            ev.Let("w_br", "f32x3", "wow.plane_right(w_bn)");
            ev.Let("w_bu", "f32x3", "cross(w_bn, w_br)");
            ev.Store("w_xyaxis", "w_bu");
            ev.Store("w_xynormal", "w_bn");
            turn = "wow.turn_of(" + up + ", w_br, w_bu)";
            // As the camera sees it, lying down, a height rises faster.
            tall = "1.0 / max(abs(dot(w_bn, wow.camera_forward())), 0.25)";
            r.mode = "PlaneAligned";
            r.binds.emplace_back("w_xyaxis", "Axis0");
            r.binds.emplace_back("w_xynormal", "Axis1");
        } else if (velocity) {
            ev.Let("w_bu", "f32x3", "wow.camera_up()");
            ev.Let("w_br", "f32x3", "cross(wow.camera_forward(), w_bu)");
            turn = "select(w_moving, wow.turn_of(wow.velocity_up(w_vw), w_br, w_bu), " + turn + ")";
        }
        if (stance_.turn == BendTurn::Live) {
            ev.Let("w_turn", "f32", turn);
        }
        const bool squares = M2BendSquares(e_.blend);
        ev.Let("w_bz", "f32", "wow.view_depth(" + centre + ")");
        ev.Let("w_bs", "f32", CfxFloat(bendGain_) + " * w_rgb.x" + (squares ? " * w_al" : "") +
                                  " * wow.bend_reach(w_bz, " + (squares ? "1.0" : "0.0") + ") / max(w_bh, 0.0001)");
        ev.Store("Color", "wow.bend(w_bs, w_bz, " + tall + ")");
        if (atlas_) {
            r.binds.emplace_back("w_cell", "TextureID");
        }
        r.binds.emplace_back("Enabled", "Enabled");
        renderers_.push_back(std::move(r));
        notes_.push_back("it bends the scene behind it, which Warcraft III does in HD alone");
    }

    /// The gate of a quad shown where @p when holds, and the twinkle shows it:
    /// @p when itself without a twinkle, else a local @p name.
    std::string Shown(Program& ev, const std::string& name, const std::string& when) {
        if (!twinkles_) {
            return when;
        }
        if (when == "true") {
            return "w_shown";
        }
        ev.Let(name, "bool", "w_shown & " + when);
        return name;
    }

    /// Stores @p comps into the size field @p field, zero where @p gate does
    /// not hold. A quad is hidden by its size: Enabled stays the constant
    /// `true`, as on every shipped renderer, because the game sizes a page's
    /// vertices by its enabled particles while Blizzard's hide task
    /// (`pkParticleHideTask` 0x1403B8720) writes them for every particle, past
    /// the page's range.
    static void StoreSize(Program& ev, const std::string& field, const std::string& gate,
                          const std::vector<std::string>& comps) {
        std::string value;
        for (const std::string& c : comps) {
            value += (value.empty() ? "" : ", ") + (gate == "true" ? c : "select(" + gate + ", " + c + ", 0.0)");
        }
        if (comps.size() == 1) {
            ev.Need(field, "f32");
            ev.Store(field, value);
            return;
        }
        const std::string type = "f32x" + std::to_string(comps.size());
        ev.Need(field, type);
        ev.Store(field, "#" + type + "(" + value + ")");
    }

    /// Whether the quad is premultiplied (blend 7): 12.1 then takes the
    /// opacity factor on the colour too.
    bool Premultiplied() const {
        return e_.blend == 7;
    }

    /// The colour at @p centre, under 12.1's camera fade (`particle_mod`,
    /// M2_FLAGS_RE.md §5.1d) on the opacity, and on the colour too where the
    /// quad is premultiplied; an alpha-keyed quad is unblended and takes none.
    /// Under a cutoff, AlphaRemap's cursor is the cutoff times that alpha, so
    /// its map compares the texture's alpha alone.
    void WriteColour(Program& ev, const std::string& centre) {
        if (Darkens()) {
            // `particle_mod` fades a multiplying quad by nothing, its alpha
            // neither: black covers what its brightness does not leave.
            ev.Let("w_leaves", "f32", "dot(w_rgb, #f32x3(" + CfxFloat(kLeaves[0]) + ", " + CfxFloat(kLeaves[1]) + ", " +
                                          CfxFloat(kLeaves[2]) + "))");
            ev.Store("Color", "#f32x4(0.0, 0.0, 0.0, min(w_leaves, 1.0))");
            ev.Need("w_cursor", "f32");
            ev.Store("w_cursor", "0.5");
            return;
        }
        std::string alpha = "1.0";
        std::string rgb = "w_rgb";
        if (!keyedOpaque_) {
            ev.Let("w_cf", "f32", "wow.camera_fade(" + centre + ")");
            // The light it adds dims by a power of its own (`RestateParticleLight`).
            std::string dims = "w_cf";
            if (const i64 power = trail_ ? 0 : Native(kM2CornFadeNative, 0); power > 0) {
                ev.Let("w_cfl", "f32",
                       "wow.light_alpha(w_cf, " + CfxFloat(static_cast<f32>(power) / 1000.0f) + ")");
                dims = "w_cfl";
            }
            ev.Let("w_alf", "f32", "w_al * " + (e_.blend == 4 ? dims : "w_cf"));
            alpha = "w_alf";
            if (Premultiplied()) {
                ev.Let("w_rgbf", "f32x3", "w_rgb * " + dims + ".xxx");
                rgb = "w_rgbf";
            }
        }
        if (Native(kM2CornStraightNative, 0) != 0) {
            // The client's colour takes no alpha, which this blend gives it.
            ev.Let("w_rgbs", "f32x3", "w_rgb * (1.0 / max(w_al, 0.01)).xxx");
            rgb = "w_rgbs";
        }
        std::string cut = "w_cut";
        if (const f32 power = LightPower(); power > 0.0f) {
            const std::string by = ", " + CfxFloat(power) + ")";
            ev.Let("w_rgbl", "f32x3", "wow.light(" + rgb + by);
            rgb = "w_rgbl";
            if (e_.blend == 4) {
                // Its alpha is how much light it adds, and so is what the cutoff tests.
                ev.Let("w_all", "f32", "wow.light_alpha(" + alpha + by);
                alpha = "w_all";
                cut = "wow.light_alpha(w_cut" + by;
            }
        }
        ev.Store("Color", "#f32x4(" + rgb + ".x, " + rgb + ".y, " + rgb + ".z, " + alpha + ")");
        if (cutoff_) {
            ev.Need("w_cursor", "f32");
            ev.Store("w_cursor", keyedOpaque_ ? cut : cut + " * " + alpha);
            if (Premultiplied()) {
                notes_.push_back("its alpha cutoff clears only the alpha of its premultiplied quads, whose "
                                 "colour still adds where the client cuts it");
            }
        }
    }

    /// XYQuad's plane (`RenderParticlesPrep` 0x141963990, `IBuildVertices_Unlit_A`):
    /// particle space's X and Y (the emitter's frame, divided by its X axis'
    /// length, for a model-space emitter; the world's otherwise), spun about
    /// their normal. Under VelocityOrient the plane's X turns toward the
    /// velocity's XY there and shortens by how little of the velocity lies in
    /// the plane, and a velocity along the normal leaves no quad.
    void WriteXyPlane(Program& ev, bool modelSpace, bool velocity, bool spins) {
        const std::string up = XyUp(ev, modelSpace, velocity, spins);
        if (velocity) {
            StoreSize(ev, "w_xysize", Shown(ev, "", "true"), {HalfX() + " * w_qk", HalfY() + " * w_qkeep"});
        }
        ev.Need("w_xyaxis", "f32x3");
        ev.Need("w_xynormal", "f32x3");
        ev.Store("w_xyaxis", up);
        ev.Store("w_xynormal", "w_qn");
    }

    /// The up of an XY quad in its plane, whose normal is `w_qn`; under
    /// VelocityOrient `w_qk` and `w_qkeep` are what is left of its two sides.
    static std::string XyUp(Program& ev, bool modelSpace, bool velocity, bool spins) {
        if (modelSpace) {
            ev.Let("w_qx0", "f32x3", "wow.now_dir_to_world(#f32x3(1.0, 0.0, 0.0))");
            ev.Let("w_qy0", "f32x3", "wow.now_dir_to_world(#f32x3(0.0, 1.0, 0.0))");
            ev.Let("w_ql", "f32", "max(sqrt(dot(w_qx0, w_qx0)), 0.000001)");
            ev.Let("w_qx", "f32x3", "w_qx0 / w_ql.xxx");
            ev.Let("w_qy", "f32x3", "w_qy0 / w_ql.xxx");
        } else {
            ev.Let("w_qx", "f32x3", "#f32x3(1.0, 0.0, 0.0)");
            ev.Let("w_qy", "f32x3", "#f32x3(0.0, 1.0, 0.0)");
        }
        ev.Let("w_qn", "f32x3", "wow.unit(cross(w_qx, w_qy))");
        std::string ex = "w_qx";
        std::string ey = "w_qy";
        if (velocity) {
            ev.Let("w_qa", "f32", "0.0 - w_v1.x");
            ev.Let("w_qb", "f32", "0.0 - w_v1.y");
            ev.Let("w_qab2", "f32", "w_qa * w_qa + w_qb * w_qb");
            ev.Let("w_qv2", "f32", "dot(w_v1, w_v1)");
            ev.Let("w_qturn", "bool", "w_qv2 > 0.00000023841858");
            ev.Let("w_qin", "bool", "w_qab2 > 0.00000023841858");
            ev.Let("w_qr", "f32", "select(w_qin, 1.0 / sqrt(max(w_qab2, 0.000000000001)), 0.0)");
            ev.Let("w_qra", "f32", "w_qa * w_qr");
            ev.Let("w_qrb", "f32", "w_qb * w_qr");
            ev.Let("w_ex", "f32x3", "select(w_qturn, w_qx * w_qra.xxx + w_qy * w_qrb.xxx, w_qx)");
            ev.Let("w_ey", "f32x3", "select(w_qturn, w_qy * w_qra.xxx - w_qx * w_qrb.xxx, w_qy)");
            ev.Let("w_qin1", "f32", "select(w_qin, 1.0, 0.0)");
            ev.Let("w_qkeep", "f32", "select(w_qturn, w_qin1, 1.0)");
            ev.Let("w_qk", "f32", "select(w_qturn, w_qin1 * sqrt(w_qab2 / max(w_qv2, 0.000000000001)), 1.0)");
            ex = "w_ex";
            ey = "w_ey";
        }
        return "wow.xy_up(" + ex + ", " + ey + ", " + std::string(spins ? "w_ang" : "0.0") + ")";
    }

    /// A model particle (`RenderParticle(CModelParticle&)` 0x1016a35d0; our
    /// `ModelParticleEmitter::TransformFor`): the model at the particle,
    /// scaled by the scale curve with Z the mean of the two, tumbling about
    /// the axis drawn at birth, then turned by its emitter, as it was at birth
    /// in the world and live in the emitter's frame. Warcraft III's Mesh
    /// renderer makes a model of each particle and binds it no colour.
    void WriteModel(Program& ev, bool modelSpace) {
        Layer& L = particles_;
        ev.Let("w_msx", "f32", size2d_ ? "w_sz.x * w_f" : "w_sz * w_f");
        ev.Let("w_msy", "f32", size2d_ ? "w_sz.y * w_f" : "w_msx");
        ev.Let("w_ms", "f32", "Wc3.Attributes.Scale");
        ev.Let("w_msz", "f32", "(w_msx + w_msy) * 0.5");
        StoreSize(ev, "w_msize", Shown(ev, "", "true"), {"w_msx * w_ms", "w_msy * w_ms", "w_msz * w_ms"});

        // The tumble's three draws (`CreateParticle(CModelParticle&)`
        // 0x1016a08e0): min + u*range on X but range*(1 + u) on Y and Z, as the
        // client reads it; NegateSpinRandom flips each on a draw of its own.
        Program& in = L.init;
        in.Need("w_tumble", "f32x3");
        const Vector3f lo = e_.tumbleMin;
        const Vector3f span{e_.tumbleMax.x - lo.x, e_.tumbleMax.y - lo.y, e_.tumbleMax.z - lo.z};
        in.Let("w_tu0", "f32", "rand(0.0, 1.0)");
        in.Let("w_tu1", "f32", "rand(0.0, 1.0)");
        in.Let("w_tu2", "f32", "rand(0.0, 1.0)");
        std::string omega = "#f32x3(" + CfxFloat(lo.x) + " + w_tu0 * " + CfxFloat(span.x) + ", " +
                            CfxFloat(span.y) + " * (1.0 + w_tu1), " + CfxFloat(span.z) + " * (1.0 + w_tu2))";
        if (Has(e_.flags, PF::NegateSpinRandom)) {
            in.Let("w_om0", "f32x3", omega);
            in.Let("w_ts0", "f32", "rand(0.0, 1.0)");
            in.Let("w_ts1", "f32", "rand(0.0, 1.0)");
            in.Let("w_ts2", "f32", "rand(0.0, 1.0)");
            in.Let("w_tsx", "f32", "select(w_ts0 < 0.5, 1.0, -1.0)");
            in.Let("w_tsy", "f32", "select(w_ts1 < 0.5, 1.0, -1.0)");
            in.Let("w_tsz", "f32", "select(w_ts2 < 0.5, 1.0, -1.0)");
            omega = "w_om0 * #f32x3(w_tsx, w_tsy, w_tsz)";
        }
        in.Store("w_tumble", omega);
        if (modelSpace) {
            ev.Let("w_mbx", "f32x3", "wow.unit(wow.now_dir_to_world(#f32x3(1.0, 0.0, 0.0)))");
            ev.Let("w_mby", "f32x3", "wow.unit(wow.now_dir_to_world(#f32x3(0.0, 1.0, 0.0)))");
            ev.Let("w_mbz", "f32x3", "wow.unit(wow.now_dir_to_world(#f32x3(0.0, 0.0, 1.0)))");
            ev.Let("w_mb", "f32x4", "wow.quat_from_axes(w_mbx, w_mby, w_mbz)");
        } else {
            in.Need("w_mbasis", "f32x4");
            in.Let("w_mbx", "f32x3", "wow.unit(wow.birth_dir_to_world(#f32x3(1.0, 0.0, 0.0)))");
            in.Let("w_mby", "f32x3", "wow.unit(wow.birth_dir_to_world(#f32x3(0.0, 1.0, 0.0)))");
            in.Let("w_mbz", "f32x3", "wow.unit(wow.birth_dir_to_world(#f32x3(0.0, 0.0, 1.0)))");
            in.Store("w_mbasis", "wow.quat_from_axes(w_mbx, w_mby, w_mbz)");
            ev.Need("w_mbasis", "f32x4");
            ev.Let("w_mb", "f32x4", "w_mbasis");
        }
        ev.Need("w_tumble", "f32x3");
        ev.Let("w_om", "f32x3", "w_tumble");
        ev.Let("w_mt", "f32x4", "wow.tumble(w_om, w_age1)");
        ev.Need("w_morient", "orientation");
        ev.Store("w_morient", "orientation_mult(transmute::<orientation>(w_mb), transmute::<orientation>(w_mt))");

        Renderer r{"w_model", "", false, {}};
        r.geometry = "Mesh";
        r.path = particleModel_;
        r.binds.emplace_back("Position", "Position");
        r.binds.emplace_back("w_msize", "SizeScale");
        r.binds.emplace_back("w_morient", "Orientation");
        renderers_.push_back(std::move(r));
        notes_.push_back("its particles are models, which Warcraft III draws without the particle's "
                         "colour and alpha");
    }

    /// Trail @p k, driven by every live particle (`UpdateLiveParticle`
    /// 0x1016aa080): each emits the trail's rate a second, born on the
    /// particle (M2_TRAIL_EMITTER_DESIGN.md D1). The client's trail keeps one
    /// accumulator for all its parents; each particle keeps its own here.
    void WriteTrailDrive(const Writer& trail, u32 k) {
        Layer& L = particles_;
        const std::string n = std::to_string(k);
        const std::string acc = "w_ta" + n;
        const std::string event = "__e_Trail" + n;
        const wem::M2ParticleEmitterPayload& t = trail.e_;
        L.init.Need(acc, "i32x2");
        L.init.Store(acc, "#i32x2(0, 0)");
        Program& ev = L.evolve;
        ev.Need(acc, "i32x2");
        ev.Let("w_tac" + n, "i32x2", acc);
        const bool varies = t.emissionRateVariation != 0.0f;
        std::string rate = varies ? "wow.rate(" + CfxFloat(t.emissionRate) + ", " +
                                        CfxFloat(t.emissionRateVariation) + ")"
                                  : CfxFloat(std::max(t.emissionRate, 0.0f));
        if (!Has(t.flags, PF::LodIgnoreDistance)) {
            rate += " * wow.lod(w_cp)";
        }
        ev.Let("w_trt" + n, "f32", rate);
        ev.Let("w_tam" + n, "f32", "wow.emit_amount(w_trt" + n + ", 1.0)");
        const std::string amount =
            varies ? PayDebt(L, ev, "w_tdb" + n, "w_tam" + n, "w_tdb" + n) : "w_tam" + n;
        ev.Let("w_tg" + n, "i32x3", "generate(w_tac" + n + ", " + amount + ", 1.0, 0.0, 1.0)");
        ev.Let("w_tk" + n, "i32", event + ".initPayload(0, w_tg" + n + ")");
        ev.Let("w_tz" + n, "f32", "0.0");
        ev.Let("w_te" + n + "a", "i32", "buildPayloadElement(w_tg" + n + ", w_cp, w_cp, 0)");
        ev.Let("w_tq" + n + "a", "i32", event + ".appendPayload(w_tk" + n + ", 0, w_te" + n + "a)");
        ev.Let("w_te" + n + "b", "i32", "buildPayloadElement(w_tg" + n + ", w_tz" + n + ", w_tz" + n + ", 0)");
        ev.Let("w_tq" + n + "b", "i32", event + ".appendPayload(w_tq" + n + "a, 1, w_te" + n + "b)");
        ev.lines.push_back(event + ".kick(w_tq" + n + "b);");
        ev.Store(acc, "w_tg" + n + ".xy");
        if (Has(t.flags, PF::RandFlipbookStart)) {
            notes_.push_back("its trail " + n + " starts its flipbook at its first cell");
        }
    }

    /// Whether its life varies, which takes a draw per particle.
    bool LifeVaries() const {
        return e_.lifespanVariation != 0.0f;
    }

    /// Whether 12.1 fades it into the scene: the model's 0x1000, unless it is
    /// a projected XY quad (`M2ModelAdapter`'s `softExempt`).
    bool Soft() const {
        return (WowGlobalFlags(doc_, model_) & kM2SoftParticles) != 0 &&
               !(Has(e_.flags, PF::XYQuad) && Has(e_.flags, PF::ProjectParticle));
    }

    /// A generated texture's archive-relative path, which the bundle then names.
    std::string Generated(CornGeneratedTexture texture) {
        if (std::find(generated_.begin(), generated_.end(), texture) == generated_.end()) {
            generated_.push_back(texture);
        }
        const std::string folder = options_.fxFolder.empty() ? std::string("textures") : options_.fxFolder;
        return folder + "/" + CornGeneratedName(texture);
    }

    /// Whether the export keyed this particle's texture (`BakeAlphaKeyParticles`,
    /// or a multi-texture sheet baked keyed).
    bool AlphaKeyed() const {
        return Native(kM2CornAlphaKeyedNative, 0) != 0;
    }

    /// Whether its texture's alpha says how much of the scene it leaves
    /// (`BakeRestatedParticles`).
    bool Darkens() const {
        return Native(kM2CornDarkensNative, 0) != 0;
    }

    /// Whether AlphaRemap draws it, through the map a cutoff or a multiply takes.
    bool Remaps() const {
        return cutoff_ || Darkens();
    }

    /// The head's half-extents, as locals of the evolve.
    static std::string HalfX() {
        return "w_hx";
    }
    std::string HalfY() const {
        return size2d_ ? "w_hy" : "w_hx";
    }

    std::vector<std::vector<f32>> ColourValues() const {
        std::vector<std::vector<f32>> out;
        for (const Vector3f& c : e_.colors) {
            out.push_back({c.x, c.y, c.z});
        }
        return out;
    }

    /// The power that turns this particle's colour into the light `Color`
    /// holds (`RestateParticleLight`); 0 where it goes as authored.
    f32 LightPower() const {
        const i64 light = trail_ ? trailLight_ : Native(kM2CornLightNative, 0);
        return static_cast<f32>(light) / 1000.0f;
    }

    /// A lifetime track at `w_tc`: a constant when it has one key (or none),
    /// else a sampled curve at the client's key-finder times.
    std::string LifetimeCurve(Layer& L, Program& p, const std::string& name, u32 channels,
                              const std::vector<f32>& times, const std::vector<std::vector<f32>>& values) {
        const std::vector<CfxCurveKey> keys = CfxLifetimeKeys(times, values);
        const auto constant = [&](const std::vector<f32>& v) {
            if (channels == 1) {
                return CfxFloat(v.empty() ? 1.0f : v[0]);
            }
            return CfxVec3(v.size() > 0 ? v[0] : 1.0f, v.size() > 1 ? v[1] : 1.0f,
                           v.size() > 2 ? v[2] : 1.0f);
        };
        if (keys.empty()) {
            return constant({});
        }
        const bool flat = std::all_of(keys.begin(), keys.end(),
                                      [&](const CfxCurveKey& k) { return k.values == keys[0].values; });
        if (keys.size() == 1 || flat) {
            return constant(keys[0].values);
        }
        samplers_->Blank();
        for (const std::string& line : Split(CfxCurve(Handle(name + "Curve"), channels, keys))) {
            samplers_->Line(line);
        }
        L.samplers.emplace_back(name, Handle(name + "Curve"));
        p.Need(name, channels == 3 ? "samplerCurve3C" : "samplerCurve1C");
        return name + ".sample(w_tc)";
    }

    // --- files ---------------------------------------------------------------

    std::string EffectText() const {
        CfxWriter w;
        w.Line("// Generated by WhiteoutFlakes from a World of Warcraft particle emitter");
        w.Line("// (M2_CORN_EMITTER_DESIGN.md). Rebuild with: cornsyrup build <this>.cfxb <out>.pkb");
        w.Open("header");
        w.Line("format = \"cfx/1\";");
        w.Line("cfx_version = 100;");
        w.Line("family = Warcraft3;");
        w.Line("LayerGraphCompileCache = &graph;");
        w.Line("AttributeFlatList = &attrs;");
        w.Close();
        w.Open("attributes");
        std::set<std::string> attributes = emitter_.attributes;
        attributes.insert(root_.attributes.begin(), root_.attributes.end());
        attributes.insert(particles_.attributes.begin(), particles_.attributes.end());
        attributes.emplace(kCornToldAttribute);
        for (const auto& trail : trails_) {
            attributes.insert(trail->particles_.attributes.begin(), trail->particles_.attributes.end());
        }
        const auto rest = [&](CornLane lane) { return lanes_.rest[static_cast<std::size_t>(lane)]; };
        for (const std::string& a : attributes) {
            std::string type = "f32";
            std::string value;
            if (a == "Game.ColorMultiplier") {
                type = "f32x4";
                value = "(" + CfxFloat(rest(CornLane::ColorX)) + ", " + CfxFloat(rest(CornLane::ColorY)) +
                        ", " + CfxFloat(rest(CornLane::ColorZ)) + ", " + CfxFloat(rest(CornLane::Alpha)) + ")";
            } else if (a == "Game.LifespanMultiplier") {
                value = "(" + CfxFloat(rest(CornLane::Lifespan)) + ", 0, 0, 0)";
            } else if (a == "Game.EmissionRateMultiplier") {
                value = "(" + CfxFloat(rest(CornLane::EmissionRate)) + ", 0, 0, 0)";
            } else if (a == "Game.SpeedMultiplier") {
                value = "(" + CfxFloat(rest(CornLane::Speed)) + ", 0, 0, 0)";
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
        w.Line("&w_root emits \"Signal\" -> &w_emitter;");
        w.Line("&w_emitter emits \"__e_Child\" -> &w_particles;");
        for (std::size_t k = 0; k < trails_.size(); ++k) {
            const std::string n = std::to_string(k);
            w.Line("&w_particles emits \"__e_Trail" + n + "\" -> &w_trail" + n + ";");
        }
        w.Line("entry;");
        w.Line("entry \"Root\" fires &w_root.\"Signal\";");
        w.Close();
        return w.Text();
    }

    static std::string FunctionsText() {
        return "// The `wow` library, beside the bundle: cornsyrup.exe resolves it from here.\n"
               "import \"../cfxlib/wow/root.cfx\";\n"
               "import \"../cfxlib/wow/emitter.cfx\";\n"
               "import \"../cfxlib/wow/birth.cfx\";\n"
               "import \"../cfxlib/wow/motion.cfx\";\n"
               "import \"../cfxlib/wow/look.cfx\";\n";
    }

    std::string BlendType() {
        if (distorts_) {
            return {}; // Its record's blend is baked, and it blends nothing.
        }
        switch (e_.blend) {
        case 4:
            return {}; // Additive, the default
        case 3:
            return "AdditiveNoAlpha";
        case 7:
            return "PremultipliedAlpha";
        case 2:
            return "AlphaBlend";
        case 5:
        case 6:
            if (Darkens()) {
                return "AlphaBlend";
            }
            notes_.push_back("it multiplies the scene, which draws as alpha blending: its texture was not read");
            return "AlphaBlend";
        case 1:
            // Keyed in its texture's alpha, and drawn at full alpha: the
            // client tests the texture and draws the quad unblended.
            if (!AlphaKeyed()) {
                notes_.push_back("its alpha key draws as alpha blending: its texture was not keyed");
            }
            return "AlphaBlend";
        default:
            notes_.push_back("its blend " + std::to_string(e_.blend) + " draws as alpha blending");
            return "AlphaBlend";
        }
    }

    std::string RenderersText() {
        CfxWriter w;
        bool first = true;
        WriteRenderers(w, first);
        for (const auto& trail : trails_) {
            trail->WriteRenderers(w, first);
        }
        return w.Text();
    }

    /// This writer's renderers into @p w: the bundle's own, or a trail's into
    /// its parent's file.
    void WriteRenderers(CfxWriter& w, bool& first) {
        const std::string blend = BlendType();
        std::string path;
        if (trail_) {
            path = trailTexture_;
        } else if (e_.texture < doc_.textures.size()) {
            path = options_.texturePath ? options_.texturePath(e_.texture)
                                        : "textures/" + std::to_string(e_.texture) + ".dds";
            textures_.push_back(e_.texture);
        }
        // 12.1 lights it with the zone's hemisphere and sun; here it takes
        // Warcraft III's own lighting, which reads the game's flat normal and
        // neutral ORM.
        const bool lit = LitByWow(e_);
        const bool soft = Soft() && !Darkens();
        // 12.1 fades a distortion over a yard, whatever its size.
        const f32 softness = !soft ? 0.0f : distorts_ ? 1.0f : SoftnessDistance(e_, kSimUnit);
        const std::string lut = Darkens() ? Generated(e_.blend == 6 ? CornGeneratedTexture::Sc2MultiplyLut2x
                                                                   : CornGeneratedTexture::Sc2MultiplyLut)
                                : cutoff_ ? Generated(CornGeneratedTexture::CutoffLut)
                                          : std::string();
        for (const Renderer& r : renderers_) {
            if (!first) {
                w.Blank();
            }
            first = false;
            if (r.geometry == "Mesh") {
                w.Open("renderer " + prefix_ + r.name + " : Mesh");
                w.Line("EnableRendering = true;");
                w.Line("path = \"" + r.path + "\";");
                w.Close();
                continue;
            }
            w.Open("renderer " + prefix_ + r.name + " : Billboard");
            CfxOpenLook(w, "Billboard", distorts_);
            w.Line("EnableRendering = true;");
            if (atlas_) {
                w.Line("Atlas = true;");
            }
            if (r.size2d) {
                w.Line("EnableSize2D = true;");
            }
            if (lit) {
                w.Line("Lit = true;");
            }
            if (soft) {
                w.Line("SoftParticles = true;");
            }
            if (Remaps()) {
                w.Line("AlphaRemap = true;");
            }
            w.Line("BillboardingMode = " + r.mode + ";");
            CfxBlend(w, blend, false, distorts_);
            if (!path.empty()) {
                w.Line((distorts_ ? "Distortion.DistortionMap = \"" : "Diffuse.DiffuseMap = \"") + path + "\";");
            }
            if (atlas_) {
                w.Line("Atlas.Source = 1;");
                w.Line("Atlas.SubDiv = (" + std::to_string(std::max<u32>(e_.columns, 1)) + ", " +
                       std::to_string(std::max<u32>(e_.rows, 1)) + ");");
            }
            if (lit) {
                w.Line(std::string("Lit.NormalMap = \"") + kWc3LitNormalMap + "\";");
                w.Line(std::string("Lit.SpecularMap = \"") + kWc3LitOrmMap + "\";");
            }
            if (soft) {
                w.Line("SoftParticles.SoftnessDistance = " + CfxFloat(softness) + ";");
            }
            if (Remaps()) {
                w.Line("AlphaRemap.AlphaMap = \"" + lut + "\";");
            }
            if (drawOrder_ != 0) {
                w.Line("DrawOrder = " + std::to_string(drawOrder_) + ";");
            }
            w.Close();
        }
    }

    /// @p L's properties, and what a layer that calls `self.kill` needs: the
    /// kill sets a bit in `self.metaData`, and with no such field the game's
    /// kill does nothing (`_FnParticleSelf_Kill`). The baker gives every such
    /// layer both lines; cornsyrup writes only what the text says.
    static std::vector<std::string> Properties(const Layer& L) {
        std::vector<std::string> out = L.properties;
        const auto kills = [](const Program& p) {
            return std::any_of(p.lines.begin(), p.lines.end(),
                               [](const std::string& l) { return l.find("self.kill(") != std::string::npos; });
        };
        if (kills(L.init) || kills(L.evolve)) {
            for (const char* p : {"NeedsEvolveOnDeath;", "metaData;"}) {
                if (std::find(out.begin(), out.end(), p) == out.end()) {
                    out.push_back(p);
                }
            }
        }
        return out;
    }

    /// The samplers and attributes @p L's programs read, as property lines.
    static void WriteBindings(CfxWriter& w, const Layer& L) {
        for (const auto& [sname, handle] : L.samplers) {
            w.Line("sampler \"" + sname + "\" : Curve = &" + handle + ";");
        }
        for (const std::string& a : L.attributes) {
            w.Line("attrib \"__a_" + a + "\";");
        }
    }

    static void WriteLayer(CfxWriter& w, const std::string& name, const Layer& L, const std::string& events,
                           const std::string& bind) {
        w.Open("layer " + name);
        w.Open("properties");
        for (const std::string& p : Properties(L)) {
            w.Line(p);
        }
        WriteBindings(w, L);
        w.Close();
        for (const std::string& line : Split(events)) {
            if (!line.empty()) {
                w.Line(line);
            }
        }
        L.init.Write(w, "init");
        L.evolve.Write(w, "evolve");
        for (const std::string& line : Split(bind)) {
            if (!line.empty()) {
                w.Line(line);
            }
        }
        w.Close();
    }

    /// The `root { … }` a Particles layer reads its payload through. Listed,
    /// not `root auto`: cornsyrup derives only the canonical payload names, and
    /// ours would silently read nothing (§15, P0.11).
    std::string RootBlock() const {
        std::string root = "root {\n";
        for (const auto& [name, type] : payload_) {
            root += "    " + name + " : " + type + " = 1;\n";
        }
        return root + "}";
    }

    std::string Binds() const {
        std::string bind;
        for (const Renderer& r : renderers_) {
            bind += "bind " + prefix_ + r.name + " {\n";
            for (const auto& [field, pin] : r.binds) {
                bind += "    \"" + field + "\" -> " + pin + ";\n";
            }
            if (Remaps() && r.geometry != "Mesh") {
                bind += "    \"w_cursor\" -> Cursor;\n";
            }
            bind += "}\n";
        }
        return bind;
    }

    std::string CodeText() const {
        CfxWriter w;
        w.Open(keyedRoot_ ? "layer w_root extends wow.RootKeyed" : "layer w_root extends wow.Root");
        w.Line("using { \"_sd_eventStream\" = w_sd0; }");
        if (keyedRoot_) {
            w.Open("properties");
            WriteBindings(w, root_);
            w.Close();
            root_.evolve.Write(w, "evolve");
        }
        w.Close();
        w.Blank();
        std::string event = keyedRoot_ ? "root {\n    w_first : f32 = 1;\n}\n" : "root;\n";
        event += "event __e_Child {\n";
        for (const auto& [name, type] : payload_) {
            event += "    " + name + " : " + type + " = 0;\n";
        }
        event += "}";
        WriteLayer(w, "w_emitter", emitter_, event, "");
        w.Blank();
        // The Particles layer reads its payload, and kicks its trails.
        std::string events = RootBlock();
        for (std::size_t k = 0; k < trails_.size(); ++k) {
            events += "\nevent __e_Trail" + std::to_string(k) + " {\n";
            for (const auto& [name, type] : trails_[k]->payload_) {
                events += "    " + name + " : " + type + " = 0;\n";
            }
            events += "}";
        }
        WriteLayer(w, "w_particles", particles_, events, Binds());
        for (std::size_t k = 0; k < trails_.size(); ++k) {
            w.Blank();
            WriteLayer(w, "w_trail" + std::to_string(k), trails_[k]->particles_, trails_[k]->RootBlock(),
                       trails_[k]->Binds());
        }
        return w.Text();
    }

    const wem::Document& doc_;
    u32 model_;
    u32 node_;
    const M2CornLanePlan& lanes_;
    const M2CornOptions& options_;
    const wem::M2ParticleEmitterPayload& e_;
    /// The node's natives; none for a trail.
    const wem::NodeNative* native_ = nullptr;

    /// What the root layer has beside its template: only its `evolve`, only
    /// under `keyedRoot_`.
    Layer root_;
    Layer emitter_;
    Layer particles_;
    /// The bundle's `samplers.cfx`: this writer's own, which its trails write into.
    CfxWriter ownSamplers_ = [] {
        CfxWriter w;
        w.Open("sampler w_sd0 : EventStream");
        w.Line("Times = [0];");
        w.Close();
        return w;
    }();
    CfxWriter* samplers_ = nullptr;
    /// Its renderers' `DrawOrder` (`DrawOrderOf`); a trail's is its parent's.
    u32 drawOrder_ = 0;
    std::vector<u32> textures_;
    std::vector<CornGeneratedTexture> generated_;
    std::vector<std::string> notes_;
    std::set<M2CornTrack> clockCurves_;
    std::vector<const Program*> programClocks_;
    std::set<std::pair<const Program*, std::string>> programValues_;
    /// One renderer of the Particles layer and what it binds.
    struct Renderer {
        std::string name;
        std::string mode; ///< BillboardingMode
        bool size2d = false;
        std::vector<std::pair<std::string, std::string>> binds; ///< field, pin
        std::string geometry = "Billboard";
        std::string path; ///< A Mesh renderer's model.
    };
    std::vector<Renderer> renderers_;
    bool size2d_ = false;
    bool atlas_ = false;
    bool twinkles_ = false;
    /// It bends the scene (`kM2CornBendNative`), by this gain and turned so.
    bool distorts_ = false;
    f32 bendGain_ = 0.0f;
    BendStance stance_;
    /// Blend 1 over a keyed map: unblended, at full alpha.
    bool keyedOpaque_ = false;
    /// It has an EXP2 cutoff, drawn by AlphaRemap.
    bool cutoff_ = false;
    /// What the Emitter hands each newborn, in element order.
    std::vector<std::pair<std::string, std::string>> payload_;
    bool ring_ = false;
    /// The rate or enabled track is keyed, so the root carries update 1's share.
    bool keyedRoot_ = false;
    bool inheritVelocity_ = false;
    u32 evElement_ = 0;
    u32 varqElement_ = 0;
    u32 ageElement_ = 0;

    /// What the host resolved for this node's other models, if anything.
    const M2CornForeign* foreign_ = nullptr;
    /// Its particle model's MDX; empty for quads.
    std::string particleModel_;
    /// A trail's renderer and sampler names are behind this.
    std::string prefix_;
    bool trail_ = false;
    std::string trailTexture_;
    i64 trailLight_ = 0;
    std::vector<std::unique_ptr<M2CornLanePlan>> trailPlans_;
    std::vector<std::unique_ptr<Writer>> trails_;
};

} // namespace

M2CornBundleText WriteM2CornBundle(const wem::Document& staged, u32 model, u32 node,
                                   const M2CornLanePlan& lanes, const M2CornOptions& options) {
    return Writer(staged, model, node, lanes, options).Write();
}

} // namespace whiteout::flakes

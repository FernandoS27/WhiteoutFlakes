#include "sc2_ribbon_writer.h"

#include "cfx_program.h"
#include "m2_corn_writer.h"
#include "sc2_corn_reads.h"

#include "renderer/ribbon/ribbon_desc.h"
#include "renderer/sc2/sc2_element.h"

#include <whiteout/models/m3/structures/base.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>

namespace whiteout::flakes {

namespace {

namespace rib = ::whiteout::flakes::renderer::ribbon;
namespace wem = ::whiteout::models::wem;
using cfx::AppendPayload;
using cfx::Layer;
using cfx::Lines;
using cfx::Payload;
using cfx::Program;
using cfx::WriteLayer;
using R = wem::Sc2RibbonProperty;
using RF = ::whiteout::m3::RibbonFlag;
using RibbonType = ::whiteout::m3::RibbonType;

std::string F(f32 v) {
    return CfxFloat(v);
}

std::string V3(f32 x, f32 y, f32 z) {
    return CfxVec3(x, y, z);
}

std::string V3(const Vector3f& v) {
    return CfxVec3(v.x, v.y, v.z);
}

/// A constant point as CFX, never a literal zero vector: one times a broadcast
/// builds and our runtime cannot decode it (cornsyrup trap 5).
std::string Point(const Vector3f& v) {
    if (v.x == 0.0f && v.y == 0.0f && v.z == 0.0f)
        return "(w_dt - w_dt).xxx";
    return V3(v);
}

u32 Sub(R r, u32 element = 0) {
    return wem::EmitterPropertySub(static_cast<u32>(r), element);
}

/// `InterpolateValue`'s function for @p mode. A ribbon interpolates its keys as
/// written: unlike a particle's, its Bezier mid is never converted.
std::string Keys(i32 mode, bool vector) {
    static constexpr const char* kScalar[] = {"sc2.keys_linear", "sc2.keys_smooth", "sc2.keys_bezier",
                                              "sc2.keys_hold", "sc2.keys_bezhold"};
    static constexpr const char* kVector[] = {"sc2.keys_linear3", "sc2.keys_smooth3", "sc2.keys_bezier3",
                                              "sc2.keys_hold3", "sc2.keys_bezhold3"};
    return (vector ? kVector : kScalar)[std::clamp(mode, 0, 4)];
}

/// The five head waves, in `WaveChannel` order, and the spline's three.
struct WaveProps {
    R amplitude;
    R frequency;
};
constexpr WaveProps kWaves[rib::WaveChannel::kCount] = {
    {R::YawAmplitude, R::YawFrequency},     {R::PitchAmplitude, R::PitchFrequency},
    {R::SpeedAmplitude, R::SpeedFrequency}, {R::SizeAmplitude, R::SizeFrequency},
    {R::AlphaAmplitude, R::AlphaFrequency},
};
constexpr WaveProps kSplineWaves[rib::SplineWaveChannel::kCount] = {
    {R::SplineYawAmplitude, R::SplineYawFrequency},
    {R::SplinePitchAmplitude, R::SplinePitchFrequency},
    {R::SplineVelocityAmplitude, R::SplineVelocityFrequency},
};

/// The fold's keys, one per `along = k / (n − 1)`.
std::vector<CfxCurveKey> FoldKeys(const std::vector<std::array<f32, 4>>& fold) {
    std::vector<CfxCurveKey> keys;
    const f32 last = static_cast<f32>(std::max<std::size_t>(fold.size(), 2) - 1);
    for (std::size_t k = 0; k < fold.size(); ++k)
        keys.push_back({static_cast<f32>(k) / last, {fold[k][0], fold[k][1], fold[k][2], fold[k][3]}});
    return keys;
}

class Writer {
public:
    explicit Writer(const Sc2RibbonCorn& r) : r_(r), d_(r.desc->sc2) {
        spline_ = d_.hasSpline;
        world_ = !spline_ && d_.IsWorldSpace();
        legacy_ = !spline_ && rib::IntegratesOnCpu(d_.simTechnique);
        length_ = d_.cullMethod == rib::CullMethod::Length;
        velTangent_ = !spline_ && rib::TangentFromVelocity(d_.simTechnique);
        smooth_ = rib::UsesSmoothFrame(d_.simTechnique, spline_);
        const RibbonType x = d_.ribbonType;
        side_ = x == RibbonType::Planar || (x == RibbonType::Billboard && velTangent_);
        noise_ = d_.HasNoise();
        waves_ = !spline_ && std::any_of(std::begin(d_.waveTypes), std::end(d_.waveTypes),
                                         [](u32 type) { return type != 0; });
        if (x == RibbonType::Cylinder || x == RibbonType::Star)
            Note("its tube is drawn as a strip facing the camera, as wide as the tube and textured as its faces seen "
                 "square on; its shading is not (§14 Q3)");
    }

    Sc2CornBundleText Write() {
        if (spline_) {
            WriteSplineEmitter();
            WriteSplineNode();
        } else {
            WriteTrailEmitter();
            WriteTrailNode();
        }
        WriteRenderers();
        Sc2CornBundleText out;
        out.files.emplace_back("effect.cfx", EffectText());
        out.files.emplace_back("functions.cfx", FunctionsText());
        out.files.emplace_back("samplers.cfx", samplers_.Text());
        out.files.emplace_back("renderers.cfx", renderers_.Text());
        out.files.emplace_back("code.cfx", CodeText());
        out.notes = notes_;
        out.generated = generated_;
        out.team = Team(0) != Sc2CornTeam::None || Team(1) != Sc2CornTeam::None;
        return out;
    }

private:
    void Note(const std::string& note) {
        if (std::find(notes_.begin(), notes_.end(), note) == notes_.end())
            notes_.push_back(note);
    }

    bool Has(RF bit) const {
        return d_.Has(bit);
    }

    std::string Comp(Layer& L, Program& p, R r, u32 c = 0) {
        return reads_.Comp(L, p, Sub(r), c);
    }

    std::string Made(Layer& L, Program& p, u32 n, u32 c = 0) {
        return reads_.Comp(L, p, Sc2CornMadeProperty(n), c);
    }

    std::string Vec3(Layer& L, Program& p, R r) {
        return reads_.Vec3(L, p, Sub(r));
    }

    /// A colour stop as f32x4, 0-1.
    std::string Colour(Layer& L, Program& p, R r) {
        return "#f32x4(" + Comp(L, p, r, 0) + ", " + Comp(L, p, r, 1) + ", " + Comp(L, p, r, 2) + ", " +
               Comp(L, p, r, 3) + ")";
    }

    std::string Scale(Layer& L, Program& p) {
        L.attributes.insert("Game.Scale");
        if (p.read.insert({"w_scale", "w_scale"}).second)
            p.Let("w_scale", "f32", "Wc3.Attributes.Scale");
        return "w_scale";
    }

    // --- the noise table ---------------------------------------------------

    /// The table's curves on @p L (sc2/noise.cfx names them).
    void UseNoise(Layer& L, bool oneD) {
        const auto& table = renderer::sc2::GlobalNoiseTable();
        const auto add = [&](const std::string& handle, const std::string& name, u32 channels, auto value) {
            if (noiseCurves_.insert(handle).second) {
                std::vector<CfxCurveKey> keys;
                for (u32 i = 0; i < 256; ++i)
                    keys.push_back({static_cast<f32>(i), value(i)});
                samplers_.Blank();
                for (const std::string& line : Lines(CfxCurve(handle, channels, keys)))
                    samplers_.Line(line);
            }
            if (std::none_of(L.samplers.begin(), L.samplers.end(), [&](const auto& s) { return s.first == name; }))
                L.samplers.emplace_back(name, handle);
        };
        add("w_hnp", "w_snp", 1, [&](u32 i) { return std::vector<f32>{static_cast<f32>(table.PermEntry(i))}; });
        if (oneD) {
            add("w_hn1", "w_sn1", 1, [&](u32 i) { return std::vector<f32>{table.Grad1Entry(i)}; });
        } else {
            add("w_hng", "w_sng", 3, [&](u32 i) {
                const Vector3f g = table.Grad3Entry(i);
                return std::vector<f32>{g.x, g.y, g.z};
            });
        }
    }

    // --- the waves ---------------------------------------------------------

    /// Head wave @p channel (or the spline's, @p splineGroup) at @p clock, or
    /// empty for an unarmed one (`SampleWave`).
    std::string Wave(Layer& L, Program& p, i32 channel, const std::string& clock, bool splineGroup = false) {
        const u32 type = splineGroup ? d_.spline.waveTypes[channel] : d_.waveTypes[channel];
        if (type == 0 || type > 6)
            return {};
        const WaveProps& props = splineGroup ? kSplineWaves[channel] : kWaves[channel];
        const std::string tag = (splineGroup ? "s" : "") + std::to_string(channel);
        const std::string amp = Comp(L, p, props.amplitude);
        const std::string w = "w_wv" + tag;
        if (type == 5) {
            p.Let(w, "f32", "sc2.wave_rand(" + amp + ")");
            Note("its random waves draw from PopcornFX's generator, not the game's");
            return w;
        }
        const std::string phase = "w_wp" + tag;
        p.Let(phase, "f32", Comp(L, p, props.frequency) + " * " + clock + " + " + Comp(L, p, R::Overlay));
        if (type == 6) {
            UseNoise(L, true);
            p.Let(w, "f32", "sc2.noise_1d(" + phase + ") * " + amp);
            return w;
        }
        static constexpr const char* kFn[] = {"", "sc2.wave_sin", "sc2.wave_cos", "sc2.wave_saw", "sc2.wave_square"};
        p.Let(w, "f32", std::string(kFn[type]) + "(" + phase + ", " + amp + ")");
        return w;
    }

    static std::string Plus(const std::string& base, const std::string& wave) {
        return wave.empty() ? base : "(" + base + " + " + wave + ")";
    }

    /// The basis operands as `YawPitchBasis` takes them.
    std::pair<std::string, std::string> Operands(const std::string& yaw, const std::string& pitch) const {
        return Has(RF::SwapYawPitch) ? std::pair{yaw, pitch} : std::pair{pitch, yaw};
    }

    // --- the trail's Emitter ----------------------------------------------

    /// `WriteHead` at the clock `w_vt`, into `w_hp` (where), `w_hv` (its
    /// launch), `w_hu` (its up), `w_hs` (its half-width keys), `w_hr` (its
    /// twist keys), `w_hc0..2` (its colour stops) and `w_hl` (its life). The
    /// emitter runs it for its newest segment; under a launch that waves each
    /// node runs it again, at the clock it was laid at.
    void WriteLaunch(Layer& L, Program& ev) {
        const std::string yaw = Plus(Comp(L, ev, R::InitialYaw), Wave(L, ev, rib::WaveChannel::Yaw, "w_vt"));
        const std::string pitch = Plus(Comp(L, ev, R::InitialPitch), Wave(L, ev, rib::WaveChannel::Pitch, "w_vt"));
        const std::string speed = Plus(Comp(L, ev, R::InitialSpeed), Wave(L, ev, rib::WaveChannel::Speed, "w_vt"));
        const std::string sizeWave = Wave(L, ev, rib::WaveChannel::Size, "w_vt");
        const std::string alphaWave = Wave(L, ev, rib::WaveChannel::Alpha, "w_vt");
        const auto [a2, a3] = Operands(yaw, pitch);
        ev.Let("w_hd", "f32x3", "sc2.rib_dir(" + a2 + ", " + a3 + ")");
        ev.Let("w_hsp", "f32", speed);
        ev.Let("w_hvl", "f32x3", "w_hd * w_hsp.xxx");
        // Up: the basis's column 1 for techniques 0 and 1, -column 0 for the rest.
        const bool column1 = d_.simTechnique == rib::SimTechnique::GpuOnly ||
                             d_.simTechnique == rib::SimTechnique::Spline;
        const std::string up = column1 ? V3(0, 1, 0) : V3(-1, 0, 0);
        // The half-width keys: the size wave added, halved, and in the world
        // scaled by the emitter as it is now (R7).
        ev.Let("w_hsz", "f32x3", Vec3(L, ev, R::SizeAnimation));
        const std::string sized = sizeWave.empty() ? std::string("w_hsz") : "(w_hsz + " + sizeWave + ".xxx)";
        const std::string widthScale = world_ ? "(" + Scale(L, ev) + " * 0.5)" : std::string("0.5");
        ev.Let("w_hs", "f32x3", sized + " * " + widthScale + ".xxx");
        if (d_.ribbonType != RibbonType::Billboard)
            ev.Let("w_hr", "f32x3", Vec3(L, ev, R::RotationAnimation));
        const R stops[3] = {R::ColorStart, R::ColorMid, R::ColorEnd};
        for (int n = 0; n < 3; ++n) {
            const std::string c = "w_hc" + std::to_string(n);
            if (alphaWave.empty()) {
                ev.Let(c, "f32x4", Colour(L, ev, stops[n]));
            } else {
                ev.Let(c + "r", "f32x4", Colour(L, ev, stops[n]));
                ev.Let(c, "f32x4", "#f32x4(" + c + "r.x, " + c + "r.y, " + c + "r.z, clamp(" + c + "r.w + " +
                                       alphaWave + ", 0.0, 1.0))");
            }
        }
        ev.Let("w_hl", "f32", length_ ? std::string("1.0") : Comp(L, ev, R::Lifetime));

        std::string dir;
        if (world_) {
            const std::string s = Scale(L, ev);
            ev.Let("w_hp", "f32x3", "w_now");
            ev.Let("w_hv0", "f32x3", "sc2.dir_birth(w_hvl) * " + s + ".xxx");
            ev.Let("w_hu", "f32x3", "sc2.unit_or(sc2.dir_birth(" + up + "), " + up + ")");
            dir = "sc2.dir_birth(w_hd) * " + s + ".xxx";
        } else {
            ev.Let("w_hp", "f32x3", "w_now - w_now");
            ev.Let("w_hv0", "f32x3", "w_hvl");
            ev.Let("w_hu", "f32x3", up);
            dir = "w_hd";
        }
        std::string v = "w_hv0";
        if (inherit_) {
            // In both spaces, as SC2 adds it (DRIFT-2).
            ev.Let("w_hv1", "f32x3", v + " + w_pvel * (" + Comp(L, ev, R::ParticleVelocity) + ").xxx");
            v = "w_hv1";
            if (!world_)
                Note("its inherited velocity is added in its own space, as StarCraft II adds it");
        }
        ev.Let("w_hv", "f32x3", rib::AppliesStationaryFloor(d_.simTechnique) ? "sc2.rib_floor(" + v + ", " + dir + ")"
                                                                             : v);
    }

    void WriteTrailEmitter() {
        Layer& L = emit_;
        L.properties = {"Events = [];"};
        Program& in = L.init;
        Program& ev = L.evolve;
        const bool preRoll = r_.preRoll > 0.0f && d_.SimulatesInit();
        inherit_ = d_.InheritsParentVelocity();

        in.Line("self.invLife = 0.0;");
        in.Store("w_eacc", "f32", "0.0");
        in.Store("w_egen", "i32x2", "#i32x2(0, 0)");
        in.Let("w_o0", "f32x3", "sc2.origin_now()");
        in.Store("w_eprev", "f32x3", "w_o0");
        in.Store("w_evt", "f32", "0.0");
        in.Store("w_eon", "f32", "0.0");
        // The newest segment laid: whether there is one, its clock, where it
        // was born, its launch and its life.
        in.Store("w_ehas", "f32", "0.0");
        in.Store("w_elast", "f32", "0.0");
        in.Store("w_etp", "f32x3", "w_o0 - w_o0");
        in.Store("w_etv", "f32x3", "w_o0 - w_o0");
        in.Store("w_etl", "f32", "0.0");
        if (length_)
            in.Store("w_earc", "f32", "0.0");
        if (preRoll || inherit_)
            in.Store("w_efirst", "f32", "1.0");
        if (inherit_)
            RingInit(in);

        ev.Let("w_running", "bool", "effect.isRunning()");
        ev.Line("self.kill(lnot(w_running));");
        ev.Let("w_dt", "f32", "scene.dt");
        ev.Let("w_now", "f32x3", "sc2.origin_now()");
        // Every field once, ahead of any store.
        const std::string last = ev.Read("w_eprev", "f32x3");
        const std::string acc = ev.Read("w_eacc", "f32");
        const std::string gen = ev.Read("w_egen", "i32x2");
        const std::string on = ev.Read("w_eon", "f32");
        const std::string has = ev.Read("w_ehas", "f32");
        const std::string at = ev.Read("w_elast", "f32");
        const std::string tailP = ev.Read("w_etp", "f32x3");
        const std::string tailV = ev.Read("w_etv", "f32x3");
        const std::string tailL = ev.Read("w_etl", "f32");
        if (preRoll || inherit_) {
            ev.Let("w_first", "bool", ev.Read("w_efirst", "f32") + " > 0.5");
            ev.Store("w_efirst", "f32", "0.0");
        }
        // `SimulateInit`: 33 ms blocks over the lifetime's peak, which the
        // emitter's clock runs through before its first frame, and which take
        // that frame's place.
        const u32 blocks = preRoll ? static_cast<u32>(std::ceil(std::floor(r_.preRoll * 1000.0f) / 33.0f)) : 0u;
        const std::string budget = F(static_cast<f32>(blocks) * 0.033f);
        std::string span = "w_dt";
        if (preRoll) {
            ev.Let("w_span", "f32", "select(w_first, " + budget + ", w_dt)");
            span = "w_span";
        }
        ev.Let("w_vt", "f32", ev.Read("w_evt", "f32") + " + " + span);
        ev.Store("w_evt", "f32", "w_vt");
        ev.Let("w_g", "f32", reads_.Gated(L, ev, Comp(L, ev, R::Active), r_.lanes.gates));
        ev.Let("w_ok", "bool", "w_g > 1.5");

        if (inherit_) {
            Ring(ev, last);
            Note(cfx::kSc2RingNote);
        }
        WriteLaunch(L, ev);

        // The period (`EmitGate`): the lifetime, or maxLength read as
        // seconds, over the divisions.
        const std::string aux = length_ ? Comp(L, ev, R::MaxLength) : std::string("w_hl");
        if (d_.divisions > 0.0f)
            ev.Let("w_per", "f32", "max(" + aux + " / " + F(d_.divisions) + ", 0.000001)");
        else
            ev.Let("w_per", "f32", "1000000000.0");

        // The re-emission gate: a legacy or length-mode trail lays nothing while
        // its newest segment is still at the head. The segment's position is its
        // launch since its birth, without its drag.
        std::string pass = "true";
        if (legacy_ || length_) {
            ev.Let("w_tage", "f32", "w_vt - " + at);
            ev.Let("w_tpos", "f32x3", tailP + " + " + tailV + " * w_tage.xxx");
            ev.Let("w_tmv", "f32x3", world_ ? std::string("w_tpos - w_now") : std::string("w_tpos"));
            ev.Let("w_pass", "bool", "(" + has + " < 0.5) | (dot(w_tmv, w_tmv) >= 0.0001)");
            pass = "w_pass";
            if (length_ && !legacy_)
                Note("it lays nothing while it stands still, where StarCraft II piles segments up at its head");
        }

        // The sub-steps' cap: one segment a step, at 60, 30 or 15 Hz, or one a
        // block of the pre-roll.
        ev.Let("w_acc0", "f32", "select(" + pass + ", " + acc + " + " + span + ", " + acc + ")");
        const std::string cap = "max(floor(w_dt * select(w_dt < 0.016666668, 60.0, select(w_dt < 0.033333335, 30.0, "
                                "15.0)) + 0.5), 1.0)";
        ev.Let("w_cap", "f32",
               preRoll ? "select(w_first, " + F(static_cast<f32>(blocks)) + ", " + cap + ")" : cap);
        ev.Let("w_laps", "f32", "select(" + pass + ", min(floor(w_acc0 / w_per), w_cap), 0.0)");
        ev.Store("w_eacc", "f32",
                 preRoll ? std::string("select(w_first, w_acc0 - floor(w_acc0 / w_per) * w_per, w_acc0 - w_laps * w_per)")
                         : std::string("w_acc0 - w_laps * w_per"));
        // A lapse samples the gate: lay while it is open, stop when not.
        ev.Let("w_on0", "bool", on + " > 0.5");
        ev.Let("w_lapsed", "bool", "w_laps > 0.5");
        ev.Let("w_lay", "f32", "select(w_ok, w_laps, 0.0)");
        const std::string segments = "w_lay";
        const std::string lapsed = "w_lapsed";
        ev.Let("w_on1", "bool", "select(" + lapsed + ", w_ok, w_on0)");

        // The old trail still lives behind the gap: a resume joins it
        // invisibly (`AppendResumeJoint`).
        std::string arcNow = "0.0";
        if (length_) {
            // The newest segment's arc as a node measures its own (§5.4).
            ev.Let("w_estep", "f32x3", tailV + " * w_dt.xxx" + (world_ ? " - (w_now - " + last + ")" : std::string()));
            ev.Let("w_arcnow", "f32", ev.Read("w_earc", "f32") + " + sqrt(dot(w_estep, w_estep))");
            arcNow = "w_arcnow";
            const std::string reach = world_ ? Comp(L, ev, R::MaxLength) + " * " + Scale(L, ev)
                                             : Comp(L, ev, R::MaxLength);
            ev.Let("w_live", "bool", "(" + has + " > 0.5) & (w_arcnow < " + reach + ")");
        } else {
            ev.Let("w_live", "bool", "(" + has + " > 0.5) & (w_vt - " + at + " < " + tailL + ")");
        }
        // The complement as its own comparison: `lnot` is a bitwise not.
        ev.Let("w_off0", "bool", on + " < 0.5");
        ev.Let("w_resume", "bool", "w_ok & " + lapsed + " & w_off0 & w_live");
        ev.Let("w_join", "f32", "select(w_resume, 2.0, 0.0)");
        // The head: one node a frame at the emitter while it lays (D8).
        ev.Let("w_head", "f32", "select(w_on1, 1.0, 0.0)");
        ev.Let("w_n", "f32", "w_join + " + segments + " + w_head");
        ev.Let("w_gen", "i32x3", "generate(" + gen + ", w_n, 1.0, 0.0, 1.0)");

        // One kick: the joint, the segments oldest first, the head last, so
        // the spawn's own order is the strip's. Each newborn finds its part by
        // its place in the spawn.
        Payload birth;
        std::vector<std::tuple<std::string, std::string, int>> elements;
        const auto add = [&](const std::string& name, const std::string& type, const std::string& from,
                             const std::string& to, int lerp) {
            birth.Add(name, type);
            elements.emplace_back(from, to, lerp);
        };
        add("w_pk", "f32", "0.0", "w_n", 1);
        const std::string counts = "#f32x4(w_join, " + segments + ", w_head, w_n)";
        add("w_pn", "f32x4", counts, counts, 0);
        add("w_pp", "f32x3", "w_hp", "w_hp", 0);
        if (waves_) {
            if (inherit_)
                add("w_pi", "f32x3", "w_pvel", "w_pvel", 0);
        } else {
            add("w_pv", "f32x3", "w_hv", "w_hv", 0);
            add("w_pu", "f32x3", "w_hu", "w_hu", 0);
            add("w_ps", "f32x3", "w_hs", "w_hs", 0);
            if (d_.ribbonType != RibbonType::Billboard)
                add("w_pr", "f32x3", "w_hr", "w_hr", 0);
            for (int n = 0; n < 3; ++n) {
                const std::string c = "w_hc" + std::to_string(n);
                add("w_pc" + std::to_string(n), "f32x4", c, c, 0);
            }
        }
        const std::string clock = "#f32x4(w_vt, w_hl, " + span + ", " + (length_ ? "w_per" : "0.0") + ")";
        add("w_pa", "f32x4", clock, clock, 0);
        add("w_ptp", "f32x3", tailP, tailP, 0);
        add("w_ptv", "f32x3", tailV, tailV, 0);
        const std::string tail = "#f32x4(" + at + ", " + tailL + ", " + arcNow + ", 0.0)";
        add("w_ptt", "f32x4", tail, tail, 0);
        const std::string key = AppendPayload(ev, "__e_N", 0, "w_gen", "p", elements);
        ev.Line("__e_N.kick(" + key + ");");
        ev.Store("w_egen", "i32x2", "w_gen.xy");

        ev.Let("w_laid", "bool", segments + " > 0.5");
        ev.Store("w_ehas", "f32", "select(w_laid, 1.0, " + has + ")");
        ev.Store("w_elast", "f32", "select(w_laid, w_vt, " + at + ")");
        ev.Store("w_etp", "f32x3", "select(w_laid, w_hp, " + tailP + ")");
        ev.Store("w_etv", "f32x3", "select(w_laid, w_hv, " + tailV + ")");
        ev.Store("w_etl", "f32", "select(w_laid, w_hl, " + tailL + ")");
        if (length_)
            ev.Store("w_earc", "f32", "select(w_laid, 0.0, w_arcnow)");
        ev.Store("w_eon", "f32", "select(w_on1, 1.0, 0.0)");
        ev.Store("w_eprev", "f32x3", "w_now");
        L.events = "root;\n" + birth.Event("__e_N");
        payload_ = birth;

        if (Has(RF::CollideTerrain) || Has(RF::CollideObjects))
            Note("its collisions are not written (P2)");
        if (d_.forceMask != 0)
            Note("its force fields are not written (P3)");
        if (Has(RF::ScaleTimeByParent) || Has(RF::LocalTime))
            Note("its parent's time scale and local time are not written");
        if (legacy_)
            Note("its step-by-step motion runs once a frame, where StarCraft II steps at 60, 30 or 15 Hz");
    }

    // --- the trail's Node -------------------------------------------------

    void WriteTrailNode() {
        Layer& L = node_;
        Program& in = L.init;
        Program& ev = L.evolve;
        L.properties = {"child;"};
        const bool planar = d_.ribbonType != RibbonType::Billboard;

        // --- init: which part of the spawn it is, and its launch -----------
        u32 e = 0;
        const auto take = [&](const std::string& name, const std::string& type, const char* fn) {
            in.Let(name, type, std::string(fn) + "(" + std::to_string(e++) + ")");
        };
        take("w_ik", "f32", "extractPayloadElementF1");
        take("w_in", "f32x4", "extractPayloadElementF4");
        take("w_ip", "f32x3", "extractPayloadElementF3");
        if (waves_) {
            if (inherit_)
                take("w_pvel", "f32x3", "extractPayloadElementF3");
        } else {
            take("w_hv", "f32x3", "extractPayloadElementF3");
            take("w_hu", "f32x3", "extractPayloadElementF3");
            take("w_hs", "f32x3", "extractPayloadElementF3");
            if (planar)
                take("w_hr", "f32x3", "extractPayloadElementF3");
            take("w_hc0", "f32x4", "extractPayloadElementF4");
            take("w_hc1", "f32x4", "extractPayloadElementF4");
            take("w_hc2", "f32x4", "extractPayloadElementF4");
        }
        take("w_ia", "f32x4", "extractPayloadElementF4");
        take("w_itp", "f32x3", "extractPayloadElementF3");
        take("w_itv", "f32x3", "extractPayloadElementF3");
        take("w_itt", "f32x4", "extractPayloadElementF4");
        in.Let("w_k", "f32", "floor(w_ik + 0.5) - 1.0");
        in.Let("w_j", "f32", "w_in.x");
        in.Let("w_ns", "f32", "w_in.y");
        in.Let("w_tail", "bool", "(w_j > 0.5) & (w_k < 0.5)");
        in.Let("w_copy", "bool", "(w_j > 0.5) & (w_k > 0.5) & (w_k < 1.5)");
        in.Let("w_head", "bool", "(w_in.z > 0.5) & (w_k > w_in.w - 1.5)");
        in.Let("w_hide", "bool", "w_tail | w_copy");
        // A segment's age: spread over the frame (or the pre-roll), the
        // newest at 0; the old tail's copy is as old as the tail.
        in.Let("w_si", "f32", "w_k - w_j");
        in.Let("w_sa", "f32", "w_ia.z * (1.0 - (w_si + 1.0) / max(w_ns, 1.0))");
        in.Let("w_a0", "f32", "select(w_tail, w_ia.x - w_itt.x, select(w_head | w_copy, 0.0, w_sa))");
        if (waves_) {
            in.Let("w_vt", "f32", "w_ia.x - select(w_tail, 0.0, w_a0)");
            in.Let("w_now", "f32x3", "w_ip");
            WriteLaunch(L, in);
        }
        in.Let("w_p0", "f32x3", "select(w_tail, w_itp, w_ip)");
        in.Let("w_v0", "f32x3", "select(w_tail, w_itv, w_hv)");
        in.Store("w_qp0", "f32x3", "w_p0");
        in.Store("w_qv0", "f32x3", "w_v0");
        in.Store("w_qup", "f32x3", "w_hu");
        in.Store("w_qsz", "f32x3", "select(w_hide, w_hs - w_hs, w_hs)");
        if (planar)
            in.Store("w_qrot", "f32x3", "w_hr");
        for (int n = 0; n < 3; ++n) {
            const std::string c = "w_hc" + std::to_string(n);
            in.Store("w_qc" + std::to_string(n), "f32x4",
                     "select(w_hide, #f32x4(" + c + ".x, " + c + ".y, " + c + ".z, 0.0), " + c + ")");
        }
        in.Store("w_qage", "f32", "w_a0");
        in.Store("w_qlife", "f32", "select(w_tail, w_itt.y, w_ia.y)");
        in.Store("w_qhead", "f32", "select(w_head, 1.0, 0.0)");
        in.Store("w_qev", "f32", "0.0");
        if (noise_ && legacy_)
            in.Store("w_qbirth", "f32", "select(w_tail, w_itt.x, w_ia.x - w_a0)");
        if (length_ || legacy_)
            in.Let("w_pb", "f32x3", "w_p0 + w_v0 * w_a0.xxx");
        if (length_) {
            // Where it is from the head: a segment is born there and launched
            // through its age; the old tail's copy brings the arc it had.
            in.Let("w_rel0", "f32x3", world_ ? std::string("w_pb - sc2.origin_now()") : std::string("w_pb"));
            in.Store("w_qrel", "f32x3", "w_rel0");
            in.Store("w_qarc", "f32", "select(w_tail, w_itt.z, sqrt(dot(w_rel0, w_rel0)))");
            in.Store("w_qcut", "f32x3", "w_rel0");
            in.Store("w_qper", "f32", "w_ia.w");
            in.Store("w_qend", "f32", "0.0");
        }
        if (legacy_) {
            in.Store("w_qp", "f32x3", "w_pb");
            in.Store("w_qv", "f32x3", "w_v0");
        }
        in.Line("self.invLife = 0.0;");

        // --- evolve: where it is, how far along, how it looks --------------
        ev.Let("w_dt", "f32", "scene.dt");
        ev.Let("w_age", "f32", ev.Read("w_qage", "f32") + " + w_dt");
        ev.Store("w_qage", "f32", "w_age");
        const std::string s = Scale(L, ev);
        const std::string p0 = ev.Read("w_qp0", "f32x3");
        const std::string v0 = ev.Read("w_qv0", "f32x3");
        const f32 mass = d_.mass > 0.0f ? d_.mass : 1.0f;
        const f32 drag = d_.drag > 0.0f ? d_.drag : rib::kDragFloor;
        if (legacy_) {
            // `Simulate_Type4`: the full gravity, `pos += (½·a·dt + v)·dt`,
            // `v += a·dt`, then the damping with no floor.
            Vector3f a = d_.gravity3;
            if (world_)
                a = {-a.y, a.x, a.z}; // StarCraft II's world axes turned into Warcraft III's
            const std::string p = ev.Read("w_qp", "f32x3");
            const std::string v = ev.Read("w_qv", "f32x3");
            ev.Let("w_damp", "f32", "max(1.0 - " + F(drag / mass) + " * w_dt, 0.0)");
            if (a.x == 0.0f && a.y == 0.0f && a.z == 0.0f) {
                ev.Let("w_p", "f32x3", p + " + " + v + " * w_dt.xxx");
                ev.Let("w_vel", "f32x3", v + " * w_damp.xxx");
            } else {
                ev.Let("w_ga", "f32x3", world_ ? V3(a) + " * " + s + ".xxx" : V3(a));
                ev.Let("w_p", "f32x3", p + " + (w_ga * (w_dt * 0.5).xxx + " + v + ") * w_dt.xxx");
                ev.Let("w_vel", "f32x3", "(" + v + " + w_ga * w_dt.xxx) * w_damp.xxx");
            }
            ev.Store("w_qp", "f32x3", "w_p");
            ev.Store("w_qv", "f32x3", "w_vel");
        } else {
            // The closed form, gravity along z (`CalculateDisplacementAndVelocity`,
            // whose g = −gravity3.z it subtracts).
            const std::string g = world_ ? F(d_.gravity3.z) + " * " + s : F(d_.gravity3.z);
            ev.Let("w_gz", "f32", g);
            const std::string args = v0 + ", 0.0, 0.0, w_gz, " + F(drag / mass) + ", w_age";
            ev.Let("w_disp", "f32x3", "sc2.drift(" + args + ")");
            ev.Let("w_vel", "f32x3", "sc2.drift_vel(" + args + ")");
            ev.Let("w_p", "f32x3", p0 + " + w_disp");
        }
        ev.Let("w_pw0", "f32x3", world_ ? std::string("w_p") : "sc2.point_now(w_p * " + s + ".xxx)");

        // How far along: the age over the life, or the arc over the length.
        std::string dead;
        std::string drawn = "w_pw0";
        if (length_) {
            const std::string maxLength = Comp(L, ev, R::MaxLength);
            // The node's travel away from the head stands for the strip's arc
            // to it: the emitter's path behind nodes that stay, the node's own
            // path below an emitter that stays (§5.4).
            ev.Let("w_rel", "f32x3", world_ ? std::string("w_p - sc2.origin_now()") : std::string("w_p"));
            const std::string rel0 = ev.Read("w_qrel", "f32x3");
            const std::string arc0 = ev.Read("w_qarc", "f32");
            ev.Let("w_rstep", "f32x3", "w_rel - " + rel0);
            ev.Let("w_arc", "f32", arc0 + " + sqrt(dot(w_rstep, w_rstep))");
            ev.Store("w_qarc", "f32", "w_arc");
            ev.Store("w_qrel", "f32x3", "w_rel");
            ev.Let("w_ml", "f32", "max(" + maxLength + (world_ ? " * " + s : std::string()) + ", 0.000001)");
            Note("its length is each segment's travel away from its emitter, not the strip's arc");
            // Past the cut it holds the point it crossed at, as StarCraft II
            // moves the segment the cut falls on onto it, and goes a period on,
            // when the next has come to the cut.
            ev.Let("w_cross", "bool", "(" + arc0 + " < w_ml) & (w_arc >= w_ml)");
            ev.Let("w_cutf", "f32", "(w_ml - " + arc0 + ") / max(w_arc - " + arc0 + ", 0.000001)");
            ev.Let("w_cut", "f32x3",
                   "select(w_cross, " + rel0 + " + w_rstep * w_cutf.xxx, " + ev.Read("w_qcut", "f32x3") + ")");
            ev.Store("w_qcut", "f32x3", "w_cut");
            ev.Let("w_end", "f32",
                   "select(w_cross, w_age + " + ev.Read("w_qper", "f32") + ", " + ev.Read("w_qend", "f32") + ")");
            ev.Store("w_qend", "f32", "w_end");
            ev.Let("w_held", "bool", "w_arc >= w_ml");
            ev.Let("w_pw1", "f32x3",
                   "select(w_held, " +
                       (world_ ? std::string("sc2.origin_now() + w_cut") : "sc2.point_now(w_cut * " + s + ".xxx)") +
                       ", w_pw0)");
            drawn = "w_pw1";
            std::string t = "min(w_arc / w_ml, 1.0)";
            if (Has(RF::UseLengthAndTime))
                t = "max(" + t + ", saturate(w_age))";
            ev.Let("w_t", "f32", t);
            dead = "w_held & (w_age >= w_end)";
        } else {
            const std::string life = ev.Read("w_qlife", "f32");
            ev.Let("w_t", "f32", "saturate(w_age / max(" + life + ", 0.0001))");
            dead = "w_age > " + life;
            const Sc2CornRead* lifetime = r_.lanes.find(Sub(R::Lifetime));
            if (d_.simTechnique == rib::SimTechnique::GpuOnly && lifetime != nullptr && lifetime->animated)
                Note("an animated lifetime retires each segment on its own, where technique 0 waits for the older");
        }
        // The head lives the frame it is born: it goes at its second evolve,
        // whether its first had the newborn's share of the frame (the game's)
        // or the whole of it (ours).
        ev.Let("w_ev", "f32", ev.Read("w_qev", "f32") + " + 1.0");
        ev.Store("w_qev", "f32", "w_ev");
        ev.Line("self.kill((" + dead + ") | ((" + ev.Read("w_qhead", "f32") + " > 0.5) & (w_ev > 1.5)));");

        std::string position = drawn;
        if (noise_ && legacy_) {
            // `NoiseDisplacement`, muted toward the head, in the world's axes.
            UseNoise(L, false);
            ev.Let("w_nz", "f32x3", "sc2.noise_offset(w_t, " + ev.Read("w_qbirth", "f32") + " + w_age, " +
                                        F(d_.noiseAmplitude) + " * " + s + ", " + F(d_.noiseFrequency) + ", " +
                                        F(d_.noiseCoherence) + ", " + F(d_.noiseEdge) + ", false)");
            ev.Let("w_pw", "f32x3", drawn + " + #f32x3(0.0 - w_nz.y, w_nz.x, w_nz.z)");
            position = "w_pw";
        } else if (noise_) {
            Note("its noise is not written on this technique");
        }

        // Size, twist and colour from `t` (`Sc2SampleAttributes`); a GPU
        // technique's size keys are clamped to [0, 10] first (O10).
        const std::string sz = ev.Read("w_qsz", "f32x3");
        std::string keys = sz;
        if (!legacy_) {
            ev.Let("w_qszc", "f32x3",
                   "#f32x3(clamp(" + sz + ".x, 0.0, 10.0), clamp(" + sz + ".y, 0.0, 10.0), clamp(" + sz +
                       ".z, 0.0, 10.0))");
            keys = "w_qszc";
        }
        const std::string halfUnits = world_ ? std::string("0.5") : "(0.5 * " + s + ")";
        WriteLook(L, ev, keys, halfUnits, "w_t", "w_t", "");
        if (planar) {
            const std::string rot = ev.Read("w_qrot", "f32x3");
            ev.Let("w_tw", "f32", "sc2.rib_twist(w_t, " + rot + ".x, " + rot + ".y, " + rot + ".z, " +
                                      F(d_.RotationMidTime()) + ")");
        }

        // The frame: the tangent from the velocity, the up as born.
        if (side_) {
            const std::string vel = world_ ? std::string("w_vel") : std::string("sc2.dir_now(w_vel)");
            ev.Let("w_tan", "f32x3", "sc2.unit_or(" + vel + " * #f32x3(-1.0, -1.0, -1.0), #f32x3(1.0, 0.0, 0.0))");
            if (d_.ribbonType == RibbonType::Billboard) {
                ev.Let("w_cam", "f32x3", "sc2.camera_forward()");
                ev.Store("w_axis", "f32x3", "sc2.rib_side_billboard(w_tan, w_cam)");
            } else {
                const std::string upRead = ev.Read("w_qup", "f32x3");
                ev.Let("w_up", "f32x3",
                       world_ ? upRead : "sc2.unit_or(sc2.dir_now(" + upRead + "), #f32x3(0.0, 0.0, 1.0))");
                ev.Store("w_axis", "f32x3", std::string(smooth_ ? "sc2.rib_side_smooth" : "sc2.rib_side_flat") +
                                                "(w_tan, w_up, w_tw)");
                if (smooth_ && !velTangent_)
                    Note("its twist turns about its launch direction, where StarCraft II turns it about the strip");
            }
        }
        ev.Store("Position", "f32x3", position);
        // Its bone hidden, a trail stops laying and what it laid lives out.
        ev.Store("Enabled", "bool", "true");
    }

    // --- the spline -------------------------------------------------------

    void WriteSplineEmitter() {
        Layer& L = emit_;
        L.properties = {"Events = [];"};
        Program& in = L.init;
        Program& ev = L.evolve;
        in.Line("self.invLife = 0.0;");
        in.Store("w_egen", "i32x2", "#i32x2(0, 0)");
        in.Store("w_efirst", "f32", "1.0");
        ev.Let("w_running", "bool", "effect.isRunning()");
        ev.Line("self.kill(lnot(w_running));");
        const std::string gen = ev.Read("w_egen", "i32x2");
        ev.Let("w_first", "bool", ev.Read("w_efirst", "f32") + " > 0.5");
        ev.Let("w_n", "f32", "select(w_first, " + F(static_cast<f32>(rib::kSplineSamples)) + ", 0.0)");
        ev.Let("w_gen", "i32x3", "generate(" + gen + ", w_n, 1.0, 0.0, 1.0)");
        // Its 32 samples in one spawn, in `t` order: the newborn finds its `t`
        // by its place in the spawn.
        Payload birth;
        birth.Add("w_pk", "f32");
        const std::string key = AppendPayload(ev, "__e_N", 0, "w_gen", "p", {{"0.0", "w_n", 1}});
        ev.Line("__e_N.kick(" + key + ");");
        ev.Store("w_egen", "i32x2", "w_gen.xy");
        ev.Store("w_efirst", "f32", "0.0");
        L.events = "root;\n" + birth.Event("__e_N");
        payload_ = birth;
    }

    /// A point of the end bone's frame in the emitter's: `p·M`.
    std::string EndPoint(Layer& L, Program& p, const std::string& v) {
        std::string rows[4];
        for (u32 r = 0; r < 4; ++r) {
            if (!r_.end.baked)
                rows[r] = V3(r_.end.rows[r]);
            else
                rows[r] = "#f32x3(" + Made(L, p, kSc2RibbonEndMade + r, 0) + ", " +
                          Made(L, p, kSc2RibbonEndMade + r, 1) + ", " + Made(L, p, kSc2RibbonEndMade + r, 2) + ")";
        }
        return rows[0] + " * (" + v + ").xxx + " + rows[1] + " * (" + v + ").yyy + " + rows[2] + " * (" + v +
               ").zzz + " + rows[3];
    }

    void WriteSplineNode() {
        Layer& L = node_;
        Program& in = L.init;
        Program& ev = L.evolve;
        L.properties = {"child;"};
        const auto& sp = d_.spline;
        const f32 last = static_cast<f32>(rib::kSplineSamples - 1);
        in.Let("w_ik", "f32", "extractPayloadElementF1(0)");
        in.Store("w_qt", "f32", "(floor(w_ik + 0.5) - 1.0) / " + F(last));
        in.Store("w_qage", "f32", "0.0");
        in.Line("self.invLife = 0.0;");

        ev.Let("w_dt", "f32", "scene.dt");
        ev.Let("w_age", "f32", ev.Read("w_qage", "f32") + " + w_dt");
        ev.Store("w_qage", "f32", "w_age");
        const std::string t = ev.Read("w_qt", "f32");
        const std::string s = Scale(L, ev);
        // A time-mode spline dies whole at its lifetime and is never re-armed.
        if (!length_)
            ev.Line("self.kill(w_age >= " + Comp(L, ev, R::Lifetime) + ");");

        // The control points, in the emitter's frame (`BuildSplineFrameSc2`),
        // the waves on the spline's own age. A set yaw or pitch wave replaces
        // the angle outright.
        const auto angle = [&](i32 channel, R base, bool splineGroup) {
            const std::string w = Wave(L, ev, channel, "w_age", splineGroup);
            return w.empty() ? Comp(L, ev, base) : w;
        };
        const std::string ribYaw = angle(rib::WaveChannel::Yaw, R::InitialYaw, false);
        const std::string ribPitch = angle(rib::WaveChannel::Pitch, R::InitialPitch, false);
        const std::string endYaw = angle(rib::SplineWaveChannel::Yaw, R::SplineYaw, true);
        const std::string endPitch = angle(rib::SplineWaveChannel::Pitch, R::SplinePitch, true);
        const std::string speedWave = Wave(L, ev, rib::WaveChannel::Speed, "w_age");
        const std::string velWave = Wave(L, ev, rib::SplineWaveChannel::Velocity, "w_age", true);
        const std::string sizeWave = Wave(L, ev, rib::WaveChannel::Size, "w_age");
        const std::string alphaWave = Wave(L, ev, rib::WaveChannel::Alpha, "w_age");
        const auto [ra2, ra3] = Operands(ribYaw, ribPitch);
        const auto [ea2, ea3] = Operands(endYaw, endPitch);
        std::string base = Comp(L, ev, R::SplineVelocityBaseFactor);
        if (!speedWave.empty())
            base = "(" + base + " + " + speedWave + " * " + F(sp.emissionVectorNormFactor) + ")";
        std::string end = Comp(L, ev, R::SplineVelocityEndFactor);
        if (!velWave.empty())
            end = "(" + end + " + " + velWave + " * " + F(sp.velocityNormFactor) + ")";
        ev.Let("w_c0", "f32x3", Point(sp.emissionOffset));
        ev.Let("w_c1", "f32x3", "sc2.rib_basis(" + V3(sp.emissionVector) + ", " + ra2 + ", " + ra3 + ") * (" + base +
                                    ").xxx");
        ev.Let("w_e3", "f32x3", "sc2.rib_basis(" + V3(sp.endOffset) + ", " + ea2 + ", " + ea3 + ")");
        ev.Let("w_e2", "f32x3", "sc2.rib_basis(" + V3(sp.endTangent) + ", " + ea2 + ", " + ea3 + ") * (" + end +
                                    ").xxx");
        ev.Let("w_c3", "f32x3", EndPoint(L, ev, "w_e3"));
        ev.Let("w_c2", "f32x3", EndPoint(L, ev, "w_e2"));
        if (d_.gravity3.x != 0.0f || d_.gravity3.y != 0.0f || d_.gravity3.z != 0.0f)
            Note("its spline's sag under gravity is not written");

        ev.Let("w_p", "f32x3", "sc2.rib_bezier(w_c0, w_c1, w_c2, w_c3, " + t + ")");
        ev.Let("w_pw0", "f32x3", "sc2.point_now(w_p * " + s + ".xxx)");
        std::string position = "w_pw0";
        if (noise_) {
            UseNoise(L, false);
            ev.Let("w_nz", "f32x3", "sc2.noise_offset(" + t + ", w_age, " + F(d_.noiseAmplitude) + " * " + s + ", " +
                                        F(d_.noiseFrequency) + ", " + F(d_.noiseCoherence) + ", " + F(d_.noiseEdge) +
                                        ", true)");
            ev.Let("w_pw", "f32x3", "w_pw0 + #f32x3(0.0 - w_nz.y, w_nz.x, w_nz.z)");
            position = "w_pw";
        }

        // Size and colour at `t`: the size wave in the keys, both halvings at
        // once (no head writer halved it), the alpha wave on top.
        ev.Let("w_sk", "f32x3", Vec3(L, ev, R::SizeAnimation));
        const std::string keys = sizeWave.empty() ? std::string("w_sk") : "(w_sk + " + sizeWave + ".xxx)";
        WriteLook(L, ev, keys, "(0.25 * " + s + ")", t, "(1.0 - " + t + ")", alphaWave);

        if (side_) {
            // A planar spline's flattened side: the curve's derivative crossed
            // with the stabilised up, no twist.
            ev.Let("w_tan", "f32x3", "sc2.unit_or(sc2.dir_now(sc2.rib_bezier_d(w_c0, w_c1, w_c2, w_c3, " + t +
                                         ")), #f32x3(1.0, 0.0, 0.0))");
            const std::string up = noise_ ? V3(0, 0, 1) : std::string("sc2.rib_spline_up(w_c0, w_c1, w_c2, w_c3)");
            ev.Let("w_up", "f32x3", "sc2.unit_or(sc2.dir_now(" + up + "), #f32x3(0.0, 0.0, 1.0))");
            ev.Store("w_axis", "f32x3", "sc2.rib_side_flat(w_tan, w_up, 0.0)");
        }
        ev.Store("Position", "f32x3", position);
        Gate(L, ev);
    }

    // --- shared -----------------------------------------------------------

    /// Half width, colour and the texture's U from @p t: @p keys the size
    /// keys, @p units what the interpolated size is scaled by, @p along the
    /// strip's V, @p alphaWave added to the alpha after it is interpolated.
    void WriteLook(Layer& L, Program& ev, const std::string& keys, const std::string& units, const std::string& t,
                   const std::string& along, const std::string& alphaWave) {
        namespace mid = rib::MidChannel;
        const auto interp = [&](i32 mode, i32 channel, const std::string& a, const std::string& b,
                                const std::string& c, bool vector) {
            std::string call = Keys(mode, vector) + "(" + t + ", " + a + ", " + b + ", " + c + ", " + F(d_.midTime[channel]);
            if (mode >= 3)
                call += ", " + F(d_.midHold[channel]);
            return call + ")";
        };
        ev.Let("w_szk", "f32x3", keys);
        ev.Store("w_half", "f32", interp(d_.sizeSmoothing, mid::Size, "w_szk.x", "w_szk.y", "w_szk.z", false) + " * " +
                                      units);
        std::string c[3];
        if (spline_) {
            const R stops[3] = {R::ColorStart, R::ColorMid, R::ColorEnd};
            for (int n = 0; n < 3; ++n) {
                c[n] = "w_cs" + std::to_string(n);
                ev.Let(c[n], "f32x4", Colour(L, ev, stops[n]));
            }
        } else {
            for (int n = 0; n < 3; ++n)
                c[n] = ev.Read("w_qc" + std::to_string(n), "f32x4");
        }
        ev.Let("w_k0", "f32x3", "#f32x3(" + c[0] + ".x, " + c[0] + ".y, " + c[0] + ".z)");
        ev.Let("w_k1", "f32x3", "#f32x3(" + c[1] + ".x, " + c[1] + ".y, " + c[1] + ".z)");
        ev.Let("w_k2", "f32x3", "#f32x3(" + c[2] + ".x, " + c[2] + ".y, " + c[2] + ".z)");
        ev.Let("w_rgb", "f32x3", interp(d_.colorSmoothing, mid::Color, "w_k0", "w_k1", "w_k2", true));
        std::string alpha =
            interp(d_.colorSmoothing, mid::Alpha, c[0] + ".w", c[1] + ".w", c[2] + ".w", false);
        if (!alphaWave.empty())
            alpha = "clamp(" + alpha + " + " + alphaWave + ", 0.0, 1.0)";
        ev.Let("w_alpha", "f32", alpha);

        // The material's take: the vertex colour where it says so, the gain,
        // the fold of a still layer, the player's colour where it takes part.
        using FoldKeys4 = std::vector<std::array<f32, 4>>;
        std::vector<std::pair<const FoldKeys4*, std::string>> folds;
        const auto foldOf = [&](const FoldKeys4& keys) -> std::string {
            if (keys.empty())
                return {};
            for (const auto& [made, name] : folds)
                if (*made == keys)
                    return name;
            const std::string n = folds.empty() ? std::string() : std::to_string(folds.size());
            samplers_.Blank();
            for (const std::string& line : Lines(CfxCurve("w_hfold" + n, 4, FoldKeys(keys))))
                samplers_.Line(line);
            L.samplers.emplace_back("w_sfold" + n, "w_hfold" + n);
            ev.Need("w_sfold" + n, "samplerCurve4C");
            ev.Let("w_fold" + n, "f32x4", "w_sfold" + n + ".sample(" + along + ")");
            folds.emplace_back(&keys, "w_fold" + n);
            return "w_fold" + n;
        };
        if (Team(0) != Sc2CornTeam::None || Team(1) != Sc2CornTeam::None || FarTeam(0) != Sc2CornTeam::None ||
            FarTeam(1) != Sc2CornTeam::None) {
            L.attributes.insert("Game.TeamColor");
            ev.Let("w_team", "f32x4", "Wc3.Attributes.TeamColor");
            ev.Let("w_tc", "f32x3", "#f32x3(w_team.x, w_team.y, w_team.z)");
        }
        const auto colour = [&](const Sc2CornSheet& s, f32 gain, const FoldKeys4& keys,
                                const std::vector<Sc2CornProperty>& gains, bool team, const std::string& name,
                                const std::string& tag) {
            std::string rgb = s.vertexColour ? std::string("saturate(w_rgb)") : V3(1, 1, 1);
            std::string a = reads_.Times(L, ev, s.vertexAlpha ? "saturate(w_alpha)" : "1.0", r_.gains.alpha);
            // Blend 7 fades its colour by the strip's alpha, never by the masks.
            if (s.premultiplied && s.vertexAlpha)
                rgb = "(" + rgb + " * saturate(w_alpha).xxx)";
            if (gain != 1.0f)
                rgb = "(" + rgb + " * " + V3(gain, gain, gain) + ")";
            if (!gains.empty())
                rgb = "(" + rgb + " * (" + reads_.Times(L, ev, "1.0", gains) + ").xxx)";
            if (const std::string fold = foldOf(keys); !fold.empty()) {
                rgb = "(" + rgb + " * #f32x3(" + fold + ".x, " + fold + ".y, " + fold + ".z))";
                a = "(" + a + " * " + fold + ".w)";
            }
            if (team)
                rgb = "(" + rgb + " * w_tc)";
            ev.Let(tag + "rgb", "f32x3", rgb);
            ev.Let(tag + "a", "f32", a);
            ev.Store(name, "f32x4", "#f32x4(" + tag + "rgb.x, " + tag + "rgb.y, " + tag + "rgb.z, " + tag + "a)");
        };
        // Each sheet, and its team sheet where one is added over it.
        const auto strip = [&](const Sc2RibbonSheet& sheet, const std::vector<Sc2CornProperty>& gains,
                               Sc2CornTeam team, const std::string& name, const std::string& teamName,
                               const std::string& tag) {
            colour(sheet.look, sheet.look.gain, sheet.fold, gains, team == Sc2CornTeam::Whole, name, tag);
            if (team == Sc2CornTeam::Added)
                colour(sheet.look, sheet.look.teamGain, sheet.teamFold.empty() ? sheet.fold : sheet.teamFold, gains,
                       true, teamName, tag + "t");
        };
        strip(r_.sheet, r_.gains.colour, Team(0), "Color", "w_tcolor0", "w_m0");
        if (r_.add)
            strip(*r_.add, r_.gains.add, Team(1), "w_color1", "w_tcolor1", "w_m1");
        if (r_.far) {
            strip(r_.far->sheet, r_.gains.colour, FarTeam(0), "w_fcolor0", "w_ftcolor0", "w_f0");
            if (r_.far->add)
                strip(*r_.far->add, r_.gains.add, FarTeam(1), "w_fcolor1", "w_ftcolor1", "w_f1");
        }

        // U along the strip: V less the scroll, over the period.
        const Sc2CornRead* scroll = r_.lanes.find(Sc2CornMadeProperty(kSc2RibbonScrollMade));
        const std::string shift = scroll != nullptr ? Made(L, ev, kSc2RibbonScrollMade) : std::string();
        const auto u = [&](const Sc2RibbonSheet& sheet, const std::string& name) {
            std::string value = sheet.scrolls && !shift.empty() ? "(" + along + " - " + shift + ")" : along;
            if (sheet.period != 1.0f)
                value += " / " + F(sheet.period);
            ev.Store(name, "f32", value);
        };
        u(r_.sheet, "w_u");
        if (r_.add)
            u(*r_.add, "w_u1");
        if (r_.far) {
            u(r_.far->sheet, "w_fu0");
            if (r_.far->add)
                u(*r_.far->add, "w_fu1");
        }
        f32 test = 0.0f;
        bool remaps = false;
        for (const Sc2RibbonSheet* sheet : {&r_.sheet, r_.add ? &*r_.add : nullptr, r_.far ? &r_.far->sheet : nullptr,
                                            r_.far && r_.far->add ? &*r_.far->add : nullptr})
            if (sheet != nullptr && Remaps(sheet->look)) {
                remaps = true;
                test = std::max(test, sheet->look.alphaTest);
            }
        if (remaps)
            ev.Store("w_cursor", "f32", F(Sc2AlphaLutCursor(test)));
    }

    /// A spline's gate: the strip draws while the emitter's bone shows.
    void Gate(Layer& L, Program& ev) {
        const Sc2CornRead* gate = r_.lanes.find(Sub(R::Active));
        if (gate != nullptr && (gate->animated || !r_.lanes.gates.empty())) {
            ev.Let("w_gv", "f32", reads_.Gated(L, ev, Comp(L, ev, R::Active), r_.lanes.gates));
            ev.Store("Enabled", "bool", "w_gv > 0.5");
        } else {
            ev.Store("Enabled", "bool", gate != nullptr && gate->value[0] <= 0.5f ? "false" : "true");
        }
    }

    // --- the renderers ----------------------------------------------------

    /// How the team colour takes part in @p sheet: in none where it was not written.
    static Sc2CornTeam TeamOf(const Sc2RibbonSheet* sheet, const std::string& texture, const std::string& teamTexture) {
        if (sheet == nullptr || texture.empty())
            return Sc2CornTeam::None;
        const Sc2CornTeam team = sheet->look.team;
        return team == Sc2CornTeam::Added && teamTexture.empty() ? Sc2CornTeam::None : team;
    }

    /// The near wall's sheet (0) or added one (1).
    Sc2CornTeam Team(int which) const {
        return which == 0 ? TeamOf(&r_.sheet, r_.texturePath, r_.teamTexturePath)
                          : TeamOf(r_.add ? &*r_.add : nullptr, r_.addTexturePath, r_.addTeamTexturePath);
    }

    /// The far wall's, the same way.
    Sc2CornTeam FarTeam(int which) const {
        if (!r_.far)
            return Sc2CornTeam::None;
        const Sc2RibbonWall& w = *r_.far;
        return which == 0 ? TeamOf(&w.sheet, w.texturePath, w.teamTexturePath)
                          : TeamOf(w.add ? &*w.add : nullptr, w.addTexturePath, w.addTeamTexturePath);
    }

    /// The renderer of @p s reads its alpha through a map: for what its masks
    /// have past 1, or for its alpha test.
    bool Remaps(const Sc2CornSheet& s) const {
        return (s.alphaTest > 0.0f || s.alphaSteps != 0) && s.transparentType != "AdditiveNoAlpha" &&
               !r_.generatedFolder.empty();
    }

    void WriteRenderers() {
        Layer& L = node_;
        // What is added over the base draws after it, at the next DrawOrder.
        const u32 over = r_.drawOrder + 1;
        std::string list = "&w_r0";
        WriteRenderer(r_.sheet, r_.texturePath, r_.normalPath, r_.sheet.look.transparentType, "w_r0", "Color", "w_u",
                      r_.drawOrder);
        if (Team(0) == Sc2CornTeam::Added) {
            WriteRenderer(r_.sheet, r_.teamTexturePath, r_.normalPath, r_.sheet.look.teamType, "w_r2", "w_tcolor0",
                          "w_u", over);
            list += ", &w_r2";
        }
        if (r_.add) {
            WriteRenderer(*r_.add, r_.addTexturePath, {}, r_.add->look.transparentType, "w_r1", "w_color1", "w_u1",
                          over);
            list += ", &w_r1";
            if (Team(1) == Sc2CornTeam::Added) {
                WriteRenderer(*r_.add, r_.addTeamTexturePath, {}, r_.add->look.teamType, "w_r3", "w_tcolor1", "w_u1",
                              over);
                list += ", &w_r3";
            }
        }
        // The far wall, the same strips, drawn before the near wall's: by
        // DrawOrder in the game, by their place in the list in our runtime.
        if (r_.far) {
            const Sc2RibbonWall& w = *r_.far;
            const u32 back = r_.drawOrder >= kSc2RibbonFarOrders ? r_.drawOrder - kSc2RibbonFarOrders : 0;
            std::string far = "&w_r4";
            WriteRenderer(w.sheet, w.texturePath, w.normalPath, w.sheet.look.transparentType, "w_r4", "w_fcolor0",
                          "w_fu0", back);
            if (FarTeam(0) == Sc2CornTeam::Added) {
                WriteRenderer(w.sheet, w.teamTexturePath, w.normalPath, w.sheet.look.teamType, "w_r6", "w_ftcolor0",
                              "w_fu0", back + 1);
                far += ", &w_r6";
            }
            if (w.add) {
                WriteRenderer(*w.add, w.addTexturePath, {}, w.add->look.transparentType, "w_r5", "w_fcolor1", "w_fu1",
                              back + 1);
                far += ", &w_r5";
                if (FarTeam(1) == Sc2CornTeam::Added) {
                    WriteRenderer(*w.add, w.addTeamTexturePath, {}, w.add->look.teamType, "w_r7", "w_ftcolor1",
                                  "w_fu1", back + 1);
                    far += ", &w_r7";
                }
            }
            list = far + ", " + list;
        }
        L.properties.insert(L.properties.begin(), "Renderers = [" + list + "];");
        L.events = payload_.Root();
    }

    void WriteRenderer(const Sc2RibbonSheet& sheet, const std::string& texture, const std::string& normal,
                       const std::string& blend, const std::string& name, const std::string& colour,
                       const std::string& u, u32 drawOrder) {
        const Sc2CornSheet& s = sheet.look;
        const bool remap = Remaps(s) && blend != "AdditiveNoAlpha";
        if (s.alphaTest > 0.0f && r_.generatedFolder.empty())
            Note("its alpha test is not written: the export writes no textures");
        // The game lights a renderer whose `Lit` names a normal map; the
        // specular map is the diffuse-only ORM the particles take.
        const bool lit = s.lit && !r_.generatedFolder.empty();
        if (s.lit && !lit)
            Note("it is lit in StarCraft II; unlit here, the export writes no textures");
        renderers_.Open("renderer " + name + " : Ribbon");
        renderers_.Line("Transparent = true;");
        renderers_.Line("Diffuse = true;");
        renderers_.Line("EnableRendering = true;");
        renderers_.Line("CustomTextureU = true;");
        if (sheet.repeat)
            renderers_.Line("TextureRepeat = true;");
        if (lit)
            renderers_.Line("Lit = true;");
        if (s.softness > 0.0f)
            renderers_.Line("SoftParticles = true;");
        if (remap)
            renderers_.Line("AlphaRemap = true;");
        renderers_.Line(std::string("BillboardingMode = ") + (side_ ? "SideAxisAligned" : "ViewPos") + ";");
        if (!blend.empty())
            renderers_.Line("Transparent.Type = " + blend + ";");
        if (!texture.empty())
            renderers_.Line("Diffuse.DiffuseMap = \"" + texture + "\";");
        if (lit) {
            renderers_.Line("Lit.NormalMap = \"" + (normal.empty() ? kWc3LitNormalMap : normal) + "\";");
            renderers_.Line(std::string("Lit.SpecularMap = \"") + kWc3LitOrmMap + "\";");
        }
        if (s.softness > 0.0f)
            renderers_.Line("SoftParticles.SoftnessDistance = " + F(s.softness) + ";");
        if (remap) {
            const CornGeneratedTexture map = Sc2AlphaLutFor(s.alphaSteps, s.alphaTest > 0.0f);
            Generated(map);
            renderers_.Line("AlphaRemap.AlphaMap = \"" + r_.generatedFolder + "/" + CornGeneratedName(map) + "\";");
        }
        if (drawOrder != 0)
            renderers_.Line("DrawOrder = " + std::to_string(drawOrder) + ";");
        renderers_.Close();
        renderers_.Blank();

        std::string bind = "bind " + name + " {\n";
        bind += "    \"Position\" -> Position;\n";
        bind += "    \"w_half\" -> SizeScale;\n";
        bind += "    \"" + colour + "\" -> Color;\n";
        bind += "    \"Enabled\" -> Enabled;\n";
        bind += "    \"SelfID\" -> SelfID;\n";
        bind += "    \"ParentID\" -> ParentID;\n";
        bind += "    \"" + u + "\" -> TextureU;\n";
        if (side_)
            bind += "    \"w_axis\" -> Axis;\n";
        if (remap)
            bind += "    \"w_cursor\" -> Cursor;\n";
        node_.bind += bind + "}\n";
    }

    void Generated(CornGeneratedTexture texture) {
        if (std::find(generated_.begin(), generated_.end(), texture) == generated_.end())
            generated_.push_back(texture);
    }

    // --- the files --------------------------------------------------------

    std::string EffectText() const {
        CfxWriter w;
        w.Line("// Generated by WhiteoutFlakes from a StarCraft II ribbon");
        w.Line("// (SC2_RIBBON_CORN_EXPORT_DESIGN.md). Rebuild with: cornsyrup build <this>.cfxb <out>.pkb");
        w.Open("header");
        w.Line("format = \"cfx/1\";");
        w.Line("cfx_version = 100;");
        w.Line("family = Warcraft3;");
        w.Line("LayerGraphCompileCache = &graph;");
        w.Line("AttributeFlatList = &attrs;");
        w.Close();
        w.Open("attributes");
        std::set<std::string> attributes = emit_.attributes;
        attributes.insert(node_.attributes.begin(), node_.attributes.end());
        const auto rest = [&](CornLane lane) { return r_.lanes.rest[static_cast<std::size_t>(lane)]; };
        for (const std::string& a : attributes) {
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
        w.Line("&w_emit emits \"__e_N\" -> &w_node;");
        w.Line("entry;");
        w.Line("entry \"Root\" fires &w_root.\"Signal\";");
        w.Close();
        return w.Text();
    }

    static std::string FunctionsText() {
        return "// The `sc2` library, beside the bundle: cornsyrup.exe resolves it from here.\n"
               "import \"../cfxlib/sc2/root.cfx\";\n"
               "import \"../cfxlib/sc2/space.cfx\";\n"
               "import \"../cfxlib/sc2/birth.cfx\";\n"
               "import \"../cfxlib/sc2/motion.cfx\";\n"
               "import \"../cfxlib/sc2/look.cfx\";\n"
               "import \"../cfxlib/sc2/ribbon.cfx\";\n"
               "import \"../cfxlib/sc2/noise.cfx\";\n";
    }

    std::string CodeText() const {
        CfxWriter w;
        w.Open("layer w_root extends sc2.Root");
        w.Line("using { \"_sd_eventStream\" = w_sd0; }");
        w.Close();
        w.Blank();
        WriteLayer(w, "w_emit", emit_);
        w.Blank();
        WriteLayer(w, "w_node", node_);
        return w.Text();
    }

    const Sc2RibbonCorn& r_;
    const rib::RibbonDesc::Sc2& d_;
    bool spline_ = false;
    bool world_ = false;
    bool legacy_ = false;
    bool length_ = false;
    bool velTangent_ = false;
    bool smooth_ = false;
    bool side_ = false;
    bool noise_ = false;
    bool inherit_ = false;
    /// The launch waves with the clock, so a node works out its own.
    bool waves_ = false;
    Layer emit_;
    Layer node_;
    Payload payload_;
    CfxWriter samplers_ = [] {
        CfxWriter w;
        w.Open("sampler w_sd0 : EventStream");
        w.Line("Times = [0];");
        w.Close();
        return w;
    }();
    cfx::Sc2Reads reads_{r_.lanes, samplers_};
    CfxWriter renderers_;
    std::set<std::string> noiseCurves_;
    std::vector<std::string> notes_;
    std::vector<CornGeneratedTexture> generated_;
};

} // namespace

std::string Sc2RibbonRefusal(const Sc2RibbonCorn& ribbon) {
    if (!ribbon.sheet.look.refusal.empty())
        return ribbon.sheet.look.refusal;
    if (ribbon.lanes.overflow)
        return "more animated properties than lanes";
    return {};
}

Sc2CornBundleText WriteSc2RibbonBundle(const Sc2RibbonCorn& ribbon) {
    return Writer(ribbon).Write();
}

} // namespace whiteout::flakes

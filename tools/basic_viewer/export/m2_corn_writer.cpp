#include "m2_corn_writer.h"

#include "multitex_particle_bake.h"

#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include "renderer/particle/output/particle_geometry.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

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

f32 Degamma(f32 c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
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

std::string M2CornRefusal(const wem::M2ParticleEmitterPayload& e) {
    if (e.emitterType == 4) {
        return "a bone emitter";
    }
    if (e.emitterType < 1 || e.emitterType > 3) {
        return "an emitter of unknown type " + std::to_string(e.emitterType);
    }
    if (Has(e.flags, PF::Refraction)) {
        return "a refraction particle (not written yet: P4)";
    }
    if (Has(e.flags, PF::ProjectParticle)) {
        return "a projected particle (not written yet: P4)";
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
          e_(std::get<wem::M2ParticleEmitterPayload>(doc.models[model].nodes.nodes[node].payload)) {}

    M2CornBundleText Write() {
        const u32 cells = std::max<u32>(e_.rows, 1) * std::max<u32>(e_.columns, 1);
        const bool randomBase = Has(e_.flags, PF::RandFlipbookStart) && cells > 1;

        WriteEmitter(cells, randomBase);
        WriteParticles(cells);
        std::string list;
        for (const Renderer& r : renderers_) {
            list += (list.empty() ? "&" : ", &") + r.name;
        }
        particles_.properties.insert(particles_.properties.begin(), "Renderers = [" + list + "];");

        M2CornBundleText out;
        out.files.emplace_back("effect.cfx", EffectText());
        out.files.emplace_back("functions.cfx", FunctionsText());
        out.files.emplace_back("samplers.cfx", samplers_.Text());
        out.files.emplace_back("renderers.cfx", RenderersText());
        out.files.emplace_back("code.cfx", CodeText());
        out.textures = textures_;
        out.notes = notes_;
        return out;
    }

private:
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
            samplers_.Blank();
            for (const std::string& line : Split(CfxCurve(name + "_curve", comps, keys))) {
                samplers_.Line(line);
            }
        }
        if (std::find_if(layer.samplers.begin(), layer.samplers.end(),
                         [&](const auto& s) { return s.first == name; }) == layer.samplers.end()) {
            layer.samplers.emplace_back(name, name + "_curve");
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
        L.properties = {"Events = [];", "NeedsEvolveOnDeath;", "metaData;"};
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
            in.Need("w_sqseen", "f32");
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
            in.Store("w_sqseen", "0.0");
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
            ev.Need("w_sqseen", "f32");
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
        std::string rate = "wow.rate(" + rateKey + ", " + CfxFloat(e_.emissionRateVariation) + ")";
        if (lod) {
            // The client's distance fade, after the variation draw.
            ev.Let("w_lod", "f32", "wow.lod(w_now)");
            rate += " * w_lod";
        }
        ev.Let("w_rate", "f32", rate);
        if (squirt) {
            // A burst on the enabled key's rising edge, and no stream.
            ev.Let("w_sl", "f32", "w_sqlast");
            ev.Let("w_ss", "f32", "w_sqseen");
            ev.Let("w_keye", "f32", "select(" + enabled + " > 0.5, max(" + rateKey + ", 0.0), 0.0)");
            // No more than the client's pool holds: a burst stops when it runs
            // out of slots (`Emitter2::EmitStep`), which a short-lived one
            // does — `(int)(1.15 · rate · life)` under `(int)rate`.
            ev.Let("w_amount", "f32",
                   ring_ ? std::string("wow.squirt_amount(w_rate, w_keye, w_sl, w_ss)")
                         : "min(wow.squirt_amount(w_rate, w_keye, w_sl, w_ss), " +
                               CfxFloat(static_cast<f32>(std::min<u32>(cap, 1u << 20))) + ")");
            ev.Store("w_sqlast", "w_keye");
            ev.Store("w_sqseen", "1.0");
        } else {
            ev.Let("w_amount", "f32", "wow.emit_amount(w_rate, " + enabled + ")");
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
            varqElement_ = append("w_pq", "f32", "w_pq", "w_pq", 0);
            ageElement_ = append("w_pa", "f32", "w_pa", "w_pa", 0);
        }
        ev.lines.push_back("__e_Child.kick(" + chain + ");");
        // The planned spawns drain the accumulator whether the pool served
        // them or not: an unserved one is dropped, not deferred.
        ev.Store("w_acc", "w_gen0.xy");
        ev.Store("w_prev", "w_now");
        notes_.push_back("its rate is written at full particle density");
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
        ev.Let("w_pq", "f32", "rand(-1.0, 1.0)");
        ev.Let("w_pa", "f32", "w_pr * w_dt");
        const std::string life = Read(L, ev, M2CornTrack::Lifespan);
        ev.Let("w_death", "f32",
               "w_ck + wow.life(w_pq, " + CfxFloat(e_.lifespanVariation) + ", " + life + ") - w_pa");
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

        const bool modelSpace = Has(e_.flags, PF::WorldSpace); // 0x10 set: the emitter's frame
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
        const wem::NodeNative& native = doc_.models[model_].nodes.nodes[node_].native;
        const i64 variants = atlas ? native.value(kM2CornVariantsNative, 1) : 1;
        const i64 stride = native.value(kM2CornVariantStrideNative, 0);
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
        // stream from the same start, as the client reads its seed.
        const u32 drawsForSize = randomCell ? 1u : 0u;
        const u32 draws = std::max<u32>(drawsForSize + (unscaledVary ? 2u : 1u), spins ? 2u : 0u);

        Program& in = L.init;
        in.Need("w_pos", "f32x3");
        in.Need("w_vel", "f32x3");
        in.Need("w_age", "f32");
        in.Need("w_varq", "f32");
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
            in.Store("w_pos", "w_origin + w_off * w_scale.xxx");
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
            in.Let("w_q", "f32", "extractPayloadElementF1(" + std::to_string(varqElement_) + ")");
        } else {
            in.Let("w_a", "f32", "rand(-1.0, 1.0)");
            in.Let("w_dt", "f32", "scene.dt");
            in.Store("w_age", "w_a * w_dt");
            in.Let("w_q", "f32", "rand(-1.0, 1.0)");
        }
        in.Store("w_varq", "w_q");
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
        if (varies) {
            const std::string count = CfxFloat(static_cast<f32>(variants));
            in.Let("w_vd", "f32", "rand(0.0, 1.0)");
            in.Store("w_base", "w_basecell + min(floor(w_vd * " + count + "), " +
                                   CfxFloat(static_cast<f32>(variants - 1)) + ") * " +
                                   CfxFloat(static_cast<f32>(stride)));
            notes_.push_back("its baked layers are drawn in " + std::to_string(variants) + " variants");
        } else if (needBase) {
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
        in.lines.push_back("self.invLife = rcp(wow.life(w_q, " + CfxFloat(e_.lifespanVariation) + ", " +
                           lifeAtBirth + "));");
        in.Store("Enabled", "true");

        // --- evolve: one WoW step, then what the particle looks like.
        Program& ev = L.evolve;
        ev.Need("w_pos", "f32x3");
        ev.Need("w_vel", "f32x3");
        ev.Need("w_age", "f32");
        ev.Need("w_varq", "f32");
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
            ev.Need("Enabled", "bool");
        }
        ev.Need("Position", "f32x3");
        ev.Need("Color", "f32x4");
        ev.Need(size2d ? "w_size2" : "Size", size2d ? "f32x2" : "f32");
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
        ev.Let("w_vq", "f32", "w_varq");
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
        ev.Let("w_life", "f32", "wow.life(w_vq, " + CfxFloat(e_.lifespanVariation) + ", " + life + ")");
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
        if (e_.blend == 1 && AlphaKeyed()) {
            // Unblended in the client: its alpha curve draws nothing.
            ev.Store("Color", "#f32x4(w_rgb.x, w_rgb.y, w_rgb.z, 1.0)");
        } else {
            const std::string alpha = LifetimeCurve(L, ev, "w_alpha", 1, e_.alphaTimes, alphas);
            ev.Let("w_al", "f32", alpha);
            ev.Store("Color", "#f32x4(w_rgb.x, w_rgb.y, w_rgb.z, w_al)");
        }
        // The EXP2 cutoff (`a >= c ? a : 0` at every vertex) reaches a
        // multi-texture effect through its sheet, which the bake cuts frame by
        // frame and then clears; one left here is a single-texture emitter's,
        // and the AlphaRemap LUT that would carry it is P3 (§6.8).
        if (std::any_of(e_.alphaCutoffs.begin(), e_.alphaCutoffs.end(),
                        [](const f32 c) { return c > 0.0f; })) {
            notes_.push_back("its alpha cutoff is not drawn: that needs the AlphaRemap LUT (P3)");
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
            samplers_.Blank();
            for (const std::string& line : Split(CfxCurve("w_twinkleCurve", 1, table))) {
                samplers_.Line(line);
            }
            L.samplers.emplace_back("w_twinkle", "w_twinkleCurve");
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
        const std::string sx = "w_x" + std::to_string(drawsForSize);
        if (size2d) {
            ev.Let("w_sz", "f32x3", LifetimeCurve(L, ev, "w_scale", 3, e_.scaleTimes, scales));
            ev.Let("w_jx", "f32", "wow.size_jitter(" + sx + ", " + CfxFloat(e_.scaleVariation.x) + ")");
            ev.Let("w_jy", "f32",
                   unscaledVary ? "wow.size_jitter(w_x" + std::to_string(drawsForSize + 1) + ", " +
                                      CfxFloat(e_.scaleVariation.y) + ")"
                                : std::string("w_jx"));
            ev.Let("w_f", "f32", factor);
            ev.Let("w_hx", "f32", "w_sz.x * w_jx * w_f");
            ev.Let("w_hy", "f32", "w_sz.y * w_jy * w_f");
            ev.Store("w_size2", "#f32x2(w_hx, w_hy)");
        } else {
            ev.Let("w_sz", "f32", LifetimeCurve(L, ev, "w_scale", 1, e_.scaleTimes, scales));
            ev.Let("w_j", "f32", "wow.size_jitter(" + sx + ", " + CfxFloat(e_.scaleVariation.x) + ")");
            ev.Let("w_f", "f32", factor);
            ev.Let("w_hx", "f32", "w_sz * w_j * w_f");
            ev.Store("Size", "w_hx");
        }

        // Spin: the base and rate draws come off the seed's own stream, from
        // its start — the base spin's shares the size jitter's draw.
        if (spins) {
            u32 d = 0;
            std::string base = CfxFloat(e_.baseSpin);
            std::string rate = CfxFloat(e_.spin);
            if (e_.baseSpinVariation != 0.0f) {
                base = "(w_x" + std::to_string(d++) + " * " + CfxFloat(e_.baseSpinVariation) + " + " + base + ")";
            }
            if (e_.spinVariation != 0.0f) {
                rate = "(w_x" + std::to_string(d++) + " * " + CfxFloat(e_.spinVariation) + " + " + rate + ")";
            }
            ev.Let("w_ang", "f32", "wow.spin(w_age1, " + base + ", " + rate + ", " +
                                       (negate ? std::string("w_neg") : std::string("0.0")) + ")");
            if (negate) {
                ev.Need("w_neg", "f32");
            }
        }

        // Cells: the head's, and the tail's from its own track.
        if (keyedCell) {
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
            samplers_.Blank();
            for (const std::string& line : Split(CfxCurve(name + "Curve", 3, keys))) {
                samplers_.Line(line);
            }
            L.samplers.emplace_back(name, name + "Curve");
            in.Need(name, "samplerCurve3C");
        }
        in.Let("w_local", "f32x3", "w_spline.sample(w_st)");
        in.Let("w_tan", "f32x3", "w_tangent.sample(w_st)");
    }

    /// A cell track through its curve into @p field: the value, the base cell,
    /// masked into the sheet.
    void WriteCells(Layer& L, Program& ev, const cross::M2CellReader& reader, const std::string& field,
                    const std::string& tag, u32 cells) {
        const std::string curve = "w_" + tag + "cellCurve";
        const std::string sampler = "w_" + tag + "cells";
        samplers_.Blank();
        for (const std::string& line : Split(CfxCurve(curve, 1, M2CornCellCurve(reader)))) {
            samplers_.Line(line);
        }
        L.samplers.emplace_back(sampler, curve);
        ev.Need(sampler, "samplerCurve1C");
        const std::string b = "w_" + tag + "b";
        const std::string ct = "w_" + tag + "ct";
        const std::string cv = "w_" + tag + "cv";
        ev.Let(b, "f32", "w_base");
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
        const std::string shown = twinkles_ ? std::string("w_shown") : std::string("true");

        ev.Let("w_cp", "f32x3", modelSpace ? "wow.now_to_world(w_p1)" : "w_p1");
        if (velocity || tails) {
            ev.Let("w_vw", "f32x3", modelSpace ? "wow.now_dir_to_world(w_v1)" : "w_v1");
        }
        if (velocity) {
            // Each side its own comparison: `lnot` of one is `~1` in our
            // runtime, which a renderer's Enabled reads as on.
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

        // The head: one renderer, or two for a velocity-oriented one.
        const auto flat = [&](const std::string& name, bool rotates, const std::string& enabled) {
            Renderer r{name, "ScreenAligned", size2d_, {}};
            r.binds.emplace_back("Position", "Position");
            r.binds.emplace_back(size2d_ ? "w_size2" : "Size", size2d_ ? "SizeScale2" : "SizeScale");
            r.binds.emplace_back("Color", "Color");
            if (xy) {
                // In the world's XY plane about +Z, spun there.
                r.mode = "PlaneAligned";
                ev.Need("w_xyaxis", "f32x3");
                ev.Need("w_xynormal", "f32x3");
                ev.Store("w_xyaxis", "wow.xy_axis(" + std::string(spins ? "w_ang" : "0.0") + ")");
                ev.Store("w_xynormal", "#f32x3(0.0, 0.0, 1.0)");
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
            r.binds.emplace_back(enabled, "Enabled");
            renderers_.push_back(std::move(r));
        };
        if (heads && velocity) {
            // On the camera's plane, along where the velocity points there,
            // its x extent foreshortened by how much of it points at the
            // viewer — the client's own construction.
            Renderer r{"w_head", "PlaneAligned", true, {}};
            ev.Need("w_vup", "f32x3");
            ev.Need("w_vnormal", "f32x3");
            ev.Need("w_vsize", "f32x2");
            ev.Store("w_vup", "wow.velocity_up(w_vw)");
            ev.Store("w_vnormal", "wow.view_normal()");
            ev.Let("w_valong", "f32", "wow.velocity_along(w_vw, " + HalfX() + ")");
            ev.Store("w_vsize", "#f32x2(w_valong, " + HalfY() + ")");
            ev.Need("Enabled", "bool");
            ev.Store("Enabled", shown == "true" ? std::string("w_moving") : shown + " & w_moving");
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
            ev.Need("w_senabled", "bool");
            ev.Store("w_senabled", shown == "true" ? std::string("w_still") : shown + " & w_still");
            flat("w_still", spins, "w_senabled");
        } else if (heads) {
            if (twinkles_) {
                ev.Store("Enabled", shown);
            }
            flat("w_head", spins, "Enabled");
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
            ev.Need("w_tsize", "f32x2");
            ev.Need("w_tenabled", "bool");
            ev.Need("w_stenabled", "bool");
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
            ev.Store("w_tsize", "#f32x2(w_tl * w_thalf, w_twl)");
            // (1/36)²: under a thirty-sixth of a yard on the camera's plane.
            const std::string least = CfxFloat(kTailMinPlane * kTailMinPlane);
            ev.Let("w_tpl2", "f32", "wow.plane_len2(w_tail)");
            ev.Let("w_tlong", "bool", "w_tpl2 >= " + least);
            ev.Let("w_tshort", "bool", "w_tpl2 < " + least);
            ev.Store("w_tenabled", shown == "true" ? std::string("w_tlong") : shown + " & w_tlong");
            ev.Store("w_stenabled", shown == "true" ? std::string("w_tshort") : shown + " & w_tshort");
            Renderer tail{"w_tail", "PlaneAligned", true, {}};
            tail.binds.emplace_back("w_tpos", "Position");
            tail.binds.emplace_back("w_tsize", "SizeScale2");
            tail.binds.emplace_back("w_tup", "Axis0");
            tail.binds.emplace_back("w_tnormal", "Axis1");
            tail.binds.emplace_back("Color", "Color");
            if (atlas_) {
                tail.binds.emplace_back("w_tcell", "TextureID");
            }
            tail.binds.emplace_back("w_tenabled", "Enabled");
            renderers_.push_back(std::move(tail));
            // The stub: the head's plain screen quad, unspun, in the tail's cell.
            Renderer stub{"w_stub", "ScreenAligned", size2d_, {}};
            stub.binds.emplace_back("Position", "Position");
            stub.binds.emplace_back(size2d_ ? "w_size2" : "Size", size2d_ ? "SizeScale2" : "SizeScale");
            stub.binds.emplace_back("Color", "Color");
            if (atlas_) {
                stub.binds.emplace_back("w_tcell", "TextureID");
            }
            stub.binds.emplace_back("w_stenabled", "Enabled");
            renderers_.push_back(std::move(stub));
        }
    }

    /// Whether the export keyed this particle's texture (`BakeAlphaKeyParticles`,
    /// or a multi-texture sheet baked keyed).
    bool AlphaKeyed() const {
        return doc_.models[model_].nodes.nodes[node_].native.value(kM2CornAlphaKeyedNative, 0) != 0;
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
            if (options_.colourSpace == CornColourSpace::Linear) {
                out.push_back({Degamma(c.x), Degamma(c.y), Degamma(c.z)});
            } else {
                out.push_back({c.x, c.y, c.z});
            }
        }
        return out;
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
        samplers_.Blank();
        for (const std::string& line : Split(CfxCurve(name + "Curve", channels, keys))) {
            samplers_.Line(line);
        }
        L.samplers.emplace_back(name, name + "Curve");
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
        attributes.insert(particles_.attributes.begin(), particles_.attributes.end());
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
        // A multi-texture sheet baked for an add holds colour and strength
        // apart, which only an add that weighs colour by alpha draws right.
        if (doc_.models[model_].nodes.nodes[node_].native.value(kM2CornBakedAddNative, 0) != 0) {
            return {};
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
        const std::string blend = BlendType();
        std::string path;
        if (e_.texture < doc_.textures.size()) {
            path = options_.texturePath ? options_.texturePath(e_.texture)
                                        : "textures/" + std::to_string(e_.texture) + ".dds";
            textures_.push_back(e_.texture);
        }
        CfxWriter w;
        for (const Renderer& r : renderers_) {
            if (&r != &renderers_.front()) {
                w.Blank();
            }
            w.Open("renderer " + r.name + " : Billboard");
            w.Line("Transparent = true;");
            w.Line("Diffuse = true;");
            w.Line("EnableRendering = true;");
            if (atlas_) {
                w.Line("Atlas = true;");
            }
            if (r.size2d) {
                w.Line("EnableSize2D = true;");
            }
            w.Line("BillboardingMode = " + r.mode + ";");
            if (!blend.empty()) {
                w.Line("Transparent.Type = " + blend + ";");
            }
            if (!path.empty()) {
                w.Line("Diffuse.DiffuseMap = \"" + path + "\";");
            }
            if (atlas_) {
                w.Line("Atlas.Source = 1;");
                w.Line("Atlas.SubDiv = (" + std::to_string(std::max<u32>(e_.columns, 1)) + ", " +
                       std::to_string(std::max<u32>(e_.rows, 1)) + ");");
            }
            w.Close();
        }
        return w.Text();
    }

    static void WriteLayer(CfxWriter& w, const std::string& name, const Layer& L, const std::string& events,
                           const std::string& bind) {
        w.Open("layer " + name);
        w.Open("properties");
        for (const std::string& p : L.properties) {
            w.Line(p);
        }
        for (const auto& [sname, handle] : L.samplers) {
            w.Line("sampler \"" + sname + "\" : Curve = &" + handle + ";");
        }
        for (const std::string& a : L.attributes) {
            w.Line("attrib \"__a_" + a + "\";");
        }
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

    std::string CodeText() const {
        CfxWriter w;
        w.Open("layer w_root extends wow.Root");
        w.Line("using { \"_sd_eventStream\" = w_sd0; }");
        w.Close();
        w.Blank();
        std::string event = "root;\nevent __e_Child {\n";
        std::string root = "root {\n";
        for (const auto& [name, type] : payload_) {
            event += "    " + name + " : " + type + " = 0;\n";
            root += "    " + name + " : " + type + " = 1;\n";
        }
        event += "}";
        root += "}";
        WriteLayer(w, "w_emitter", emitter_, event, "");
        w.Blank();
        std::string bind;
        for (const Renderer& r : renderers_) {
            bind += "bind " + r.name + " {\n";
            for (const auto& [field, pin] : r.binds) {
                bind += "    \"" + field + "\" -> " + pin + ";\n";
            }
            bind += "}\n";
        }
        // Listed, not `root auto`: cornsyrup derives only the canonical payload
        // names, and ours would silently read nothing (§15, P0.11).
        WriteLayer(w, "w_particles", particles_, root, bind);
        return w.Text();
    }

    const wem::Document& doc_;
    u32 model_;
    u32 node_;
    const M2CornLanePlan& lanes_;
    const M2CornOptions& options_;
    const wem::M2ParticleEmitterPayload& e_;

    Layer emitter_;
    Layer particles_;
    CfxWriter samplers_ = [] {
        CfxWriter w;
        w.Open("sampler w_sd0 : EventStream");
        w.Line("Times = [0];");
        w.Close();
        return w;
    }();
    std::vector<u32> textures_;
    std::vector<std::string> notes_;
    std::set<M2CornTrack> clockCurves_;
    std::vector<const Program*> programClocks_;
    std::set<std::pair<const Program*, std::string>> programValues_;
    /// One Billboard renderer of the Particles layer and what it binds.
    struct Renderer {
        std::string name;
        std::string mode; ///< BillboardingMode
        bool size2d = false;
        std::vector<std::pair<std::string, std::string>> binds; ///< field, pin
    };
    std::vector<Renderer> renderers_;
    bool size2d_ = false;
    bool atlas_ = false;
    bool twinkles_ = false;
    /// What the Emitter hands each newborn, in element order.
    std::vector<std::pair<std::string, std::string>> payload_;
    bool ring_ = false;
    bool inheritVelocity_ = false;
    u32 evElement_ = 0;
    u32 varqElement_ = 0;
    u32 ageElement_ = 0;
};

} // namespace

M2CornBundleText WriteM2CornBundle(const wem::Document& staged, u32 model, u32 node,
                                   const M2CornLanePlan& lanes, const M2CornOptions& options) {
    return Writer(staged, model, node, lanes, options).Write();
}

} // namespace whiteout::flakes

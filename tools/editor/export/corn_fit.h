#pragma once

// P1 of WC3_CORN_TO_SC2_PLAN.md: a CORN effect's drawn layers as StarCraft II
// `PAR_` records, fitted from the static reading (corn_read, corn_dag). What a
// layer loses, or why it does not cross, is a ledger line.

#include "corn_dag.h"

#include <whiteout/models/cross/wc3_sc2_emitters.h>

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::corn_fit {

struct LedgerLine {
    std::string layer;
    std::string what;
};

/// What a record's births are, from the effect's start, keyed per clip by
/// `KeyBirths`.
struct Births {
    /// Its rate a second (a kept pool's refill).
    f32 rate = 0.0f;
    /// From `delay` after the start, for `lasts` (0: no end).
    f64 delay = 0.0;
    f64 lasts = 0.0;
    /// Of `delay`, how far past its spawner's birth the first births show
    /// (B4).
    f64 lead = 0.0;
    /// Squirts: (seconds from the start, count), each this record's `weight`
    /// of the count after the `before` of the layer's records ahead of it,
    /// rounded on the running sum so the records add up to each.
    std::vector<std::pair<f64, u32>> squirts;
    f64 weight = 1.0;
    f64 before = 0.0;
    /// With squirts that do not stop: the last one again every `period`
    /// seconds (0: none).
    f64 period = 0.0;
    /// The squirts are the rate's first birth (M1), not bursts of their own.
    bool first = false;
    /// What the node's emission-rate multiplier scales (D§14.3).
    bool rateReads = true;
    bool squirtsRead = true;
};

struct LayerFit {
    std::string layer;
    std::vector<::whiteout::models::cross::Sc2ParticleSpec> particles;
    /// Each record's births, beside it.
    std::vector<Births> births;
};

struct EffectFit {
    std::vector<LayerFit> layers;
    std::vector<LedgerLine> ledger;
};

/// An attribute the game writes before the effect plays, by name (without
/// the `__a_` the programs address it by).
using AttributeWrite = std::pair<std::string, std::array<f32, 4>>;

/// The ten attributes `CornEffectsEmitter::PushAttributes` writes, at a node
/// with no keys: multipliers 1, white, player one's team colour, no target,
/// scale 1, and the weather patch (5 × 5 tiles at rate 1, D§14.5). The
/// cornflakes recorder plays with the same (`effect_record::GameAttributes`).
std::vector<AttributeWrite> GameAttributes();

/// How one clip of the host plays a node's effect (P1.18, D§14).
struct ClipPlay {
    f32 seconds = 0.0f;
    /// The guide has the effect on; off, nothing is born in the clip (D§14.1),
    /// and what was born lives out.
    bool on = true;
    /// The effect starts with the clip: what it does once (a burst, a spawner
    /// born late or dying, a rate's first birth) plays from the clip's start.
    /// Otherwise it runs on from an earlier clip, and only what never ends
    /// is born (D§14.2).
    bool starts = true;
    /// The node's emission-rate multiplier (KPPE) over the clip, over the one
    /// the effect is fitted at: steps of (seconds, value); none is 1.
    std::vector<std::pair<f32, f32>> rate;
    /// A loop the model runs on the world clock beside every clip: nothing is
    /// keyed in it.
    bool global = false;
};

struct FitOptions {
    /// The host's clips: a keyed field is keyed per clip.
    std::vector<ClipPlay> clips;
    corn_dag::ClassifyOptions classify;
    /// What the game writes to the effect's attributes: one the effect
    /// declares takes it, as the runtime's `setAttribute` does.
    std::vector<AttributeWrite> attributes = GameAttributes();
    /// The node keys its emission-rate multiplier: each layer's births are
    /// read without it too, for what it reaches (`Births::rateReads`).
    bool gated = false;
    /// Threads the layers are fitted on; 0: one per hardware thread.
    u32 threads = 0;
};

/// A spawner's steady births: what its parent's `generate` gives a second.
struct SpawnReading {
    bool steady = false;
    f64 rate = 0.0;
    /// Births at the spawner's start beyond the rate: its init's kicks and
    /// its first frames' excess (P1.4).
    u32 burst = 0;
    /// Every birth in the spawner's first frames, its init's kicks among
    /// them: an immortal layer's count when the rate is 0 (D§12.4); with
    /// `stops`, every birth of its life.
    u32 started = 0;
    /// When the spawner dies past its first second, in seconds from its
    /// birth: its births end then (0: never).
    f64 stops = 0.0;
    /// When the spawner is born, in seconds from the effect's start: its
    /// births start then (a delayed squirt, P2.5).
    f64 delay = 0.0;
    /// Of `delay`, how far past the spawner's birth its first births show:
    /// two frames into their step (B4).
    f64 lead = 0.0;
    /// Births that come as bursts of more than one spawner instance or event:
    /// each one's time (seconds from the effect's start) and count, squirted
    /// then (P2.5); `burst` is their sum.
    std::vector<std::pair<f64, u32>> squirts;
    /// With squirts that do not stop: the last one again every `period`
    /// seconds to each clip's end (0: none).
    f64 period = 0.0;
    /// When the spawner's own birth is not read: why; it is taken at the
    /// effect's start.
    std::string unread;
    /// Steady only as an approximation of an unsteady spawner (a burst, or
    /// the mean rate): what it is, for the ledger.
    std::string approximate;
    std::string why;
};
SpawnReading ReadSpawn(const corn_read::EffectModel& model, const corn_read::Layer& layer);

/// A 3-key StarCraft II curve (start, mid at `midTime`, end), linear between.
struct Keys3 {
    corn_dag::Lanes start{}, mid{}, end{};
    f64 midTime = 0.5;
    /// The mid value held over [midTime − hold, midTime + hold]: StarCraft
    /// II's `LinearWithHold` (0: linear).
    f64 hold = 0.0;
    /// The quadratic through the three keys, the mid at `midTime`: StarCraft
    /// II's `Bezier`, whose mid key the game turns into the control point.
    bool bezier = false;
    f64 error = 0.0; ///< The largest gap to the sampled curve, in its units.
    corn_dag::Lanes At(f64 x) const;
};
/// The 3-key curve, with a hold where one helps, closest to @p samples (at
/// life fractions @p at) over @p width lanes sharing one mid time; with
/// @p bezier, the quadratic where it does better. With @p weights (one per
/// sample, its share of what shows, Rule A), each gap counts that much and
/// the end keys are free, within [0, 1] or the samples' range. @p cost is
/// what a gap in each lane counts (one over the peak Rule A judges it on).
Keys3 FitKeys3(const std::vector<f64>& at, const std::vector<corn_dag::Lanes>& samples, u8 width,
               bool bezier = false, const std::vector<f64>* weights = nullptr,
               const corn_dag::Lanes& cost = {1.0, 1.0, 1.0, 1.0});

EffectFit FitEffect(const corn_read::EffectModel& model, const FitOptions& options);

/// @p spec's squirt and rate keys for @p births in each of @p clips, every
/// key it had replaced: in a clip the effect starts, from its start; in one it
/// runs on through, what never ends; in one the guide has off, nothing; each
/// scaled by the node's multiplier where @p births read it.
void KeyBirths(::whiteout::models::cross::Sc2ParticleSpec& spec, const Births& births,
               const std::vector<ClipPlay>& clips);

/// Reads a file of the game by its path; nothing when it is not there.
using ReadFn = std::function<std::optional<std::vector<u8>>(const std::string& path)>;

/// The textures the effects of @p document's `CORN` nodes draw with, by the
/// paths their renderers name: for the export to write beside the model.
std::vector<std::string> CornTextures(const ::whiteout::models::wem::Document& document,
                                      const ReadFn& read);

/// What a texture a renderer names is called in the written model.
using TextureName = std::function<std::string(const std::string& path)>;

/// What one `CORN` node's effect came to, for the export's summary.
struct CornNodeFate {
    std::string node;
    std::string effect;
    u32 drawn = 0;   ///< Drawn layers.
    u32 crossed = 0; ///< Of them, those that cross.
    u32 records = 0; ///< `PAR_` written.
    /// The first reason a layer does not cross, `layer: what`; for an effect
    /// that does not read, why.
    std::string stop;
};

/// Each `CORN` node of @p staged's first model, its effect read through
/// @p read and fitted with the node's own attributes (its multipliers and
/// colour, the team colour) and the document's clips: what
/// `M3ExportOptions::crossCorn` returns. Its births follow its guide and
/// `KPPE` per clip, and what it does once plays once (D§14.2): where the
/// first clip played loops, that clip plays once and holds when it is the
/// host's only one or its Birth, and a Birth is added as its first lap
/// otherwise. Each record draws @p texture's name for its renderer's. Each
/// ledger line is a warning on its node; a node whose effect does not read,
/// or crosses nothing, is left out, and the export reports it dropped.
std::vector<::whiteout::models::cross::Sc2CornCrossing>
CrossCorn(::whiteout::models::wem::Document& staged, const ReadFn& read,
          ::whiteout::models::wem::Diagnostics& out, const TextureName& texture = {},
          std::vector<CornNodeFate>* fates = nullptr);

} // namespace whiteout::flakes::corn_fit

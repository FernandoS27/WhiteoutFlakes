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
    /// What is born once the effect stops (D§7.3), in seconds from the stop:
    /// keyed from the start of each clip that stops it (`ClipPlay::stops`).
    struct Stopped {
        std::vector<std::pair<f64, u32>> squirts;
        /// A rate from `delay`, for `lasts` (0: to the clip's end).
        f32 rate = 0.0f;
        f64 delay = 0.0;
        f64 lasts = 0.0;
        bool operator==(const Stopped&) const = default;
    };
    Stopped stopped;
    /// What the node's emission-rate multiplier scales (D§14.3).
    bool rateReads = true;
    bool squirtsRead = true;
};

/// What the effect's stop does to a record's look (D§14.4): factors on its
/// material's colour and coverage multiplies, as (seconds from the stop,
/// factor), linear between and held past the last; empty: none.
struct Fade {
    std::vector<std::pair<f64, f32>> colour, coverage;
    bool operator==(const Fade&) const = default;
};

struct LayerFit {
    std::string layer;
    std::vector<::whiteout::models::cross::Sc2ParticleSpec> particles;
    /// Each record's births, beside it.
    std::vector<Births> births;
    /// Each record's fade, beside it.
    std::vector<Fade> fades;
    /// An immortal layer of few particles, baked (D§12.4): a sprite per
    /// particle and renderer, renderer by renderer, hidden where the guide
    /// has the effect off.
    std::vector<::whiteout::models::cross::Sc2BakedSprite> sprites;
    /// A layer baked ones spawn: its records ride the sprites whose place
    /// each kick hands (D§7.4), each with its own births, record by record.
    struct Ride {
        std::string layer;      ///< The baked layer.
        std::size_t sprite = 0; ///< Of its sprites.
        std::vector<Births> births;
    };
    std::vector<Ride> riding;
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
    /// Off, and the effect stops as the clip starts: what the stop births
    /// plays from its start (D§7.3).
    bool stops = false;
};

/// The speeds a trail laid by distance is fitted over (D§7.4, Q18), in
/// Warcraft III units a second: its density is the source's at `nominal`, and
/// no gap shows up to `fastest`.
struct TrailSpeed {
    f64 nominal = 900.0;
    f64 slowest = 600.0;
    f64 fastest = 2000.0;
    /// What in the game's missile data names the host, its speeds read from
    /// there; empty: the defaults.
    std::string named;
};

/// The light a renderer's sprite shows from its centre to its quad's edge,
/// as `RippleSpacing` reads it: of the texture @p path names, drawn with
/// @p blend; none when it cannot be read.
using SpriteProfile =
    std::function<std::optional<std::vector<f64>>(const std::string& path, corn_read::Blend blend)>;

struct FitOptions {
    /// The host's clips: a keyed field is keyed per clip.
    std::vector<ClipPlay> clips;
    /// The speeds its trails are fitted over.
    TrailSpeed trail;
    /// Each renderer's sprite, for how far its trail's births may stand
    /// apart; unset, or none for a texture: a soft round sprite's.
    SpriteProfile sprite;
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
    /// Of `unread`: the spawner is not born while the effect runs on a still
    /// emitter (a stop's, an impact's, or a trail's).
    bool unborn = false;
    /// Steady only as an approximation of an unsteady spawner (a burst, or
    /// the mean rate): what it is, for the ledger.
    std::string approximate;
    std::string why;
};
/// @p layer's births with its emitter flying along x at @p speed sim units a
/// second (0: still).
SpawnReading ReadSpawn(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                       f64 speed = 0.0);

/// The largest spacing, in sprite widths, at which a row of sprites whose
/// light falls off from the centre as @p profile (evenly from the centre to
/// the quad's edge) ripples along the row by at most a tenth of its peak
/// (Rule A): how far a trail's births may stand apart (D§7.4, I10). None
/// when @p profile holds no light.
std::optional<f64> RippleSpacing(const std::vector<f64>& profile);

/// What @p layer births once the effect stops (D§7.3), read with the effect
/// stopped two seconds in: bursts where few frames bear, else a rate over the
/// span they bound. Empty, with @p why, when a spawner on the way cannot be
/// read.
Births::Stopped ReadStop(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                         std::string& why);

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

/// @p spec's material keys for @p fade (D§14.4) in each of @p clips the guide
/// has the effect off in: from the clip's start where the effect stops there,
/// or, @p defaultOn false, may (it stops in whatever clip comes next, and
/// where nothing lives the keys show nothing); held at the fade's end in the
/// rest (Decay after Death), so what lives on stays faded. A fade longer than
/// its clip is cut at the clip's end.
void KeyFade(::whiteout::models::cross::Sc2ParticleSpec& spec, const Fade& fade,
             const std::vector<ClipPlay>& clips, bool defaultOn);

/// Reads a file of the game by its path; nothing when it is not there.
using ReadFn = std::function<std::optional<std::vector<u8>>(const std::string& path)>;

/// The speeds Warcraft III's missile data flies the model named @p name at
/// (its file name, without folder or extension): each unit weapon and ability
/// whose `Missileart` it is, read through @p read, their `Missilespeed`s
/// between `slowest` and `fastest` and their median `nominal`. The defaults
/// where nothing names it.
TrailSpeed TrailSpeedOf(const ReadFn& read, const std::string& name);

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
/// otherwise. What is born once it stops plays in each clip that stops it; on
/// a host with no Death, where the guide never turns it off, a Death is added
/// for the game's removal of the model (Q19), the model's own drawing hidden
/// in it. A record whose colour fades as the effect stops fades its own
/// material in the clips it is off in (`KeyFade`). A trail laid by distance
/// is fitted over @p trail, its sprites' gaps judged on @p sprite. Each
/// record draws @p texture's name for its renderer's. Each
/// ledger line is a warning on its node; a node whose effect does not read,
/// or crosses nothing, is left out, and the export reports it dropped.
std::vector<::whiteout::models::cross::Sc2CornCrossing> CrossCorn(
    ::whiteout::models::wem::Document& staged, const ReadFn& read,
    ::whiteout::models::wem::Diagnostics& out, const TextureName& texture = {},
    std::vector<CornNodeFate>* fates = nullptr, const TrailSpeed& trail = {},
    const SpriteProfile& sprite = {});

} // namespace whiteout::flakes::corn_fit

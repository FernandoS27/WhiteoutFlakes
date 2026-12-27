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

/// What a ledger line is, where a later stage of the fit acts on it: the
/// stage finds the line by this, never by its text, which is for people.
enum class Note : u8 {
    Other,
    /// The position's spatial-layer query was read as finding nothing
    /// (D§9.7): `FollowHeads` restates it where the layer rides its head.
    SpatialQueryDropped,
    /// The birth neither turns with the emitter nor keeps the world's axes:
    /// moot on a head's bone.
    FrameOfNeither,
    /// Riding its baked heads did not cross, so it was read where they are:
    /// moot once it follows a keyed head.
    HeadsBakedUnridden,
    /// Its colour's curve misses Rule A: a later stage that draws it closer
    /// (the clip-time residual, a bake) restates the line, and keeps the note
    /// while it still misses.
    ColourMissed,
    /// Its colour baked into a flipbook (P4.6): `KeepFlipbooks` restates it as it
    /// was where the model's budget gives the bake up.
    ColourBaked,
};

struct LedgerLine {
    std::string layer;
    std::string what;
    Note note = Note::Other;
};

/// What a record's births are, from the effect's start, keyed per clip by
/// `KeyBirths`.
struct Births {
    /// Its rate a second (a kept pool's refill).
    f32 rate = 0.0f;
    /// From `delay` after the start, for `lasts` (0: no end).
    f64 delay = 0.0;
    f64 lasts = 0.0;
    /// Off this long before each clip's end (0: on to it): a strip whose
    /// head's bone, keyed per clip, holds there (`LiveHeads`).
    f64 beforeEnd = 0.0;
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

/// What a burst's three colour keys miss, on its material in clip time
/// (P4.5, D§20.3 I9): every particle of a record born in one frame at one
/// life is at one life fraction with every other, so factors on the
/// material's colour and coverage keyed from the burst on carry it. At the
/// life fractions `at` of a life of `life` seconds, a factor each; empty for
/// none.
struct Residual {
    std::vector<f64> at;
    std::vector<f32> colour, coverage;
    f64 life = 0.0;
    bool operator==(const Residual&) const = default;
};

/// A colour over life its keys miss, baked into a flipbook's cells (P4.6,
/// D§10.2): the keys draw an upper envelope of it, and each cell of the
/// particle's walk is the renderer's texture times what of the envelope shows
/// there. The walk is the record's (`flipbook*`).
struct LifeFlipbook {
    /// The texture it tints, as the renderer names it, and its atlas: each
    /// cell is the atlas cell `from` names, 1 × 1 the whole image.
    std::string texture;
    u32 atlasColumns = 1, atlasRows = 1;
    /// The cells, `columns` × `rows`, and what each holds: its atlas cell and
    /// its multiply (red, green, blue, alpha, within [0, 1]).
    u32 columns = 0, rows = 0;
    std::vector<u32> from;
    std::vector<std::array<f32, 4>> multiply;
    /// Its colour's error as it shows, over the peak Rule A judges it on: with
    /// the cells, and the keys' alone.
    f64 error = 0.0, before = 0.0;
    /// The record's colour and walk as the keys alone draw it, and what the
    /// ledger said of them, for a model whose bakes are over their budget
    /// (`KeepFlipbooks`).
    ::whiteout::m3::ParticleEmitter keysAlone;
    std::string said;
    /// What the model names the texture it writes (`KeepFlipbooks`): empty, not
    /// kept.
    std::string name;
    u32 Cells() const {
        return columns * rows;
    }
};

struct LayerFit {
    std::string layer;
    std::vector<::whiteout::models::cross::Sc2ParticleSpec> particles;
    /// Each record's births, beside it.
    std::vector<Births> births;
    /// Each record's fade, beside it.
    std::vector<Fade> fades;
    /// Beside each record (or empty: none has one), what its material
    /// carries in clip time of what its colour keys miss (`KeyResidual`).
    std::vector<Residual> residuals;
    /// Beside each record (or empty: none is), its colour baked into a
    /// flipbook (P4.6); no cells where it is not.
    std::vector<LifeFlipbook> flipbooks;
    /// An immortal layer of few particles, baked (D§12.4): a sprite per
    /// particle and renderer, renderer by renderer, hidden where the guide
    /// has the effect off.
    std::vector<::whiteout::models::cross::Sc2BakedSprite> sprites;
    /// A head that lives and dies (D§12.3), beside each sprite: its place a
    /// step apart over one life, the first a step past its birth, and when
    /// it is born; `KeyLife` keys it per clip. A drawn layer baked life by
    /// life (D§12.4) holds its births alone, its streams on the sprite
    /// (`KeyBorn`).
    struct Life {
        std::vector<Vector3f> places;
        f64 step = corn_dag::kFrame;
        Births births;
    };
    std::vector<Life> lives;
    /// Its ribbon renderers' records (D§13), fitted as a billboard's would
    /// be, each with its births: `RibbonOf` restates one, its births keyed,
    /// as the strip it lays.
    struct Strip {
        ::whiteout::models::cross::Sc2ParticleSpec record;
        Births births;
        /// `Sc2RibbonSpec::textureTurns`, as the renderer lays its texture.
        i32 textureTurns = -1;
    };
    std::vector<Strip> strips;
    /// A layer baked ones spawn: its records ride the sprites whose place
    /// each kick hands (D§7.4), each with its own births, record by record.
    struct Ride {
        std::string layer;      ///< The baked layer.
        std::size_t sprite = 0; ///< Of its sprites.
        std::vector<Births> births;
        /// Each strip's, beside `strips` (none for a burst as it dies).
        std::vector<Births> strips;
        /// Its records find their head's place each step, so once a head
        /// that lives and dies is gone they find nothing and draw nowhere
        /// (the game's query answers +inf): shown only while it lives.
        bool vanishes = false;
    };
    std::vector<Ride> riding;
    /// Beside each record (or empty: none lays any), the record its
    /// particles lay as trail children (D§7.4): of a layer by name, its
    /// index among that layer's; none where the name is empty.
    struct Trail {
        std::string layer;
        std::size_t record = 0;
    };
    std::vector<Trail> trails;
    /// Beside each record (or empty: none), how StarCraft II's Euler step
    /// is met where the record takes it (D§9.1, H6): its drag and gravity set
    /// for `step`, the step whose errors at 60 and 30 Hz are equal (0: none
    /// helps), its law as fitted before, and its path's error at 60, 30 and
    /// 15 Hz as a share of how far it goes, before and after.
    struct Euler {
        bool on = false;
        f64 step = 0.0;
        f64 drag = 0.0, gravity = 0.0, speed = 0.0, speedRandom = 0.0;
        std::array<f64, 3> before{}, after{};
    };
    std::vector<Euler> euler;
    /// With `FitOptions::measure`, each added renderer whose colour three
    /// keys miss under Rule A (M3, P4.4): its error as shown in one record's
    /// keys, and with two and three records' colours summed.
    std::vector<std::array<f64, 3>> superposed;
    /// Beside each record (or empty: none is), how many records its colour
    /// is summed over (P4.4, D§20.3 I8): an added colour three keys miss,
    /// drawn as that many records at the full rate, each a copy of the
    /// renderer's whole record set in turn; 1 where it is not.
    std::vector<u32> summed;
    /// Its turbulence as StarCraft II's noise (P2.7, D§9.5), when on: the
    /// drift's RMS over life and its rate's, each off by `error` and
    /// `rateError` of its peak; two particles' drifts correlated `source`
    /// at the end of life in the source, `ours` in StarCraft II. The drift's
    /// RMS read, `rms` at the life fractions `at`.
    struct Noise {
        bool on = false;
        f64 error = 0.0, rateError = 0.0, source = 0.0, ours = 0.0;
        std::vector<f64> at, rms;
    } noise;
    /// A baked layer born only as the node's multiplier lets it: where the
    /// multiplier holds 0 through a clip, its sprites and riders are absent
    /// (fix plan F6).
    bool bornByMultiplier = false;
};

struct EffectFit {
    u32 drawn = 0; ///< The drawn layers its root starts, crossed or not.
    std::vector<LayerFit> layers;
    /// The heads that draw nothing its layers ride (D§12.3): sprites that
    /// draw nothing, apart from `layers`, the drawn layers that cross.
    std::vector<LayerFit> heads;
    std::vector<LedgerLine> ledger;
    /// A quad's axes were read at rest and turned into the world by
    /// `FitOptions::frame`: another node's frame needs a fit of its own.
    bool framed = false;
    /// A layer's births were read at the trail's speed (a trail by distance):
    /// a node moving at another speed needs a fit of its own.
    bool bySpeed = false;
};

/// An attribute the game writes before the effect plays, by name (without
/// the `__a_` the programs address it by).
using AttributeWrite = std::pair<std::string, std::array<f32, 4>>;

/// The weather a weather effect is played under (D§14.5, P2.8). The game plays
/// one only through its weather system: a copy per 512 × 512 area of the map
/// (`CWeatherEffects::InitializeAreas`), each told its area's size, a rate of
/// 1 and its centre at the ground plus the weather's `height`
/// (`CWeatherEmitterBase::SetGroundHeight`). A model placed any other way is
/// told nothing, and spawns no weather. The crossing plays it as `areas` ×
/// `areas` of them about the node, as one patch at the rate they sum to.
struct WeatherPatch {
    u32 areas = 1;
    /// Above the node, in simulation units.
    f32 height = 0.0f;
    /// The row of the game's weather data the height is read from; empty: none.
    std::string named;
};

/// The ten attributes `CornEffectsEmitter::PushAttributes` writes, at a node
/// with no keys: multipliers 1, white, player one's team colour, no target,
/// scale 1, and @p weather, its tile centre a point of the model (the effect
/// adds its node's place). The cornflakes recorder plays with the same
/// (`effect_record::GameAttributes`).
std::vector<AttributeWrite> GameAttributes(const WeatherPatch& weather = {});

/// How one clip of the host plays a node's effect (P1.18, D§14).
/// Where a spawn event object written into its host (`kWc3Fired`) plays in
/// one of the host's clips, seconds into it: from @ref start to @ref end, what
/// its effect does once played from @ref played seconds in (a Decay going on
/// from its Death).
struct Fire {
    f32 start = 0.0f;
    f32 end = 0.0f;
    f32 played = 0.0f;
};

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
    /// Runs on from a starting clip this many seconds long, which it follows:
    /// what the effect does once past that plays here, that much earlier (a
    /// missile's Stand after its short Birth; D§14.2).
    f32 after = 0.0f;
    /// The node's emission-rate multiplier (KPPE) over the clip, over the one
    /// the effect is fitted at: steps of (seconds, value); none is 1.
    std::vector<std::pair<f32, f32>> rate;
    /// A loop the model runs on the world clock beside every clip: nothing is
    /// keyed in it.
    bool global = false;
    /// Off, and the effect stops as the clip starts: what the stop births
    /// plays from its start (D§7.3).
    bool stops = false;
    /// A spawn's effect: it plays only in these, each started afresh or going
    /// on; empty: as the rest says.
    std::vector<Fire> fires;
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
    /// `nominal` is how fast the effect's node moves in the clips that play
    /// it (`CrossCorn`): the host stands, and its node's motion lays the
    /// trail (fix plan F7).
    bool played = false;
};

/// The light a renderer's sprite shows from its centre to its quad's edge,
/// as `RippleSpacing` reads it: of the texture @p path names, drawn with
/// @p blend; none when it cannot be read.
using SpriteProfile =
    std::function<std::optional<std::vector<f64>>(const std::string& path, corn_read::Blend blend)>;

/// Whether a colour three keys miss by far is baked into a life flipbook
/// (P4.6): off until the user has seen what it touches (2026-11-19).
inline constexpr bool kFlipbooksOn = false;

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
    /// The patch `attributes` holds the weather of, for the ledger.
    WeatherPatch weather;
    /// The node keys its emission-rate multiplier: each layer's births are
    /// read without it too, for what it reaches (`Births::rateReads`).
    bool gated = false;
    /// Threads the layers are fitted on; 0: one per hardware thread.
    u32 threads = 0;
    /// The census's measurements, which an export never takes: what added
    /// records summed make of a colour three keys miss (`LayerFit::superposed`).
    bool measure = false;
    /// An added colour three keys miss is drawn as two or three records
    /// summed where they pass (P4.4, `LayerFit::summed`); off, it stays one.
    bool sum = true;
    /// A burst's colour three keys miss goes on its material in clip time
    /// (P4.5, `LayerFit::residuals`); off, the keys alone draw it.
    bool residual = true;
    /// A colour its keys still miss by far is baked into a flipbook (P4.6,
    /// `LayerFit::flipbooks`); off, the keys alone draw it.
    bool flipbook = kFlipbooksOn;
    /// The effect's frame in the model where it plays, as rows (a direction d
    /// in it is d·frame): the node's turn after the +90° about z every effect
    /// is spawned with (`kCornFxSpawnFrameRotation`). A quad's axes read at
    /// rest turn by it into the world (fix plan F2). Unset, an unturned node.
    std::array<std::array<f64, 3>, 3> frame{{{0.0, 1.0, 0.0}, {-1.0, 0.0, 0.0}, {0.0, 0.0, 1.0}}};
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
    /// Of its first births' frame, the share they live: their age at their
    /// first step (B2).
    f64 share = 1.0;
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
/// @p count added records' 3-key curves whose sum is closest to @p samples
/// (I8, P4.4): each fitted in turn to what the others leave of them, its keys
/// within [0, 1], as `FitKeys3` weighs a gap.
std::vector<Keys3> FitSuperposed(const std::vector<f64>& at,
                                 const std::vector<corn_dag::Lanes>& samples, u8 width, u32 count,
                                 const std::vector<f64>& weights, const corn_dag::Lanes& cost);

/// What a bake is fitted to (P4.6): at the life fractions `at`, what the
/// source draws in each lane, what shows it beside the keys (`under`: an
/// added layer's alpha times its area, 1 for a blended one), how much a gap
/// in each lane counts there (Rule A's share of what shows) and what one
/// costs (one over the peak it is judged on). With `alpha`, lane 3 is baked
/// too, on keys of its own mid time (a blended layer's coverage).
struct FlipbookTarget {
    std::vector<f64> at;
    std::vector<corn_dag::Lanes> drawn, weights;
    std::vector<f64> under;
    corn_dag::Lanes cost{};
    bool alpha = false;
};
/// A flipbook's walk over life, as StarCraft II rounds it (`FlipbookCell`):
/// from cell `start` to `mid` at `midTime` of life, then on to `end`.
struct FlipbookWalk {
    u32 start = 0, mid = 0, end = 0;
    f64 midTime = 0.5;
    u32 At(f64 life) const;
};
/// Keys and cells drawing a `FlipbookTarget` (D§10.2): the keys an upper envelope
/// of it, each cell's multiply (within [0, 1]) what of them shows while the
/// walk is there, and the error as it shows.
struct FlipbookFit {
    Keys3 colour, alpha;
    FlipbookWalk walk;
    std::vector<std::array<f32, 4>> multiply;
    f64 error = 0.0;
};
/// @p target drawn by keys and @p cells cells: on @p walk where given (an
/// atlas's own), else on a walk whose mid cell and time put the cells where
/// the curve turns.
FlipbookFit FitFlipbook(const FlipbookTarget& target, u32 cells,
                        const FlipbookWalk* walk = nullptr);

EffectFit FitEffect(const corn_read::EffectModel& model, const FitOptions& options);

/// How StarCraft II reads the texture to show an axial quad of billboard
/// @p mode (2 axis, 3 spheroid) as the source does, drawn as @p type: the
/// tiling about the texture's centre, -1 a mirror (fix plan F1). @p along:
/// Axis0 with the record's direction (> 0) or against it.
Vector2f AxialTiling(u32 mode, ::whiteout::m3::ParticleInstanceType type, f64 along);

/// Fix plan F5: how far each game's distortion moves the scene, in screen
/// heights, for a texel deflecting fully and a colour factor of 1, a surface
/// @p depth Warcraft III units from the camera (@p fov vertical, StarCraft
/// II's). Warcraft III's falls as 1/sqrt(z), StarCraft II's as 1/z.
f64 Wc3DistortionPull(f64 depth);
f64 Sc2DistortionPull(f64 strength, f64 depth, f64 fov);
/// The DIS_ strength that pulls as Warcraft III does at its game camera,
/// for a colour factor `vc.xy·vc.w²` of @p colour.
f64 DistortionStrength(f64 colour);

/// @p spec's squirt and rate keys for @p births in each of @p clips, every
/// key it had replaced: in a clip the effect starts, from its start; in one it
/// runs on through, what never ends; in one the guide has off, nothing; each
/// scaled by the node's multiplier where @p births read it.
void KeyBirths(::whiteout::models::cross::Sc2ParticleSpec& spec, const Births& births,
               const std::vector<ClipPlay>& clips);

/// A record fitted to a ribbon renderer, its births keyed, restated as the
/// `RIB_` that lays its points as one strip (D§13). Nothing, with @p why,
/// where the points move once laid; @p ledger takes what the strip cannot
/// hold.
std::optional<::whiteout::models::cross::Sc2RibbonSpec>
RibbonOf(const ::whiteout::models::cross::Sc2ParticleSpec& spec, std::string& why,
         const std::function<void(std::string)>& ledger);

/// @p sprite's place keyed per clip for @p life (`Sc2BakedSprite::path`): in
/// each of @p clips, a life from each birth `KeyBirths` would squirt there,
/// cut where the next starts; its first place before, its last after.
void KeyLife(::whiteout::models::cross::Sc2BakedSprite& sprite, const LayerFit::Life& life,
             const std::vector<ClipPlay>& clips);

/// When a quad that lives and dies is born in each of @p clips
/// (`Sc2BakedSprite::born`): each birth `KeyBirths` would squirt there for
/// @p births. A clip none is born in joins those it is hidden in.
void KeyBorn(::whiteout::models::cross::Sc2BakedSprite& sprite, const Births& births,
             const std::vector<ClipPlay>& clips);

/// A rider's material keys for its head's @p life (`Ride::vanishes`): shown
/// from each birth to a step past the life, nothing after, up to the next; in
/// each of @p clips the head is born in, a clip a fade keys left as it is.
/// After `KeyFade`, which replaces the keys.
void KeyVanish(::whiteout::models::cross::Sc2ParticleSpec& spec, const LayerFit::Life& life,
               const std::vector<ClipPlay>& clips);

/// @p spec's material keys for @p fade (D§14.4) in each of @p clips the guide
/// has the effect off in: from the clip's start where the effect stops there,
/// or, @p defaultOn false, may (it stops in whatever clip comes next, and
/// where nothing lives the keys show nothing); held at the fade's end in the
/// rest (Decay after Death), so what lives on stays faded. A fade longer than
/// its clip is cut at the clip's end.
void KeyFade(::whiteout::models::cross::Sc2ParticleSpec& spec, const Fade& fade,
             const std::vector<ClipPlay>& clips, bool defaultOn);

/// @p spec's material factors keyed in each clip of @p clips from each burst
/// @p births fires there on, as @p residual says; nothing for none.
void KeyResidual(::whiteout::models::cross::Sc2ParticleSpec& spec, const Residual& residual,
                 const Births& births, const std::vector<ClipPlay>& clips);

/// Reads a file of the game by its path; nothing when it is not there.
using ReadFn = std::function<std::optional<std::vector<u8>>(const std::string& path)>;

/// The speeds Warcraft III's missile data flies the model named @p name at
/// (its file name, without folder or extension): each unit weapon and ability
/// whose `Missileart` it is, read through @p read, their `Missilespeed`s
/// between `slowest` and `fastest` and their median `nominal`. The defaults
/// where nothing names it.
TrailSpeed TrailSpeedOf(const ReadFn& read, const std::string& name);

/// The weather the game's data (`TerrainArt\Weather.slk`) plays the model named
/// @p name with (its file name, as the row's `modelFile` names it): its height.
/// None names it: the default patch, centred on the node.
WeatherPatch WeatherOf(const ReadFn& read, const std::string& name);

/// The textures the effects of @p document's `CORN` nodes draw with, by the
/// paths their renderers name: for the export to write beside the model.
std::vector<std::string> CornTextures(const ::whiteout::models::wem::Document& document,
                                      const ReadFn& read);
/// The distortion maps the document's PopcornFX effects bend the scene by:
/// each a normal map StarCraft II reads with x in alpha (F5).
std::vector<std::string> CornDistortionMaps(const ::whiteout::models::wem::Document& document,
                                            const ReadFn& read);

/// What a texture a renderer names is called in the written model.
using TextureName = std::function<std::string(const std::string& path)>;

/// The bytes a model's life flipbooks may take together (Q3).
inline constexpr u64 kFlipbookBudget = u64{1} << 20;
/// The most texels a side of a flipbook's cell keeps: a larger texture's
/// cells are shrunk to it.
inline constexpr u32 kFlipbookCellMost = 64;
/// A texture's width and height, by the path a renderer names; none when it
/// cannot be read.
using TextureSize = std::function<std::optional<std::array<u32, 2>>(const std::string& path)>;
/// The width and height of each cell of @p flipbook, tinting a texture of
/// @p size: its atlas cell's, at most `kFlipbookCellMost`, whole blocks.
std::array<u32, 2> FlipbookCellSize(const LifeFlipbook& flipbook, std::array<u32, 2> size);
/// What @p flipbook's texture takes written: its cells block-compressed (a
/// byte a texel), with their mips.
u64 FlipbookBytes(const LifeFlipbook& flipbook, std::array<u32, 2> size);

/// The life flipbooks a crossing bakes (P4.6, D§10.2), for the export to
/// write beside the model.
struct CornFlipbooks {
    /// Each texture's size, for what its flipbooks take; unset, none is kept
    /// (and each record draws its keys alone).
    TextureSize size;
    u64 budget = kFlipbookBudget;
    /// The model's effects are fitted with their flipbooks
    /// (`FitOptions::flipbook`).
    bool bake = kFlipbooksOn;
    /// Out: each flipbook kept, `LifeFlipbook::name` the texture it writes,
    /// and the bytes they take.
    std::vector<LifeFlipbook> made;
    u64 bytes = 0;
};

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
    /// Each line the effect's ledger says (`GroupLosses` sorts them by loss).
    std::vector<LedgerLine> ledger;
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
/// is fitted over @p trail, its sprites' gaps judged on @p sprite, and a
/// weather effect played under @p weather. Each
/// record draws @p texture's name for its renderer's. A colour baked into a
/// life flipbook keeps it within @p flipbooks' budget, which says what to
/// write; without it, its keys alone draw it. Each
/// ledger line is a warning on its node; a node whose effect does not read,
/// or crosses nothing, is left out, and the export reports it dropped.
std::vector<::whiteout::models::cross::Sc2CornCrossing> CrossCorn(
    ::whiteout::models::wem::Document& staged, const ReadFn& read,
    ::whiteout::models::wem::Diagnostics& out, const TextureName& texture = {},
    std::vector<CornNodeFate>* fates = nullptr, const TrailSpeed& trail = {},
    const SpriteProfile& sprite = {}, const WeatherPatch& weather = {},
    CornFlipbooks* flipbooks = nullptr);

} // namespace whiteout::flakes::corn_fit

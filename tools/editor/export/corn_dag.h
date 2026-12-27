#pragma once

// ============================================================================
// A resolved PopcornFX program run as a value graph, and what each drawn
// stream of a layer is (WC3_CORN_TO_SC2_DESIGN.md §3.2, §20.3 I4): the
// crossing reads a stream by evaluating it, not by matching the shape of its
// code. The evaluator runs one particle at a time with seeded draws; the
// operations and calls follow the cornflakes VM (`cbem_dispatchers.cpp`), and
// what it cannot run it names, so a stream that reaches it stays unclassified.
// ============================================================================

#include "corn_read.h"

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::corn_dag {

using Lanes = std::array<f64, 4>;

/// The simulation's frames a second, and one frame in seconds: cornflakes
/// steps an effect at 30 Hz, as the game does.
constexpr f64 kFramesPerSecond = 30.0;
constexpr f64 kFrame = 1.0 / kFramesPerSecond;

/// Past any value read: where a least starts, and less it a most.
constexpr f64 kHuge = 1e300;

/// The seed a probe of an effect steps on; one that runs again adds to it.
constexpr u64 kProbeSeed = 0x5EEDull;

/// The frames a spawner instance is stepped over: its first six seconds.
constexpr u32 kSpawnerFrames = 180;

struct Value {
    Lanes v{};
    u8 width = 1;
    bool integral = false;
};

/// A particle's fields by name, intrinsics (`self.lifeRatio`, `self.invLife`)
/// among them.
using Fields = std::unordered_map<std::string, Value>;

/// A transform: rows of rotation, a scale per axis, a translation.
struct Frame {
    std::array<std::array<f64, 3>, 3> r{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    std::array<f64, 3> s{1, 1, 1};
    std::array<f64, 3> t{0, 0, 0};
};

/// What the host gives one run.
struct Scene {
    f64 dt = kFrame;
    f64 time = 0.0;      ///< `scene.time`
    f64 effectAge = 0.0; ///< `effect.age()`
    bool running = true;
    Frame emitter;                               ///< local → world, sim units
    std::array<f64, 3> eye{0.0, -9.227, 13.679}; ///< The RTS camera.
    /// A parent payload element by its name, for `extractPayloadElement*`.
    std::function<std::optional<Value>(std::string_view)> payload;
    /// The place its spawner hands it (a payload element named Position), in
    /// the emitter's frame: `extractPayloadElement` reads it in the world,
    /// and an init-scope transform from local to world moves by it rather
    /// than by the emitter, as cornflakes' payload path does, turning by the
    /// emitter's turn only when an Orientation is handed too.
    std::optional<std::array<f64, 3>> handedAt;
    bool handedTurns = false;
    /// The running index its spawner's kick hands it, which cornflakes gives
    /// every integer payload element (`extractPayloadElementI*`): its spawner
    /// instance's births of that event before it. Unset: 0.
    std::optional<f64> spawnIndex;
    /// Shape samplers whose draw is pinned, by name: the point in the shape's
    /// own frame, before its transform. The draw is still taken, so every
    /// other draw stays as it was.
    const std::unordered_map<std::string, std::array<f64, 3>>* pins = nullptr;
    /// A field whose nudge toward the camera is dropped (D§9.7): where its
    /// store reads the camera, it is the mean over six far cameras, one on
    /// each side of each axis, whose pushes cancel.
    std::string unnudged;
    /// Every ray at the scene misses and turbulence is still
    /// (`ClassifyOptions::calm`).
    bool calm = false;
    /// A turbulence sampler's field is sampled as cornflakes samples it (its
    /// procedural noise at the effect's age), calm or not: what a bake reads.
    bool turbulence = false;
    /// A ray at the scene hits a ground plane at this height, facing up, as
    /// cornflakes' `PlaneSceneQuery` answers (P3.6's probe).
    std::optional<f64> ground;
};

/// splitmix64; draws in [0, 1).
class Rng {
public:
    explicit Rng(u64 seed) : state_(seed) {}
    /// A birth at a corner of the draws: the i-th draw at its low end (0) or
    /// its high end (just under 1) as bit i of @p mask says. A stream
    /// monotone in each of its draws takes its ends at corners, which the
    /// sampled births only come near.
    static Rng Corner(u64 mask) {
        Rng r(0);
        r.corner_ = true;
        r.mask_ = mask;
        return r;
    }
    f64 Uniform();
    u64 Bits();

private:
    u64 state_;
    bool corner_ = false;
    u64 mask_ = 0;
    u32 calls_ = 0;
};

/// What a node's value depends on (D§3.2), as bits.
enum Depends : u32 {
    kBirthRandom = 1u << 0, ///< rand, vrand, shape samples
    kLife = 1u << 1,        ///< self.lifeRatio, self.invLife
    kClock = 1u << 2,       ///< scene.time, effect.age
    kAttribute = 1u << 3,   ///< a declared attribute (folded to a constant)
    kCamera = 1u << 4,      ///< view.*
    kEmitter = 1u << 5,     ///< xform, effect.position, effect.axis*
    kWorld = 1u << 6,       ///< scene.intersect, turbulence, spatial layers
    kPayload = 1u << 7,     ///< the parent's payload
    kField = 1u << 8,       ///< another field of the particle (its state)
    kDt = 1u << 9,          ///< scene.dt
    kRunning = 1u << 10,    ///< effect.isRunning
    kSpatial = 1u << 11,    ///< a spatial-layer query, dropped (D§9.7): no neighbour
    kUnsupported = 1u << 31 ///< an operation this evaluator does not run
};

/// One program, ready to run.
class Evaluator {
public:
    Evaluator(const corn_read::EffectModel& model, const corn_read::Layer& layer,
              const corn_read::Program& program);

    /// Runs every statement once for one particle: reads @p fields, writes
    /// every store back into it. False when a node it ran is unsupported (its
    /// value is then 0 and `Unsupported` names it).
    bool Run(Fields& fields, const Scene& scene, Rng& rng);

    /// After `Run`: a node's value.
    const Value& ValueOf(i32 node) const;
    /// What a node depends on, read from the graph alone.
    u32 DependsOn(i32 node) const;
    /// What a store to @p field depends on, or the place it files in spatial
    /// layer @p field; 0 when the program does neither.
    u32 StoreDepends(std::string_view field) const;
    /// What the counts its `generate` calls make depend on: a spawner's
    /// births by time, by life, or by the distance its emitter moves.
    u32 GenerateDepends() const;
    /// The fields a store to @p field reads (its state inputs).
    std::vector<std::string> StoreReads(std::string_view field) const;

    /// The last run's `self.kill` (true when it asked to die).
    bool Killed() const {
        return killed_;
    }
    /// The last run's spawns by event name: what `generate` / `trigger`
    /// produced and was kicked.
    const std::unordered_map<std::string, u32>& Kicked() const {
        return kicked_;
    }
    /// The last run's first spawn of each kicked event: the seconds left to
    /// the frame's end where its generator places it, which it lives on its
    /// first tick (B2). A step's window runs from its `scene.dt` down to 0: a
    /// carry that starts full places it at the start, a trigger of fraction 1
    /// at the end, an event stream's event at its time in the step.
    /// Events kicked from an `EventStream` window moved off the effect's own
    /// time: how the root of several effects in one file (`corn_effect_pack.h`)
    /// leaves those its node does not name.
    const std::vector<std::string>& KickedAway() const {
        return kickedAway_;
    }
    const std::unordered_map<std::string, f64>& KickTimes() const {
        return kickTimes_;
    }
    /// One kick that hands a payload: its event, how many it spawned, and
    /// each element by its name (its first value). An element built to lerp
    /// toward a second value is in `spread` too, each spawn's own (count of
    /// them): at the spawn's place in its generator's step, as cornflakes
    /// hands it.
    struct Handing {
        std::string event;
        u32 count = 0;
        std::unordered_map<std::string, Value> elements;
        std::unordered_map<std::string, std::vector<Value>> spread;
        /// Spawn @p k's @p name: its own where spread, else the element.
        const Value* At(const std::string& name, u32 k) const;
    };
    /// The last run's kicks that hand a payload.
    const std::vector<Handing>& Handed() const {
        return handed_;
    }
    /// One place filed in a spatial layer (D§9.7): the layer, the place, and
    /// the key its readers find it by (`closestF3` at the key).
    struct Filing {
        std::string layer;
        Value place, key;
    };
    /// The last run's filings.
    const std::vector<Filing>& Filed() const {
        return filed_;
    }
    /// The last run's rays at the scene, in node order: where each starts
    /// and where it ends (along its length; one unit for a ray of none).
    struct Ray {
        std::array<f64, 3> from{}, to{};
    };
    const std::vector<Ray>& Rays() const {
        return rays_;
    }
    const std::vector<std::string>& Unsupported() const {
        return unsupported_;
    }
    const corn_read::Program& program() const {
        return program_;
    }

private:
    bool RunOnce(Fields& fields, const Scene& scene, Rng& rng);
    Value Eval(const corn_read::DagNode& n, Fields& fields, const Scene& scene, Rng& rng);
    Value Call(const corn_read::DagNode& n, Fields& fields, const Scene& scene, Rng& rng);
    void Note(const std::string& what);

    const corn_read::EffectModel& model_;
    const corn_read::Layer& layer_;
    const corn_read::Program& program_;
    std::vector<Value> values_;
    std::vector<u32> depends_;
    std::vector<u8> evaluated_;
    std::unordered_map<i32, std::size_t> index_;
    std::vector<std::string> unsupported_;
    std::unordered_map<i64, u32> generated_; ///< generate/trigger key -> count
    std::unordered_map<i64, f64> cursors_;   ///< the same key -> its first spawn's cursor
    /// The same key -> each spawn's place in the step, 0 to 1, as cornflakes
    /// lerps a payload element by it (`generatorCursors`).
    std::unordered_map<i64, std::vector<f64>> spreads_;
    std::unordered_map<std::string, u32> kicked_;
    std::unordered_set<i64> away_; ///< Keys of `KickedAway`'s windows.
    std::vector<std::string> kickedAway_;
    std::unordered_map<std::string, f64> kickTimes_;
    /// `appendPayload` elements by event and index, until their kick.
    std::unordered_map<std::string, std::unordered_map<u32, Value>> pending_;
    /// An element `buildPayloadElement` builds to lerp: its two values and
    /// its generator's key, by the node that built it; and those
    /// `appendPayload` stages, by event and index, until their kick.
    struct Lerp {
        Value a, b;
        i64 key = -1;
        bool unit = false; ///< A turn, kept of unit length (cornflakes' semantic 3 or 4).
    };
    std::unordered_map<i32, Lerp> built_;
    std::unordered_map<std::string, std::unordered_map<u32, Lerp>> pendingLerps_;
    /// @p lerp for each of @p count spawns, at its place in its generator's
    /// step (the end where the generator places fewer).
    std::vector<Value> Spread(const Lerp& lerp, u32 count) const;
    /// What a kick of @p event that spawned @p count hands, from what
    /// `appendPayload` staged for it.
    void Hand(const std::string& event, u32 count);
    /// `EventStream.generate` over the window that ends at @p end.
    Value Timeline(const corn_read::Sampler& times, f64 end, const Scene& scene);
    /// `buildPayloadElement` at @p node: its lerp from @p a to @p b over the
    /// spawns @p generated places, by its packed semantic.
    void Build(i32 node, const Value& generated, const Value& a, const Value& b, f64 packed);
    std::vector<Handing> handed_;
    /// A spatial layer's staged place (`appendPayload`), until its `insert`.
    std::unordered_map<std::string, Value> staged_;
    std::vector<Filing> filed_;
    std::vector<Ray> rays_;
    bool killed_ = false;
    i64 keys_ = 0;
    std::size_t current_ = std::size_t(-1); ///< The node being run, for `Note`.
};

// ---------------------------------------------------------------------------
// Classification (D§20.3 I4)
// ---------------------------------------------------------------------------

enum class Form : u8 {
    Constant,        ///< the same for every particle, all life
    AffineRandom,    ///< lo + (hi − lo)·u for one uniform draw u, fixed for life
    LifeCurve,       ///< a function of the life fraction alone
    LifeTimesRandom, ///< a life curve scaled by one uniform draw
    LinePerParticle, ///< a line over life per particle: a start and a change, drawn
    PerParticle,     ///< each particle its own curve over life, kept as rows
    Unclassified,
};

const char* FormName(Form form);

/// What one drawn stream is.
struct StreamReading {
    std::string field;
    u32 depends = 0;
    Form form = Form::Unclassified;
    Lanes lo{}; ///< AffineRandom: the draw's ends; LifeTimesRandom: the factor's ends
    Lanes hi{};
    /// LifeCurve / LifeTimesRandom: the curve at the life fractions `at` (an
    /// even grid, the layer's curve keys, rows near the ends and wherever it
    /// bends), with the draw at its middle for the latter.
    std::vector<Lanes> table;
    std::vector<f64> at;
    /// AffineRandom / LifeTimesRandom: each sampled birth's place between lo
    /// and hi (0 to 1), sorted: the draw's distribution, for Rule B.
    std::vector<f64> draws;
    /// LinePerParticle: each sampled birth's start and change over its life
    /// (lane 0), and their ranges over every birth, corners too: start low,
    /// start high, change low, change high.
    std::vector<std::array<f64, 2>> lines;
    std::array<f64, 4> lineRange{};
    /// PerParticle, and LinePerParticle wider than one lane: each sampled
    /// birth's values at `at`.
    std::vector<std::vector<Lanes>> rows;
    /// A vector stream along the velocity state at every row of every
    /// particle, whatever its form (a billboard's axis, P1.13): its length
    /// `alongScale·|v|`, or `alongLength`, or `alongScale` times the scalar
    /// stream `alongBy` (times |v| with `alongBySpeed`). 0 and empty when it
    /// is none of them.
    f64 alongScale = 0.0;
    f64 alongLength = 0.0;
    std::string alongBy;
    bool alongBySpeed = false;
    /// On v's direction at every row but none of those lengths: each sampled
    /// birth's rows as (life fraction, signed length ÷ |v|, |v|).
    std::vector<std::array<f64, 3>> alongRows;
    /// An axis along the velocity: how far its renderer's drawn position (the
    /// quad's centre) stands ahead of the point the velocity moves, along v,
    /// in lengths of the axis (−½: the quad trails that point). 0 when the
    /// drawn position carries none of the axis.
    f64 ahead = 0.0;
    u8 width = 1;
    std::string why; ///< Why it is unclassified.
    /// Unclassified for what it reads (the clock, the camera, the emitter,
    /// the world or the payload): its mean over births at effect ages over a
    /// few seconds and their lives, which a field held constant takes.
    std::optional<Lanes> held;
    /// Read with the emitter at rest (`ClassifyOptions::emitterAtRest`): it
    /// turns or moves with the emitter.
    bool atRest = false;
    /// It reads the clock alone, and births from this many seconds into the
    /// effect on all draw it alike (a ramp as the effect starts): read off
    /// those. 0 for none.
    f64 settles = 0.0;
    /// What the reading leaves out, for the ledger: an immortal particle's
    /// stream that repeats on a period other than the window's, read as its
    /// mean.
    std::string loss;

    /// The table at @p lifeRatio, linear between rows, held past the ends.
    Lanes At(f64 lifeRatio) const;
};

/// What the layer's lifetime is: `1 / invLife` at birth.
struct LifetimeReading {
    bool infinite = false;
    f64 lo = 0.0;
    f64 hi = 0.0;
    std::vector<f64> draws; ///< Each sampled birth's lifetime, sorted.
    bool classified = false;
    std::string why;
    /// Read off what its spawners hand it, each birth its own spawn's
    /// (`HandedPlaces::spawns`).
    bool handed = false;
    /// With `ClassifyOptions::persist`, an immortal particle born at the
    /// effect's start: its drawn streams over its age repeat every `period`
    /// seconds once past their intro (0 when they settle), and the streams are
    /// read over the window from age `windowStart`, the life fraction standing
    /// for the age through it. `periodWhy` says why there is no window.
    f64 period = 0.0;
    f64 windowStart = 0.0;
    std::string periodWhy;
    bool windowed = false;
};

/// How a birth field holds when the emitter turns and moves.
enum class FrameUse : u8 {
    Either, ///< the same both ways (on the axis, or zero)
    Turns,  ///< it turns with the emitter: drawn in the emitter's frame
    World,  ///< it keeps the world's axes
    Other,  ///< neither
};

/// The evolve step as motion: v' = A·v + b with A = e^(−k·dt) (or 1 − k·dt),
/// so drag k and the acceleration g = a + k·w it settles to. `position` is the
/// drawn field; the step is probed on `velocity`, the state field that reads
/// no other state.
struct MotionReading {
    std::string position;
    std::string velocity;
    bool classified = false;
    f64 drag = 0.0;
    std::array<f64, 3> gravity{}; ///< The effective acceleration a + k·w.
    bool exact = false;           ///< A matched e^(−k·dt) rather than 1 − k·dt.
    /// When the drag or the acceleration differs between particles, each
    /// sampled birth's (the first `seeded`); `drag` is then their mean.
    std::vector<f64> drags;
    std::vector<std::array<f64, 3>> accelerations;
    /// The particle starts at the velocity it settles to (no drag and no
    /// acceleration, or trap 7's wind that is the birth velocity).
    bool constantVelocity = false;
    /// No field moves the position: `velocity` is empty, the birth velocity
    /// is the position's rate at birth, and the drag and acceleration were
    /// read off its path over life, `pathError` of its travel off that law.
    bool pathRead = false;
    f64 pathError = 0.0;
    /// The path turns about the emitter's z (fix plan F8, D§12.2): each
    /// birth's angular speed, radians a second, pair for pair with
    /// `birthPoints` (empty: no orbit). The law above and the birth
    /// velocities are then the path as a frame turning with the particle
    /// sees it, what a record on a bone spinning at its speed draws.
    std::vector<f64> orbits;
    /// The drawn position is an axial quad's centre trailing the point the
    /// velocity moves (its axis `ahead` near −½): the position is read as
    /// that point, the drawn one less `anchor` times `anchorAxis`.
    std::string anchorAxis;
    f64 anchor = 0.0;
    /// The drawn position is an axial quad's centre a share of its axis off
    /// the point the velocity moves (`StreamReading::ahead`), and the axis
    /// changes length over life: the centre goes that point's way at a speed
    /// of its own. The birth velocities are then the centre's, its mean over
    /// its life: each the point's times a factor from `least` to `most`
    /// (under 0: it goes back), and the axis's rows are against them.
    struct Carried {
        bool on = false;
        f64 least = 1.0, most = 1.0;
    } carried;
    /// An axial quad standing on one end (a beam, D§10.4): that end stays
    /// where it is born while the far one travels, the length a curve of its
    /// own. The motion is then the far end's from the end that stays: the
    /// birth points are that end (`anchorAxis`, `anchor` and `cap`), the
    /// birth velocities the launch that carries the far end, and the drag and
    /// the acceleration that launch's law, a stiff drag bringing it to the
    /// quad's first length within a frame.
    struct Beam {
        std::string axis; ///< The quad's Axis0; empty when it is no beam.
        /// The size a spheroid's or a capsule's caps reach past each end by:
        /// the far end's as it goes, and the births' mean as they are born,
        /// which the end that stays is set back by (each birth's own would
        /// draw its place off the shape it is sampled from).
        std::string cap;
        f64 capBorn = 0.0;
        /// The far end against what shows: the law's miss over the quad's
        /// length, by least squares.
        f64 error = 0.0;
        /// How far the end that stays wanders from where it is born while the
        /// quad shows, of the quad's length.
        f64 drift = 0.0;
    } beam;
    std::string why;
    /// Each particle at birth, with the emitter at the origin: the drawn
    /// position (the shape) and the velocity, as a constant or one draw.
    StreamReading birthPosition;
    StreamReading birthVelocity;
    /// Each birth's position and velocity, pair for pair: the first `seeded`
    /// are the sampled births (a distribution), the rest the corners.
    std::vector<std::array<f64, 3>> birthPoints;
    std::vector<std::array<f64, 3>> birthVelocities;
    std::size_t seeded = 0;
    /// The drawn position at birth as a·q + c of one shape sampler's draw q
    /// (its own frame, before its transform), read by pinning q: the same a
    /// and c for every particle probed.
    struct ShapeMap {
        std::string sampler;
        std::array<std::array<f64, 3>, 3> a{}; ///< a[row][column]
        std::array<f64, 3> c{};
        bool linear = false;
        /// When the map is scaled per particle by a draw of its own: each
        /// birth's scale against `a` (pair for pair with `birthPoints`), its
        /// size alone: one under 0 mirrors the map through `c`, and the
        /// shapes a scaled map is fitted to are their own mirror (`FitShape`).
        std::vector<f64> scales;
        std::string why;
    } birthShape;
    /// The drawn position reads the emitter every step, so the particle
    /// follows it (local space) rather than staying where it was born.
    bool followsEmitter = false;
    /// The drawn position was pushed toward the camera; the reading is
    /// without the push (`Scene::unnudged`).
    bool nudged = false;
    /// Its spawner hands it an Orientation, read as none (`HandedPlaces`).
    bool handedTurns = false;
    /// The drawn position reads a spatial-layer query, read as finding nothing.
    bool spatial = false;
    /// The birth position (less the emitter's place) and velocity with the
    /// emitter turned about z.
    FrameUse positionFrame = FrameUse::Either;
    FrameUse velocityFrame = FrameUse::Either;
    /// A particle that follows the emitter, stepped with the emitter turned
    /// after its birth: `Turns` when it turns about the emitter with it,
    /// `World` when it only moves with it (its step in the world's axes).
    FrameUse stepFrame = FrameUse::Either;
    /// With `ClassifyOptions::calm`, what the reading left out of the step.
    std::string calmed;
    /// The step's bounce off the ground (P3.6, D§9.6), read by stepping
    /// particles into a plane: the new velocity is `friction`·v_t −
    /// `restitution`·v_n of the one the free step gives, and the `dieOn`-th
    /// hit kills (0: none in 64).
    struct Collision {
        bool collides = false; ///< The step casts rays at the scene.
        bool read = false;     ///< It reads as a bounce (`why` otherwise).
        f64 restitution = 0.0;
        f64 friction = 0.0;
        u32 dieOn = 0;
        std::string why;
    } collision;
    /// What the step's turbulence adds to the drawn position (P2.7, D§9.5):
    /// births at effect ages over a few seconds, stepped at 30 Hz with the
    /// field sampled (`Scene::turbulence`) and still. At each life fraction
    /// `at`, the drift's RMS over the births (`rms`) and its rate's, a second
    /// (`rate`); `correlation` is two births' drifts' mean correlation at the
    /// end of life. Empty when the step is calm, or `why`.
    struct Drift {
        std::vector<f64> at, rms, rate;
        f64 correlation = 0.0;
        std::string why;
    } drift;
};

struct LayerReading {
    LifetimeReading lifetime;
    std::vector<StreamReading> streams; ///< One per renderer input field.
    MotionReading motion;
    /// A stream reads what its spawners hand it, read as its mean over their
    /// kicks (`HandedPlaces::means`): each particle's own is lost. Read
    /// flying where at rest they hand nothing (`HandedPlaces::flying`).
    bool handedMeans = false;
    bool handedFlying = false;
};

struct ClassifyOptions {
    u32 seeds = 256;    ///< Particles drawn per classification.
    u32 corners = 64;   ///< Births at corners of the draws, for the ranges' ends.
    u32 lifeSteps = 33; ///< Life fractions tabulated.
    f64 tolerance = 1e-5;
    u64 seed = 0x5EEDC0DEull;
    /// The fields to read, by name; empty reads every renderer input's.
    std::vector<std::string> fields;
    /// The drawn position field; empty takes the renderer's Position input.
    std::string position;
    /// An immortal layer's streams read over one period of their age (D§12.4,
    /// the export's persist rung). Off for the censuses, whose pins it moves.
    bool persist = false;
    /// A stream whose only reading the classifier refuses is the emitter's
    /// frame is read with the emitter at rest and flagged `atRest`.
    bool emitterAtRest = false;
    /// The motion read as if the step never hit the scene and felt no
    /// turbulence (P1.16: a layer drawn without them beats one left out);
    /// `MotionReading::calmed` names what was left out.
    bool calm = false;
    /// With `persist`, the window a reading of the same layer found, read
    /// again over these fields alone (the team colour's second reading)
    /// rather than found anew: its period and start.
    std::optional<std::pair<f64, f64>> window;
    /// A layer whose spawner is baked (D§12.4) rides each of its particles:
    /// every birth is handed the place of its parent, which the record's
    /// bone carries, and these elements of its payload (`BakeReading`'s).
    bool riding = false;
    std::unordered_map<std::string, Value> payload;
};

/// The most spawners a reading follows up from a layer (the corpus's deepest
/// chains are six: bubbles, Frostmourne's death).
constexpr u32 kMostSpawners = 8;

/// Where @p layer's spawners hand it a place: each Position a kick of its
/// event hands over a spawner instance's life (its first six seconds), one
/// per spawn, in the emitter's frame; `turns` when an Orientation comes with
/// it. Empty when no spawner hands one.
struct HandedPlaces {
    std::vector<std::array<f64, 3>> at;
    bool turns = false;
    /// Every other element the kicks hand, by name: its mean over them.
    std::unordered_map<std::string, Value> means;
    /// With @p perSpawn, each spawn's elements but its place and turn, in the
    /// order handed: a birth takes the one at its index (`Birth`), its own
    /// rather than their means.
    std::vector<std::unordered_map<std::string, Value>> spawns;
    /// Read flying: at rest its spawners hand nothing (a trail by distance).
    bool flying = false;
};
HandedPlaces HandedDown(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                        u32 instances = 32, u32 depth = 0, bool perSpawn = false);

/// The running indices @p layer's births are handed (`Scene::spawnIndex`),
/// each as often as the runtime hands it: per seed, an instance of its
/// spawner counts its kicks from 0 over its life. Empty where an instance
/// lives past @p window frames or hands more than a few: the index is read
/// as running on.
std::vector<u32> IndicesHanded(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                               u32 window = kSpawnerFrames);

/// What a calm scene leaves out of @p layer's step (`ClassifyOptions::calm`):
/// its collision, its turbulence, both (named), or nothing (empty).
std::string Calmed(const corn_read::Layer& layer);

/// Reads every renderer input of @p layer, its lifetime and its motion; a
/// birth its spawner hands a place (`HandedDown`) takes one each.
LayerReading Classify(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                      const ClassifyOptions& options = {});

/// The field billboard @p renderer binds as its axis @p which (0: Axis0, 1:
/// Axis1), as cornflakes binds it (`buildRenderInputMapFromAsset`); empty
/// when it binds none.
std::string AxisField(const corn_read::Renderer& renderer, u32 which);

/// Whether @p layer's particles never die: a few births, each with no life.
bool Immortal(const corn_read::EffectModel& model, const corn_read::Layer& layer);

/// An immortal layer's few particles as geometry (D§12.4, the bake): each
/// born on its own seed at the effect's start, the emitter at rest, and
/// stepped at 30 Hz in a calm scene, each field read over the loop it repeats
/// on (an orbit and a pulse of their own make two).
struct BakeReading {
    struct Particle {
        /// Per field: the frames it repeats every (0: it settles), and its
        /// values over one loop, the first a whole number of loops from the
        /// effect's start.
        std::vector<u32> loops;
        std::vector<std::vector<Lanes>> values;
        /// Field @p f at frame @p frame from the effect's start, once settled.
        const Lanes& At(std::size_t f, u64 frame) const {
            return values[f][loops[f] == 0 ? 0 : frame % loops[f]];
        }
        /// A field's first loop is not its loop (an intro).
        bool intro = false;
        /// Per field: the orbit its place turns on about the effect's z,
        /// radians a second (0: none), and its arm at the effect's start;
        /// `values` are then the place less that arm turned (fix plan F8).
        std::vector<f64> orbit;
        std::vector<std::array<f64, 2>> arm;
        /// Each event it kicks: the drawn field whose place it hands as its
        /// Position (a renderer's; empty when none), and every element it
        /// hands, by name, its mean.
        std::unordered_map<std::string, std::string> handsAt;
        std::unordered_map<std::string, std::unordered_map<std::string, Value>> hands;
        /// An event its step kicks more than once, each kick handing another
        /// drawn field's place (one particle drawn in several places, shedding
        /// at each): what it kicks a second at each, by event then field.
        /// Empty for an event `handsAt` places; `ReadSlots` alone reads it.
        std::unordered_map<std::string, std::unordered_map<std::string, f64>> kicksAt;
        /// What it kicks a second once settled, by event name without the
        /// `__e_` its program and its slot may name it by.
        std::unordered_map<std::string, f64> kicks;
        /// What it kicks a second with the emitter moving (a trail by
        /// distance, D§7.4).
        std::unordered_map<std::string, f64> movingKicks;
        /// The effect's stop kills it, and what its evolve on death kicks in
        /// that frame, at life ratio 1 (the game's, cornflakes' B1).
        bool killedOnStop = false;
        std::unordered_map<std::string, u32> deathKicks;
        /// A slot (`ReadSlots`): the loop frame its head is born again at,
        /// the frame before it its death's; -1: it never dies.
        i32 reborn = -1;
    };
    std::vector<std::string> fields;
    std::vector<u8> widths;
    /// Per field, read leniently: one the bake cannot take (it does not
    /// repeat within two minutes, held at its settled value; or it reads an
    /// operation the evaluator does not run, or its parent's payload).
    std::vector<u8> unbaked;
    std::vector<Particle> particles;
    f64 step = kFrame;
    /// The drawn position reads the emitter every step: it follows it.
    bool followsEmitter = false;
    /// Why there is none: a field that does not repeat, an operation the
    /// evaluator does not run.
    std::string why;
};
/// @p count particles of @p layer born @p born seconds into the effect, @p
/// share of that step before it (B2), @p fields read (a spatial layer's name:
/// the place it files there, as its readers find it a frame later); those in
/// @p angles repeat modulo a turn. The particle born i-th is the i-th birth `Classify`
/// samples. Its kicks are read moving at @p speed too (simulation units a
/// second; 9 is Q4's 900 Warcraft III units). @p lenient marks a field that
/// the bake cannot take (`unbaked`) where it would fail the reading.
BakeReading ReadBake(const corn_read::EffectModel& model, const corn_read::Layer& layer, u32 count,
                     const std::vector<std::string>& fields,
                     const std::vector<std::string>& angles = {}, f64 born = 0.0, f64 share = 1.0,
                     f64 speed = 9.0, u64 seed = 0x5EEDC0DEull, bool lenient = false);

/// A layer that lives and dies read as @p count slots (D§12.3): the i-th
/// sampled birth born @p gap seconds after the one before, from @p born, and
/// again on the same draws each time it dies, so each field repeats over
/// that birth's life, its loop. Read as `ReadBake` reads an immortal one's:
/// `values` from the effect's start, its kicks a second as it lives (not at
/// its birth or death), what they hand; `intro` set (the source's first are
/// born one by one), and its kicks with the emitter moving at @p speed.
/// Turbulence is sampled as the bake samples it.
BakeReading ReadSlots(const corn_read::EffectModel& model, const corn_read::Layer& layer, u32 count,
                      const std::vector<std::string>& fields, f64 gap, f64 born = 0.0,
                      f64 share = 1.0, f64 speed = 9.0, u64 seed = 0x5EEDC0DEull,
                      bool lenient = false);

/// What the effect's stop does to @p layer's drawn colour @p field (D§14.4,
/// the fade on stop): particles born at the start and stopped at different
/// ages, each stepped on from the stop both stopped and running, the first's
/// colour over the second's lane by lane (0 once the stop has killed it).
struct FadeReading {
    /// Step k + 1 past the stop, per lane: the mean over the particles still
    /// alive running. Empty when the stop changes neither its colour nor its
    /// life.
    std::vector<Lanes> factor;
    u8 width = 4;
    f64 step = kFrame;
    /// The widest gap between two particles on one step and lane: a fade that
    /// is not one curve for all.
    f64 spread = 0.0;
};
FadeReading ReadFade(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                     const std::string& field, u32 probes = 12, u64 seed = 0x5EEDC0DEull);

} // namespace whiteout::flakes::corn_dag

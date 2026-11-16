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
#include <vector>

namespace whiteout::flakes::corn_dag {

using Lanes = std::array<f64, 4>;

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
    f64 dt = 1.0 / 30.0;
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
    /// What a store to @p field depends on; 0 when the program does not store it.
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
    /// The last run's first spawn of each kicked event: the share of the
    /// frame it lives on its first tick, as the runtime hands it (one less
    /// its generator's place in the frame, B2): a carry that starts full a
    /// whole frame, an event stream's event the rest of the frame after it.
    const std::unordered_map<std::string, f64>& KickShares() const {
        return kickShares_;
    }
    /// One kick that hands a payload: its event, how many it spawned, and
    /// each element by its name.
    struct Handing {
        std::string event;
        u32 count = 0;
        std::unordered_map<std::string, Value> elements;
    };
    /// The last run's kicks that hand a payload.
    const std::vector<Handing>& Handed() const {
        return handed_;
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
    std::unordered_map<std::string, u32> kicked_;
    std::unordered_map<std::string, f64> kickShares_;
    /// `appendPayload` elements by event and index, until their kick.
    std::unordered_map<std::string, std::unordered_map<u32, Value>> pending_;
    std::vector<Handing> handed_;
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
    /// PerParticle: each sampled birth's values at `at`.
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
    u8 width = 1;
    std::string why; ///< Why it is unclassified.
    /// Read with the emitter at rest (`ClassifyOptions::emitterAtRest`): it
    /// turns or moves with the emitter.
    bool atRest = false;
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
        /// birth's scale against `a` (pair for pair with `birthPoints`).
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
};

struct LayerReading {
    LifetimeReading lifetime;
    std::vector<StreamReading> streams; ///< One per renderer input field.
    MotionReading motion;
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
};

/// Where @p layer's spawners hand it a place: each Position a kick of its
/// event hands over a spawner instance's life (its first six seconds), one
/// per spawn, in the emitter's frame; `turns` when an Orientation comes with
/// it. Empty when no spawner hands one.
struct HandedPlaces {
    std::vector<std::array<f64, 3>> at;
    bool turns = false;
};
HandedPlaces HandedDown(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                        u32 instances = 32, u32 depth = 0);

/// What a calm scene leaves out of @p layer's step (`ClassifyOptions::calm`):
/// its collision, its turbulence, both (named), or nothing (empty).
std::string Calmed(const corn_read::Layer& layer);

/// Reads every renderer input of @p layer, its lifetime and its motion; a
/// birth its spawner hands a place (`HandedDown`) takes one each.
LayerReading Classify(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                      const ClassifyOptions& options = {});

} // namespace whiteout::flakes::corn_dag

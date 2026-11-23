#pragma once

// `Classify` as its readings (CORN_FIT_REDESIGN.md §4.7). What they share (the
// two programs, the scene, the births, the tables) is the classifier's state;
// each reading is a member, in the file named above it.

#include "births.h"
#include "dag_values.h"

#include <array>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::corn_dag {

/// What @p bits name, for a reason: "the clock and the camera".
std::string ReadsWhat(u32 bits);

/// Whether the first @p width lanes agree within @p tolerance of the larger,
/// or of 1.
bool Close(const Lanes& a, const Lanes& b, u8 width, f64 tolerance);

/// Is every sample one point of lo + (hi − lo)·u for a single scalar u?
bool AffineInOne(const std::vector<Lanes>& samples, u8 width, f64 tolerance, Lanes& lo, Lanes& hi);

/// The step an immortal particle is aged by (persist).
constexpr f64 kPersistStep = kFrame;

/// The life a particle that lives until it is killed is stepped over, and
/// the longer one its path is read over.
constexpr f64 kAgelessLife = 1.0;
constexpr f64 kAgelessPathLife = 2.0;

/// How far off a form's law a table's row may stand, of its own size or of
/// 1: one draw's line through the births, a curve scaled by a draw, a line
/// over life. `ClassifyOptions::tolerance` is for what must be the same.
constexpr f64 kFitTolerance = 1e-4;

/// What a probe reads twice is one within this of its size, or of 1.
constexpr f64 kProbeTolerance = 1e-6;
/// A drag or an acceleration under this is none.
constexpr f64 kNoForce = 1e-9;
/// The short step a rate is read over: (P(h) − P(0)) / h.
constexpr f64 kRateStep = 1e-4;
/// A quarter of a life: what a probe ages a particle by, and into.
constexpr f64 kQuarterLife = 0.25;

/// The births a yes-or-no probe steps: a few, or some where each must agree.
constexpr std::size_t kFewBirths = 4;
constexpr std::size_t kSomeBirths = 8;

/// A direction off every axis, which a probe nudges a vector field by.
constexpr std::array<f64, 3> kNudge{0.37, -0.61, 0.83};

/// The most births whose paths are read, and the steps of one: a frame each,
/// two at the least.
constexpr std::size_t kPaths = 16;
constexpr u32 kLeastSteps = 2, kMostSteps = 300;
/// The drags a law is tried under, a second: from the least, each this many
/// times the last; then the bracket about the best cut by the golden section,
/// this many times.
constexpr f64 kLeastDrag = 0.05, kDragStep = 1.3;
constexpr int kDragCuts = 30;
constexpr f64 kGoldenLow = 0.382, kGoldenHigh = 0.618;

/// One birth's path over its life, from where it is born (`ReadPath`).
struct ParticlePath {
    std::array<f64, 3> u{};            ///< What it moves by at birth.
    std::array<f64, 3> p0{};           ///< Where it is born.
    std::vector<f64> t;                ///< Each step's time,
    std::vector<std::array<f64, 3>> y; ///< and its place then, less `p0`.
    f64 travel = 0.0;                  ///< The farthest it gets from `p0`.
};

/// Why a position is read off its path: no field moves it (any law is
/// carried, with its error), or in place of a clock that is the particle's
/// age or of a state the step turns rather than damps (only within Rule A,
/// or as an orbit).
enum class PathFor : u8 { NoVelocity, AgeClock, TurnedState };

class LayerClassifier {
public:
    LayerClassifier(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                    const ClassifyOptions& options);
    LayerClassifier(const LayerClassifier&) = delete;
    LayerClassifier& operator=(const LayerClassifier&) = delete;

    // The readings, in the order `Classify` runs them.

    // classify_setup.cpp
    void ReadLifetime();
    /// The options an immortal layer read over its age is read again with:
    /// fewer births. None when it is read as it is.
    std::optional<ClassifyOptions> FewerBirths() const;
    // classify_window.cpp
    void ReadWindow();
    // classify_streams.cpp
    void ReadStreams();
    // classify_motion.cpp
    void ReadMotion();
    // classify_scene.cpp
    void ReadCollision();
    void ReadDrift();
    // classify_axis.cpp
    void ReadAlong();
    void ReadAnchor();
    // classify_beam.cpp
    void ReadBeam();
    // classify_birth.cpp
    void ReadBirths();
    void ReadShape();
    void ReadFrames();
    void ReadOrbitBirths();
    void ReadCarried();
    void NotePositionReads();

    LayerReading Take() {
        return std::move(reading_);
    }

private:
    /// A stream that repeats on another period than the window's: its mean.
    struct PersistMean {
        Lanes mean{};
        std::string note;
        u8 width = 1;
    };
    /// A birth stepped from the effect's start to the window.
    struct Warmed {
        Particle particle;
        Rng rng{0};
        std::size_t steps = 0;
    };
    /// Fields read together, a row a life fraction.
    struct Tables {
        std::vector<std::vector<std::vector<Lanes>>> values; ///< [field][particle][row]
        std::vector<u8> width;
        std::vector<std::string> missing;
    };
    /// One stream being read: what the rules of `kFormRules` share.
    struct StreamDraft {
        StreamReading stream;
        std::size_t index = 0;            ///< Its place in `fields_`.
        bool evolves = false;             ///< The evolve program stores it.
        std::vector<std::string> missing; ///< What its tables met and the evaluator does not run.
        std::vector<f64> grid;            ///< The life fractions of `table`'s rows.
        std::vector<std::vector<Lanes>> table; ///< [particle][row]
    };
    /// Reads the stream as one form and says so, or passes.
    using FormRule = bool (LayerClassifier::*)(StreamDraft&);
    static const FormRule kFormRules[];

    // classify_setup.cpp
    Rng BirthRng(std::size_t i) const;
    u32 DeepDepends(const std::string& f);
    // classify_window.cpp
    const std::vector<Warmed>& WarmUp();
    // classify_tables.cpp
    void BuildLifeGrid();
    Tables TabulateFields(const std::vector<std::string>& fields, const std::vector<f64>& grid,
                          bool steps);
    std::optional<Lanes> HeldMean(const std::string& field, bool steps);
    std::vector<std::vector<Lanes>> TabulateFrom(const std::string& field, bool steps,
                                                 const std::vector<f64>& grid, f64 from);
    // classify_streams.cpp
    void ReadStream(std::size_t index);
    std::vector<std::vector<Lanes>> Tabulate(StreamDraft& d, const std::vector<f64>& grid);
    bool ReadAsItsMean(StreamDraft& d);
    bool ReadsOutside(StreamDraft& d);
    bool ReadsUnsupported(StreamDraft& d);
    bool IsConstant(StreamDraft& d);
    bool IsFixedForLife(StreamDraft& d);
    bool LivesUntilKilled(StreamDraft& d);
    bool RefineGrid(StreamDraft& d);
    bool IsLifeCurve(StreamDraft& d);
    bool IsLifeTimesDraw(StreamDraft& d);
    bool IsLinePerParticle(StreamDraft& d);
    bool IsPerParticle(StreamDraft& d);
    // classify_motion.cpp
    bool RateAtBirth(const Fields& fields, const Scene& from, u64 seed, const std::string& drawn,
                     std::array<f64, 3>& rate);
    std::string StepReads(u32 reads) const;
    bool ClockIsAge(const std::string& drawn, u32 positionBad);
    bool StaysPut(const std::string& drawn);
    std::vector<std::string> StateFields() const;
    bool VelocityByRate(const std::string& drawn, const std::vector<std::string>& state,
                        u32 positionBad);
    bool FeedsRate(const std::string& field, const std::string& drawn);
    /// False when the step is no scalar damping of the velocity: nothing read.
    bool ReadDamping();
    // classify_path.cpp
    bool PathOf(std::size_t birth, const std::string& drawn, ParticlePath& path);
    void ReadPath(const std::string& drawn, u32 positionBad, PathFor why);
    // classify_beam.cpp
    /// One birth's quad over its life, a row a frame.
    struct QuadLife;
    f64 Shows(const Fields& fields) const;
    bool QuadOf(const Fields& born, const Scene& from, u64 seed, f64 life, QuadLife& quad);
    bool BeamLaunch(const Fields& born, const Scene& from, u64 seed, f64 life,
                    std::array<f64, 3>& launch);
    // classify_birth.cpp
    bool PlaceOf(const Fields& fields, std::array<f64, 3>& place) const;
    StreamReading BirthOf(const std::string& field, bool rate = false);
    bool BirthAgain(std::size_t i, const Scene& from, std::array<f64, 3>& position,
                    std::array<f64, 3>& velocity);

    const corn_read::EffectModel& model_;
    const corn_read::Layer& layer_;
    const ClassifyOptions& options_;
    /// What the readings fill in, and the two parts of it most of them write.
    LayerReading reading_;
    LifetimeReading& lifetime_ = reading_.lifetime;
    MotionReading& motion_ = reading_.motion;
    /// The places its spawners hand it, and the means of what else they hand.
    const HandedPlaces handed_;
    std::optional<Evaluator> init_, evolve_;
    Scene scene_;
    /// The sampled births, then the corners of the draws.
    std::vector<Particle> born_;
    bool initOk_ = true;
    /// The fields read: every renderer input's, or `ClassifyOptions::fields`.
    std::vector<std::string> fields_;
    std::unordered_map<std::string, u32> dependsMemo_; ///< `DeepDepends`, by field.
    std::unordered_map<std::string, PersistMean> persistMeans_;
    /// The life fractions every stream is first read at (`BuildLifeGrid`).
    std::vector<f64> lifeGrid_;
    std::vector<Warmed> warmed_;
    /// With `clockFrom_`, tables are of `lateBorn_`, born that far into the effect.
    f64 clockFrom_ = 0.0;
    std::vector<Particle> lateBorn_;
    /// Every field on the common grid, from one run.
    Tables commonTables_;
    /// What a beam's quads show by (`Shows`): their renderer's colour field,
    /// and how it blends.
    std::string beamColour_;
    corn_read::Blend beamBlend_ = corn_read::Blend::Add;
};

} // namespace whiteout::flakes::corn_dag

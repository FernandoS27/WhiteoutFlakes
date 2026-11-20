// The evolve step as motion: the drawn position, the velocity that moves it,
// its drag and the acceleration it settles to.

#include "classifier.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace whiteout::flakes::corn_dag {

namespace {

/// A position read off a clock that is the particle's age: born this late,
/// it is within `kLaterClockTolerance` of the birth at the start, quarter by
/// quarter of its life.
constexpr f64 kLater = 7.25;
constexpr f64 kLaterClockTolerance = 1e-3;
constexpr int kQuarters = 4;
/// A still position is read at its birth, a quarter and a half of its life.
constexpr int kStillSteps = 3;
/// A field is what the position moves by where it is the rate within this
/// of the larger, or of 1.
constexpr f64 kRateTolerance = 1e-3;

} // namespace

/// What @p bits name, for a reason: "the clock and the camera".
std::string ReadsWhat(u32 bits) {
    std::vector<std::string> parts;
    if (bits & kWorld)
        parts.emplace_back("the world");
    if (bits & kClock)
        parts.emplace_back("the clock");
    if (bits & kCamera)
        parts.emplace_back("the camera");
    if (bits & kPayload)
        parts.emplace_back("the parent's payload");
    if (bits & kUnsupported)
        parts.emplace_back("an operation the evaluator does not run");
    std::string named;
    for (std::size_t i = 0; i < parts.size(); ++i)
        named += (i == 0 ? "" : i + 1 == parts.size() ? " and " : ", ") + parts[i];
    return named;
}

// What the drawn position moves by at birth, over a short step from
// @p fields: a velocity no field need hold. The step ages the particle as
// the runtime does, its life fraction too (F8: a rise on a curve over
// life is part of its launch).
bool LayerClassifier::RateAtBirth(const Fields& fields, const Scene& from, u64 seed,
                                  const std::string& drawn, std::array<f64, 3>& rate) {
    std::array<std::array<f64, 3>, 2> places{};
    for (int j = 0; j < 2; ++j) {
        Fields aged = fields;
        Rng rng(seed);
        Scene step = from;
        step.dt = j == 0 ? 0.0 : kRateStep;
        step.time = step.effectAge = step.dt;
        if (const auto inv = aged.find("self.invLife"), ratio = aged.find("self.lifeRatio");
            j == 1 && inv != aged.end() && ratio != aged.end() && std::isfinite(inv->second.v[0]))
            ratio->second = Scalar(ratio->second.v[0] + kRateStep * inv->second.v[0]);
        evolve_->Run(aged, step, rng);
        const auto it = aged.find(drawn);
        if (it == aged.end())
            return false;
        places[j] = {it->second.v[0], it->second.v[1], it->second.v[2]};
    }
    for (int k = 0; k < 3; ++k)
        rate[k] = (places[1][k] - places[0][k]) / kRateStep;
    return true;
}

// A step that casts rays at the scene collides (P3.6).
std::string LayerClassifier::StepReads(u32 reads) const {
    std::string named;
    for (const corn_read::DagNode& node : evolve_->program().nodes) {
        if ((reads & kWorld) != 0 && node.name.rfind("scene.intersect", 0) == 0)
            return std::string("the step collides with the scene (P3.6)");
        if (const corn_read::Sampler* sampler = layer_.FindSampler(node.object);
            (reads & kWorld) != 0 && sampler != nullptr &&
            sampler->kind == corn_read::SamplerKind::Turbulence)
            return std::string("the step is turbulent (P2.7)");
        if (named.empty() && node.op == corn_read::NodeOp::Call &&
            (evolve_->DependsOn(node.id) & (kWorld | kUnsupported)) != 0)
            named = (node.object.empty() ? "" : node.object + ".") + node.name;
    }
    return "the step reads " + ReadsWhat(reads) + (named.empty() ? "" : ": " + named);
}

// A position that reads the clock only as the particle's own age (its
// birth's time kept at init, `scene.time − sBirthTime`): born later and
// stepped from then, it takes the same path (F8).
bool LayerClassifier::ClockIsAge(const std::string& drawn, u32 positionBad) {
    if (!evolve_ || (evolve_->StoreDepends(drawn) & positionBad) != kClock)
        return false;
    for (std::size_t i = 0; i < std::min<std::size_t>(born_.size(), kFewBirths); ++i) {
        Scene later = scene_;
        later.time = later.effectAge = kLater;
        Particle lateBirth;
        Birth(model_, layer_, init_ ? &*init_ : nullptr, BirthRng(i), lateBirth, later, handed_, i);
        Fields early = born_[i].fields, late = lateBirth.fields;
        Rng earlyRng(options_.seed ^ i), lateRng(options_.seed ^ i);
        const f64 life = std::isfinite(born_[i].life) ? born_[i].life : kAgelessPathLife;
        for (int k = 0; k <= kQuarters; ++k) {
            Scene earlyStep = scene_, lateStep = scene_;
            earlyStep.dt = lateStep.dt = k == 0 ? 0.0 : kQuarterLife * life;
            earlyStep.time = earlyStep.effectAge = kQuarterLife * life * k;
            lateStep.time = lateStep.effectAge = kLater + kQuarterLife * life * k;
            early["self.lifeRatio"] = late["self.lifeRatio"] = Scalar(kQuarterLife * k);
            evolve_->Run(early, earlyStep, earlyRng);
            evolve_->Run(late, lateStep, lateRng);
            const auto earlyPlace = early.find(drawn), latePlace = late.find(drawn);
            if (earlyPlace == early.end() || latePlace == late.end())
                return false;
            // Within the rounding a later clock costs in floats.
            for (int c = 0; c < 3; ++c)
                if (std::abs(earlyPlace->second.v[c] - latePlace->second.v[c]) >
                    kLaterClockTolerance * (1.0 + std::abs(earlyPlace->second.v[c])))
                    return false;
        }
    }
    return true;
}

// A position that no step moves: still where it was born, against
// the emitter, over a quarter and a half of its life. It needs no
// velocity, whatever state the step keeps (a zero velocity folds
// away, leaving the offset it would have moved as the only state).
bool LayerClassifier::StaysPut(const std::string& drawn) {
    bool still = true;
    for (std::size_t birth = 0; birth < std::min<std::size_t>(born_.size(), kSomeBirths) && still;
         ++birth) {
        Fields fields = born_[birth].fields;
        Rng rng(options_.seed ^ birth);
        const f64 life = std::isfinite(born_[birth].life) ? born_[birth].life : kAgelessLife;
        std::array<f64, 3> first{};
        for (int quarter = 0; quarter < kStillSteps && still; ++quarter) {
            Scene step = scene_;
            step.dt = quarter == 0 ? 0.0 : kQuarterLife * life;
            step.time = step.effectAge = kQuarterLife * life * quarter;
            fields["self.lifeRatio"] = Scalar(kQuarterLife * quarter);
            evolve_->Run(fields, step, rng);
            const auto it = fields.find(drawn);
            if (it == fields.end()) {
                still = false;
                break;
            }
            for (int k = 0; k < 3; ++k) {
                if (quarter == 0)
                    first[k] = it->second.v[k];
                else
                    still = still && std::abs(it->second.v[k] - first[k]) <=
                                         kProbeTolerance * (1.0 + std::abs(first[k]));
            }
        }
    }
    return still;
}

// The evolve-stored float3 fields that read themselves.
std::vector<std::string> LayerClassifier::StateFields() const {
    const auto isState = [&](const std::string& field) {
        const auto it = born_[0].fields.find(field);
        const bool vec3 =
            it == born_[0].fields.end() || (it->second.width == 3 && !it->second.integral);
        if (!vec3 || evolve_->program().StoreOf(field) < 0)
            return false;
        const std::vector<std::string> reads = evolve_->StoreReads(field);
        return std::find(reads.begin(), reads.end(), field) != reads.end();
    };
    std::vector<std::string> state;
    for (const corn_read::Stmt& statement : evolve_->program().stmts)
        if (statement.op == corn_read::StmtOp::Store &&
            std::find(state.begin(), state.end(), statement.target) == state.end() &&
            isState(statement.target))
            state.push_back(statement.target);
    return state;
}

// The velocity is what the position moves by: over a short step,
// (P(h) − P(0)) / h against each vector field of the particle. A
// constant one the step never stores (no drag, no acceleration: it
// folds away) is found so as well as a state.
// True when that settles the motion: read, or refused.
bool LayerClassifier::VelocityByRate(const std::string& drawn,
                                     const std::vector<std::string>& state, u32 positionBad) {
    const auto positionAfter = [&](std::size_t birth, f64 dt, std::array<f64, 3>& place) {
        Fields fields = born_[birth].fields;
        Rng rng(options_.seed ^ birth);
        Scene step = scene_;
        step.dt = dt;
        step.time = step.effectAge = dt;
        evolve_->Run(fields, step, rng);
        const auto it = fields.find(drawn);
        if (it == fields.end())
            return false;
        place = {it->second.v[0], it->second.v[1], it->second.v[2]};
        return true;
    };
    std::vector<std::string> matches;
    for (const auto& [name, value] : born_[0].fields)
        if (value.width == 3 && !value.integral && name != drawn)
            matches.push_back(name);
    for (std::size_t birth = 0; birth < std::min<std::size_t>(born_.size(), kFewBirths); ++birth) {
        std::array<f64, 3> p0{}, p1{};
        if (!positionAfter(birth, 0.0, p0) || !positionAfter(birth, kRateStep, p1)) {
            matches.clear();
            break;
        }
        std::erase_if(matches, [&](const std::string& name) {
            const auto it = born_[birth].fields.find(name);
            if (it == born_[birth].fields.end())
                return true;
            for (int k = 0; k < 3; ++k) {
                const f64 moves = (p1[k] - p0[k]) / kRateStep;
                const f64 held = it->second.v[k];
                if (std::abs(moves - held) >
                    kRateTolerance * std::max({1.0, std::abs(moves), std::abs(held)}))
                    return true;
            }
            return false;
        });
    }
    // A state that reads no other state first (an offset drawn by the
    // same call as the velocity equals it at birth, and reads it),
    // then any state, then a constant; by name, for a stable pick.
    std::sort(matches.begin(), matches.end());
    const auto readsOtherState = [&](const std::string& field) {
        const std::vector<std::string> reads = evolve_->StoreReads(field);
        for (const std::string& other : state)
            if (other != field && std::find(reads.begin(), reads.end(), other) != reads.end())
                return true;
        return false;
    };
    for (const std::string& match : matches)
        if (motion_.velocity.empty() && evolve_->program().StoreOf(match) >= 0 &&
            !readsOtherState(match))
            motion_.velocity = match;
    for (const std::string& match : matches)
        if (motion_.velocity.empty() && evolve_->program().StoreOf(match) >= 0)
            motion_.velocity = match;
    if (motion_.velocity.empty() && !matches.empty()) {
        motion_.velocity = matches.front();
        if (const u32 offending = evolve_->StoreDepends(drawn) & positionBad; offending != 0) {
            motion_.why = StepReads(offending);
            return true;
        }
        // Moved by a constant: no drag and no acceleration.
        motion_.constantVelocity = true;
        motion_.classified = true;
        return true;
    }
    return false;
}

// A state the position reads without moving by it (a shape offset a
// constant steps: the headhunter's whisps) is no velocity: the rate
// must follow it.
bool LayerClassifier::FeedsRate(const std::string& field, const std::string& drawn) {
    for (std::size_t birth = 0; birth < std::min<std::size_t>(born_.size(), kFewBirths); ++birth) {
        const auto it = born_[birth].fields.find(field);
        if (it == born_[birth].fields.end())
            return false;
        Fields nudged = born_[birth].fields;
        for (int k = 0; k < 3; ++k)
            nudged[field].v[k] += kNudge[k];
        std::array<f64, 3> rate{}, nudgedRate{};
        if (!RateAtBirth(born_[birth].fields, scene_, options_.seed ^ birth, drawn, rate) ||
            !RateAtBirth(nudged, scene_, options_.seed ^ birth, drawn, nudgedRate))
            return false;
        for (int k = 0; k < 3; ++k)
            if (std::abs(nudgedRate[k] - rate[k]) > kProbeTolerance * (1.0 + std::abs(rate[k])))
                return true;
    }
    return false;
}

// Motion. The state is the evolve-stored float3 fields that read
// themselves: the velocity is the one whose step reads no other state
// field, the position the one whose step reads the velocity. The drawn
// position may be an offset of it (sentryward draws sInitPosition + l0).
void LayerClassifier::ReadMotion() {
    std::string drawn = options_.position;
    for (const corn_read::Renderer& renderer : layer_.renderers)
        for (const corn_read::RendererInput& input : renderer.inputs)
            if (drawn.empty() && input.semantic == corn_read::kInputPosition &&
                input.additional.empty())
                drawn = input.field;
    motion_.position = drawn;
    if (drawn.empty()) {
        motion_.why = "no position input";
        return;
    }
    // What a step may not read: the camera only where the nudge is dropped;
    // in a calm scene the world, whose collision and turbulence it names.
    u32 bad = kUnsupported | kWorld | kClock | kCamera | kPayload;
    if (options_.calm && evolve_) {
        motion_.calmed = Calmed(layer_);
        if (!motion_.calmed.empty())
            bad &= ~kWorld;
    }
    const u32 positionBad = motion_.nudged ? bad & ~kCamera : bad;
    if (!evolve_ || evolve_->program().StoreOf(drawn) < 0) {
        motion_.classified = true;
        motion_.constantVelocity = true;
        motion_.why = "the position does not move";
        return;
    }
    if (StaysPut(drawn)) {
        motion_.constantVelocity = true;
        motion_.why = "the position does not move";
        motion_.classified = true;
        return;
    }
    const std::vector<std::string> state = StateFields();
    if (VelocityByRate(drawn, state, positionBad))
        return;
    for (const std::string& field : state) {
        const std::vector<std::string> reads = evolve_->StoreReads(field);
        bool readsOther = false;
        for (const std::string& other : state)
            readsOther = readsOther || (other != field && std::find(reads.begin(), reads.end(),
                                                                    other) != reads.end());
        if (!readsOther && motion_.velocity.empty() && FeedsRate(field, drawn))
            motion_.velocity = field;
    }
    if (motion_.velocity.empty()) {
        const bool ageClock = ClockIsAge(drawn, positionBad);
        ReadPath(drawn, ageClock ? positionBad & ~kClock : positionBad,
                 ageClock ? PathFor::AgeClock : PathFor::NoVelocity);
        return;
    }
    if (const u32 offending = (evolve_->StoreDepends(motion_.velocity) & bad) |
                              (evolve_->StoreDepends(drawn) & positionBad);
        offending != 0) {
        // A clock read as the particle's age, or as the step's own length
        // (now less the time it kept the step before: a turn by it), draws
        // the same path born later: its path is read.
        if (offending == kClock && ClockIsAge(drawn, positionBad)) {
            motion_.velocity.clear();
            ReadPath(drawn, positionBad & ~kClock, PathFor::AgeClock);
            return;
        }
        motion_.why = StepReads(offending);
        return;
    }
    // A state the step turns (an offset spun about the emitter's z each
    // step, a rise added: the flames' sparks) is no velocity: its path is.
    if (!ReadDamping()) {
        motion_.velocity.clear();
        motion_.why.clear();
        motion_.drags.clear();
        motion_.accelerations.clear();
        ReadPath(drawn, positionBad, PathFor::TurnedState);
    }
}

// Probe v' = A·v + b on real particles: nothing but v is overridden, so a
// wind that is the birth velocity stays itself (trap 7).
bool LayerClassifier::ReadDamping() {
    const f64 dt = kFrame;
    const std::array<std::array<f64, 3>, 4> probes{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    Rng rng(options_.seed);
    // One particle's step: its drag and the acceleration it settles to.
    bool scalar = true;
    const auto stepOf = [&](std::size_t birth, f64& drag, std::array<f64, 3>& g, bool& exact) {
        std::array<std::array<f64, 3>, 4> next{};
        for (std::size_t j = 0; j < probes.size(); ++j) {
            Fields fields = born_[birth].fields;
            fields["self.lifeRatio"] = Scalar(kQuarterLife);
            Value probe;
            probe.width = 3;
            for (int k = 0; k < 3; ++k)
                probe.v[k] = probes[j][k];
            fields[motion_.velocity] = probe;
            Scene step = scene_;
            step.dt = dt;
            evolve_->Run(fields, step, rng);
            const auto it = fields.find(motion_.velocity);
            if (it == fields.end()) {
                motion_.why = "the step does not store the velocity";
                return false;
            }
            for (int k = 0; k < 3; ++k)
                next[j][k] = it->second.v[k];
        }
        const std::array<f64, 3> b = next[0];
        const f64 a = next[1][0] - b[0];
        for (int k = 0; k < 3; ++k)
            for (int j = 0; j < 3; ++j)
                if (std::abs((next[1 + j][k] - b[k]) - (k == j ? a : 0.0)) > kProbeTolerance) {
                    motion_.why = "the velocity step is not a scalar damping";
                    scalar = false;
                    return false;
                }
        drag = 0.0;
        g = {};
        exact = true;
        if (std::abs(a - 1.0) < kNoForce) {
            for (int k = 0; k < 3; ++k)
                g[k] = b[k] / dt;
        } else {
            exact = a > 0.0;
            drag = exact ? -std::log(a) / dt : (1.0 - a) / dt;
            // Settles to v∞ = b / (1 − A); the effective acceleration is k·v∞.
            for (int k = 0; k < 3; ++k)
                g[k] = drag * b[k] / (1.0 - a);
        }
        return true;
    };
    bool settlesAtBirth = true;
    bool sameGravity = true;
    for (std::size_t birth = 0; birth < std::min<std::size_t>(born_.size(), kSomeBirths); ++birth) {
        f64 drag = 0.0;
        std::array<f64, 3> g{};
        bool exact = true;
        if (!stepOf(birth, drag, g, exact))
            return scalar;
        // Does the particle start where it settles? Then it never changes speed.
        const auto held = born_[birth].fields.find(motion_.velocity);
        const std::array<f64, 3> v0 =
            held != born_[birth].fields.end()
                ? std::array<f64, 3>{held->second.v[0], held->second.v[1], held->second.v[2]}
                : std::array<f64, 3>{0, 0, 0};
        for (int k = 0; k < 3; ++k) {
            const f64 vInf = drag > 0.0 ? g[k] / drag : std::numeric_limits<f64>::quiet_NaN();
            if (drag == 0.0
                    ? std::abs(g[k]) > kNoForce
                    : std::abs(vInf - v0[k]) > kProbeTolerance * std::max(1.0, std::abs(v0[k])))
                settlesAtBirth = false;
        }
        if (birth == 0) {
            motion_.drag = drag;
            motion_.gravity = g;
            motion_.exact = exact;
        } else {
            sameGravity = sameGravity && std::abs(drag - motion_.drag) < kProbeTolerance;
            for (int k = 0; k < 3; ++k)
                sameGravity = sameGravity && std::abs(g[k] - motion_.gravity[k]) <
                                                 kProbeTolerance * std::max(1.0, std::abs(g[k]));
        }
    }
    motion_.constantVelocity = settlesAtBirth;
    if (!sameGravity && !settlesAtBirth) {
        // Each sampled birth's own: the fit reads them as a random mass
        // (D§9.2), or says why not.
        for (std::size_t birth = 0; birth < std::min<std::size_t>(born_.size(), options_.seeds);
             ++birth) {
            f64 drag = 0.0;
            std::array<f64, 3> g{};
            bool exact = true;
            if (!stepOf(birth, drag, g, exact))
                return scalar;
            motion_.drags.push_back(drag);
            motion_.accelerations.push_back(g);
        }
        f64 mean = 0.0;
        for (const f64 k : motion_.drags)
            mean += k / static_cast<f64>(motion_.drags.size());
        motion_.drag = mean;
    }
    motion_.classified = true;
    return true;
}

} // namespace whiteout::flakes::corn_dag

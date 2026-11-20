// A position no field moves: its path over life, as the law StarCraft II
// integrates (F8, D§12.2).

#include "classifier.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace whiteout::flakes::corn_dag {

namespace {

using V3 = std::array<f64, 3>;

/// The most births whose paths are read, and the steps of one: a frame each,
/// two at the least.
constexpr std::size_t kPaths = 16;
constexpr u32 kLeastSteps = 2, kMostSteps = 300;
/// A path that comes within this of the emitter's z, of 1 and its travel,
/// turns about nothing.
constexpr f64 kNearAxis = 1e-3;
/// A path's error is over its travel, read as this at the least.
constexpr f64 kLeastTravel = 1e-4;
/// A law this close to every path, of its travel, is exact: no drag is tried.
constexpr f64 kExactLaw = 1e-3;
/// The drags tried, a second: from the least, each this many times the last,
/// to under the most; then the bracket about the best cut by the golden
/// section, this many times.
constexpr f64 kLeastDrag = 0.05, kMostDrag = 500.0, kDragStep = 1.3;
constexpr int kDragCuts = 30;
constexpr f64 kGoldenLow = 0.382, kGoldenHigh = 0.618;
/// An orbit stands where most paths sweep a twelfth of a turn or more over
/// their lives, and the law in the turning frame misses by this share of
/// what it missed by, or less.
constexpr f64 kOrbitSweep = kTwoPi / 12.0;
constexpr f64 kOrbitGain = 0.5;
/// Rule A: how far off its law, of its travel, a path read off a clock that
/// is its age may stand.
constexpr f64 kRuleA = 0.1;

// A path's turn about the emitter's z, radians a second: its
// unwrapped angle's slope over its life, by least squares; 0 where it
// passes near the axis, which no turn reads.
f64 TurnOf(const ParticlePath& path) {
    const f64 near = kNearAxis * (1.0 + path.travel);
    if (std::hypot(path.p0[0], path.p0[1]) < near || path.t.empty())
        return 0.0;
    f64 last = std::atan2(path.p0[1], path.p0[0]), angle = 0.0;
    f64 sumT = 0.0, sumA = 0.0, sumTT = 0.0, sumTA = 0.0, count = 1.0;
    for (std::size_t i = 0; i < path.t.size(); ++i) {
        const f64 x = path.p0[0] + path.y[i][0], y = path.p0[1] + path.y[i][1];
        if (std::hypot(x, y) < near)
            return 0.0;
        const f64 bearing = std::atan2(y, x);
        angle += std::remainder(bearing - last, kTwoPi);
        last = bearing;
        const f64 t = path.t[i];
        sumT += t;
        sumA += angle;
        sumTT += t * t;
        sumTA += t * angle;
        count += 1.0;
    }
    const f64 den = count * sumTT - sumT * sumT;
    return den > 0.0 ? (count * sumTA - sumT * sumA) / den : 0.0;
}

// At drag k: y = u·φ1(t) + g·φ2(t), g by least squares over every
// path; the error is the worst point's over its path's travel.
f64 FitAt(const std::vector<ParticlePath>& paths, f64 k, V3& g) {
    const auto phi1 = [k](f64 t) { return k > 0.0 ? (1.0 - std::exp(-k * t)) / k : t; };
    const auto phi2 = [&](f64 t) { return k > 0.0 ? (t - phi1(t)) / k : 0.5 * t * t; };
    for (int axis = 0; axis < 3; ++axis) {
        f64 num = 0.0, den = 0.0;
        for (const ParticlePath& path : paths)
            for (std::size_t i = 0; i < path.t.size(); ++i) {
                const f64 basis = phi2(path.t[i]);
                num += (path.y[i][axis] - path.u[axis] * phi1(path.t[i])) * basis;
                den += basis * basis;
            }
        g[axis] = den > 0.0 ? num / den : 0.0;
    }
    f64 error = 0.0;
    for (const ParticlePath& path : paths)
        for (std::size_t i = 0; i < path.t.size(); ++i) {
            f64 squared = 0.0;
            for (int axis = 0; axis < 3; ++axis) {
                const f64 miss =
                    path.y[i][axis] - path.u[axis] * phi1(path.t[i]) - g[axis] * phi2(path.t[i]);
                squared += miss * miss;
            }
            error = std::max(error, std::sqrt(squared) / std::max(path.travel, kLeastTravel));
        }
    return error;
}

// The drag and the acceleration every path shares, and how far the worst is off.
f64 LawOf(const std::vector<ParticlePath>& paths, f64& drag, V3& g) {
    drag = 0.0;
    f64 error = FitAt(paths, 0.0, g);
    if (error <= kExactLaw)
        return error;
    // A drag from a twentieth to a few hundred a second, then the
    // bracket about the best refined.
    f64 best = error, bestDrag = 0.0;
    for (f64 k = kLeastDrag; k < kMostDrag; k *= kDragStep) {
        V3 gk{};
        if (const f64 tried = FitAt(paths, k, gk); tried < best) {
            best = tried;
            bestDrag = k;
        }
    }
    if (bestDrag > 0.0) {
        f64 lo = bestDrag / kDragStep, hi = bestDrag * kDragStep;
        for (int i = 0; i < kDragCuts; ++i) {
            const f64 a = lo + (hi - lo) * kGoldenLow, b = lo + (hi - lo) * kGoldenHigh;
            V3 ga{}, gb{};
            if (FitAt(paths, a, ga) < FitAt(paths, b, gb))
                hi = b;
            else
                lo = a;
        }
        drag = 0.5 * (lo + hi);
        error = FitAt(paths, drag, g);
        if (error > best) {
            drag = bestDrag;
            error = FitAt(paths, drag, g);
        }
    }
    return error;
}

} // namespace

// Birth @p birth's path over its life from where it is born.
bool LayerClassifier::PathOf(std::size_t birth, const std::string& drawn, ParticlePath& path) {
    if (!RateAtBirth(born_[birth].fields, scene_, options_.seed ^ birth, drawn, path.u))
        return false;
    const f64 life = std::isfinite(born_[birth].life) ? born_[birth].life : kAgelessPathLife;
    Fields fields = born_[birth].fields;
    Rng rng(options_.seed ^ birth);
    Scene step = scene_;
    step.dt = 0.0;
    step.time = step.effectAge = 0.0;
    fields["self.lifeRatio"] = Scalar(0.0);
    evolve_->Run(fields, step, rng);
    V3& p0 = path.p0;
    if (const auto it = fields.find(drawn); it != fields.end())
        p0 = {it->second.v[0], it->second.v[1], it->second.v[2]};
    const u32 steps = std::clamp<u32>(static_cast<u32>(life / kFrame), kLeastSteps, kMostSteps);
    for (u32 k = 1; k <= steps; ++k) {
        const f64 t = k * kFrame;
        step.dt = kFrame;
        step.time = step.effectAge = t;
        fields["self.lifeRatio"] = Scalar(std::min(1.0, t / life));
        evolve_->Run(fields, step, rng);
        const auto it = fields.find(drawn);
        if (it == fields.end())
            break;
        V3 y{};
        for (int axis = 0; axis < 3; ++axis)
            y[axis] = it->second.v[axis] - p0[axis];
        path.t.push_back(t);
        path.y.push_back(y);
        path.travel = std::max(path.travel, std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]));
    }
    return true;
}

// No field moves the position: its path, stepped at 30 Hz over each
// sampled life as the runtime steps it, read as the law StarCraft II
// integrates, a launch (the rate at birth) under a drag and an
// acceleration all share. A line or a fall is exact. An orbit about the
// emitter's z is read as a turn of the particle's own and the law in the
// frame turning with it (F8, D§12.2); any other path is carried as the
// nearest law with its error. A path read in place of a clock that is the
// age, or of a state the step turns, crosses only within Rule A, as it did
// not before.
void LayerClassifier::ReadPath(const std::string& drawn, u32 positionBad, PathFor why) {
    if (const u32 offending = evolve_->StoreDepends(drawn) & positionBad; offending != 0) {
        motion_.why = StepReads(offending);
        return;
    }
    std::vector<ParticlePath> paths;
    for (std::size_t birth = 0;
         birth < std::min<std::size_t>({born_.size(), options_.seeds, kPaths}); ++birth) {
        ParticlePath path;
        if (!PathOf(birth, drawn, path)) {
            motion_.why = "no velocity field feeds the position";
            return;
        }
        paths.push_back(std::move(path));
    }
    V3 g{};
    f64 drag = 0.0;
    f64 error = LawOf(paths, drag, g);
    // An orbit: each path seen from a frame turning at its own speed,
    // which a bone spinning so carries, the law read on what is left. It
    // stands where most paths turn a twelfth of a turn or more over their
    // lives and the law then misses by half as much or less; past Rule A
    // it is carried as any path is (a rise that eases in and out).
    bool orbit = false;
    f64 orbitError = std::numeric_limits<f64>::infinity();
    if (error > kExactLaw && !paths.empty()) {
        std::vector<f64> turns, swept;
        for (const ParticlePath& path : paths) {
            turns.push_back(TurnOf(path));
            swept.push_back(std::abs(turns.back()) * (path.t.empty() ? 0.0 : path.t.back()));
        }
        std::vector<f64> sorted = swept;
        std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
        if (sorted[sorted.size() / 2] >= kOrbitSweep) {
            std::vector<ParticlePath> turned = paths;
            for (std::size_t i = 0; i < turned.size(); ++i) {
                ParticlePath& path = turned[i];
                const f64 turn = turns[i];
                const V3 p0 = path.p0;
                path.u = {path.u[0] + turn * p0[1], path.u[1] - turn * p0[0], path.u[2]};
                for (std::size_t k = 0; k < path.t.size(); ++k) {
                    const f64 cosine = std::cos(turn * path.t[k]),
                              sine = std::sin(turn * path.t[k]);
                    const f64 x = p0[0] + path.y[k][0], y = p0[1] + path.y[k][1];
                    path.y[k][0] = cosine * x + sine * y - p0[0];
                    path.y[k][1] = -sine * x + cosine * y - p0[1];
                }
            }
            f64 turnedDrag = 0.0;
            V3 turnedG{};
            const f64 turnedError = LawOf(turned, turnedDrag, turnedG);
            orbitError = turnedError;
            if (std::isfinite(turnedError) && turnedError <= kOrbitGain * error) {
                orbit = true;
                error = turnedError;
                drag = turnedDrag;
                g = turnedG;
            }
        }
    }
    if (!std::isfinite(error) || paths.empty()) {
        motion_.why = "no velocity field feeds the position, and its path cannot be read";
        return;
    }
    if (why != PathFor::NoVelocity && !orbit && error > kRuleA) {
        char line[200];
        char tried[48] = "";
        if (std::isfinite(orbitError))
            std::snprintf(tried, sizeof tried, "; as an orbit, %.3f", orbitError);
        std::snprintf(line, sizeof line,
                      "%s, and its path is no law within Rule A (off by %.3f of its travel%s)",
                      why == PathFor::AgeClock ? "the step reads the clock as the particle's age"
                                               : "the velocity step is not a scalar damping",
                      error, tried);
        motion_.why = line;
        return;
    }
    if (orbit) {
        // Every birth's speed, the corners' too.
        motion_.orbits.assign(born_.size(), 0.0);
        for (std::size_t birth = 0; birth < born_.size(); ++birth) {
            ParticlePath path;
            if (PathOf(birth, drawn, path))
                motion_.orbits[birth] = TurnOf(path);
        }
    }
    motion_.pathRead = true;
    motion_.pathError = error;
    motion_.drag = drag;
    motion_.gravity = g;
    motion_.exact = true;
    motion_.constantVelocity =
        drag == 0.0 && std::abs(g[0]) + std::abs(g[1]) + std::abs(g[2]) < kNoForce;
    motion_.classified = true;
}

} // namespace whiteout::flakes::corn_dag

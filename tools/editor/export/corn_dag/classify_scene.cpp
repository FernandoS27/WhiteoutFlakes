// What a calm reading left out of the step (`ClassifyOptions::calm`): its
// bounce off the ground (P3.6) and its turbulence's drift (P2.7).

#include "classifier.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::corn_dag {

namespace {

/// A hit that leaves the velocity this close to what it was is no bounce.
constexpr f64 kUnchanged = 1e-9;
/// One bounce for every particle and speed: each within this of the first.
constexpr f64 kSameBounce = 1e-4;
/// The most hits one particle is stepped into, for the one that kills it.
constexpr u32 kMostHits = 64;
/// A birth's draws through its drift: the seed crossed with this.
constexpr u64 kDriftSalt = 0xD71Full;

} // namespace

// The bounce (P3.6): a particle stepped into a ground plane halfway down
// its free step, against the free step itself; hits on one particle, its
// other fields kept (a bounce counter), until one kills it.
void LayerClassifier::ReadCollision() {
    MotionReading::Collision& collision = motion_.collision;
    if (!options_.calm || !evolve_ || !motion_.classified || born_.empty())
        return;
    for (const corn_read::DagNode& node : evolve_->program().nodes)
        collision.collides = collision.collides || node.name.rfind("scene.intersect", 0) == 0;
    if (!collision.collides)
        return;
    if (motion_.velocity.empty()) {
        collision.why = "the position moves by no velocity";
        return;
    }
    using V3 = std::array<f64, 3>;
    Rng rng(options_.seed);
    // One step at velocity v: the velocity and the drawn position after.
    const auto stepAt = [&](Fields& fields, const V3& velocity, std::optional<f64> ground,
                            V3& velocityOut, V3& placeOut) {
        fields["self.lifeRatio"] = Scalar(kQuarterLife);
        Value given;
        given.width = 3;
        for (int k = 0; k < 3; ++k)
            given.v[k] = velocity[k];
        fields[motion_.velocity] = given;
        Scene step = scene_;
        step.dt = kFrame;
        step.ground = ground;
        evolve_->Run(fields, step, rng);
        const auto velocityAfter = fields.find(motion_.velocity);
        const auto placeAfter = fields.find(motion_.position);
        if (velocityAfter == fields.end() || placeAfter == fields.end())
            return false;
        for (int k = 0; k < 3; ++k) {
            velocityOut[k] = velocityAfter->second.v[k];
            placeOut[k] = placeAfter->second.v[k];
        }
        return true;
    };
    // From f, the free step and the hit on a plane halfway down its first
    // ray (the drawn position may be an offset of where it starts); the
    // hit's kill.
    const auto hit = [&](Fields& fields, const V3& velocity, V3& free, V3& bounced, bool& killed) {
        Fields fall = fields;
        V3 place{};
        if (!stepAt(fall, velocity, std::nullopt, free, place) || evolve_->Killed() ||
            evolve_->Rays().empty())
            return false;
        const Evaluator::Ray ray = evolve_->Rays().front();
        if (!(ray.to[2] < ray.from[2]))
            return false;
        const bool ok = stepAt(fields, velocity, 0.5 * (ray.from[2] + ray.to[2]), bounced, place);
        killed = evolve_->Killed();
        return ok;
    };
    // Into the ground and along it, at two speeds.
    constexpr std::array<V3, 2> kInto{{{3.0, 1.0, -6.0}, {-1.0, 2.0, -12.0}}};
    bool first = true;
    for (std::size_t birth = 0; birth < std::min<std::size_t>(born_.size(), kFewBirths); ++birth)
        for (const V3& velocity : kInto) {
            Fields fields = born_[birth].fields;
            V3 free{}, bounced{};
            bool killed = false;
            if (!hit(fields, velocity, free, bounced, killed)) {
                collision.why = "its step casts no ray down";
                return;
            }
            // A hit that kills has no bounce to read.
            if (killed)
                continue;
            const f64 along = free[0] * free[0] + free[1] * free[1];
            const f64 friction = (bounced[0] * free[0] + bounced[1] * free[1]) / along;
            const f64 restitution = -bounced[2] / free[2];
            const f64 sideways =
                std::hypot(bounced[0] - friction * free[0], bounced[1] - friction * free[1]);
            if (std::abs(restitution + 1.0) < kUnchanged && std::abs(friction - 1.0) < kUnchanged) {
                collision.why = "its hit leaves the velocity as it was";
                return;
            }
            if (sideways > kProbeTolerance * std::sqrt(along) || restitution < 0.0 ||
                friction < 0.0) {
                collision.why = "its hit is not a bounce";
                return;
            }
            if (first) {
                collision.restitution = restitution;
                collision.friction = friction;
                first = false;
            } else if (std::abs(restitution - collision.restitution) > kSameBounce ||
                       std::abs(friction - collision.friction) > kSameBounce) {
                collision.why = "its bounce differs between particles or speeds";
                return;
            }
        }
    Fields fields = born_[0].fields;
    for (u32 i = 1; i <= kMostHits && collision.dieOn == 0; ++i) {
        V3 free{}, bounced{};
        bool killed = false;
        if (!hit(fields, kInto[0], free, bounced, killed))
            break;
        if (killed)
            collision.dieOn = i;
    }
    collision.read = true;
    if (motion_.calmed.find("turbulence") != std::string::npos)
        motion_.calmed = "its turbulence (P2.7)";
    else
        motion_.calmed.clear();
}

// The turbulence's drift (P2.7): what the field adds to the drawn
// position, each birth stepped at 30 Hz with the field and without it
// (the field's time is the effect's age, so births spread over 2 s).
void LayerClassifier::ReadDrift() {
    MotionReading::Drift& drift = motion_.drift;
    if (!options_.calm || !evolve_ || !motion_.classified || motion_.position.empty() ||
        motion_.calmed.find("turbulence") == std::string::npos)
        return;
    if (!reading_.lifetime.classified || reading_.lifetime.infinite) {
        drift.why = "it lives until killed";
        return;
    }
    constexpr u32 kRows = 32, kBirths = 64;
    constexpr f64 kSpan = 2.0;
    const std::size_t births = std::min<std::size_t>(kBirths, options_.seeds);
    std::vector<std::array<std::array<f64, 3>, kRows + 1>> drifts(births);
    std::vector<f64> lives(births, kAgelessLife);
    for (std::size_t i = 0; i < births; ++i) {
        Scene from = scene_;
        from.time = from.effectAge = kSpan * static_cast<f64>(i) / static_cast<f64>(births);
        Particle particle;
        Birth(model_, layer_, init_ ? &*init_ : nullptr, BirthRng(i), particle, from, handed_, i);
        const f64 life =
            std::isfinite(particle.life) && particle.life > 0.0 ? particle.life : kAgelessLife;
        lives[i] = life;
        const u32 substeps =
            std::max<u32>(1, static_cast<u32>(std::lround(life * kFramesPerSecond / kRows)));
        Fields calm = particle.fields, moved = particle.fields;
        Rng calmRng(options_.seed ^ (kDriftSalt + i)), movedRng = calmRng;
        for (u32 k = 0; k <= kRows; ++k)
            for (u32 substep = k == 0 ? substeps - 1 : 0; substep < substeps; ++substep) {
                const f64 lifeRatio =
                    (static_cast<f64>(k) - 1.0 + (substep + 1.0) / substeps) / kRows;
                Scene step = from;
                step.dt = k == 0 ? 0.0 : life / (kRows * substeps);
                step.time = step.effectAge = from.time + life * std::max(lifeRatio, 0.0);
                calm["self.lifeRatio"] = moved["self.lifeRatio"] = Scalar(std::max(lifeRatio, 0.0));
                evolve_->Run(calm, step, calmRng);
                step.turbulence = true;
                evolve_->Run(moved, step, movedRng);
                if (substep + 1 != substeps)
                    continue;
                const auto calmPlace = calm.find(motion_.position),
                           movedPlace = moved.find(motion_.position);
                if (calmPlace == calm.end() || movedPlace == moved.end()) {
                    drift.why = "its position is not stored";
                    return;
                }
                for (int c = 0; c < 3; ++c)
                    drifts[i][k][c] = movedPlace->second.v[c] - calmPlace->second.v[c];
            }
    }
    drift.at.resize(kRows + 1);
    drift.rms.assign(kRows + 1, 0.0);
    drift.rate.assign(kRows + 1, 0.0);
    for (u32 k = 0; k <= kRows; ++k) {
        drift.at[k] = static_cast<f64>(k) / kRows;
        for (std::size_t i = 0; i < births; ++i)
            for (int c = 0; c < 3; ++c) {
                drift.rms[k] += drifts[i][k][c] * drifts[i][k][c] / static_cast<f64>(births);
                if (k > 0) {
                    const f64 rate = (drifts[i][k][c] - drifts[i][k - 1][c]) * kRows / lives[i];
                    drift.rate[k] += rate * rate / static_cast<f64>(births);
                }
            }
        drift.rms[k] = std::sqrt(drift.rms[k]);
        drift.rate[k] = std::sqrt(drift.rate[k]);
    }
    drift.rate[0] = drift.rate.size() > 1 ? drift.rate[1] : 0.0;
    // Two births' mean correlation: (|Σd|² − Σ|d|²) over (n − 1)·Σ|d|².
    std::array<f64, 3> sum{};
    f64 squares = 0.0;
    for (std::size_t i = 0; i < births; ++i)
        for (int c = 0; c < 3; ++c) {
            sum[c] += drifts[i][kRows][c];
            squares += drifts[i][kRows][c] * drifts[i][kRows][c];
        }
    if (births > 1 && squares > 0.0)
        drift.correlation = (sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2] - squares) /
                            (static_cast<f64>(births - 1) * squares);
}

} // namespace whiteout::flakes::corn_dag

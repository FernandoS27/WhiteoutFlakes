// Records StarCraft II steps by Euler, set for its step (D§9.1, H6).

#include "euler_step.h"

#include "renderer/sc2/sc2_constants.h"
#include "renderer/sc2/sc2_element.h"

namespace whiteout::flakes::corn_fit {

f64 FloorLaunch(f64 drag, f64 life) {
    const f64 floor = renderer::sc2::kDragFloor;
    if (drag >= floor || life <= 0.0)
        return 1.0;
    // Under this drag a launch travels its time.
    constexpr f64 kLeastDrag = 1e-12;
    const auto travel = [](f64 k, f64 t) {
        return k > kLeastDrag ? (1.0 - std::exp(-k * t)) / k : t;
    };
    return 2.0 / (1.0 + travel(floor, life) / travel(drag, life));
}

std::string EulerCause(const m3::ParticleEmitter& p) {
    using F = m3::ParticleFlag;
    constexpr f32 kGate = renderer::sc2::kGpuMotionGate;
    if (m3::hasFlag(p.flags, F::Sort))
        return "it sorts";
    if (m3::hasFlag(p.flags, F::CollideTerrain))
        return "it bounces";
    if (m3::hasFlag(p.flags, F::SpawnTrailingParticles))
        return "it lays a trail";
    if (p.noiseAmplitude >= kGate)
        return "it is noisy";
    if (m3::hasFlag(p.flags, F::ModelParticles | F::RequiresGpuSim) ||
        p.instanceType == m3::ParticleInstanceType::TerrainOriented ||
        p.instanceType == m3::ParticleInstanceType::TerrainDirOriented ||
        (p.localForcesFallback | p.worldForcesFallback) != 0 || p.windMultiplier >= kGate ||
        p.killRadius >= kGate)
        return "its kind";
    return {};
}

namespace {

/// A drag this small or less is none: the exact law is the one without drag.
constexpr f64 kNoDrag = 1e-9;

/// How far a particle launched at @p v (along, up) strays when StarCraft II
/// steps it by Euler (`StepEuler`) every @p h under drag @p k and gravity
/// @p g from the exact law (@p k0, @p g0) over @p life: the most it is off,
/// as a share of the farthest the exact one goes; negative when it stays.
f64 EulerMiss(f64 k0, f64 g0, f64 k, f64 g, std::array<f64, 2> v, f64 life, f64 h) {
    // A step this far past the life is still within it; a particle that
    // reaches no farther than `kNoReach` stays.
    constexpr f64 kTimeSlack = 1e-9;
    constexpr f64 kNoReach = 1e-6;
    std::array<f64, 2> at{0.0, 0.0};
    f64 off = 0.0, reach = 0.0;
    const std::array<f64, 2> v0 = v;
    for (f64 t = h; t <= life + kTimeSlack; t += h) {
        // Over-damped, the step cancels the whole velocity (the binary's).
        const f64 drag = k * h >= 1.0 ? 1.0 / h : k;
        v[0] -= drag * v[0] * h;
        v[1] += (g - drag * v[1]) * h;
        at[0] += v[0] * h;
        at[1] += v[1] * h;
        const f64 travel = k0 > kNoDrag ? (1.0 - std::exp(-k0 * t)) / k0 : t;
        const f64 fall = k0 > kNoDrag ? g0 * (t - travel) / k0 : 0.5 * g0 * t * t;
        const f64 x = v0[0] * travel, z = v0[1] * travel + fall;
        off = std::max(off, std::hypot(at[0] - x, at[1] - z));
        reach = std::max(reach, std::hypot(x, z));
    }
    return reach > kNoReach ? off / reach : -1.0;
}

/// @p record's mean Euler error at 60, 30 and 15 Hz with its drag and gravity
/// set for @p step, against its law (@p k0, @p g0): over launches up, level
/// and down at its low and high speed, each for its short and long life (ten
/// seconds at most).
std::array<f64, 3> EulerErrors(const m3::ParticleEmitter& record, f64 k0, f64 g0, f64 step) {
    const f64 decay = step > 0.0 && k0 > kNoDrag ? 1.0 - std::exp(-k0 * step) : 0.0;
    const f64 k = decay > 0.0 ? decay / step : k0;
    const f64 g = decay > 0.0 ? g0 * decay / (k0 * step) : g0;
    const f64 lo = record.initialSpeed.initValue;
    const bool spread =
        m3::hasFlag(record.additionalFlags, m3::ParticleAdditionalFlag::EmitSpeedRandomize);
    const f64 hi = spread ? record.initialSpeedRandom.initValue : lo;
    constexpr f64 kLongest = 10.0;
    const f64 shortLife = std::min<f64>(record.lifetime.initValue, kLongest);
    const f64 longLife =
        m3::hasFlag(record.additionalFlags, m3::ParticleAdditionalFlag::LifespanRandomize)
            ? std::min<f64>(record.lifetimeRandom.initValue, kLongest)
            : shortLife;
    std::array<f64, 3> out{};
    const std::array<f64, 3> hz{60.0, 30.0, 15.0};
    for (std::size_t rateIndex = 0; rateIndex < hz.size(); ++rateIndex) {
        f64 sum = 0.0;
        int n = 0;
        for (const f64 speed : {lo, hi})
            for (const std::array<f64, 2> v :
                 {std::array<f64, 2>{0.0, speed}, {speed, 0.0}, {0.0, -speed}})
                for (const f64 life : {shortLife, longLife})
                    if (const f64 e = EulerMiss(k0, g0, k, g, v, life, 1.0 / hz[rateIndex]);
                        e >= 0.0) {
                        sum += e;
                        ++n;
                    }
        out[rateIndex] = n > 0 ? sum / n : 0.0;
    }
    return out;
}

} // namespace

LayerFit::Euler MeetEuler(cross::Sc2ParticleSpec& spec) {
    m3::ParticleEmitter& record = spec.record;
    LayerFit::Euler out;
    if (EulerCause(record).empty())
        return out;
    out.on = true;
    out.drag = record.drag;
    out.gravity = record.gravity;
    const bool spread =
        m3::hasFlag(record.additionalFlags, m3::ParticleAdditionalFlag::LifespanRandomize);
    const f64 life = 0.5 * (record.lifetime.initValue +
                            (spread ? record.lifetimeRandom.initValue : record.lifetime.initValue));
    if (const f64 launch = FloorLaunch(record.drag, life); launch != 1.0) {
        record.initialSpeed.initValue = static_cast<f32>(record.initialSpeed.initValue / launch);
        record.initialSpeedRandom.initValue =
            static_cast<f32>(record.initialSpeedRandom.initValue / launch);
    }
    out.speed = record.initialSpeed.initValue;
    out.speedRandom = record.initialSpeedRandom.initValue;
    const f64 k0 = record.drag, g0 = record.gravity;
    out.before = EulerErrors(record, k0, g0, 0.0);
    out.after = out.before;
    // A record of no more drag than this is not set for a step.
    constexpr f64 kDragToStep = 1e-6;
    if (k0 <= kDragToStep)
        return out;
    // Log-spaced from 1/60 to 1/10 s; the first that does best.
    constexpr int kSteps = 40;
    // The shortest step's rate, the longest step over the shortest, and what
    // a later step must do better by.
    constexpr f64 kShortestHz = 60.0;
    constexpr f64 kStepRange = 6.0;
    constexpr f64 kBetterBy = 1e-9;
    f64 best = std::max(out.before[0], out.before[1]);
    for (int i = 0; i <= kSteps; ++i) {
        const f64 step = std::pow(kStepRange, static_cast<f64>(i) / kSteps) / kShortestHz;
        const std::array<f64, 3> errors = EulerErrors(record, k0, g0, step);
        if (std::max(errors[0], errors[1]) < best - kBetterBy) {
            best = std::max(errors[0], errors[1]);
            out.step = step;
            out.after = errors;
        }
    }
    if (out.step > 0.0) {
        const f64 decay = 1.0 - std::exp(-k0 * out.step);
        record.drag = static_cast<f32>(decay / out.step);
        record.gravity = static_cast<f32>(g0 * decay / (k0 * out.step));
    }
    return out;
}

} // namespace whiteout::flakes::corn_fit

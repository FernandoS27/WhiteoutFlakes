#pragma once

// A layer's birth places as StarCraft II emitter shapes (D§8.2).

#include "fit_common.h"

#include <cstdlib>

namespace whiteout::flakes::corn_fit {

/// One record's share of a layer's births: its shape, where it sits from the
/// layer's centre, and its weight.
struct Shell {
    m3::EmitterShape shape = m3::EmitterShape::Point;
    bool cutout = false;
    f32 inner = 0.0f;
    f32 outer = 0.0f;
    std::array<f32, 3> dims{};
    std::array<f32, 3> innerDims{};
    std::array<f64, 3> at{};
    f64 weight = 1.0;
};

/// A layer's birth positions as StarCraft II shapes (`sc2_kernels_spawn.cpp`)
/// around a centre the record is moved to.
struct ShapePlan {
    std::vector<Shell> shells;
    std::array<f64, 3> centre{};
    f64 ks = 0.0; ///< The law's KS distance; 0 when exact.
    std::string why;
};

/// A radius law over [r0, r1] (its CDF) as @p k shells each uniform in r,
/// StarCraft II's law, the outermost ending at r1 so that no particle leaves
/// the source's support: the breakpoints searched for the smallest KS
/// distance. Each shell is {lo, hi, weight}.
template <class Cdf>
std::pair<std::vector<std::array<f64, 3>>, f64> SplitRadius(f64 r0, f64 r1, u32 k, Cdf F) {
    constexpr int kGrid = 200;
    const int steps = k <= 2 ? 60 : 30;
    std::array<f64, kGrid + 1> grid{}, cdf{};
    for (int g = 0; g <= kGrid; ++g) {
        grid[g] = r0 + (r1 - r0) * g / kGrid;
        cdf[g] = std::clamp(F(grid[g]), 0.0, 1.0);
    }
    const auto score = [&](const std::vector<std::array<f64, 3>>& shells) {
        f64 worst = 0.0;
        for (int g = 0; g <= kGrid; ++g) {
            f64 G = 0.0;
            for (const auto& sh : shells)
                G += sh[2] *
                     std::clamp((grid[g] - sh[0]) / std::max(sh[1] - sh[0], 1e-12), 0.0, 1.0);
            worst = std::max(worst, std::abs(cdf[g] - G));
        }
        return worst;
    };
    const auto at = [&](int i) { return r0 + (r1 - r0) * i / steps; };
    const auto mass = [&](f64 r) { return std::clamp(F(r), 0.0, 1.0); };
    std::pair<std::vector<std::array<f64, 3>>, f64> best{{}, 2.0};
    const auto keep = [&](std::vector<std::array<f64, 3>> shells) {
        const f64 f = score(shells);
        if (f < best.second)
            best = {std::move(shells), f};
    };
    // The first shell from i takes the mass below it too.
    for (int i = 0; i < steps; ++i) {
        if (k == 1) {
            keep({{at(i), r1, 1.0}});
            continue;
        }
        for (int j = i + 1; j < steps; ++j) {
            if (k == 2) {
                keep({{at(i), at(j), mass(at(j))}, {at(j), r1, 1.0 - mass(at(j))}});
                continue;
            }
            for (int l = j + 1; l < steps; ++l)
                keep({{at(i), at(j), mass(at(j))},
                      {at(j), at(l), mass(at(l)) - mass(at(j))},
                      {at(l), r1, 1.0 - mass(at(l))}});
        }
    }
    return best;
}

/// The layer's birth positions as shapes: a point at its place, or the one
/// shape sampler the position is linear in (`MotionReading::birthShape`),
/// scaled and turned as the shape's symmetry allows, and moved. The laws are
/// cornflakes' (`cbem_dispatchers.cpp`): a surface sphere or cylinder is
/// exact (a hollow round shape draws its radius from [inner, outer], so inner
/// = outer); a volume's radius is shells held inside the source's radius; a
/// box surface picks its face pair by area where StarCraft II picks each axis
/// a third of the time, so faces join the shell where its share is short. As
/// few records as pass Rule B for @p seen particles.
ShapePlan FitShape(const corn_read::Layer& layer, const corn_dag::MotionReading& motion, f64 seen);

/// Where no law fits the births (a shape off StarCraft II's, or a position
/// that draws more than its shape): the box they fill, a volume, its KS the
/// worst axis's against a uniform over it. The corners' births reach the
/// extents; the sampled ones are the distribution.
ShapePlan BoxOfBirths(const corn_dag::MotionReading& motion);

/// An orbit's bones (F8, D§12.2): as few speeds as keep every particle within
/// a twelfth of a turn of its bone over @p life, each a bone at its group's
/// middle speed and the share of the sampled births it takes. Greedy over
/// the speeds sorted, the corners' too, so the ends are held.
struct Spin {
    f64 speed = 0.0; ///< radians a second
    f64 weight = 1.0;
    f64 drift = 0.0; ///< the most a particle of it turns off its bone, radians
};

std::vector<Spin> OrbitSpins(const corn_dag::MotionReading& motion, f64 life);

/// An orbit's births as its spinning bone has them: each turned about z by
/// an angle of its own, spread evenly round (a golden-ratio sequence), its
/// velocity with it.
corn_dag::MotionReading RoundTheRing(corn_dag::MotionReading m);

/// The ring an orbit's births fill about the effect's z: an upright cylinder
/// round its axis, its radius law in shells uniform in r as few as pass Rule
/// B for @p seen particles, its height the births' span.
ShapePlan RingOfBirths(const corn_dag::MotionReading& motion, f64 seen);

/// The arc an orbit's sampled births begin within about the effect's z,
/// radians: the full turn less the widest gap between their angles.
f64 BirthArc(const corn_dag::MotionReading& motion);

/// @p m with its birth positions and/or velocities turned −90° about z.
/// Twice over: a field the source draws in the world's axes is first brought
/// into the effect's frame, which is the world's turned +90° (right while the
/// host itself does not turn); then every field into the record's axes, which
/// are the effect's in StarCraft II's basis (+X forward becomes −Y), the turn
/// the export gives the model.
corn_dag::MotionReading TurnedBack(corn_dag::MotionReading m, bool positions, bool velocities);

} // namespace whiteout::flakes::corn_fit

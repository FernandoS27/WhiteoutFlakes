#include "corn_fit.h"
#include "wc3_to_sc2_export.h"

#include "io/slk.h"
#include "renderer/corn_effects/corn_guide.h"
#include "renderer/sc2/sc2_constants.h"
#include "renderer/sc2/sc2_element.h"

#include <whiteout/models/wem/anim/pose.h>
#include <whiteout/models/wem/anim/track_read.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <set>
#include <span>
#include <thread>
#include <tuple>

namespace whiteout::flakes::corn_fit {

namespace cross = ::whiteout::models::cross;
namespace m3 = ::whiteout::m3;
namespace wem = ::whiteout::models::wem;
using corn_dag::Form;
using corn_dag::Lanes;

namespace {

constexpr f64 kDegToRad = std::numbers::pi / 180.0;
/// Below this a mid time collapses a random set onto its end (the kernels'
/// 0.996); a fitted mid time stays under it.
constexpr f64 kMidTimeCap = 0.99;

/// Rule B's critical KS distance (α = 0.05) for @p n particles seen, against
/// an exact law; with @p sampled, against the reader's births, a sample too.
f64 Critical(f64 n, f64 sampled = 0.0) {
    n = std::max(1.0, n);
    return sampled > 0.0 ? 1.358 * std::sqrt((n + sampled) / (n * sampled)) : 1.358 / std::sqrt(n);
}

/// The one-sample KS distance of @p v against the CDF @p cdf.
template <class Cdf>
f64 KsAgainst(std::vector<f64> v, Cdf cdf) {
    std::sort(v.begin(), v.end());
    f64 d = 0.0;
    const f64 n = static_cast<f64>(v.size());
    for (std::size_t i = 0; i < v.size(); ++i) {
        const f64 f = std::clamp(cdf(v[i]), 0.0, 1.0);
        d = std::max({d, f - static_cast<f64>(i) / n, static_cast<f64>(i + 1) / n - f});
    }
    return d;
}

/// @p v against a uniform draw over [lo, hi]; 0 for a constant.
f64 KsUniform(const std::vector<f64>& v, f64 lo, f64 hi) {
    if (v.empty() || !(hi - lo > 1e-9 * std::max({1.0, std::abs(lo), std::abs(hi)})))
        return 0.0;
    return KsAgainst(v, [&](f64 x) { return (x - lo) / (hi - lo); });
}

/// The uniform closest to @p v in W2, its mean ± √3σ (D§10.5), kept within
/// the extremes [lo, hi]: the mean is what a law's mean path follows.
std::pair<f64, f64> W2Uniform(const std::vector<f64>& v, f64 lo, f64 hi) {
    if (v.empty())
        return {lo, hi};
    f64 mu = 0.0, square = 0.0;
    for (const f64 x : v) {
        mu += x / static_cast<f64>(v.size());
        square += x * x / static_cast<f64>(v.size());
    }
    const f64 half = std::sqrt(3.0 * std::max(0.0, square - mu * mu));
    return {std::clamp(mu - half, lo, hi), std::clamp(mu + half, lo, hi)};
}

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
ShapePlan FitShape(const corn_read::Layer& layer, const corn_dag::MotionReading& motion, f64 seen) {
    ShapePlan out;
    const corn_dag::StreamReading& at = motion.birthPosition;
    if (at.form == Form::Constant) {
        out.centre = {at.lo[0], at.lo[1], at.lo[2]};
        out.shells.emplace_back();
        return out;
    }
    const corn_dag::MotionReading::ShapeMap& map = motion.birthShape;
    if (!map.linear) {
        out.why = map.why.empty() ? at.why : map.why;
        return out;
    }
    const corn_read::Shape& s = layer.FindSampler(map.sampler)->shape;
    // What the sampler's axes became: a sphere may turn any way, a cylinder
    // about its own axis, a box onto its axes; each scaled.
    f64 largest = 0.0;
    for (const auto& row : map.a)
        for (const f64 v : row)
            largest = std::max(largest, std::abs(v));
    const f64 tol = 1e-6 * (1.0 + largest);
    const auto column = [&](int c) {
        return std::array<f64, 3>{map.a[0][c], map.a[1][c], map.a[2][c]};
    };
    const auto dot = [](const std::array<f64, 3>& x, const std::array<f64, 3>& y) {
        return x[0] * y[0] + x[1] * y[1] + x[2] * y[2];
    };
    const auto same = [](f64 x, f64 y) {
        return std::abs(x - y) <= 1e-6 * std::max({1.0, std::abs(x), std::abs(y)});
    };
    // Columns @p from..@p to orthogonal and of one length @p k.
    const auto turnedAndScaled = [&](int from, int to, f64& k) {
        k = std::sqrt(dot(column(from), column(from)));
        for (int i = from; i <= to; ++i) {
            if (!same(std::sqrt(dot(column(i), column(i))), k))
                return false;
            for (int j = i + 1; j <= to; ++j)
                if (std::abs(dot(column(i), column(j))) > tol * (1.0 + k * k))
                    return false;
        }
        return true;
    };
    out.centre = map.c;
    const bool volume = s.dimensionality == corn_read::Dimensionality::Volume;
    const f64 critical = Critical(seen);
    // A map scaled per particle by a draw: the radius is the shape's times
    // the scale, a sample of the reader's births.
    const std::vector<f64>& scales = map.scales;
    const std::size_t sampled = std::min(motion.seeded, scales.size());
    f64 sLo = 1.0, sHi = 1.0;
    if (!scales.empty()) {
        sLo = *std::min_element(scales.begin(), scales.end());
        sHi = *std::max_element(scales.begin(), scales.end());
    }
    // A round shape's radius over [r0, r1]: @p F its law in a volume.
    const auto round = [&](Shell base, f64 r0, f64 r1, f64 dims, auto F) {
        base.cutout = true;
        // Either shell, by its area, when an inner one is set (trap 6).
        const f64 w1 = std::pow(r1, dims - 1.0);
        const f64 w0 = r0 > 0.0 ? std::pow(r0, dims - 1.0) : 0.0;
        if (!volume && scales.empty()) {
            for (const auto& [r, w] : {std::pair{r1, w1}, std::pair{r0, w0}})
                if (w > 0.0) {
                    Shell sh = base;
                    sh.inner = sh.outer = static_cast<f32>(r);
                    sh.weight = w / (w0 + w1);
                    out.shells.push_back(sh);
                }
            return;
        }
        // The radius at the first birth's scale, then over every birth's.
        const auto unit = [&](f64 r) {
            if (volume)
                return r <= r0 ? 0.0 : r >= r1 ? 1.0 : F(r);
            return (r >= r1 ? w1 : 0.0) / (w0 + w1) + (r0 > 0.0 && r >= r0 ? w0 : 0.0) / (w0 + w1);
        };
        const auto law = [&](f64 r) {
            if (scales.empty())
                return unit(r);
            f64 sum = 0.0;
            for (std::size_t i = 0; i < sampled; ++i)
                sum += scales[i] > 0.0 ? unit(r / scales[i]) : 1.0;
            return sum / static_cast<f64>(std::max<std::size_t>(1, sampled));
        };
        const f64 lo = r0 * sLo, hi = r1 * sHi;
        const f64 limit = scales.empty() ? critical : Critical(seen, static_cast<f64>(sampled));
        auto split = SplitRadius(lo, hi, 1, law);
        for (u32 k = 2; k <= 3 && split.second > limit; ++k)
            split = SplitRadius(lo, hi, k, law);
        out.ks = split.second;
        for (const auto& [from, to, w] : split.first) {
            Shell sh = base;
            sh.inner = static_cast<f32>(from);
            sh.outer = static_cast<f32>(to);
            sh.weight = w;
            out.shells.push_back(sh);
        }
    };
    switch (s.type) {
    case corn_read::ShapeType::Sphere:
    case corn_read::ShapeType::ComplexEllipsoid: {
        if (s.hemisphere && s.type == corn_read::ShapeType::ComplexEllipsoid) {
            out.why = "a hemisphere (a dome mesh, P4.3)";
            return out;
        }
        f64 k = 0.0;
        if (!turnedAndScaled(0, 2, k)) {
            out.why = "an ellipsoid";
            return out;
        }
        Shell base;
        base.shape = m3::EmitterShape::Sphere;
        const f64 r0 = std::min(s.innerRadius, s.radius) * k,
                  r1 = std::max(s.innerRadius, s.radius) * k;
        round(base, r0, r1, 3.0,
              [&](f64 r) { return (r * r * r - r0 * r0 * r0) / (r1 * r1 * r1 - r0 * r0 * r0); });
        break;
    }
    case corn_read::ShapeType::Cylinder: {
        f64 k = 0.0;
        const bool upright = std::abs(map.a[0][2]) <= tol && std::abs(map.a[1][2]) <= tol &&
                             std::abs(map.a[2][0]) <= tol && std::abs(map.a[2][1]) <= tol;
        if (!upright) {
            out.why = "the shape is turned off the vertical";
            return out;
        }
        if (!turnedAndScaled(0, 1, k)) {
            out.why = "an elliptic cylinder";
            return out;
        }
        if (!scales.empty() && s.height != 0.0f && map.a[2][2] != 0.0) {
            out.why = "a cylinder scaled by a draw (its height with its radius)";
            return out;
        }
        Shell base;
        base.shape = m3::EmitterShape::Cylinder;
        base.dims = {0.0f, 0.0f, static_cast<f32>(s.height * std::abs(map.a[2][2]))};
        // cornflakes: r = u^e (r1 − r0) + r0, e = (r0/r1 + 1) / 2.
        const f64 r0 = s.innerRadius * k, r1 = s.radius * k;
        const f64 e = 0.5 * ((r1 > 0.0 ? r0 / r1 : 0.0) + 1.0);
        round(base, r0, r1, 2.0, [&](f64 r) { return std::pow((r - r0) / (r1 - r0), 1.0 / e); });
        break;
    }
    case corn_read::ShapeType::Box: {
        if (!scales.empty()) {
            out.why = "a box scaled by a draw";
            return out;
        }
        // Each axis onto one axis: a scaled signed permutation. The
        // dimensions are the box's full size.
        Shell sh;
        sh.shape = m3::EmitterShape::Box;
        std::array<int, 3> rows{}, columns{};
        std::array<int, 3> from{};
        for (std::size_t r = 0; r < 3; ++r)
            for (std::size_t c = 0; c < 3; ++c)
                if (std::abs(map.a[r][c]) > tol) {
                    ++rows[r];
                    ++columns[c];
                    from[r] = static_cast<int>(c);
                    sh.dims[r] = static_cast<f32>(s.box[c] * std::abs(map.a[r][c]));
                }
        for (std::size_t i = 0; i < 3; ++i)
            if (rows[i] > 1 || columns[i] > 1) {
                out.why = "the shape is turned off its axes";
                return out;
            }
        if (volume) {
            out.shells.push_back(sh);
            break;
        }
        // The surface: a shell a hair thick, either face of an axis picked a
        // third of the time; the face pairs whose area asks for more join it
        // as faces of their own.
        std::array<f64, 3> share{};
        const f64 total = f64(sh.dims[1]) * sh.dims[2] + f64(sh.dims[2]) * sh.dims[0] +
                          f64(sh.dims[0]) * sh.dims[1];
        if (!(total > 0.0)) {
            out.shells.push_back(sh);
            break;
        }
        for (int r = 0; r < 3; ++r)
            share[r] = f64(sh.dims[(r + 1) % 3]) * sh.dims[(r + 2) % 3] / total;
        Shell shell = sh;
        for (std::size_t i = 0; i < 3; ++i)
            shell.innerDims[i] = shell.dims[i] * 0.9999f;
        shell.cutout = true;
        // One record: each coordinate's law is the face pair's share at its
        // ends and a uniform between, so the distance is half the share's.
        f64 ks = 0.0;
        for (const f64 p : share)
            ks = std::max(ks, 0.5 * std::abs(p - 1.0 / 3.0));
        if (ks <= critical) {
            out.ks = ks;
            out.shells.push_back(shell);
            break;
        }
        const f64 least = std::min({share[0], share[1], share[2]});
        shell.weight = 3.0 * least;
        if (shell.weight > 0.0)
            out.shells.push_back(shell);
        for (int r = 0; r < 3; ++r) {
            const f64 extra = share[r] - least;
            if (extra <= 1e-9)
                continue;
            for (const f64 side : {-0.5, 0.5}) {
                Shell face = sh;
                face.dims[r] = 0.0f;
                face.at[r] = side * sh.dims[r];
                face.weight = 0.5 * extra;
                out.shells.push_back(face);
            }
        }
        break;
    }
    default:
        out.why = "a shape StarCraft II has no law for";
        return out;
    }
    // The heaviest first: it takes the clip's first particle.
    std::stable_sort(out.shells.begin(), out.shells.end(),
                     [](const Shell& x, const Shell& y) { return x.weight > y.weight; });
    return out;
}

/// Where no law fits the births (a shape off StarCraft II's, or a position
/// that draws more than its shape): the box they fill, a volume, its KS the
/// worst axis's against a uniform over it. The corners' births reach the
/// extents; the sampled ones are the distribution.
ShapePlan BoxOfBirths(const corn_dag::MotionReading& motion) {
    ShapePlan out;
    const std::vector<std::array<f64, 3>>& P = motion.birthPoints;
    if (P.empty()) {
        out.why = "no births";
        return out;
    }
    std::array<f64, 3> lo{1e300, 1e300, 1e300}, hi{-1e300, -1e300, -1e300};
    for (const auto& p : P)
        for (std::size_t k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], p[k]);
            hi[k] = std::max(hi[k], p[k]);
        }
    Shell sh;
    sh.shape = m3::EmitterShape::Box;
    for (std::size_t k = 0; k < 3; ++k) {
        out.centre[k] = 0.5 * (lo[k] + hi[k]);
        sh.dims[k] = static_cast<f32>(hi[k] - lo[k]);
    }
    const std::size_t seeded = std::min(motion.seeded, P.size());
    for (std::size_t k = 0; k < 3; ++k) {
        if (!(hi[k] > lo[k]))
            continue;
        std::vector<f64> v;
        for (std::size_t i = 0; i < seeded; ++i)
            v.push_back(P[i][k]);
        out.ks = std::max(out.ks, KsUniform(v, lo[k], hi[k]));
    }
    if (sh.dims[0] <= 0.0f && sh.dims[1] <= 0.0f && sh.dims[2] <= 0.0f)
        sh.shape = m3::EmitterShape::Point;
    out.shells.push_back(sh);
    return out;
}

/// An orbit's bones (F8, D§12.2): as few speeds as keep every particle within
/// a twelfth of a turn of its bone over @p life, each a bone at its group's
/// middle speed and the share of the sampled births it takes. Greedy over
/// the speeds sorted, the corners' too, so the ends are held.
struct Spin {
    f64 speed = 0.0; ///< radians a second
    f64 weight = 1.0;
    f64 drift = 0.0; ///< the most a particle of it turns off its bone, radians
};
std::vector<Spin> OrbitSpins(const corn_dag::MotionReading& motion, f64 life) {
    std::vector<f64> all = motion.orbits;
    std::sort(all.begin(), all.end());
    const f64 width = 2.0 * (2.0 * std::numbers::pi / 12.0) / std::max(life, 1e-3);
    std::vector<Spin> out;
    const std::size_t seeded = std::min(motion.seeded, motion.orbits.size());
    for (std::size_t i = 0; i < all.size();) {
        std::size_t j = i;
        while (j + 1 < all.size() && all[j + 1] - all[i] <= width)
            ++j;
        Spin s;
        s.speed = 0.5 * (all[i] + all[j]);
        s.drift = 0.5 * (all[j] - all[i]) * life;
        std::size_t in = 0;
        for (std::size_t k = 0; k < seeded; ++k)
            in += motion.orbits[k] >= all[i] && motion.orbits[k] <= all[j] ? 1 : 0;
        s.weight = seeded > 0 ? static_cast<f64>(in) / static_cast<f64>(seeded) : 1.0;
        if (s.weight > 0.0 || out.empty())
            out.push_back(s);
        i = j + 1;
    }
    return out;
}

/// An orbit's births as its spinning bone has them: each turned about z by
/// an angle of its own, spread evenly round (a golden-ratio sequence), its
/// velocity with it.
corn_dag::MotionReading RoundTheRing(corn_dag::MotionReading m) {
    constexpr f64 kGolden = 0.6180339887498949;
    for (std::size_t i = 0; i < m.birthPoints.size(); ++i) {
        const f64 a = 2.0 * std::numbers::pi * std::fmod(static_cast<f64>(i) * kGolden, 1.0);
        const f64 c = std::cos(a), s = std::sin(a);
        for (auto* v : {&m.birthPoints[i], i < m.birthVelocities.size() ? &m.birthVelocities[i] : nullptr})
            if (v != nullptr) {
                const f64 x = (*v)[0];
                (*v)[0] = c * x - s * (*v)[1];
                (*v)[1] = s * x + c * (*v)[1];
            }
    }
    return m;
}

/// The ring an orbit's births fill about the effect's z: an upright cylinder
/// round its axis, its radius law in shells uniform in r as few as pass Rule
/// B for @p seen particles, its height the births' span.
ShapePlan RingOfBirths(const corn_dag::MotionReading& motion, f64 seen) {
    ShapePlan out;
    const std::vector<std::array<f64, 3>>& P = motion.birthPoints;
    if (P.empty()) {
        out.why = "no births";
        return out;
    }
    f64 r0 = 1e300, r1 = 0.0, z0 = 1e300, z1 = -1e300;
    std::vector<f64> radii;
    const std::size_t seeded = std::min(motion.seeded, P.size());
    for (std::size_t i = 0; i < P.size(); ++i) {
        const f64 r = std::hypot(P[i][0], P[i][1]);
        r0 = std::min(r0, r);
        r1 = std::max(r1, r);
        z0 = std::min(z0, P[i][2]);
        z1 = std::max(z1, P[i][2]);
        if (i < seeded)
            radii.push_back(r);
    }
    std::sort(radii.begin(), radii.end());
    const auto law = [&](f64 r) {
        return static_cast<f64>(std::upper_bound(radii.begin(), radii.end(), r) - radii.begin()) /
               static_cast<f64>(std::max<std::size_t>(1, radii.size()));
    };
    Shell base;
    base.shape = m3::EmitterShape::Cylinder;
    base.cutout = true;
    base.dims = {0.0f, 0.0f, static_cast<f32>(z1 - z0)};
    const f64 limit = Critical(seen, static_cast<f64>(radii.size()));
    auto split = SplitRadius(r0, r1, 1, law);
    for (u32 k = 2; k <= 3 && split.second > limit; ++k)
        split = SplitRadius(r0, r1, k, law);
    out.ks = split.second;
    out.centre = {0.0, 0.0, 0.5 * (z0 + z1)};
    for (const auto& [from, to, w] : split.first) {
        Shell sh = base;
        sh.inner = static_cast<f32>(from);
        sh.outer = static_cast<f32>(to);
        sh.weight = w;
        out.shells.push_back(sh);
    }
    std::stable_sort(out.shells.begin(), out.shells.end(),
                     [](const Shell& x, const Shell& y) { return x.weight > y.weight; });
    return out;
}

/// The arc an orbit's sampled births begin within about the effect's z,
/// radians: the full turn less the widest gap between their angles.
f64 BirthArc(const corn_dag::MotionReading& motion) {
    std::vector<f64> angles;
    for (std::size_t i = 0; i < std::min(motion.seeded, motion.birthPoints.size()); ++i)
        angles.push_back(std::atan2(motion.birthPoints[i][1], motion.birthPoints[i][0]));
    if (angles.size() < 2)
        return 0.0;
    std::sort(angles.begin(), angles.end());
    f64 gap = angles.front() + 2.0 * std::numbers::pi - angles.back();
    for (std::size_t i = 1; i < angles.size(); ++i)
        gap = std::max(gap, angles[i] - angles[i - 1]);
    return 2.0 * std::numbers::pi - gap;
}

/// @p m with its birth positions and/or velocities turned −90° about z.
/// Twice over: a field the source draws in the world's axes is first brought
/// into the effect's frame, which is the world's turned +90° (right while the
/// host itself does not turn); then every field into the record's axes, which
/// are the effect's in StarCraft II's basis (+X forward becomes −Y), the turn
/// the export gives the model.
corn_dag::MotionReading TurnedBack(corn_dag::MotionReading m, bool positions, bool velocities) {
    const auto turn = [](auto& v) {
        const f64 x = v[0];
        v[0] = v[1];
        v[1] = -x;
    };
    if (positions) {
        for (auto& p : m.birthPoints)
            turn(p);
        turn(m.birthShape.c);
        std::swap(m.birthShape.a[0], m.birthShape.a[1]);
        for (f64& x : m.birthShape.a[1])
            x = -x;
        turn(m.birthPosition.lo);
        turn(m.birthPosition.hi);
    }
    if (velocities) {
        for (auto& v : m.birthVelocities)
            turn(v);
        turn(m.birthVelocity.lo);
        turn(m.birthVelocity.hi);
    }
    return m;
}

/// A drag or an acceleration that differs between particles as StarCraft
/// II's random mass (D§9.2): with mass m a particle decays at drag / m and
/// settles at gravity · m / drag, so its acceleration is the gravity alone.
/// A drag per particle under one acceleration is then m = k̄ / k; an
/// acceleration per particle under one drag keeps its terminal speed with
/// m = g / ḡ, its decay off by the same factor. The mass is uniform.
struct MassPlan {
    f64 drag = 0.0, gravity = 0.0, ks = 0.0;
    /// The mass as 1–3 uniform pieces {lo, hi, weight}, a record each, as
    /// few as pass Rule B.
    std::vector<std::array<f64, 3>> pieces;
    std::string why;
    /// Carried with a loss: what the plan misses (the ledger's line).
    std::string miss;
};

MassPlan FitMass(const corn_dag::MotionReading& motion, f64 seen, f64 life) {
    MassPlan out;
    const std::vector<f64>& k = motion.drags;
    std::vector<f64> g;
    for (const auto& a : motion.accelerations)
        g.push_back(a[2]);
    const auto spread = [](const std::vector<f64>& v, f64& mean) {
        f64 lo = 1e300, hi = -1e300;
        mean = 0.0;
        for (const f64 x : v) {
            lo = std::min(lo, x);
            hi = std::max(hi, x);
            mean += x / static_cast<f64>(v.size());
        }
        return hi - lo > 1e-6 * std::max({1.0, std::abs(lo), std::abs(hi)});
    };
    f64 kMean = 0.0, gMean = 0.0;
    const bool kVaries = spread(k, kMean), gVaries = spread(g, gMean);
    std::vector<f64> mass;
    // What a random mass cannot draw crosses at the mean drag and
    // acceleration (D§9.2: about 22% of the speed).
    const auto atMean = [&](std::string what) {
        out.drag = kMean;
        out.gravity = gMean;
        out.pieces = {{1.0, 1.0, 1.0}};
        out.miss = std::move(what) + ": the mean";
        return out;
    };
    if (kVaries && gVaries)
        return atMean("the drag and the acceleration both differ between particles");
    if (kVaries) {
        for (const f64 x : k) {
            if (!(x > 0.0))
                return atMean("a drag that is 0 for some particles");
            mass.push_back(kMean / x);
        }
        out.drag = kMean;
        out.gravity = gMean;
    } else {
        if (!(kMean > 0.0))
            return atMean("an acceleration per particle without drag (two records, D§9.2)");
        for (const f64 x : g) {
            if (!(x * gMean > 0.0))
                return atMean("an acceleration per particle that changes sign");
            mass.push_back(x / gMean);
        }
        out.drag = kMean;
        out.gravity = gMean;
        // The decay is the mass's too. Each particle's mean velocity over the
        // mean life, the source's law against the record's, is a value per
        // particle, not a draw: Rule A, within τ of the fastest.
        const auto mean = [&](f64 v0, f64 vInf, f64 decay) {
            const f64 x = decay * life;
            return vInf + (v0 - vInf) * (x > 1e-9 ? (1.0 - std::exp(-x)) / x : 1.0);
        };
        f64 worst = 0.0, peak = 0.0;
        for (std::size_t i = 0; i < mass.size() && i < motion.birthVelocities.size(); ++i) {
            const auto& v0 = motion.birthVelocities[i];
            const f64 vInf = g[i] / kMean;
            const f64 side = std::sqrt(v0[0] * v0[0] + v0[1] * v0[1]);
            const f64 z0 = mean(v0[2], vInf, kMean), xy0 = mean(side, 0.0, kMean);
            const f64 z1 = mean(v0[2], vInf, kMean / mass[i]),
                      xy1 = mean(side, 0.0, kMean / mass[i]);
            worst = std::max(worst, std::hypot(z1 - z0, xy1 - xy0));
            peak = std::max(peak, std::hypot(z0, xy0));
        }
        if (constexpr f64 kTau = 0.1; worst > kTau * peak)
            out.miss = "an acceleration per particle, its decay as a random mass off by " +
                       std::to_string(peak > 0.0 ? worst / peak : 1.0) + " of the speed";
    }
    std::sort(mass.begin(), mass.end());
    const f64 lo = mass.front(), hi = mass.back();
    if (!(hi - lo > 1e-9 * hi)) {
        out.pieces = {{lo, hi, 1.0}};
        return out;
    }
    const auto law = [&](f64 x) {
        return static_cast<f64>(std::upper_bound(mass.begin(), mass.end(), x) - mass.begin()) /
               static_cast<f64>(mass.size());
    };
    const f64 limit = Critical(seen, static_cast<f64>(mass.size()));
    auto split = SplitRadius(lo, hi, 1, law);
    for (u32 n = 2; n <= 3 && split.second > limit; ++n)
        split = SplitRadius(lo, hi, n, law);
    out.ks = split.second;
    out.pieces = split.first;
    if (out.ks > limit && out.miss.empty())
        out.miss = "no random mass within Rule B (KS " + std::to_string(out.ks) + ")";
    return out;
}

/// A layer's birth velocities as one of StarCraft II's laws
/// (`SampleSpawnVelocity`): the cone (yaw about x, then pitch and the
/// horizontal spread in one angle, the vertical spread across it), radial
/// from the shape's centre, or a random direction; the speed fixed or
/// uniform over a range.
struct VelocityPlan {
    u32 type = 0;                         ///< 0 cone, 1 radial, 3 random
    f64 yaw = 0.0, pitch = 0.0;           ///< degrees
    f64 horizontal = 0.0, vertical = 0.0; ///< radians
    f64 lo = 0.0, hi = 0.0;               ///< the speed's range
    f64 ks = 0.0;                         ///< the worst marginal's KS distance
    std::string law;
    std::string why;
    /// Carried with a loss: the best law, outside Rule B.
    std::string miss;
};

VelocityPlan FitVelocity(const corn_dag::MotionReading& motion, const ShapePlan& shape, f64 seen) {
    VelocityPlan out;
    out.law = "a cone";
    if (motion.velocity.empty() && !motion.pathRead)
        return out;
    const corn_dag::StreamReading& birth = motion.birthVelocity;
    if (birth.form == Form::Unclassified && birth.why != "a birth draw of rank above one") {
        out.why = birth.why;
        return out;
    }
    const std::vector<std::array<f64, 3>>& V = motion.birthVelocities;
    const std::vector<std::array<f64, 3>>& P = motion.birthPoints;
    const std::size_t seeded = std::min(motion.seeded, V.size());
    if (V.empty() || seeded == 0) {
        out.why = "no births";
        return out;
    }
    const auto length = [](const std::array<f64, 3>& v) {
        return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    };
    // The speed: fixed, or uniform within the range the corners reach.
    std::vector<f64> speeds;
    f64 sLo = 1e300, sHi = -1e300;
    for (std::size_t i = 0; i < V.size(); ++i) {
        const f64 sp = length(V[i]);
        if (i < seeded)
            speeds.push_back(sp);
        sLo = std::min(sLo, sp);
        sHi = std::max(sHi, sp);
    }
    std::tie(sLo, sHi) = W2Uniform(speeds, sLo, sHi);
    const f64 speedKs = KsUniform(speeds, sLo, sHi);
    const f64 crit = Critical(seen, static_cast<f64>(seeded));

    // The cone: the yaw that centres the vertical spread on the mean
    // direction, then each direction's two angles.
    VelocityPlan cone;
    {
        std::array<f64, 3> m{};
        f64 moving = 0.0;
        for (std::size_t i = 0; i < seeded; ++i) {
            const f64 l = length(V[i]);
            for (int k = 0; k < 3; ++k)
                m[k] += l > 0.0 ? V[i][k] / l : 0.0;
            moving += l > 0.0 ? 1.0 : 0.0;
        }
        const f64 a = std::atan2(-m[1], m[2]);
        const f64 ca = std::cos(a), sa = std::sin(a);
        std::vector<f64> hs, vs;
        f64 hLo = 1e300, hHi = -1e300, vMax = 0.0;
        for (std::size_t i = 0; i < V.size(); ++i) {
            const f64 l = length(V[i]);
            if (!(l > 0.0))
                continue;
            const std::array<f64, 3> u{V[i][0] / l, V[i][1] / l, V[i][2] / l};
            const std::array<f64, 3> w{u[0], ca * u[1] + sa * u[2], -sa * u[1] + ca * u[2]};
            const f64 v = std::asin(std::clamp(w[1], -1.0, 1.0));
            const f64 h = std::atan2(-w[0], w[2]);
            if (i < seeded) {
                hs.push_back(h);
                vs.push_back(v);
            }
            hLo = std::min(hLo, h);
            hHi = std::max(hHi, h);
            vMax = std::max(vMax, std::abs(v));
        }
        cone.law = "a cone";
        cone.yaw = a / kDegToRad;
        if (hs.empty()) {
            hLo = hHi = 0.0;
        }
        // Each angle's uniform as the speed's, the vertical one about 0.
        std::tie(hLo, hHi) = W2Uniform(hs, hLo, hHi);
        f64 vSquare = 0.0;
        for (const f64 v : vs)
            vSquare += v * v / static_cast<f64>(vs.size());
        vMax = std::min(vMax, std::sqrt(3.0 * vSquare));
        cone.pitch = -0.5 * (hLo + hHi) / kDegToRad;
        cone.horizontal = 0.5 * (hHi - hLo);
        cone.vertical = vMax;
        // A spread past a half turn wraps: no cone.
        const bool wraps = cone.horizontal > 0.5 * std::numbers::pi;
        // Uniform angles shorten the mean direction by sinc(H)·sinc(V), not
        // as the source's spread does (one near the horizon, say): both
        // spreads scale until the mean direction is the source's, which the
        // mean path, and so the rise, follows. H may pass the horizon; V
        // stops at the pole.
        const auto shortening = [&](f64 s) {
            const auto sinc = [](f64 x) { return x > 1e-9 ? std::sin(x) / x : 1.0; };
            return sinc(std::min(s * cone.horizontal, std::numbers::pi)) *
                   sinc(std::min(s * cone.vertical, 0.5 * std::numbers::pi));
        };
        if (const f64 spread = std::max(cone.horizontal, cone.vertical);
            !wraps && moving > 0.0 && spread > 1e-6) {
            const f64 target = std::min(1.0, length(m) / moving);
            f64 lo = 0.0, hi = (cone.horizontal > 1e-6 ? std::numbers::pi / cone.horizontal
                                                         : 0.5 * std::numbers::pi / spread);
            if (shortening(hi) >= target) {
                lo = hi;
            } else {
                for (int it = 0; it < 60; ++it) {
                    const f64 s = 0.5 * (lo + hi);
                    (shortening(s) > target ? lo : hi) = s;
                }
            }
            cone.horizontal = std::min(lo * cone.horizontal, std::numbers::pi);
            cone.vertical = std::min(lo * cone.vertical, 0.5 * std::numbers::pi);
        }
        const f64 hMid = 0.5 * (hLo + hHi);
        cone.ks = std::max({speedKs, KsUniform(hs, hMid - cone.horizontal, hMid + cone.horizontal),
                            KsUniform(vs, -cone.vertical, cone.vertical)});
        if (wraps)
            cone.ks = std::max(cone.ks, 1.0);
    }

    // Radial: every velocity along its position from the shape's centre.
    VelocityPlan radial;
    radial.law = "radial";
    radial.type = 1;
    radial.ks = 2.0;
    if (shape.shells.size() >= 1 && shape.shells.front().shape != m3::EmitterShape::Point &&
        P.size() == V.size()) {
        std::vector<f64> signedSpeeds;
        f64 lo = 1e300, hi = -1e300;
        bool along = true;
        for (std::size_t i = 0; i < V.size() && along; ++i) {
            std::array<f64, 3> r{P[i][0] - shape.centre[0], P[i][1] - shape.centre[1],
                                 P[i][2] - shape.centre[2]};
            const f64 lr = length(r), lv = length(V[i]);
            if (!(lr > 1e-9))
                continue;
            const f64 dot = (V[i][0] * r[0] + V[i][1] * r[1] + V[i][2] * r[2]) / lr;
            const std::array<f64, 3> cr{V[i][1] * r[2] - V[i][2] * r[1],
                                        V[i][2] * r[0] - V[i][0] * r[2],
                                        V[i][0] * r[1] - V[i][1] * r[0]};
            along = length(cr) / lr <= 1e-4 * std::max(1.0, lv);
            if (i < seeded)
                signedSpeeds.push_back(dot);
            lo = std::min(lo, dot);
            hi = std::max(hi, dot);
        }
        if (along && !signedSpeeds.empty()) {
            std::tie(radial.lo, radial.hi) = W2Uniform(signedSpeeds, lo, hi);
            radial.ks = KsUniform(signedSpeeds, radial.lo, radial.hi);
        }
    }

    // A random direction: uniform on the sphere, apart from the position.
    VelocityPlan random;
    random.law = "a random direction";
    random.type = 3;
    {
        std::vector<f64> zs, azimuths;
        for (std::size_t i = 0; i < seeded; ++i) {
            const f64 l = length(V[i]);
            if (!(l > 0.0))
                continue;
            zs.push_back(V[i][2] / l);
            azimuths.push_back(std::atan2(V[i][1], V[i][0]));
        }
        random.ks = std::max({speedKs, KsUniform(zs, -1.0, 1.0),
                              KsUniform(azimuths, -std::numbers::pi, std::numbers::pi)});
        if (zs.size() < 2)
            random.ks = 2.0;
    }

    // Radial keeps each velocity on its birth's place, which neither other
    // law can: it wins a tie (its speeds the others' mirrored, to a rounding).
    out = random.ks < cone.ks ? random : cone;
    if (radial.ks <= out.ks + 1e-9)
        out = radial;
    if (out.type != 1) {
        out.lo = sLo;
        out.hi = sHi;
    }
    // Past Rule B the best law still crosses, its distance in the ledger: a
    // layer drawn near beats one left out (P1.16). A distance of 1 or more is
    // no law at all (a cone past a half turn, too few births).
    if (out.ks > crit) {
        const std::string what = "no law within Rule B (" + out.law + ", KS " +
                                 std::to_string(out.ks) + " over " + std::to_string(crit) + ")";
        (out.ks < 1.0 ? out.miss : out.why) = what;
    }
    return out;
}

/// The input @p r binds at @p semantic (0 position, 1 size, 6 rotation), or
/// the extra one it names (`Color`, `TextureID`).
std::string InputField(const corn_read::Renderer& r, u32 semantic,
                       std::string_view additional = {}) {
    for (const corn_read::RendererInput& in : r.inputs)
        if (additional.empty() ? (in.semantic == semantic && in.additional.empty())
                               : in.additional == additional)
            return in.field;
    return {};
}

const corn_dag::StreamReading* StreamOf(const corn_dag::LayerReading& reading,
                                        const std::string& field) {
    for (const corn_dag::StreamReading& s : reading.streams)
        if (s.field == field)
            return &s;
    return nullptr;
}

/// The sRGB curve, carried on above 1 (an HDR colour).
f64 EncodeSrgb(f64 c) {
    c = std::max(c, 0.0);
    return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
}

u8 Byte(f64 v) {
    return static_cast<u8>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0));
}

/// How much wider a layer's births spread one way than another: the widths
/// along the sampled births' principal axes, each the full width of a uniform
/// spread of that variance, the widest less the narrowest (F2).
f64 BirthSpread(const corn_dag::MotionReading& mo) {
    const std::size_t n = std::min(mo.seeded, mo.birthPoints.size());
    if (n < 4)
        return 0.0;
    std::array<f64, 3> mean{};
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t k = 0; k < 3; ++k)
            mean[k] += mo.birthPoints[i][k] / static_cast<f64>(n);
    std::array<std::array<f64, 3>, 3> c{};
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t a = 0; a < 3; ++a)
            for (std::size_t b = 0; b < 3; ++b)
                c[a][b] += (mo.birthPoints[i][a] - mean[a]) * (mo.birthPoints[i][b] - mean[b]) /
                           static_cast<f64>(n);
    // The eigenvalues of a symmetric 3×3 (the trigonometric solution).
    const f64 p1 = c[0][1] * c[0][1] + c[0][2] * c[0][2] + c[1][2] * c[1][2];
    const f64 q = (c[0][0] + c[1][1] + c[2][2]) / 3.0;
    const f64 p2 = (c[0][0] - q) * (c[0][0] - q) + (c[1][1] - q) * (c[1][1] - q) +
                   (c[2][2] - q) * (c[2][2] - q) + 2.0 * p1;
    const f64 p = std::sqrt(p2 / 6.0);
    f64 lo = q, hi = q;
    if (p > 1e-12) {
        std::array<std::array<f64, 3>, 3> b{};
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t j = 0; j < 3; ++j)
                b[i][j] = (c[i][j] - (i == j ? q : 0.0)) / p;
        const f64 det = b[0][0] * (b[1][1] * b[2][2] - b[1][2] * b[2][1]) -
                        b[0][1] * (b[1][0] * b[2][2] - b[1][2] * b[2][0]) +
                        b[0][2] * (b[1][0] * b[2][1] - b[1][1] * b[2][0]);
        const f64 phi = std::acos(std::clamp(det / 2.0, -1.0, 1.0)) / 3.0;
        hi = q + 2.0 * p * std::cos(phi);
        lo = q + 2.0 * p * std::cos(phi + 2.0 * std::numbers::pi / 3.0);
    }
    const auto width = [](f64 variance) { return 2.0 * std::sqrt(3.0 * std::max(variance, 0.0)); };
    return width(hi) - width(lo);
}

/// How far a particle travels over @p life at its mean birth speed and its
/// acceleration, drag left out (F2).
f64 WorldTravel(const corn_dag::MotionReading& mo, f64 life) {
    const std::size_t n = std::min(mo.seeded, mo.birthVelocities.size());
    f64 speed = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& v = mo.birthVelocities[i];
        speed += std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) / static_cast<f64>(n);
    }
    const f64 g = std::sqrt(mo.gravity[0] * mo.gravity[0] + mo.gravity[1] * mo.gravity[1] +
                            mo.gravity[2] * mo.gravity[2]);
    return speed * life + 0.5 * g * life * life;
}

/// A billboard renderer's axis @p which (0 or 1).
const corn_dag::StreamReading* AxisStream(const corn_read::Renderer& r,
                                          const corn_dag::LayerReading& reading, u32 which) {
    const std::string field = corn_dag::AxisField(r, which);
    return field.empty() ? nullptr : StreamOf(reading, field);
}

/// The size key over life, its random set's too: a full width.
f64 MeanSizeKey(const m3::ParticleEmitter& p) {
    const f64 mt = p.sizeMidTime;
    const auto mean = [mt](const auto& k) {
        return 0.5 * (k.x + k.y) * mt + 0.5 * (k.y + k.z) * (1.0 - mt);
    };
    const f64 key = mean(p.sizeAnimation.initValue);
    return p.sizeRandomEnable ? 0.5 * (key + mean(p.sizeRandomAnimation.initValue)) : key;
}

} // namespace

// Warcraft III's game camera, `CAMERA_FIELD_TARGET_DISTANCE` and
// `CAMERA_FIELD_FIELD_OF_VIEW` at their defaults.
constexpr f64 kWc3CameraDistance = 1650.0;
constexpr f64 kWc3CameraFov = 70.0 * std::numbers::pi / 180.0;

// The composite (`distortion\perm_000.hlsl`) moves the scene by the buffer's
// (2b - 1) times 0.01 to 0.0175 of the screen, a pair of taps a channel: green's
// mean is 0.01375. The particle pass (`popcornMotionPassBody`) writes
// 0.5 + 0.5 (2t - 1) sqrt(1000 / z) vc.xy vc.w at alpha vc.w over the buffer's
// 0.5, so the buffer holds 0.5 + 0.5 m vc.w.
f64 Wc3DistortionPull(f64 depth) {
    return 0.01375 * std::sqrt(1000.0 / depth);
}

// `CDisplacementMaterial_ApplyForDraw` pulls by the DIS_ strength times 0.1
// game units at the surface (`DisplaceParams`); the export writes the model
// at a hundredth of Warcraft III's units.
f64 Sc2DistortionPull(f64 strength, f64 depth, f64 fov) {
    const f64 units = strength * 0.1 * 100.0;
    return units / (2.0 * depth * std::tan(0.5 * fov));
}

f64 DistortionStrength(f64 colour) {
    const f64 z = kWc3CameraDistance;
    return colour * Wc3DistortionPull(z) / Sc2DistortionPull(1.0, z, kWc3CameraFov);
}

// The source puts V = 0 at +Axis0 and runs U across (p - eye) × Axis0
// (`TAxialBillboarderQuadImpl<0>::Align`, `CBillboarder::FillTexcoords`), the
// spheroid across the negated side. A Tail or Trail puts V = 0 at +v and runs
// U across cam × v̂; a SingleAxis runs U across its axis × cam.
Vector2f AxialTiling(u32 mode, m3::ParticleInstanceType type, f64 along) {
    const f64 source = mode == 3 ? -1.0 : 1.0;
    const f64 sc2 = type == m3::ParticleInstanceType::SingleAxis ? -1.0 : 1.0;
    const f64 v = along < 0.0 ? -1.0 : 1.0;
    return {source == sc2 * v ? 1.0f : -1.0f, static_cast<f32>(v)};
}

namespace {

/// A quad off the camera's axes (D§10.4) as StarCraft II's instance type.
/// - An axial quad (axis, spheroid, capsule) whose Axis0 is along the
///   velocity is a Tail: centred, stretched on the velocity,
///   `key·T·max(1, |v|)` long, or `key·T` with a fixed tail. The source's is
///   `|Axis0|`, plus a size at each end for the spheroid's and the capsule's
///   caps.
/// - A plane on constant axes is fixed in the world: FaceWorldDir on its
///   normal (Axis1), turned about it onto the source's width axis.
/// What has no type yet faces the camera, with a ledger line naming how its
/// axes read.
/// @p frame: the effect's in the model (`FitOptions::frame`), which an axis
/// read at rest turns by into the world; @p framed is set when one does.
template <class Ledger>
void Orient(const corn_read::Renderer& r, const corn_dag::LayerReading& reading,
            cross::Sc2ParticleSpec& spec, const Ledger& ledger,
            const std::array<std::array<f64, 3>, 3>& frame, bool& framed) {
    static constexpr const char* kModes[] = {"screen", "view position", "axis",
                                             "spheroid", "capsule", "plane"};
    m3::ParticleEmitter& p = spec.record;
    const u32 mode = std::min<u32>(r.billboardMode, 5);
    const corn_dag::StreamReading* axis = AxisStream(r, reading, 0);
    const corn_dag::StreamReading* normal = AxisStream(r, reading, 1);
    // A constant stream's value in the world: one read at rest is in the
    // effect's frame, which the game spawns turned (F2).
    const auto world = [&](const corn_dag::StreamReading& s) {
        std::array<f64, 3> v{s.lo[0], s.lo[1], s.lo[2]};
        if (!s.atRest)
            return v;
        framed = true;
        std::array<f64, 3> out{};
        for (std::size_t j = 0; j < 3; ++j)
            out[j] = v[0] * frame[0][j] + v[1] * frame[1][j] + v[2] * frame[2][j];
        return out;
    };
    if ((axis != nullptr && axis->atRest && axis->form == Form::Constant) ||
        (normal != nullptr && normal->atRest && normal->form == Form::Constant))
        ledger("billboard: its axes turn with the node: read at rest, right while the node does "
               "not turn");
    if (mode == 5 && axis != nullptr && normal != nullptr && axis->form == Form::Constant &&
        normal->form == Form::Constant) {
        using V = std::array<f64, 3>;
        const auto cross = [](const V& a, const V& b) {
            return V{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                     a[0] * b[1] - a[1] * b[0]};
        };
        const auto dot = [](const V& a, const V& b) {
            return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        };
        const auto unit = [&](const V& a) {
            const f64 l = std::sqrt(dot(a, a));
            return l > 1e-12 ? V{a[0] / l, a[1] / l, a[2] / l} : V{0.0, 0.0, 0.0};
        };
        // Fixed in the source's world, and read in the same axes by the
        // record's facing (G4: a wall turned a quarter lies across the
        // source's from above).
        const V a0 = world(*axis);
        const V a1 = world(*normal);
        const V n = unit(a1);
        // The source's width (`CPlanarBillboarderQuad::Align`; with Axis0 on
        // Axis1, across Axis1 from x when Axis1 is near z, else from z), and
        // StarCraft II's for that facing (ExpandQuad: z × the facing, a hair
        // off z).
        V w = unit(cross(a0, a1));
        if (dot(w, w) < 0.5) {
            const bool fromX = std::abs(a1[2]) > 0.9 * std::sqrt(dot(a1, a1));
            w = unit(cross(a1, fromX ? V{1.0, 0.0, 0.0} : V{0.0, 0.0, 1.0}));
        }
        const V right = unit(cross(V{0.0, 0.0, 1.0}, unit(V{n[0], n[1] + 1e-6, n[2]})));
        if (dot(n, n) > 0.5 && dot(w, w) > 0.5) {
            // MakeRotation turns clockwise about the facing, and the source
            // turns its plane's quad by minus its angle: the record's angle is
            // the source's less the turn from StarCraft II's width to its own.
            const f32 turn = static_cast<f32>(std::atan2(dot(n, cross(right, w)), dot(right, w)));
            p.instanceType = m3::ParticleInstanceType::FaceWorldDir;
            p.instanceAngle = {static_cast<f32>(n[0]), static_cast<f32>(n[1]),
                               static_cast<f32>(n[2])};
            p.rotationAnimation.initValue.x -= turn;
            p.rotationRandomAnimation.initValue.x -= turn;
            spec.look.twoSided = true;
            if (std::abs(std::sqrt(dot(a1, a1)) - 1.0) > 0.01)
                ledger("billboard: a plane's height is |Axis1| times its width: drawn square");
            return;
        }
    }
    // A plane facing its velocity: FaceTravelDir, whose width is z × v̂. The
    // source's is Axis0 × v̂, so the turn between them is one angle only for
    // some axes (upright: none); each sampled birth's must agree. The kernel
    // reads the raw velocity, so in world space alone.
    if (mode == 5 && axis != nullptr && normal != nullptr && axis->form == Form::Constant &&
        normal->alongLength != 0.0 && normal->alongBy.empty() &&
        (p.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) ==
            m3::ParticleAdditionalFlag::WorldSpace) {
        using V = std::array<f64, 3>;
        const auto cross = [](const V& a, const V& b) {
            return V{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                     a[0] * b[1] - a[1] * b[0]};
        };
        const auto dot = [](const V& a, const V& b) {
            return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        };
        const auto unit = [&](const V& a) {
            const f64 l = std::sqrt(dot(a, a));
            return l > 1e-12 ? V{a[0] / l, a[1] / l, a[2] / l} : V{0.0, 0.0, 0.0};
        };
        const V a0{axis->lo[0], axis->lo[1], axis->lo[2]};
        const corn_dag::MotionReading& mo = reading.motion;
        bool one = normal->alongLength > 0.0, seen = false;
        f64 turn = 0.0;
        for (std::size_t i = 0; i < mo.seeded && i < mo.birthVelocities.size() && one; ++i) {
            const V v = unit(mo.birthVelocities[i]);
            const V w = unit(cross(a0, v));
            if (dot(v, v) < 0.5 || dot(w, w) < 0.5)
                continue;
            const V right = unit(cross(V{0.0, 0.0, 1.0}, unit(V{v[0], v[1] + 1e-6, v[2]})));
            const f64 t = std::atan2(dot(v, cross(right, w)), dot(right, w));
            if (!seen)
                turn = t;
            seen = true;
            one = std::abs(std::remainder(t - turn, 2.0 * std::numbers::pi)) < 1e-2;
        }
        if (seen && one) {
            p.instanceType = m3::ParticleInstanceType::FaceTravelDir;
            p.rotationAnimation.initValue.x -= static_cast<f32>(turn);
            p.rotationRandomAnimation.initValue.x -= static_cast<f32>(turn);
            spec.look.twoSided = true;
            if (std::abs(std::abs(normal->alongLength) - 1.0) > 0.01)
                ledger("billboard: a plane's height is |Axis1| times its width: drawn square");
            return;
        }
    }
    const f64 key = MeanSizeKey(p);
    const bool sized = p.sizeRandomEnable || p.sizeAnimation.initValue.x != p.sizeAnimation.initValue.z ||
                       p.sizeAnimation.initValue.x != p.sizeAnimation.initValue.y;
    const bool axial = mode >= 2 && mode <= 4 && axis != nullptr && key > 0.0;
    const f64 caps = mode == 2 ? 0.0 : key;
    // The texture the source's way up (F1): a single image through its
    // layers' transform. An atlas no transform reaches; a capsule's caps read
    // the sprite's corners, which no tiling lays along a Tail.
    const auto mirror = [&](f64 along) {
        const Vector2f t = AxialTiling(mode, p.instanceType, along);
        if (mode == 4 || (t.x == 1.0f && t.y == 1.0f))
            return;
        if (p.flipbookColumns > 1 || p.flipbookRows > 1) {
            ledger("billboard: its atlas reads the texture the other way: not mirrored, which "
                   "would take a mirrored copy of the atlas");
            return;
        }
        spec.look.uvTiling = t;
    };
    // Along the velocity: centred on the particle (Tail), or behind it where
    // the motion is read at the point the quad trails (Trail, which draws
    // from its particle back along v). What stands off it is a loss.
    // @p along: Axis0 with the velocity (> 0) or against it.
    const auto tail = [&](f64 along) {
        const bool anchored = !reading.motion.anchorAxis.empty();
        const bool trails = anchored && axis->ahead < -0.25;
        p.instanceType = trails ? m3::ParticleInstanceType::Trail : m3::ParticleInstanceType::Tail;
        mirror(along);
        const f64 off = trails ? axis->ahead + 0.5 : axis->ahead;
        if (std::abs(off) <= 0.02 || (!anchored && axis->alongLength != 0.0))
            return;
        char line[192];
        std::snprintf(line, sizeof(line),
                      anchored ? "billboard: a Trail off the source's quad: %.2f of its length "
                                 "along its axis"
                               : "billboard: a quad off the point the velocity moves: %.2f of its "
                                 "length along its axis, its offset at birth kept",
                      off);
        ledger(line);
    };
    // A fixed axis in the world (a constant reads no emitter): SingleAxis,
    // whose half height is |instanceAngle| half sizes. It spins its quad by
    // the angle, the source's axial quads never do.
    if (axial && axis->form == Form::Constant) {
        const std::array<f64, 3> a = world(*axis);
        const f64 l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        if (l > 1e-9) {
            const f64 k = (l + caps) / (key * l);
            p.instanceType = m3::ParticleInstanceType::SingleAxis;
            p.instanceAngle = {static_cast<f32>(a[0] * k), static_cast<f32>(a[1] * k),
                               static_cast<f32>(a[2] * k)};
            p.rotationAnimation.initValue = {0.0f, 0.0f, 0.0f};
            p.rotationRandomAnimation.initValue = {0.0f, 0.0f, 0.0f};
            p.rotationRandomEnable = 0;
            mirror(1.0);
            ledger("billboard: an axis quad widens across the camera's direction, the source's "
                   "across each particle's view (apart looking down the axis)");
            if (sized)
                ledger("billboard: an axis's length scales with its size, the source's does not");
            return;
        }
    }
    // Along the velocity at a length of the size (·|v|): exact, the size
    // being half the key.
    if (axial && !axis->alongBy.empty() && axis->alongBy == InputField(r, 1)) {
        tail(axis->alongScale);
        const f64 c = 0.5 * std::abs(axis->alongScale);
        if (!axis->alongBySpeed) {
            p.flags |= m3::ParticleFlag::FixTailLengthOnCreation;
            p.tailLength = static_cast<f32>(c + caps / key);
            return;
        }
        p.tailLength = static_cast<f32>(c);
        if (caps > 0.0)
            ledger(std::string("billboard: a ") + kModes[mode] +
                   "'s caps: its tail scales them with the speed");
        return;
    }
    if (axial && (axis->alongScale != 0.0 || axis->alongLength != 0.0) && axis->alongBy.empty()) {
        tail(axis->alongScale != 0.0 ? axis->alongScale : axis->alongLength);
        if (axis->alongLength != 0.0) {
            p.flags |= m3::ParticleFlag::FixTailLengthOnCreation;
            p.tailLength = static_cast<f32>((std::abs(axis->alongLength) + caps) / key);
            if (sized)
                ledger("billboard: a tail's length scales with its size, the source's does not");
            return;
        }
        const corn_dag::MotionReading& mo = reading.motion;
        std::vector<f64> speeds;
        for (std::size_t i = 0; i < mo.seeded && i < mo.birthVelocities.size(); ++i) {
            const auto& v = mo.birthVelocities[i];
            speeds.push_back(std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]));
        }
        std::sort(speeds.begin(), speeds.end());
        const f64 median = speeds.empty() ? 1.0 : speeds[speeds.size() / 2];
        const f64 k = std::abs(axis->alongScale);
        // Below speed 1 StarCraft II holds the length it has at 1.
        p.tailLength = static_cast<f32>((k * median + caps) / (key * std::max(1.0, median)));
        const f64 slow = speeds.empty() ? 0.0
                                        : static_cast<f64>(std::lower_bound(speeds.begin(),
                                                                            speeds.end(), 1.0) -
                                                           speeds.begin()) /
                                              static_cast<f64>(speeds.size());
        if (caps > 0.0)
            ledger(std::string("billboard: a ") + kModes[mode] +
                   "'s caps, its length matched at the median speed");
        if (slow > 0.05)
            ledger("billboard: a tail holds its length below speed 1 (" + std::to_string(slow) +
                   " of the births)");
        if (sized)
            ledger("billboard: a tail's length scales with its size, the source's does not");
        return;
    }
    // Along the velocity at a length of its own (a curve of life times a
    // draw): the one tail nearest the source's length over the sampled rows,
    // least squares against `key(t)·T·max(1, |v|)`, its residual reported.
    if (axial && !axis->alongRows.empty()) {
        const f64 mt = std::clamp<f64>(p.sizeMidTime, 1e-6, 1.0 - 1e-6);
        const auto keyAt = [&](f64 t) {
            const auto at = [&](const auto& k) {
                return t < mt ? k.x + (k.y - k.x) * (t / mt)
                              : k.y + (k.z - k.y) * ((t - mt) / (1.0 - mt));
            };
            const f64 a = at(p.sizeAnimation.initValue);
            return p.sizeRandomEnable ? 0.5 * (a + at(p.sizeRandomAnimation.initValue)) : a;
        };
        f64 num = 0.0, den = 0.0, sum = 0.0;
        const auto each = [&](const auto& use) {
            for (const auto& [t, k, speed] : axis->alongRows) {
                const f64 kt = keyAt(t);
                use(std::abs(k) * speed + (mode == 2 ? 0.0 : kt), kt * std::max(1.0, speed));
            }
        };
        each([&](f64 source, f64 unit) {
            num += source * unit;
            den += unit * unit;
            sum += source * source;
        });
        if (den > 0.0 && sum > 0.0) {
            const f64 length = num / den;
            f64 miss = 0.0;
            each([&](f64 source, f64 unit) {
                miss += (length * unit - source) * (length * unit - source);
            });
            f64 along = 0.0;
            for (const auto& row : axis->alongRows)
                along += row[1];
            tail(along);
            p.tailLength = static_cast<f32>(length);
            ledger("billboard: a tail whose length follows a curve of its own: one tail, RMS " +
                   std::to_string(std::sqrt(miss / sum)) + " of the length");
            return;
        }
    }
    std::string what = std::string("billboard: ") + kModes[mode];
    for (u32 which = 0; which < 2; ++which) {
        const corn_dag::StreamReading* s = AxisStream(r, reading, which);
        what += std::string(which == 0 ? ", Axis0 " : ", Axis1 ") +
                (s == nullptr                ? "none"
                 : !s->alongBy.empty()       ? (s->alongBySpeed ? "k·field·v" : "k·field·v/|v|")
                 : s->alongScale != 0.0      ? "k·v"
                 : s->alongLength != 0.0     ? "L·v/|v|"
                 : s->form == Form::Unclassified
                     ? "(" + s->why.substr(0, s->why.find(':')) + ")"
                     : std::string(corn_dag::FormName(s->form)));
    }
    ledger(what + ": drawn facing the camera");
}

/// A colour stream's value at life fraction @p x, at its low draw or its high
/// one; nothing for a form this does not compare.
std::optional<Lanes> ValueAt(const corn_dag::StreamReading& s, f64 x, bool high) {
    switch (s.form) {
    case Form::Constant:
        return s.lo;
    case Form::AffineRandom:
        return high ? s.hi : s.lo;
    case Form::LifeCurve:
        return s.At(x);
    case Form::LifeTimesRandom: {
        Lanes v = s.At(x);
        for (f64& c : v)
            c *= high ? s.hi[0] : s.lo[0];
        return v;
    }
    default:
        return std::nullopt;
    }
}

constexpr std::array<f32, 4> kTeamWhite{1.0f, 1.0f, 1.0f, 1.0f};
constexpr std::array<f32, 4> kPlayerTwo{0.0f, 66.0f / 255.0f, 1.0f, 1.0f};
/// The team each lane alone: a colour read with each is its colour per unit
/// of team lane by lane, where white is no player's colour (a saturation
/// pushed up reads white as red).
constexpr std::array<std::array<f32, 4>, 3> kTeamLanes{
    {{1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f}}};

/// How far `c` times the team misses a colour as players one and two show it
/// (P1.2), sample by sample: within 2% of `c`'s peak it is the team's times
/// `c`; nearer each player's reading than the other player's is, the team's
/// times `c` still shows each player's colour better than one player's does.
struct TeamMiss {
    f64 peak = 1e-6, off = 0.0, apart = 0.0;
    void Add(const Lanes& c, const Lanes& one, const Lanes& two,
             const std::array<f32, 4>& oneTeam) {
        for (std::size_t k = 0; k < 4; ++k) {
            const f64 a = k < 3 ? oneTeam[k] : 1.0, b = k < 3 ? kPlayerTwo[k] : 1.0;
            peak = std::max(peak, std::abs(c[k]));
            off = std::max({off, std::abs(one[k] - c[k] * a), std::abs(two[k] - c[k] * b)});
            apart = std::max(apart, std::abs(one[k] - two[k]));
        }
    }
    bool Exact() const {
        return off <= 0.02 * peak;
    }
    bool Near() const {
        return off < apart;
    }
    /// The miss over the peak; 0 within 2% of it.
    f64 Lost() const {
        return Exact() ? 0.0 : off / peak;
    }
};

/// @p r with lanes 1 and 2 of @p g and @p b: a colour read lane by lane, each
/// with the team that lane alone. None when their forms differ.
std::optional<corn_dag::StreamReading> MergeLanes(corn_dag::StreamReading r,
                                                  const corn_dag::StreamReading& g,
                                                  const corn_dag::StreamReading& b) {
    const bool lifeTimes = r.form == Form::LifeTimesRandom;
    if (r.form != Form::Constant && r.form != Form::AffineRandom && r.form != Form::LifeCurve &&
        !lifeTimes)
        return std::nullopt;
    for (const corn_dag::StreamReading* o : {&g, &b})
        if (o->form != r.form ||
            (lifeTimes && (std::abs(o->lo[0] - r.lo[0]) > 1e-6 * std::abs(r.hi[0]) + 1e-12 ||
                           std::abs(o->hi[0] - r.hi[0]) > 1e-6 * std::abs(r.hi[0]) + 1e-12)))
            return std::nullopt;
    for (const auto& [o, k] : {std::pair{&g, 1}, std::pair{&b, 2}}) {
        if (!lifeTimes) {
            r.lo[k] = o->lo[k];
            r.hi[k] = o->hi[k];
        }
        for (std::size_t i = 0; i < r.table.size() && i < r.at.size(); ++i)
            r.table[i][k] = o->At(r.at[i])[k];
    }
    return r;
}

/// The team's colour (P1.2). @p played is the colour read with player one's;
/// read again with the team white and with player two's blue, it is the
/// team's times one colour of its own when each reading is that colour (the
/// white one) times its team, within 2% of the peak, alpha alike. Otherwise
/// that colour is read lane by lane (`kTeamLanes`), and whichever misses less
/// crosses when it is near (`TeamMiss`): `off` says by how much. Then the
/// material's team layer shows each player's colour. `reads` is false when
/// the team never reaches the colour.
struct TeamReading {
    bool reads = false;
    std::optional<corn_dag::StreamReading> times;
    f64 off = 0.0;
};
TeamReading TeamTimes(const corn_read::EffectModel& model,
                                                 const corn_read::Layer& layer,
                                                 corn_dag::ClassifyOptions options,
                                                 const corn_dag::StreamReading& played,
                                                 const std::array<f32, 4>& playedTeam,
                                                 std::optional<std::pair<f64, f64>> window) {
    const corn_read::Attribute* declared = nullptr;
    for (const corn_read::Attribute& a : model.attributes)
        if (a.name == "Game.TeamColor")
            declared = &a;
    TeamReading out;
    if (declared == nullptr || (played.depends & corn_dag::kAttribute) == 0)
        return out;
    // The colour alone; an immortal layer's in the window the played reading
    // found, which a reading of one field would find anew on that field.
    const std::size_t index = static_cast<std::size_t>(&layer - model.layers.data());
    options.fields = {played.field};
    if (window)
        options.window = window;
    const auto readAs = [&](const std::array<f32, 4>& team, const corn_dag::ClassifyOptions& o)
        -> std::optional<corn_dag::StreamReading> {
        corn_read::EffectModel m = model;
        for (corn_read::Attribute& a : m.attributes)
            if (a.name == "Game.TeamColor")
                a.value = team;
        corn_dag::LayerReading r = corn_dag::Classify(m, m.layers[index], o);
        for (corn_dag::StreamReading& s : r.streams)
            if (s.field == played.field)
                return std::move(s);
        return std::nullopt;
    };
    std::optional<corn_dag::StreamReading> white = readAs(kTeamWhite, options);
    // Blue only checks the factor: fewer draws (the export-time budget).
    corn_dag::ClassifyOptions few = options;
    few.seeds = std::min<u32>(options.seeds, 32);
    few.corners = std::min<u32>(options.corners, 16);
    const std::optional<corn_dag::StreamReading> blue = readAs(kPlayerTwo, few);
    if (!white || !blue)
        return out;
    // The team reaches the colour when white and blue read apart.
    for (u32 i = 0; i <= 20 && !out.reads; ++i)
        for (const bool high : {false, true}) {
            const auto w = ValueAt(*white, i / 20.0, high);
            const auto b = ValueAt(*blue, i / 20.0, high);
            for (std::size_t k = 0; k < 4 && w && b; ++k)
                out.reads = out.reads || std::abs((*w)[k] - (*b)[k]) > 1e-6;
        }
    out.reads = out.reads || white->form != blue->form;
    if (!out.reads || blue->form != played.form)
        return out;
    const auto miss = [&](const corn_dag::StreamReading& c) -> std::optional<TeamMiss> {
        if (c.form != played.form)
            return std::nullopt;
        TeamMiss m;
        for (u32 i = 0; i <= 20; ++i)
            for (const bool high : {false, true}) {
                const auto w = ValueAt(c, i / 20.0, high);
                const auto one = ValueAt(played, i / 20.0, high);
                const auto two = ValueAt(*blue, i / 20.0, high);
                if (!w || !one || !two)
                    return std::nullopt;
                m.Add(*w, *one, *two, playedTeam);
            }
        return m;
    };
    std::optional<TeamMiss> best = miss(*white);
    std::optional<corn_dag::StreamReading> chosen = std::move(white);
    if (!best || !best->Exact()) {
        std::array<std::optional<corn_dag::StreamReading>, 3> lanes;
        for (std::size_t k = 0; k < 3; ++k)
            lanes[k] = readAs(kTeamLanes[k], options);
        std::optional<corn_dag::StreamReading> merged;
        if (lanes[0] && lanes[1] && lanes[2])
            merged = MergeLanes(*lanes[0], *lanes[1], *lanes[2]);
        if (const std::optional<TeamMiss> m = merged ? miss(*merged) : std::nullopt;
            m && (!best || m->off / m->peak < best->off / best->peak)) {
            best = m;
            chosen = std::move(merged);
        }
    }
    if (best && (best->Exact() || best->Near())) {
        out.times = std::move(chosen);
        out.off = best->Lost();
    }
    return out;
}

/// The ledger's line for a colour the team's layer shows, @p off its miss.
std::string TeamLine(f64 off) {
    if (off <= 0.0)
        return "colour: the team's, through the material's team layer (P1.2)";
    char line[160];
    std::snprintf(line, sizeof(line),
                  "colour: the team's times a colour of its own: off by %.2f of its peak, the "
                  "team read other than as a factor (P1.2)",
                  off);
    return line;
}

/// @p t held from its last key to @p clipEnd, at its last value (a rate) or
/// at 0 (a squirt, whose every key fires): StarCraft II wraps a track at its
/// own last key while a sequence loops, so a rate keyed to start or stop, or a
/// squirt keyed past 0, would play again each lap of its keys.
wem::SubTrack HeldToEnd(wem::SubTrack t, f32 clipEnd, bool zero) {
    if (!t.times.empty() && t.times.back() < clipEnd && t.values.size() >= 4) {
        t.times.push_back(clipEnd);
        u32 held = 0; // 0 as an f32 and as a u32
        if (!zero)
            std::memcpy(&held, t.values.data() + t.values.size() - sizeof held, sizeof held);
        const auto* raw = reinterpret_cast<const u8*>(&held);
        t.values.insert(t.values.end(), raw, raw + sizeof held);
    }
    return t;
}

/// A stepped key of @p v, an f32 or a u32, at @p at.
template <class T>
void StepKey(wem::SubTrack& t, f64 at, T v) {
    t.interp = wem::Interpolation::Step;
    t.times.push_back(static_cast<f32>(at));
    const auto* raw = reinterpret_cast<const u8*>(&v);
    t.values.insert(t.values.end(), raw, raw + sizeof v);
}

/// The squirts @p births fires in @p play, seconds into it: from the start
/// where the effect starts; where it runs on, only a periodic one goes on
/// (its phase lost); each period again to the clip's end. @p before: what
/// the starting clip fired ahead of them.
std::vector<std::pair<f64, u32>> FiredIn(const Births& births, const ClipPlay& play, u64& before) {
    std::vector<std::pair<f64, u32>> fired;
    before = 0;
    if (play.on && play.starts) {
        fired = births.squirts;
    } else if (play.on && play.after > 0.0f && !births.squirts.empty() &&
               (!births.first || births.lasts > 0.0)) {
        // The rest of the starting clip's, that much earlier; a periodic
        // one on in its phase. An endless rate's first birth is not: each
        // lap would fire it again.
        for (const auto& [at, count] : births.squirts)
            if (at >= play.after - 1e-9)
                fired.emplace_back(at - play.after, count);
            else
                before += count;
        if (fired.empty() && births.period > 0.0) {
            f64 t = births.squirts.back().first;
            while (t < play.after - 1e-9)
                t += births.period;
            fired = {{t - play.after, births.squirts.back().second}};
        }
    } else if (play.on && births.period > 0.0 && !births.squirts.empty()) {
        fired = {{0.0, births.squirts.back().second}};
    }
    if (births.period > 0.0 && !fired.empty())
        for (f64 t = fired.back().first + births.period; t < play.seconds && fired.size() < 4096;
             t += births.period)
            fired.emplace_back(t, births.squirts.back().second);
    return fired;
}

} // namespace

void KeyBirths(cross::Sc2ParticleSpec& spec, const Births& births,
               const std::vector<ClipPlay>& clips) {
    m3::ParticleEmitter& p = spec.record;
    spec.keys.clear();
    p.squirtAmount.animId = 0;
    p.emissionRate.animId = 0;
    p.emissionRate.initValue = births.rate;
    cross::Sc2Keyed squirts, rates;
    bool rateKeyed = false;
    for (u32 c = 0; c < clips.size(); ++c) {
        const ClipPlay& play = clips[c];
        if (play.global)
            continue;
        // The node's multiplier at @p t on what reads it; the guide's off
        // reaches all.
        const auto scale = [&](f64 t, bool reads) {
            f32 v = play.on ? 1.0f : 0.0f;
            if (play.on && reads)
                for (const auto& [at, value] : play.rate)
                    if (at <= t + 1e-6)
                        v = value;
            return v;
        };

        // Each squirt is the record's share of the births so far less its
        // share before them, so a layer's records sum to each; StarCraft II
        // fires each key the playhead crosses.
        u64 so = 0;
        const std::vector<std::pair<f64, u32>> fired = FiredIn(births, play, so);
        wem::SubTrack squirt;
        const auto share = [&](u64 total) {
            const f64 t = static_cast<f64>(total);
            return std::llround(t * (births.before + births.weight)) - std::llround(t * births.before);
        };
        for (const auto& [at, count] : fired) {
            const u32 n = static_cast<u32>(share(so + count) - share(so));
            so += count;
            if (n > 0 && at <= play.seconds + 1e-6 &&
                scale(at, births.first ? births.rateReads : births.squirtsRead) > 0.0f)
                StepKey(squirt, at, n);
        }
        // What is born once the effect stops, from the start of a clip that
        // stops it (D§7.3).
        const bool stopping = !play.on && play.stops;
        if (stopping)
            for (const auto& [at, n] : births.stopped.squirts)
                if (n > 0 && at <= play.seconds + 1e-6)
                    StepKey(squirt, at, n);
        if (!squirt.times.empty())
            squirts.emplace_back(c, squirt.times.size() == 1 && squirt.times[0] == 0.0f
                                        ? squirt
                                        : HeldToEnd(squirt, play.seconds, true));

        // The rate, stepped: from the spawner's birth to its death where the
        // effect starts; where it runs on, on unless it has died; times the
        // multiplier.
        std::vector<std::pair<f64, f32>> base;
        if (stopping && births.stopped.rate > 0.0f) {
            const Births::Stopped& s = births.stopped;
            if (s.delay > 0.0)
                base.emplace_back(0.0, 0.0f);
            base.emplace_back(s.delay, s.rate);
            if (s.lasts > 0.0)
                base.emplace_back(s.delay + s.lasts, 0.0f);
        } else if (!play.on) {
            base = {{0.0, 0.0f}};
        } else if (play.starts) {
            if (births.delay > 0.0)
                base.emplace_back(0.0, 0.0f);
            base.emplace_back(births.delay, births.rate);
            if (births.lasts > 0.0)
                base.emplace_back(births.delay + births.lasts, 0.0f);
        } else if (play.after > 0.0f && births.lasts > 0.0) {
            // A window: the rest of it. An endless rate runs on as below, so
            // no lap starts with its delay.
            const f64 from = births.delay - play.after, to = from + births.lasts;
            if (to <= 0.0) {
                base = {{0.0, 0.0f}};
            } else {
                if (from > 0.0)
                    base.emplace_back(0.0, 0.0f);
                base.emplace_back(std::max(0.0, from), births.rate);
                base.emplace_back(to, 0.0f);
            }
        } else {
            base = {{0.0, births.lasts > 0.0 ? 0.0f : births.rate}};
        }
        std::vector<f64> times;
        for (const auto& [at, v] : base)
            times.push_back(at);
        if (births.rateReads)
            for (const auto& [at, v] : play.rate)
                times.push_back(at);
        std::sort(times.begin(), times.end());
        wem::SubTrack rate;
        f32 last = -1.0f;
        for (const f64 t : times) {
            if (t > play.seconds + 1e-6 && !rate.times.empty())
                break;
            f32 b = 0.0f;
            for (const auto& [at, v] : base)
                if (at <= t + 1e-9)
                    b = v;
            const f32 v = b * (stopping ? 1.0f : scale(t, births.rateReads));
            if (rate.times.empty() || v != last)
                StepKey(rate, t, v);
            last = v;
        }
        rateKeyed = rateKeyed || rate.times.size() != 1 || last != births.rate;
        rates.emplace_back(c, HeldToEnd(std::move(rate), play.seconds, false));
    }
    if (!squirts.empty()) {
        spec.keys.push_back(std::move(squirts));
        p.squirtAmount.animId = static_cast<u32>(spec.keys.size());
    }
    if (rateKeyed && (births.rate > 0.0f || births.stopped.rate > 0.0f)) {
        spec.keys.push_back(std::move(rates));
        p.emissionRate.animId = static_cast<u32>(spec.keys.size());
    }
}

void KeyLife(cross::Sc2BakedSprite& sprite, const LayerFit::Life& life,
             const std::vector<ClipPlay>& clips) {
    sprite.path.clear();
    if (life.places.empty())
        return;
    // A key a line through its neighbours draws within a five-hundredth of
    // the path's span is dropped, as the lib's loops drop theirs.
    f64 span = 0.0;
    for (const Vector3f& p : life.places)
        for (std::size_t l = 0; l < 3; ++l)
            span = std::max(span, std::abs(static_cast<f64>(p.data[l] - life.places.front().data[l])));
    const f64 tolerance = std::max(1e-4, 0.002 * span);
    for (u32 c = 0; c < clips.size(); ++c) {
        const ClipPlay& play = clips[c];
        if (play.global)
            continue;
        u64 before = 0;
        const std::vector<std::pair<f64, u32>> fired = FiredIn(life.births, play, before);
        std::vector<std::pair<f64, Vector3f>> keys;
        for (std::size_t i = 0; i < fired.size(); ++i) {
            const f64 from = fired[i].first;
            if (from > play.seconds + 1e-6)
                break;
            const f64 until = i + 1 < fired.size() ? fired[i + 1].first : play.seconds;
            // Held where the last life ended, up to this one's birth.
            if (!keys.empty() && keys.back().first < from - 2e-3)
                keys.emplace_back(from - 1e-3, keys.back().second);
            keys.emplace_back(from, life.places.front());
            for (std::size_t k = 0; k < life.places.size(); ++k) {
                const f64 at = from + static_cast<f64>(k + 1) * life.step;
                if (at > until + 1e-9)
                    break;
                keys.emplace_back(at, life.places[k]);
            }
        }
        if (keys.empty())
            continue;
        if (keys.front().first > 1e-6)
            keys.insert(keys.begin(), {0.0, keys.front().second});
        if (keys.back().first < play.seconds - 1e-6)
            keys.emplace_back(play.seconds, keys.back().second);
        // Greedy: from each kept key, as far as a line to a later one draws
        // every key between.
        std::vector<std::size_t> kept{0};
        for (std::size_t a = 0; a + 1 < keys.size();) {
            std::size_t b = a + 1;
            for (std::size_t e = a + 2; e < keys.size(); ++e) {
                bool fits = true;
                for (std::size_t m = a + 1; m < e && fits; ++m) {
                    const f64 f = (keys[m].first - keys[a].first) / (keys[e].first - keys[a].first);
                    for (std::size_t l = 0; l < 3; ++l) {
                        const f64 from = keys[a].second.data[l], to = keys[e].second.data[l];
                        fits = fits && std::abs(from + (to - from) * f - keys[m].second.data[l]) <= tolerance;
                    }
                }
                if (!fits)
                    break;
                b = e;
            }
            kept.push_back(b);
            a = b;
        }
        wem::SubTrack t;
        t.interp = wem::Interpolation::Linear;
        for (const std::size_t k : kept) {
            t.times.push_back(static_cast<f32>(keys[k].first));
            const f32 v[3] = {keys[k].second.x, keys[k].second.y, keys[k].second.z};
            const auto* raw = reinterpret_cast<const u8*>(v);
            t.values.insert(t.values.end(), raw, raw + sizeof v);
        }
        sprite.path.emplace_back(c, std::move(t));
    }
}

void KeyVanish(cross::Sc2ParticleSpec& spec, const LayerFit::Life& life,
               const std::vector<ClipPlay>& clips) {
    if (life.places.empty())
        return;
    // Its last place is found a step past its life; the step after, nothing.
    const f64 lives = static_cast<f64>(life.places.size() + 1) * life.step;
    for (u32 c = 0; c < clips.size(); ++c) {
        const ClipPlay& play = clips[c];
        if (play.global)
            continue;
        u64 before = 0;
        const std::vector<std::pair<f64, u32>> fired = FiredIn(life.births, play, before);
        // Shown up to the first birth: what lives then came before the clip.
        std::vector<std::pair<f64, f32>> shown{{0.0, 1.0f}};
        for (std::size_t i = 0; i < fired.size() && fired[i].first <= play.seconds + 1e-6; ++i) {
            const f64 from = fired[i].first, until = from + lives;
            if (shown.back().second == 0.0f)
                shown.emplace_back(from, 1.0f);
            if (until < play.seconds && (i + 1 == fired.size() || fired[i + 1].first > until))
                shown.emplace_back(until, 0.0f);
        }
        if (shown.size() == 1)
            continue;
        // A fade keys only the clips that stop the effect (`KeyFade`), and
        // a head is born only in those that play it: no clip has both.
        for (cross::Sc2Keyed* keyed : {&spec.colourKeys, &spec.coverageKeys}) {
            if (std::any_of(keyed->begin(), keyed->end(),
                            [&](const auto& k) { return k.first == c; }))
                continue;
            wem::SubTrack t;
            for (const auto& [at, v] : shown)
                StepKey(t, at, v);
            keyed->emplace_back(c, HeldToEnd(std::move(t), static_cast<f32>(play.seconds), false));
        }
    }
}

void KeyFade(cross::Sc2ParticleSpec& spec, const Fade& fade, const std::vector<ClipPlay>& clips,
             bool defaultOn) {
    const auto keyed = [&](const std::vector<std::pair<f64, f32>>& keys, cross::Sc2Keyed& out) {
        out.clear();
        if (keys.empty())
            return;
        for (u32 c = 0; c < clips.size(); ++c) {
            const ClipPlay& play = clips[c];
            if (play.on || play.global)
                continue;
            const bool held = defaultOn && !play.stops;
            const f32 end = play.seconds;
            wem::SubTrack t;
            t.interp = wem::Interpolation::Linear;
            const auto put = [&t](f64 at, f32 v) {
                t.times.push_back(static_cast<f32>(at));
                const auto* raw = reinterpret_cast<const u8*>(&v);
                t.values.insert(t.values.end(), raw, raw + sizeof v);
            };
            if (held || end <= 0.0f) {
                put(0.0, held ? keys.back().second : keys.front().second);
            } else {
                for (std::size_t k = 0; k < keys.size(); ++k) {
                    if (keys[k].first <= end + 1e-6) {
                        put(keys[k].first, keys[k].second);
                        continue;
                    }
                    const auto& [t0, v0] = keys[k - 1];
                    const auto& [t1, v1] = keys[k];
                    put(end, static_cast<f32>(v0 + (v1 - v0) * (end - t0) / (t1 - t0)));
                    break;
                }
            }
            out.emplace_back(c, HeldToEnd(std::move(t), end, false));
        }
    };
    keyed(fade.colour, spec.colourKeys);
    keyed(fade.coverage, spec.coverageKeys);
}

Lanes Keys3::At(f64 x) const {
    Lanes v{};
    // `InterpolateValue` mode 3 (mode 0 at no hold).
    const f64 m = std::clamp(midTime, 1e-6, 1.0 - 1e-6);
    if (bezier) {
        // Mode 2 on the control point `M3_ConvertColorNode` solves for.
        for (std::size_t k = 0; k < 4; ++k) {
            const f64 c = (mid[k] - (1.0 - m) * (1.0 - m) * start[k] - m * m * end[k]) /
                          (2.0 * m * (1.0 - m));
            v[k] = (1.0 - x) * (1.0 - x) * start[k] + 2.0 * x * (1.0 - x) * c + x * x * end[k];
        }
        return v;
    }
    const f64 t0 = std::max(m - hold, 1e-6), t1 = std::min(m + hold, 1.0 - 1e-6);
    for (std::size_t k = 0; k < 4; ++k)
        v[k] = x < t0   ? start[k] + (mid[k] - start[k]) * (x / t0)
               : x < t1 ? mid[k]
                        : mid[k] + (end[k] - mid[k]) * ((x - t1) / (1.0 - t1));
    return v;
}

Keys3 FitKeys3(const std::vector<f64>& at, const std::vector<Lanes>& samples, u8 width,
               bool bezier, const std::vector<f64>* weights, const Lanes& cost) {
    Keys3 best;
    best.error = std::numeric_limits<f64>::infinity();
    if (at.empty() || samples.size() != at.size())
        return best;
    const bool weighted = weights != nullptr && weights->size() == at.size();
    const auto weight = [&](std::size_t i) { return weighted ? (*weights)[i] : 1.0; };
    // A free key stays within [0, 1], or the samples' range past it.
    Lanes least{}, most{1.0, 1.0, 1.0, 1.0};
    for (const Lanes& v : samples)
        for (std::size_t k = 0; k < 4; ++k) {
            least[k] = std::min(least[k], v[k]);
            most[k] = std::max(most[k], v[k]);
        }
    // The ends are the curve's ends. For a mid time m, each sample's line is
    // A + B·mid, so the mid is a least-squares fit, lane by lane.
    std::vector<f64> times;
    for (u32 k = 1; k < 50; ++k)
        times.push_back(k / 50.0);
    for (const f64 a : at)
        if (a > 0.0 && a < kMidTimeCap)
            times.push_back(a);
    // A hold, where one helps: the mid value over [m − h, m + h].
    constexpr f64 kHolds[] = {0.0, 0.02, 0.05, 0.1, 0.15, 0.2, 0.25, 0.3, 0.35, 0.4, 0.45};
    for (const f64 m : times)
        for (const f64 h : kHolds) {
            if (h > 0.0 && (m - h < 0.01 || m + h > 0.99))
                continue;
            Keys3 c;
            c.midTime = m;
            c.hold = h;
            c.start = samples.front();
            c.end = samples.back();
            const f64 t0 = m - h, t1 = m + h;
            for (std::size_t k = 0; k < width; ++k) {
                f64 num = 0.0, den = 0.0;
                for (std::size_t i = 0; i < at.size(); ++i) {
                    const f64 x = at[i];
                    // Each sample's value as a + b·mid.
                    const f64 b = x < t0   ? x / t0
                                  : x < t1 ? 1.0
                                           : 1.0 - (x - t1) / (1.0 - t1);
                    const f64 a = x < t0   ? c.start[k] * (1.0 - x / t0)
                                  : x < t1 ? 0.0
                                           : c.end[k] * ((x - t1) / (1.0 - t1));
                    num += b * (samples[i][k] - a);
                    den += b * b;
                }
                c.mid[k] = den > 0.0 ? num / den : samples[samples.size() / 2][k];
            }
            const auto score = [&](Keys3& k3) {
                k3.error = 0.0;
                for (std::size_t i = 0; i < at.size(); ++i) {
                    const Lanes v = k3.At(at[i]);
                    for (std::size_t k = 0; k < width; ++k)
                        k3.error = std::max(k3.error, weight(i) * cost[k] *
                                                          std::abs(v[k] - samples[i][k]));
                }
            };
            score(c);
            // A hold only where it does better by a thousandth of the curve.
            if (c.error < best.error - (h > 0.0 ? 1e-3 : 0.0))
                best = c;
            if (!weighted)
                continue;
            // Weighted, the three keys together as well, each sample p·start +
            // q·mid + r·end; a key the weights say nothing of stays where the
            // curve puts it.
            Keys3 loose = c;
            for (std::size_t k = 0; k < width; ++k) {
                f64 A[3][4] = {};
                for (std::size_t i = 0; i < at.size(); ++i) {
                    const f64 x = at[i];
                    const f64 phi[3] = {x < t0 ? 1.0 - x / t0 : 0.0,
                                        x < t0   ? x / t0
                                        : x < t1 ? 1.0
                                                 : 1.0 - (x - t1) / (1.0 - t1),
                                        x < t1 ? 0.0 : (x - t1) / (1.0 - t1)};
                    const f64 w2 = weight(i) * weight(i);
                    for (int r = 0; r < 3; ++r) {
                        for (int q = 0; q < 3; ++q)
                            A[r][q] += w2 * phi[r] * phi[q];
                        A[r][3] += w2 * phi[r] * samples[i][k];
                    }
                }
                const f64 pinned[3] = {c.start[k], c.mid[k], c.end[k]};
                const f64 ridge = 1e-6 * (A[0][0] + A[1][1] + A[2][2]) + 1e-12;
                for (int r = 0; r < 3; ++r) {
                    A[r][r] += ridge;
                    A[r][3] += ridge * pinned[r];
                }
                for (int p = 0; p < 3; ++p)
                    for (int r = p + 1; r < 3; ++r) {
                        const f64 f = A[r][p] / A[p][p];
                        for (int q = p; q < 4; ++q)
                            A[r][q] -= f * A[p][q];
                    }
                f64 key[3];
                for (int r = 2; r >= 0; --r) {
                    f64 sum = A[r][3];
                    for (int q = r + 1; q < 3; ++q)
                        sum -= A[r][q] * key[q];
                    key[r] = std::clamp(sum / A[r][r], least[k], most[k]);
                }
                loose.start[k] = key[0];
                loose.mid[k] = key[1];
                loose.end[k] = key[2];
            }
            score(loose);
            if (loose.error < best.error - (h > 0.0 ? 1e-3 : 0.0))
                best = loose;
        }
    if (!bezier)
        return best;
    // The quadratic through the mid at m: each sample A + B·mid as well.
    for (const f64 m : times) {
        Keys3 c;
        c.midTime = m;
        c.bezier = true;
        c.start = samples.front();
        c.end = samples.back();
        const f64 w = 2.0 * m * (1.0 - m);
        for (std::size_t k = 0; k < width; ++k) {
            f64 num = 0.0, den = 0.0;
            for (std::size_t i = 0; i < at.size(); ++i) {
                const f64 x = at[i];
                const f64 b = 2.0 * x * (1.0 - x) / w;
                const f64 a = (1.0 - x) * (1.0 - x) * c.start[k] + x * x * c.end[k] -
                              b * ((1.0 - m) * (1.0 - m) * c.start[k] + m * m * c.end[k]);
                num += b * (samples[i][k] - a);
                den += b * b;
            }
            c.mid[k] = den > 0.0 ? num / den : samples[samples.size() / 2][k];
        }
        for (std::size_t i = 0; i < at.size(); ++i) {
            const Lanes v = c.At(at[i]);
            for (std::size_t k = 0; k < width; ++k)
                c.error =
                    std::max(c.error, weight(i) * cost[k] * std::abs(v[k] - samples[i][k]));
        }
        if (c.error < best.error - 1e-3)
            best = c;
    }
    return best;
}

namespace {

/// What one instance of a spawner kicks of an event: at its birth, and on each
/// step after it until its own clock ends it.
struct SpawnerKicks {
    u32 atBirth = 0;
    std::vector<u32> frames; ///< One per step, from its birth.
    bool dies = false;
    std::string why;
    /// The share of its first frame the first spawn lives (`KickTimes`).
    f64 share = 1.0;
    /// How far apart the places its kicks hand lie: the diagonal of their
    /// box, 0 for a spawner that stands.
    f64 spread = 0.0;
};

/// @p layer's programs read the running index its spawner's kick hands it
/// (`corn_dag::Scene::spawnIndex`).
bool ReadsSpawnIndex(const corn_read::Layer& layer) {
    for (const auto* program : {&layer.init, &layer.evolve})
        if (*program)
            for (const corn_read::DagNode& n : (*program)->nodes)
                if (n.op == corn_read::NodeOp::Call &&
                    n.name.rfind("extractPayloadElementI", 0) == 0)
                    return true;
    return false;
}

/// One instance of @p spawner born on frame @p born (30 Hz from the effect's
/// start), stepped as the runtime steps it up to frame @p last: its clock is
/// its `self.invLife`, advanced before each step, or its step's store to
/// `self.lifeRatio`; it steps once more on the frame it reaches 1, then dies.
/// Its first step is @p share of a frame, its clock's and its `scene.dt`
/// (the runtime's newborn share, B2). From frame @p stop on the effect is
/// stopped: not running, its age held. The emitter flies along x at
/// @p speed sim units a second from the effect's start. Its own spawner's
/// kick hands it @p index (`Scene::spawnIndex`). With @p ground, its rays hit
/// a plane at that height (`Scene::ground`); otherwise all miss.
constexpr u32 kNeverStops = ~0u;
SpawnerKicks StepSpawner(const corn_read::EffectModel& model, const corn_read::Layer& spawner,
                         const corn_read::EventSlot& slot, u32 born, u32 last, u64 seed = 0x5EEDull,
                         f64 share = 1.0, u32 stop = kNeverStops, f64 speed = 0.0,
                         std::optional<f64> index = std::nullopt,
                         std::optional<f64> ground = std::nullopt) {
    SpawnerKicks out;
    // The evaluator names a kicked event as the program does (`__e_` first).
    const auto named = [](const std::string& event, const std::string& name) {
        return event == name || event == "__e_" + name;
    };
    const f64 dt = 1.0 / 30.0;
    bool kicked = false;
    std::array<f64, 3> lo{}, hi{};
    bool placed = false;
    const auto ours = [&](const corn_dag::Evaluator& e) {
        u32 n = 0;
        // A name no slot holds: a lone one is taken as this slot's.
        const auto mine = [&](const std::string& event) {
            bool known = false;
            for (const corn_read::EventSlot& s : model.eventSlots)
                known = known || named(event, s.name);
            return named(event, slot.name) || (!known && e.Kicked().size() == 1);
        };
        for (const auto& [event, count] : e.Kicked()) {
            if (mine(event)) {
                n += count;
                if (const auto it = e.KickTimes().find(event);
                    !kicked && count > 0 && it != e.KickTimes().end()) {
                    out.share = it->second / dt;
                    kicked = true;
                }
            }
        }
        for (const corn_dag::Evaluator::Handing& h : e.Handed()) {
            const auto at = h.elements.find("Position");
            if (h.count == 0 || at == h.elements.end() || !mine(h.event))
                continue;
            for (std::size_t k = 0; k < 3; ++k) {
                lo[k] = placed ? std::min(lo[k], at->second.v[k]) : at->second.v[k];
                hi[k] = placed ? std::max(hi[k], at->second.v[k]) : at->second.v[k];
            }
            placed = true;
            out.spread =
                std::sqrt((hi[0] - lo[0]) * (hi[0] - lo[0]) + (hi[1] - lo[1]) * (hi[1] - lo[1]) +
                          (hi[2] - lo[2]) * (hi[2] - lo[2]));
        }
        return n;
    };
    corn_dag::Fields fields;
    fields["self.lifeRatio"] = corn_dag::Value{};
    corn_dag::Rng rng(seed);
    corn_dag::Scene scene;
    // At its birth, the frame's end less what its kick left of it: the game's
    // `scene.time` and `effect.age` less the window's end (B2).
    scene.time = (born + 1.0 - share) * dt;
    scene.effectAge = std::max(0.0, (std::min(born, stop) + 1.0 - share) * dt);
    scene.running = born < stop;
    scene.emitter.t = {speed * scene.time, 0.0, 0.0};
    scene.spawnIndex = index;
    scene.ground = ground;
    // Born with the time its kick left it: what a kick at its birth hands on.
    scene.dt = dt * share;
    // Without its collision and turbulence, as its particles' motion is read
    // (`corn_dag::Calmed`, ledgered).
    scene.calm = true;
    if (spawner.init) {
        corn_dag::Evaluator init(model, spawner, *spawner.init);
        if (!init.Run(fields, scene, rng)) {
            out.why = "its spawner runs an operation the evaluator does not";
            for (const std::string& u : init.Unsupported())
                out.why += ": " + u;
            return out;
        }
        out.atBirth = ours(init);
    }
    if (!spawner.evolve)
        return out;
    corn_dag::Evaluator evolve(model, spawner, *spawner.evolve);
    const auto invLifeIt = fields.find("self.invLife");
    const f64 invLife = invLifeIt != fields.end() ? invLifeIt->second.v[0] : 0.0;
    const bool writesLife = spawner.evolve->StoreOf("self.lifeRatio") >= 0;
    // Summed in f32, as the runtime sums it: fifteen steps of 2/30 reach 1
    // there, and fall short of it in f64 (a step more, and its kicks).
    f32 lifeRatio = 0.0f;
    for (u32 f = born; f < last && !out.dies; ++f) {
        const f32 step = static_cast<f32>(dt) * (f == born ? static_cast<f32>(share) : 1.0f);
        scene.dt = step;
        scene.time = (f + 1) * dt;
        scene.effectAge = (std::min(f, stop) + 1) * dt;
        scene.running = f < stop;
        scene.emitter.t = {speed * scene.time, 0.0, 0.0};
        lifeRatio += step * static_cast<f32>(invLife);
        if (!(lifeRatio < 1.0f))
            lifeRatio = 1.0f;
        const bool living = lifeRatio < 1.0f;
        fields["self.lifeRatio"] = corn_dag::Value{{lifeRatio, 0.0, 0.0, 0.0}};
        const auto run = [&] {
            if (evolve.Run(fields, scene, rng))
                return true;
            out.why = "its spawner runs an operation the evaluator does not";
            for (const std::string& u : evolve.Unsupported())
                out.why += ": " + u;
            return false;
        };
        if (!run())
            return out;
        out.frames.push_back(ours(evolve));
        if (writesLife)
            lifeRatio = static_cast<f32>(std::min(fields["self.lifeRatio"].v[0], 1.0));
        const bool killed = evolve.Killed();
        // Killed before its clock ran out, on a layer that evolves on its
        // death: the game steps it once more in that frame, at life ratio 1
        // in an empty window, and its OnDeath fires (B1).
        if (killed && living && spawner.needsEvolveOnDeath) {
            scene.dt = 0.0;
            fields["self.lifeRatio"] = corn_dag::Value{{1.0, 0.0, 0.0, 0.0}};
            if (!run())
                return out;
            out.frames.back() += ours(evolve);
        }
        if (killed || !(lifeRatio < 1.0f))
            out.dies = true;
    }
    return out;
}

/// What each particle of @p head kicks of @p slot's event a second as it
/// lives, its birth's and its death's kicks aside: StarCraft II's trail rate
/// (D§7.4), the mean of eight seeds over a ground at the emitter's height
/// (a head that hits it dies there, as StarCraft II's on the terrain, and a
/// falling one lays more a second the longer it falls). 0 where it kicks none
/// as it lives; where
/// the places its kicks hand lie within two Warcraft III units (a head that
/// stands lays them where it stands, as its children cross already); or
/// where over a ground at the emitter's height it kicks under half as many a
/// second (its hits, which a calm scene, every ray missing, reads as kicks
/// on every step).
f64 TrailRate(const corn_read::EffectModel& model, const corn_read::Layer& head,
              const corn_read::EventSlot& slot) {
    constexpr u32 kFrames = 180;
    constexpr f64 kStands = 0.02;
    f64 spread = 0.0;
    const auto rate = [&](std::optional<f64> ground) {
        f64 kicks = 0.0, frames = 0.0;
        for (u32 s = 0; s < 8; ++s) {
            const SpawnerKicks k = StepSpawner(model, head, slot, 0, kFrames, 0x5EEDull + s, 1.0,
                                               kNeverStops, 0.0, std::nullopt, ground);
            if (!k.why.empty())
                return 0.0;
            const std::size_t lived = k.frames.size() - (k.dies && !k.frames.empty() ? 1 : 0);
            for (std::size_t f = 0; f < lived; ++f)
                kicks += k.frames[f];
            frames += static_cast<f64>(lived);
            spread = std::max(spread, k.spread);
        }
        return frames > 0.0 ? kicks * 30.0 / frames : 0.0;
    };
    const f64 calm = rate(std::nullopt);
    if (!(calm > 0.0) || spread <= kStands)
        return 0.0;
    // Over the ground its life ends as it hits, so its rate is that life's.
    const f64 grounded = rate(0.0);
    return grounded < 0.5 * calm ? 0.0 : grounded;
}

/// The spatial layers @p layer's programs call @p call on: `closestF3` reads
/// a place from one, `insert` files one (D§9.7).
std::vector<std::string> SpatialLayers(const corn_read::Layer& layer, std::string_view call) {
    std::vector<std::string> out;
    for (const auto* program : {&layer.init, &layer.evolve})
        if (*program)
            for (const corn_read::DagNode& n : (*program)->nodes)
                if (n.op == corn_read::NodeOp::Call && n.name == call && !n.object.empty() &&
                    std::find(out.begin(), out.end(), n.object) == out.end())
                    out.push_back(n.object);
    return out;
}

/// The share of @p head's kicks of @p headSlot that @p relay, which they
/// spawn, passes on to @p slot: a layer that draws nothing and kicks only as
/// it is born, handing on the place it was handed, so what it spawns is born
/// where @p head kicked (P3.3: Starfall's puffs, every fifth of a falling
/// star's). Each head instance hands its kicks their running index from 0
/// (`IndicesHanded`), which the relay may test; the share is over those of
/// eight seeds. 0 where @p relay is no such layer. @p first: it passes on
/// the first, which a head kicks as it is born. @p follows: it hands no
/// place, and @p child finds its place in a spatial layer @p head files
/// (Lightning Shield's sparks, on their orb as it goes).
f64 RelayShare(const corn_read::EffectModel& model, const corn_read::Layer& head,
               const corn_read::EventSlot& headSlot, const corn_read::Layer& relay,
               const corn_read::EventSlot& slot, const corn_read::Layer* child, bool& first,
               bool& follows) {
    first = follows = false;
    if (relay.Drawn() || relay.parentEvents.size() != 1 || !relay.init)
        return 0.0;
    constexpr u32 kMostKicks = 4096;
    constexpr u64 kSeed = 0x5EEDull;
    // What the relay kicks for the i-th of a head's kicks; none as it lives.
    std::vector<u32> passes;
    const auto passed = [&](u32 i) -> std::optional<u32> {
        while (passes.size() <= i) {
            const SpawnerKicks k = StepSpawner(model, relay, slot, 0, 8, kSeed, 1.0, kNeverStops,
                                               0.0, static_cast<f64>(passes.size()));
            if (!k.why.empty() || std::any_of(k.frames.begin(), k.frames.end(),
                                              [](u32 n) { return n > 0; }))
                return std::nullopt;
            passes.push_back(k.atBirth);
        }
        return passes[i];
    };
    if (!passed(0))
        return 0.0;
    u64 kicks = 0, on = 0;
    for (u32 s = 0; s < 8; ++s) {
        const SpawnerKicks k = StepSpawner(model, head, headSlot, 0, 180, kSeed + s);
        if (!k.why.empty())
            return 0.0;
        u64 n = k.atBirth;
        for (const u32 f : k.frames)
            n += f;
        n = std::min<u64>(n, kMostKicks);
        for (u32 i = 0; i < n; ++i) {
            const std::optional<u32> p = passed(i);
            if (!p)
                return 0.0;
            on += *p;
        }
        kicks += n;
    }
    if (kicks == 0 || on == 0)
        return 0.0;
    // It hands on the place it was handed: a kick it passes, read handed a
    // place off the emitter, hands that place.
    u32 passing = 0;
    while (passing < passes.size() && passes[passing] == 0)
        ++passing;
    corn_dag::Evaluator init(model, relay, *relay.init);
    corn_dag::Fields fields;
    fields["self.lifeRatio"] = corn_dag::Value{};
    corn_dag::Rng rng(kSeed);
    corn_dag::Scene scene;
    scene.calm = true;
    scene.spawnIndex = static_cast<f64>(passing);
    constexpr std::array<f64, 3> kMark{1.25, -2.5, 3.75};
    scene.handedAt = kMark;
    if (!init.Run(fields, scene, rng))
        return 0.0;
    bool filed = false;
    if (child != nullptr) {
        const std::vector<std::string> files = SpatialLayers(head, "insert");
        for (const std::string& s : SpatialLayers(*child, "closestF3"))
            filed = filed || std::find(files.begin(), files.end(), s) != files.end();
    }
    bool hands = false;
    for (const corn_dag::Evaluator::Handing& h : init.Handed()) {
        if (h.count == 0 || (h.event != slot.name && h.event != "__e_" + slot.name))
            continue;
        const auto at = h.elements.find("Position");
        if (at == h.elements.end()) {
            if (!filed)
                return 0.0;
            follows = hands = true;
            continue;
        }
        for (std::size_t k = 0; k < 3; ++k)
            if (std::abs(at->second.v[k] - kMark[k]) > 1e-6)
                return 0.0;
        hands = true;
    }
    first = hands && passing == 0;
    return hands ? static_cast<f64>(on) / static_cast<f64>(kicks) : 0.0;
}

/// What an event slot reaches through a relay (`RelayShare`): the head that
/// spawns its spawner, the head's event, and the share passed on.
struct Relayed {
    std::size_t head = 0, headSlot = 0;
    f64 share = 0.0;
    bool first = false, follows = false;
};

/// @p slot's spawner as a relay of its own spawner for @p child, where it is
/// one.
std::optional<Relayed> RelayedBy(const corn_read::EffectModel& model, const corn_read::EventSlot& slot,
                                 const corn_read::Layer& child) {
    const i32 r = slot.parentLayer;
    if (r < 0 || static_cast<std::size_t>(r) >= model.layers.size())
        return std::nullopt;
    const corn_read::Layer& relay = model.layers[static_cast<std::size_t>(r)];
    if (relay.Drawn() || relay.parentEvents.size() != 1)
        return std::nullopt;
    const i32 e = relay.parentEvents[0];
    if (e < 0 || static_cast<std::size_t>(e) >= model.eventSlots.size())
        return std::nullopt;
    const corn_read::EventSlot& headSlot = model.eventSlots[static_cast<std::size_t>(e)];
    const i32 g = headSlot.parentLayer;
    if (g < 0 || static_cast<std::size_t>(g) >= model.layers.size())
        return std::nullopt;
    Relayed out{static_cast<std::size_t>(g), static_cast<std::size_t>(e)};
    out.share = RelayShare(model, model.layers[out.head], headSlot, relay, slot, &child, out.first,
                           out.follows);
    if (!(out.share > 0.0))
        return std::nullopt;
    return out;
}

/// Where a head that lives and dies (D§12.3) files its place in spatial
/// layer @p layer over one life from its birth @p born seconds into the
/// effect: a place a frame, each what the layer's readers find a frame later
/// (the runtime reads the last frame's filings). The same over eight seeds,
/// within a hundredth of its span, or none (`why`). @p follows: the place
/// moves with the emitter; @p worldAxes: off the axis, it keeps the world's
/// axes as the emitter turns. @p settles: it never dies, but comes to rest
/// (a breath's head, on the curve it walks once): its places up to there,
/// still after. @p spread: a head that dies drew its path per instance (the
/// steam tank's impact, on a ring about the emitter), and StarCraft II keys
/// one: the places are their mean over seeds, the draws this far from it
/// (RMS).
struct HeadPath {
    std::vector<std::array<f64, 3>> places;
    bool follows = false, worldAxes = false, settles = false;
    f64 spread = 0.0;
    std::string why;
};

HeadPath ReadHeadPath(const corn_read::EffectModel& model, const corn_read::Layer& head,
                      const std::string& layer, f64 born) {
    HeadPath out;
    constexpr f64 dt = 1.0 / 30.0;
    constexpr u32 kLongest = 3600;
    constexpr std::array<f64, 3> kMoved{1.5, -2.5, 0.75};
    const f64 c = std::cos(0.7), s = std::sin(0.7);
    std::string failed;
    bool died = false;
    const auto run = [&](u64 seed, bool moved, bool turned)
        -> std::optional<std::vector<std::array<f64, 3>>> {
        died = false;
        failed = "it files no place a step";
        if (!head.evolve)
            return std::nullopt;
        failed = "it runs an operation the evaluator does not";
        corn_dag::Fields fields;
        fields["self.lifeRatio"] = corn_dag::Value{};
        corn_dag::Rng rng(seed);
        corn_dag::Scene scene;
        scene.calm = true;
        if (moved)
            scene.emitter.t = kMoved;
        if (turned)
            scene.emitter.r = {{{c, -s, 0.0}, {s, c, 0.0}, {0.0, 0.0, 1.0}}};
        scene.time = scene.effectAge = born;
        if (head.init) {
            corn_dag::Evaluator init(model, head, *head.init);
            if (!init.Run(fields, scene, rng))
                return std::nullopt;
        }
        corn_dag::Evaluator evolve(model, head, *head.evolve);
        const auto it = fields.find("self.invLife");
        const f64 invLife = it != fields.end() ? it->second.v[0] : 0.0;
        const bool writesLife = head.evolve->StoreOf("self.lifeRatio") >= 0;
        std::vector<std::array<f64, 3>> places;
        // Summed in f32, as the runtime sums it (`StepSpawner`).
        f32 lifeRatio = 0.0f;
        for (u32 f = 0; f < kLongest; ++f) {
            scene.dt = dt;
            scene.time = scene.effectAge = born + (f + 1) * dt;
            lifeRatio = std::min(1.0f, lifeRatio + static_cast<f32>(dt * invLife));
            fields["self.lifeRatio"] = corn_dag::Value{{lifeRatio, 0.0, 0.0, 0.0}};
            if (!evolve.Run(fields, scene, rng))
                return std::nullopt;
            const auto filing = std::find_if(evolve.Filed().begin(), evolve.Filed().end(),
                                             [&](const corn_dag::Evaluator::Filing& g) { return g.layer == layer; });
            if (filing == evolve.Filed().end()) {
                failed = "it files no place a step";
                return std::nullopt;
            }
            places.push_back({filing->place.v[0], filing->place.v[1], filing->place.v[2]});
            if (writesLife)
                lifeRatio = static_cast<f32>(std::min(fields["self.lifeRatio"].v[0], 1.0));
            if (evolve.Killed() || !(lifeRatio < 1.0f)) {
                died = true;
                return places;
            }
        }
        return places;
    };
    std::optional<std::vector<std::array<f64, 3>>> rest = run(0x5EEDull, false, false);
    if (!rest || rest->empty()) {
        out.why = failed;
        return out;
    }
    std::array<f64, 3> lo = rest->front(), hi = rest->front();
    for (const auto& p : *rest)
        for (std::size_t l = 0; l < 3; ++l) {
            lo[l] = std::min(lo[l], p[l]);
            hi[l] = std::max(hi[l], p[l]);
        }
    const f64 tolerance =
        std::max(1e-3, 0.01 * std::hypot(hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]));
    // Never dead: its way up to where it stays, a second still at least.
    if (!died) {
        const std::array<f64, 3> end = rest->back();
        std::size_t moving = 0;
        for (std::size_t k = 0; k < rest->size(); ++k)
            if (std::hypot((*rest)[k][0] - end[0], (*rest)[k][1] - end[1], (*rest)[k][2] - end[2]) >
                tolerance)
                moving = k + 1;
        if (moving + 30 > rest->size()) {
            out.why = "it never dies";
            return out;
        }
        rest->resize(moving + 1);
        out.settles = true;
    }
    // @p a against @p b, each of @p a's places less @p by; @p a as long as
    // @p b at least, a head that never dies read as far.
    const auto same = [&](const std::vector<std::array<f64, 3>>& a,
                          const std::vector<std::array<f64, 3>>& b, std::array<f64, 3> by) {
        if (a.size() < b.size() || (a.size() != b.size() && !out.settles))
            return false;
        for (std::size_t k = 0; k < b.size(); ++k)
            if (std::hypot(a[k][0] - by[0] - b[k][0], a[k][1] - by[1] - b[k][1],
                           a[k][2] - by[2] - b[k][2]) > tolerance)
                return false;
        return true;
    };
    bool drawn = false;
    for (u64 seed = 1; seed < 8 && !drawn; ++seed) {
        const auto other = run(0x5EEDull + seed, false, false);
        if (!other) {
            out.why = "its path is not the same over seeds";
            return out;
        }
        drawn = !same(*other, *rest, {});
    }
    std::vector<std::array<f64, 3>> mean;
    if (drawn) {
        if (out.settles) {
            out.why = "its path is not the same over seeds";
            return out;
        }
        constexpr u64 kDraws = 32;
        std::vector<std::vector<std::array<f64, 3>>> draws{*rest};
        for (u64 seed = 1; seed < kDraws; ++seed) {
            auto other = run(0x5EEDull + seed, false, false);
            if (!other || !died || other->size() != rest->size()) {
                out.why = "its path is not the same over seeds, nor its life";
                return out;
            }
            draws.push_back(std::move(*other));
        }
        mean.assign(rest->size(), {});
        for (const auto& d : draws)
            for (std::size_t k = 0; k < d.size(); ++k)
                for (std::size_t l = 0; l < 3; ++l)
                    mean[k][l] += d[k][l] / static_cast<f64>(kDraws);
        f64 sum = 0.0;
        for (const auto& d : draws)
            for (std::size_t k = 0; k < d.size(); ++k)
                sum += std::pow(d[k][0] - mean[k][0], 2.0) + std::pow(d[k][1] - mean[k][1], 2.0) +
                       std::pow(d[k][2] - mean[k][2], 2.0);
        out.spread = std::sqrt(sum / static_cast<f64>(kDraws * rest->size()));
    }
    const auto moved = run(0x5EEDull, true, false);
    if (!moved) {
        out.why = failed;
        return out;
    }
    out.follows = same(*moved, *rest, kMoved);
    if (!out.follows && !same(*moved, *rest, {})) {
        out.why = "its place reads the emitter other than as its place";
        return out;
    }
    out.places = drawn ? std::move(mean) : *rest;
    bool off = false;
    for (const auto& p : out.places)
        off = off || std::hypot(p[0], p[1]) > 1e-3;
    if (const auto turned = run(0x5EEDull, false, true))
        out.worldAxes = off && same(*turned, *rest, {});
    return out;
}

/// @p spec drawing nothing: a head that only lays its trail (P3.1).
void Hide(cross::Sc2ParticleSpec& spec) {
    m3::ParticleEmitter& p = spec.record;
    for (auto* size : {&p.sizeAnimation, &p.sizeRandomAnimation}) {
        size->initValue = {0.0f, 0.0f, 0.0f};
        size->animId = 0;
    }
    p.sizeRandomEnable = 0;
    for (auto* colour : {&p.colorStart, &p.colorMid, &p.colorEnd, &p.colorStartRandom,
                         &p.colorMidRandom, &p.colorEndRandom})
        colour->initValue.a = 0;
    spec.look = cross::Sc2Look{};
    spec.look.blend = m3::BlendMode::AlphaAdd;
    p.flags &= ~m3::ParticleFlag::Sort;
    spec.colourKeys.clear();
    spec.coverageKeys.clear();
}

/// The turbulence's drift (`MotionReading::Drift`) as StarCraft II's noise
/// (P2.7, D§9.5): an offset of `amplitude`, ramped in to `edge` of life, times
/// the game's Perlin table at (age in seconds × `frequency`, life ×
/// `coherence` + a phase drawn in [0, `coherence`)), as `CpuVertexBody` adds
/// it. The amplitude by least squares on the drift's RMS over life, the rest
/// by a search: of the settings within Rule A of that RMS, the one whose
/// errors on it, on its rate and on its births' correlation sum least; else
/// the nearest RMS.
struct NoisePlan {
    f32 amplitude = 0.0f, frequency = 0.0f, coherence = 0.0f, edge = 0.0f;
    LayerFit::Noise fit;
};

NoisePlan FitNoise(const corn_dag::MotionReading::Drift& drift, const std::vector<f64>& lives) {
    NoisePlan out;
    const std::size_t rows = drift.at.size();
    f64 peak = 0.0, ratePeak = 0.0;
    for (std::size_t k = 0; k < rows; ++k) {
        peak = std::max(peak, drift.rms[k]);
        ratePeak = std::max(ratePeak, drift.rate[k]);
    }
    if (rows < 3 || peak <= 0.0 || lives.empty())
        return out;
    constexpr std::size_t kBirths = 96;
    constexpr f64 kTau = 0.1;
    f64 meanLife = 0.0;
    for (const f64 l : lives)
        meanLife += l / static_cast<f64>(lives.size());
    const renderer::sc2::NoiseTable& table = renderer::sc2::GlobalNoiseTable();
    bool bestPass = false;
    f64 bestKey = std::numeric_limits<f64>::infinity();
    for (const f64 cells : {0.0, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0})
        for (const f64 coherence : {0.0, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0}) {
            if (cells == 0.0 && coherence == 0.0)
                continue;
            const f64 frequency = cells / meanLife;
            // Per row, over StarCraft II's births: the mean |N|², and the
            // rate's mean square in three terms, |N_k|², N_k·N_k−1 and
            // |N_k−1|² over the row's span in seconds squared.
            std::vector<f64> n2(rows, 0.0), a(rows, 0.0), b(rows, 0.0), c(rows, 0.0);
            std::array<f64, 3> endSum{};
            f64 endSquares = 0.0;
            for (std::size_t m = 0; m < kBirths; ++m) {
                const f64 life = lives[m % lives.size()];
                const f64 u = 0.5 + 0.6180339887498949 * static_cast<f64>(m);
                const f64 phase = coherence * (u - std::floor(u));
                f32 prev[3] = {};
                for (std::size_t k = 0; k < rows; ++k) {
                    f32 s[3];
                    table.Sample(static_cast<f32>(drift.at[k] * life * frequency),
                                 static_cast<f32>(drift.at[k] * coherence + phase), s);
                    const f64 sq = f64(s[0]) * s[0] + f64(s[1]) * s[1] + f64(s[2]) * s[2];
                    n2[k] += sq / kBirths;
                    if (k > 0) {
                        const f64 span = life * (drift.at[k] - drift.at[k - 1]);
                        const f64 w = 1.0 / (span * span * kBirths);
                        a[k] += sq * w;
                        b[k] += (f64(s[0]) * prev[0] + f64(s[1]) * prev[1] + f64(s[2]) * prev[2]) * w;
                        c[k] += (f64(prev[0]) * prev[0] + f64(prev[1]) * prev[1] + f64(prev[2]) * prev[2]) * w;
                    }
                    std::copy(s, s + 3, prev);
                }
                for (int l = 0; l < 3; ++l)
                    endSum[l] += prev[l];
                endSquares += f64(prev[0]) * prev[0] + f64(prev[1]) * prev[1] + f64(prev[2]) * prev[2];
            }
            const f64 ours =
                endSquares > 0.0
                    ? (endSum[0] * endSum[0] + endSum[1] * endSum[1] + endSum[2] * endSum[2] - endSquares) /
                          (static_cast<f64>(kBirths - 1) * endSquares)
                    : 0.0;
            for (int e = 1; e <= 50; ++e) {
                const f64 edge = e / 50.0;
                const auto ramp = [&](f64 q) { return q < edge ? q / edge : 1.0; };
                f64 gr = 0.0, gg = 0.0;
                for (std::size_t k = 0; k < rows; ++k) {
                    const f64 g = ramp(drift.at[k]) * std::sqrt(n2[k]);
                    gr += g * drift.rms[k];
                    gg += g * g;
                }
                if (gg <= 0.0)
                    continue;
                const f64 amp = gr / gg;
                f64 err = 0.0, rateErr = 0.0;
                for (std::size_t k = 0; k < rows; ++k) {
                    const f64 d = amp * ramp(drift.at[k]) * std::sqrt(n2[k]) - drift.rms[k];
                    err += d * d;
                    if (k == 0)
                        continue;
                    const f64 r1 = ramp(drift.at[k]), r0 = ramp(drift.at[k - 1]);
                    const f64 r2 = r1 * r1 * a[k] - 2.0 * r1 * r0 * b[k] + r0 * r0 * c[k];
                    const f64 dr = amp * std::sqrt(std::max(r2, 0.0)) - drift.rate[k];
                    rateErr += dr * dr;
                }
                err = std::sqrt(err / static_cast<f64>(rows)) / peak;
                rateErr = ratePeak > 0.0 ? std::sqrt(rateErr / static_cast<f64>(rows - 1)) / ratePeak : 0.0;
                const bool pass = err <= kTau;
                const f64 key = pass ? err + rateErr + std::abs(ours - drift.correlation) : err;
                if ((pass && !bestPass) || (pass == bestPass && key < bestKey)) {
                    bestPass = pass;
                    bestKey = key;
                    out.amplitude = static_cast<f32>(amp);
                    out.frequency = static_cast<f32>(frequency);
                    out.coherence = static_cast<f32>(coherence);
                    out.edge = static_cast<f32>(edge);
                    out.fit = {true, err, rateErr, drift.correlation, ours, drift.at, drift.rms};
                }
            }
        }
    return out;
}

/// The factor a launch under StarCraft II's drag floor (`kDragFloor`, on the
/// GPU's closed form) is sped up by to pay back the travel the floor takes
/// from @p drag over @p life: matched at the middle of that life's error.
f64 FloorLaunch(f64 drag, f64 life) {
    const f64 floor = renderer::sc2::kDragFloor;
    if (drag >= floor || life <= 0.0)
        return 1.0;
    const auto travel = [](f64 k, f64 t) { return k > 1e-12 ? (1.0 - std::exp(-k * t)) / k : t; };
    return 2.0 / (1.0 + travel(floor, life) / travel(drag, life));
}

/// Why StarCraft II steps @p p by Euler on the CPU, as `CanUseGpuMotion`
/// decides at load (sc2_emitter_desc.h); empty when it takes the closed form.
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

/// How far a particle launched at @p v (along, up) strays when StarCraft II
/// steps it by Euler (`StepEuler`) every @p h under drag @p k and gravity
/// @p g from the exact law (@p k0, @p g0) over @p life: the most it is off,
/// as a share of the farthest the exact one goes; negative when it stays.
f64 EulerMiss(f64 k0, f64 g0, f64 k, f64 g, std::array<f64, 2> v, f64 life, f64 h) {
    std::array<f64, 2> at{0.0, 0.0};
    f64 off = 0.0, reach = 0.0;
    const std::array<f64, 2> v0 = v;
    for (f64 t = h; t <= life + 1e-9; t += h) {
        // Over-damped, the step cancels the whole velocity (the binary's).
        const f64 drag = k * h >= 1.0 ? 1.0 / h : k;
        v[0] -= drag * v[0] * h;
        v[1] += (g - drag * v[1]) * h;
        at[0] += v[0] * h;
        at[1] += v[1] * h;
        const f64 p1 = k0 > 1e-9 ? (1.0 - std::exp(-k0 * t)) / k0 : t;
        const f64 fall = k0 > 1e-9 ? g0 * (t - p1) / k0 : 0.5 * g0 * t * t;
        const f64 x = v0[0] * p1, z = v0[1] * p1 + fall;
        off = std::max(off, std::hypot(at[0] - x, at[1] - z));
        reach = std::max(reach, std::hypot(x, z));
    }
    return reach > 1e-6 ? off / reach : -1.0;
}

/// @p p's mean Euler error at 60, 30 and 15 Hz with its drag and gravity set
/// for @p step, against its law (@p k0, @p g0): over launches up, level and
/// down at its low and high speed, each for its short and long life (ten
/// seconds at most).
std::array<f64, 3> EulerErrors(const m3::ParticleEmitter& p, f64 k0, f64 g0, f64 step) {
    const f64 decay = step > 0.0 && k0 > 1e-9 ? 1.0 - std::exp(-k0 * step) : 0.0;
    const f64 k = decay > 0.0 ? decay / step : k0;
    const f64 g = decay > 0.0 ? g0 * decay / (k0 * step) : g0;
    const f64 lo = p.initialSpeed.initValue;
    const bool spread =
        m3::hasFlag(p.additionalFlags, m3::ParticleAdditionalFlag::EmitSpeedRandomize);
    const f64 hi = spread ? p.initialSpeedRandom.initValue : lo;
    constexpr f64 kLongest = 10.0;
    const f64 shortLife = std::min<f64>(p.lifetime.initValue, kLongest);
    const f64 longLife =
        m3::hasFlag(p.additionalFlags, m3::ParticleAdditionalFlag::LifespanRandomize)
            ? std::min<f64>(p.lifetimeRandom.initValue, kLongest)
            : shortLife;
    std::array<f64, 3> out{};
    const std::array<f64, 3> hz{60.0, 30.0, 15.0};
    for (std::size_t r = 0; r < hz.size(); ++r) {
        f64 sum = 0.0;
        int n = 0;
        for (const f64 s : {lo, hi})
            for (const std::array<f64, 2> v : {std::array<f64, 2>{0.0, s}, {s, 0.0}, {0.0, -s}})
                for (const f64 life : {shortLife, longLife})
                    if (const f64 e = EulerMiss(k0, g0, k, g, v, life, 1.0 / hz[r]); e >= 0.0) {
                        sum += e;
                        ++n;
                    }
        out[r] = n > 0 ? sum / n : 0.0;
    }
    return out;
}

/// @p spec set for StarCraft II's Euler step where it takes it (D§9.1, H6):
/// a launch the drag floor sped up slowed back (the step has no floor), and
/// the drag and gravity set for the step, between 1/60 and 1/10 s, that
/// makes the errors at 60 and 30 Hz equal (its velocity exact at that
/// step's ends), the step a game at 60 frames a second alternates between.
LayerFit::Euler MeetEuler(cross::Sc2ParticleSpec& spec) {
    m3::ParticleEmitter& p = spec.record;
    LayerFit::Euler out;
    if (EulerCause(p).empty())
        return out;
    out.on = true;
    out.drag = p.drag;
    out.gravity = p.gravity;
    const bool spread =
        m3::hasFlag(p.additionalFlags, m3::ParticleAdditionalFlag::LifespanRandomize);
    const f64 life =
        0.5 * (p.lifetime.initValue + (spread ? p.lifetimeRandom.initValue : p.lifetime.initValue));
    if (const f64 launch = FloorLaunch(p.drag, life); launch != 1.0) {
        p.initialSpeed.initValue = static_cast<f32>(p.initialSpeed.initValue / launch);
        p.initialSpeedRandom.initValue = static_cast<f32>(p.initialSpeedRandom.initValue / launch);
    }
    out.speed = p.initialSpeed.initValue;
    out.speedRandom = p.initialSpeedRandom.initValue;
    const f64 k0 = p.drag, g0 = p.gravity;
    out.before = EulerErrors(p, k0, g0, 0.0);
    out.after = out.before;
    if (k0 <= 1e-6)
        return out;
    // Log-spaced from 1/60 to 1/10 s; the first that does best.
    constexpr int kSteps = 40;
    f64 best = std::max(out.before[0], out.before[1]);
    for (int i = 0; i <= kSteps; ++i) {
        const f64 step = std::pow(6.0, static_cast<f64>(i) / kSteps) / 60.0;
        const std::array<f64, 3> e = EulerErrors(p, k0, g0, step);
        if (std::max(e[0], e[1]) < best - 1e-9) {
            best = std::max(e[0], e[1]);
            out.step = step;
            out.after = e;
        }
    }
    if (out.step > 0.0) {
        const f64 decay = 1.0 - std::exp(-k0 * out.step);
        p.drag = static_cast<f32>(decay / out.step);
        p.gravity = static_cast<f32>(g0 * decay / (k0 * out.step));
    }
    return out;
}

/// How many instances of @p layer are born on each frame (30 Hz from the
/// effect's start, @p frames of them), expected: a root layer once at the
/// start, any other as its spawner's instances kick its event, each spawner
/// instance's kicks the mean of eight seeds (a count or a time can be drawn).
/// A spawn kicked to a layer the runtime steps before its spawner's is born
/// the frame after. Empty, with @p why, when a spawner on the way cannot be
/// read. @p share, where given, is the share of its first frame the first
/// instance lives (`StepSpawner`). The effect stops on frame @p stop.
std::vector<f64> ExpectedBirths(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                                u32 frames, std::string& why, u32 depth = 0, f64* share = nullptr,
                                u32 stop = kNeverStops) {
    std::vector<f64> out(frames, 0.0);
    bool wasHanded = false;
    const auto handed = [&](f64 s) {
        if (share != nullptr && !wasHanded)
            *share = s;
        wasHanded = true;
    };
    if (layer.parentEvents.empty()) {
        out[0] = 1.0;
        handed(1.0);
        return out;
    }
    if (depth > corn_dag::kMostSpawners) {
        why = "spawned through more than " + std::to_string(corn_dag::kMostSpawners) + " spawners";
        return {};
    }
    // Each event that spawns it, summed.
    for (const i32 slotIndex : layer.parentEvents) {
        if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= model.eventSlots.size()) {
            why = "its event is not in the graph";
            return {};
        }
        const corn_read::EventSlot& slot = model.eventSlots[static_cast<std::size_t>(slotIndex)];
        if (slot.parentLayer < 0 ||
            static_cast<std::size_t>(slot.parentLayer) >= model.layers.size()) {
            ++out[0];
            handed(1.0);
            continue;
        }
        const corn_read::Layer& parent = model.layers[static_cast<std::size_t>(slot.parentLayer)];
        f64 parentShare = 1.0;
        const std::vector<f64> parents =
            ExpectedBirths(model, parent, frames, why, depth + 1, &parentShare, stop);
        if (parents.empty())
            return {};
        const u32 late = &layer < &parent ? 1u : 0u;
        u32 held = 0;
        for (const f64 n : parents)
            held += n > 0.0 ? 1 : 0;
        // Past a few birth frames, each instance kicks as the first one does,
        // shifted to its own birth; with a stop, each meets it at its own age,
        // so each is stepped, on a seed of its own.
        const bool shares = held > 8 && stop >= frames;
        const u32 seeds = held > 8 && !shares ? 1u : 8u;
        // A spawner that reads the running index its own spawner's kick
        // hands it (every Nth birth, D§7.1) is read over the first 120,
        // which every N the corpus uses divides; one stepped per birth frame,
        // over those born on it. The index counts from 0 in each instance of
        // that spawner: one that dies hands its few alone (F4: a blade's two
        // sides, 0 and 1).
        constexpr u32 kIndices = 120;
        const bool indexed = ReadsSpawnIndex(parent);
        const std::vector<u32> indices = indexed ? corn_dag::IndicesHanded(model, parent) : std::vector<u32>{};
        const u32 span = indices.empty() ? kIndices : static_cast<u32>(indices.size());
        f64 before = 0.0; // the instances born on earlier frames
        // An instance's kicks over the seeds, per step from its birth.
        struct Mean {
            f64 atBirth = 0.0;
            std::vector<f64> frames;
        };
        const auto meanKicks = [&](u32 b, u32 last, Mean& m) {
            u32 runs = seeds;
            if (indexed)
                runs = seeds == 1 ? std::clamp<u32>(static_cast<u32>(std::ceil(parents[b])), 1, 8)
                                  : span;
            for (u32 s = 0; s < runs; ++s) {
                std::optional<f64> index;
                if (indexed)
                    index = indices.empty()
                                ? (seeds == 1 ? std::floor(before) + s : static_cast<f64>(s))
                                : static_cast<f64>(indices[seeds == 1 ? static_cast<std::size_t>(std::floor(before) + s) % indices.size() : s]);
                const SpawnerKicks k =
                    StepSpawner(model, parent, slot, b, last, 0x5EEDull + s + (seeds == 1 ? b : 0u),
                                parentShare, stop, 0.0, index);
                if (!k.why.empty()) {
                    why = k.why;
                    return false;
                }
                if (k.atBirth > 0 || std::any_of(k.frames.begin(), k.frames.end(),
                                                 [](u32 n) { return n > 0; }))
                    handed(k.share);
                m.atBirth += k.atBirth / static_cast<f64>(runs);
                m.frames.resize(std::max(m.frames.size(), k.frames.size()), 0.0);
                for (std::size_t f = 0; f < k.frames.size(); ++f)
                    m.frames[f] += k.frames[f] / static_cast<f64>(runs);
            }
            return true;
        };
        Mean shared;
        bool haveShared = false;
        for (u32 b = 0; b < frames; before += parents[b], ++b) {
            if (!(parents[b] > 0.0))
                continue;
            Mean own;
            if (shares && !haveShared) {
                if (!meanKicks(b, frames + b, shared))
                    return {};
                haveShared = true;
            } else if (!shares && !meanKicks(b, frames, own)) {
                return {};
            }
            const Mean& k = shares ? shared : own;
            if (b + late < frames)
                out[b + late] += parents[b] * k.atBirth;
            for (std::size_t f = 0; f < k.frames.size() && b + f + late < frames; ++f)
                out[b + f + late] += parents[b] * k.frames[f];
        }
    }
    return out;
}

/// `ExpectedBirths` in whole instances, the remainder carried to the next
/// frame.
std::vector<u32> BirthFrames(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                             u32 frames, std::string& why, f64* share = nullptr,
                             u32 stop = kNeverStops) {
    std::vector<u32> out;
    f64 owed = 0.0;
    for (const f64 x : ExpectedBirths(model, layer, frames, why, 0, share, stop)) {
        owed += x;
        const u32 n = static_cast<u32>(std::floor(owed + 1e-9));
        owed -= n;
        out.push_back(n);
    }
    return out;
}

/// @p births (30 Hz, frame 0 at @p from seconds) as squirts: each frame that
/// holds births, its time and count; none past 32 such frames (births over
/// time, not bursts).
std::vector<std::pair<f64, u32>> Bursts(const std::vector<u32>& births, f64 from = 0.0) {
    std::vector<std::pair<f64, u32>> out;
    for (std::size_t f = 0; f < births.size(); ++f)
        if (births[f] != 0)
            out.emplace_back(from + static_cast<f64>(f) / 30.0, births[f]);
    if (out.size() > 32)
        out.clear();
    return out;
}

/// A layer born of more than one spawner instance, or more than one event:
/// its births over the effect's first six seconds as bursts, a window of
/// births that ends, or a rate on to the end (P2.5).
SpawnReading BurstsOf(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                      const std::string& what) {
    SpawnReading out;
    std::string why;
    const std::vector<u32> births = BirthFrames(model, layer, 180, why);
    if (births.empty()) {
        out.why = what + ": " + why;
        return out;
    }
    // The runtime's spawner first emits two frames in (B4's 2 dt).
    out.squirts = Bursts(births, 2.0 / 30.0);
    // Bursts that last to the reading's end do not stop: past the first, at
    // one period and one count, they repeat to each clip's end; otherwise
    // they are births over time.
    if (out.squirts.size() >= 4) {
        const auto& s = out.squirts;
        const f64 period = (s.back().first - s[1].first) / static_cast<f64>(s.size() - 2);
        bool periodic = true;
        for (std::size_t i = 2; i < s.size(); ++i)
            periodic = periodic && std::abs(s[i].first - s[i - 1].first - period) <= 1.5 / 30.0 &&
                       std::abs(static_cast<i64>(s[i].second) - static_cast<i64>(s[1].second)) <= 1;
        const f64 end = 2.0 / 30.0 + static_cast<f64>(births.size()) / 30.0;
        if (periodic && end - s.back().first < 1.5 * period)
            out.period = period;
        else if (end - s.back().first < 1.0)
            out.squirts.clear();
    }
    if (out.squirts.empty()) {
        constexpr f64 dt = 1.0 / 30.0;
        std::size_t firstF = births.size(), lastF = 0;
        u64 all = 0;
        for (std::size_t f = 0; f < births.size(); ++f)
            if (births[f] != 0) {
                all += births[f];
                firstF = std::min(firstF, f);
                lastF = f;
            }
        if (all == 0) {
            // Born only as something stops or dies (D§7.3).
            out.unborn = true;
            out.why = what + ", and none of them kicks it while the effect runs";
            return out;
        }
        char line[220];
        if (births.size() - lastF > 30) {
            // Births that end a second before the reading does: their mean
            // rate over the span they bound, keyed to start and stop then, as
            // one spawner's that dies (P2.5). Their spawners first emit two
            // frames into their step (B4).
            const f64 span = static_cast<f64>(lastF + 1 - firstF) * dt;
            out.rate = static_cast<f64>(all) / span;
            out.lead = 2.0 * dt;
            out.delay = static_cast<f64>(firstF) * dt + out.lead;
            out.stops = span;
            out.started = static_cast<u32>(all);
            out.steady = true;
            std::snprintf(line, sizeof(line),
                          "%s: their births run %.2f s from %.2f s: their mean rate, %.2f a "
                          "second, keyed to start and stop then in each clip (P2.5)",
                          what.c_str(), span, out.delay, out.rate);
            out.approximate = line;
            return out;
        }
        // Births on to the reading's end: their rate past the first second,
        // or from the first that come later (then keyed from there), steady
        // within one a second (or a tenth), else their mean (P1.16).
        const std::size_t from = std::max<std::size_t>(30, firstF);
        if (firstF >= 30) {
            out.lead = 2.0 * dt;
            out.delay = static_cast<f64>(firstF) * dt + out.lead;
        }
        u64 total = 0;
        for (std::size_t f = from; f < births.size(); ++f)
            total += births[f];
        out.rate = static_cast<f64>(total) / (static_cast<f64>(births.size() - from) * dt);
        bool steady = true;
        for (std::size_t s = from; s + 30 <= births.size(); s += 30) {
            u64 n = 0;
            for (std::size_t f = s; f < s + 30; ++f)
                n += births[f];
            steady = steady && std::abs(static_cast<f64>(n) - out.rate) <=
                                   std::max(1.0, 0.1 * out.rate) + 1e-9;
        }
        out.steady = true;
        std::snprintf(line, sizeof(line), "%s: %s, %.2f a second", what.c_str(),
                      steady ? "a steady rate" : "births not at a steady rate, their mean",
                      out.rate);
        out.approximate = line;
        if (out.delay > 0.0) {
            char at[48];
            std::snprintf(at, sizeof(at), ", from %.2f s", out.delay);
            out.approximate += at;
        }
        return out;
    }
    out.steady = true;
    std::string times;
    for (const auto& [at, count] : out.squirts) {
        out.burst += count;
        if (at < 0.1)
            out.started += count;
        char t[24];
        std::snprintf(t, sizeof(t), "%s%.2f s", times.empty() ? "" : ", ", at);
        times += t;
    }
    char then[64] = "";
    if (out.period > 0.0)
        std::snprintf(then, sizeof(then), ", then every %.2f s to its end", out.period);
    out.approximate = what + ": " + std::to_string(out.squirts.size()) + " burst(s), at " +
                      times + ", squirted then in each clip" + then + " (P2.5)";
    return out;
}

} // namespace

/// A spawner on @p layer's way counts its births by the distance its emitter
/// moves or turns (a trail, P2.4): read with the emitter still, they are a
/// still host's.
bool BirthsFollowEmitter(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                         u32 depth = 0) {
    if (depth > corn_dag::kMostSpawners)
        return false;
    for (const i32 e : layer.parentEvents) {
        if (e < 0 || static_cast<std::size_t>(e) >= model.eventSlots.size())
            continue;
        const i32 p = model.eventSlots[static_cast<std::size_t>(e)].parentLayer;
        if (p < 0 || static_cast<std::size_t>(p) >= model.layers.size())
            continue;
        const corn_read::Layer& spawner = model.layers[static_cast<std::size_t>(p)];
        for (const bool init : {true, false}) {
            const auto& program = init ? spawner.init : spawner.evolve;
            if (program && (corn_dag::Evaluator(model, spawner, *program).GenerateDepends() &
                            corn_dag::kEmitter) != 0)
                return true;
        }
        if (BirthsFollowEmitter(model, spawner, depth + 1))
            return true;
    }
    return false;
}

/// What a calm scene leaves out of a spawner's step on @p layer's way
/// (`corn_dag::Calmed`): its births are read without it.
std::string SpawnersCalmed(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                           u32 depth = 0) {
    if (depth > corn_dag::kMostSpawners)
        return {};
    for (const i32 e : layer.parentEvents) {
        if (e < 0 || static_cast<std::size_t>(e) >= model.eventSlots.size())
            continue;
        const i32 p = model.eventSlots[static_cast<std::size_t>(e)].parentLayer;
        if (p < 0 || static_cast<std::size_t>(p) >= model.layers.size())
            continue;
        const corn_read::Layer& spawner = model.layers[static_cast<std::size_t>(p)];
        if (std::string calmed = corn_dag::Calmed(spawner); !calmed.empty())
            return calmed;
        if (std::string calmed = SpawnersCalmed(model, spawner, depth + 1); !calmed.empty())
            return calmed;
    }
    return {};
}

// What a spawner that kicks nothing is read as, standing and flying (a trail
// by distance is read both ways, D§7.4).
constexpr const char* kSpawnsNothingStill =
    "its spawner spawns nothing while its emitter stands still";
constexpr const char* kSpawnsNothingFlying = "its spawner spawns nothing as its emitter flies";
constexpr const char* kSpawnsNothingEither = "its spawner spawns nothing, still or flying";

SpawnReading ReadSpawn(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                       f64 speed) {
    SpawnReading out;
    if (layer.parentEvents.size() != 1)
        return BurstsOf(model, layer,
                        "spawned by " + std::to_string(layer.parentEvents.size()) + " events");
    const i32 slotIndex = layer.parentEvents[0];
    if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= model.eventSlots.size()) {
        out.why = "its event is not in the graph";
        return out;
    }
    const corn_read::EventSlot& slot = model.eventSlots[static_cast<std::size_t>(slotIndex)];
    if (slot.parentLayer < 0 || static_cast<std::size_t>(slot.parentLayer) >= model.layers.size()) {
        out.why = "spawned by the root";
        return out;
    }
    const corn_read::Layer& spawner = model.layers[static_cast<std::size_t>(slot.parentLayer)];
    constexpr u32 kFrames = 180;
    const f64 dt = 1.0 / 30.0;
    // When the spawner is born: once, at the start or when its own spawner
    // kicks it (a delayed squirt, P2.5); more often is P2.5's.
    std::string bornWhy;
    f64 share = 1.0;
    std::vector<u32> born = BirthFrames(model, spawner, kFrames, bornWhy, &share);
    u32 instances = 0, first = kFrames;
    for (u32 f = 0; f < born.size(); ++f) {
        instances += born[f];
        if (born[f] != 0 && first == kFrames)
            first = f;
    }
    // A birth this cannot read, or one six seconds on a still emitter do not
    // show (a death's or an impact's): taken at the start, the loss in the
    // ledger (P1.16).
    std::string unread;
    if (born.empty())
        unread = "its spawner's birth is not read (" + bornWhy + ")";
    else if (instances == 0)
        unread = "its spawner is not born in six seconds on a still emitter";
    out.unborn = !born.empty() && instances == 0;
    if (!unread.empty()) {
        instances = 1;
        first = 0;
    }
    if (instances > 1)
        return BurstsOf(model, layer, "its spawner is born " + std::to_string(instances) + " times");
    // A layer the runtime steps before its spawner's takes its spawns the
    // frame after.
    out.delay = (first + (&layer < &spawner ? 1u : 0u)) * dt;
    out.unread = unread;
    // The spawner from its birth, frame by frame, a second past the window:
    // one that lives six seconds from a frame it is handed none of still
    // dies in it.
    const SpawnerKicks kicks = StepSpawner(model, spawner, slot, first, first + kFrames + 30,
                                           0x5EEDull, share, kNeverStops, speed);
    if (!kicks.why.empty()) {
        out.why = kicks.why;
        return out;
    }
    out.share = kicks.share;
    const u32 atBirth = kicks.atBirth;
    if (!spawner.evolve) {
        // Its births are its init's alone: a burst.
        out.steady = atBirth > 0;
        out.burst = atBirth;
        out.started = atBirth;
        if (!out.steady)
            out.why = "its spawner neither evolves nor kicks at its birth";
        return out;
    }
    const std::vector<u32>& births = kicks.frames;
    const bool dies = kicks.dies;
    u64 all = atBirth;
    for (const u32 b : births)
        all += b;
    if (all == 0) {
        out.why = speed == 0.0 ? kSpawnsNothingStill : kSpawnsNothingFlying;
        return out;
    }
    // Births that end (its first @p end steps): a burst when they come within
    // a tenth of a second, its count the mean of a few draws (a count can be
    // random; an immortal layer's count, D§12.4); else their mean rate over
    // the span they run, keyed to start and stop then (P2.5).
    const auto finite = [&](std::size_t end) {
        out.why.clear();
        out.steady = true;
        std::size_t firstF = atBirth > 0 ? 0 : births.size(), lastF = 0;
        u64 total = atBirth;
        for (std::size_t f = 0; f < end && f < births.size(); ++f)
            if (births[f] != 0) {
                total += births[f];
                firstF = std::min(firstF, f);
                lastF = std::max(lastF, f);
            }
        out.started = static_cast<u32>(total);
        if (lastF <= firstF + 3) {
            constexpr u32 kDraws = 8;
            u64 drawn = 0;
            for (u32 d = 0; d < kDraws; ++d) {
                const SpawnerKicks k =
                    StepSpawner(model, spawner, slot, first, first + static_cast<u32>(end),
                                0x5EEDull + 1 + d, share, kNeverStops, speed);
                drawn += k.atBirth;
                for (const u32 n : k.frames)
                    drawn += n;
            }
            out.burst = std::max<u32>(1, static_cast<u32>(std::lround(
                                             static_cast<f64>(drawn) / kDraws)));
            out.started = out.burst;
            out.rate = 0.0;
            // Kicked by its steps, not its init: then, two frames in (B4).
            if (atBirth == 0)
                out.squirts = {{out.delay + (2.0 + static_cast<f64>(firstF)) * dt, out.burst}};
            return out;
        }
        // Few enough: a squirt on each frame that holds births, exactly when,
        // each frame's count the mean of a few draws (a rate can be drawn
        // each step), the remainder carried to the next.
        constexpr u32 kDraws = 8;
        std::vector<f64> mean(std::min(end, births.size()), 0.0);
        for (u32 d = 0; d < kDraws && !mean.empty(); ++d) {
            const SpawnerKicks k =
                StepSpawner(model, spawner, slot, first, first + static_cast<u32>(end),
                            0x5EEDull + 1 + d, share, kNeverStops, speed);
            mean[0] += k.atBirth / static_cast<f64>(kDraws);
            for (std::size_t f = 0; f < mean.size() && f < k.frames.size(); ++f)
                mean[f] += k.frames[f] / static_cast<f64>(kDraws);
        }
        std::vector<u32> series;
        u64 drawn = 0;
        f64 owed = 0.0;
        for (const f64 x : mean) {
            owed += x;
            series.push_back(static_cast<u32>(std::floor(owed + 1e-9)));
            owed -= series.back();
            drawn += series.back();
        }
        // The runtime's spawner first emits two frames in (B4's 2 dt). A
        // trail flown is a rate over its span however few its frames.
        if (std::vector<std::pair<f64, u32>> keys = speed > 0.0
                                                        ? std::vector<std::pair<f64, u32>>{}
                                                        : Bursts(series, out.delay + 2.0 * dt);
            !keys.empty()) {
            out.squirts = std::move(keys);
            out.burst = static_cast<u32>(drawn);
            out.rate = 0.0;
            out.delay = 0.0; // in the squirts' times
            return out;
        }
        const f64 span = static_cast<f64>(lastF + 1 - firstF) * dt;
        out.burst = atBirth;
        out.rate = static_cast<f64>(total - atBirth) / span;
        out.lead = (2.0 + static_cast<f64>(firstF)) * dt;
        out.delay += out.lead;
        out.stops = span;
        char line[140];
        std::snprintf(line, sizeof(line),
                      "its births run %.2f s: their mean rate, %.2f a second, keyed to start and "
                      "stop then in each clip",
                      span, out.rate);
        out.approximate = line;
        return out;
    };
    if (dies)
        return finite(births.size());
    // Steady: every second after the first holds the same births, within one.
    // The rate over the span its births bound, where they bound one: a kick
    // every two seconds is 0.5 a second, not two in five.
    u64 total = 0;
    std::vector<u64> perSecond;
    u32 firstBirth = kFrames, lastBirth = 0;
    for (u32 f = 30; f < kFrames; ++f) {
        total += births[f];
        if ((f - 30) % 30 == 0)
            perSecond.push_back(0);
        perSecond.back() += births[f];
        if (births[f] != 0) {
            firstBirth = std::min(firstBirth, f);
            lastBirth = f;
        }
    }
    const auto steadyAt = [&](f64 rate) {
        bool steady = true;
        for (const u64 s : perSecond)
            steady = steady && std::abs(static_cast<f64>(s) - rate) <= 1.0 + 1e-9;
        return steady;
    };
    // Unsteady, the mean over the whole window.
    out.rate = static_cast<f64>(total) / ((kFrames - 30) * dt);
    if (const f64 span = lastBirth > firstBirth ? static_cast<f64>(total - births[lastBirth]) /
                                                      ((lastBirth - firstBirth) * dt)
                                                : out.rate;
        steadyAt(span))
        out.rate = span;
    out.steady = steadyAt(out.rate);
    // The first second: where it holds the rate after its first frames, what
    // those frames hold beyond it is a burst at the start. The carry's one
    // (M1) is in it.
    constexpr u32 kHead = 3;
    u64 head = atBirth, rest = 0;
    for (u32 f = 0; f < 30; ++f)
        (f < kHead ? head : rest) += births[f];
    out.started = static_cast<u32>(head);
    const f64 restWant = out.rate * (30 - kHead) * dt;
    const f64 excess = static_cast<f64>(head) - out.rate * kHead * dt;
    if (std::abs(static_cast<f64>(rest) - restWant) <= 1.0 + 1e-9 && excess >= 1.5)
        out.burst = static_cast<u32>(std::lround(excess));
    if (!out.steady) {
        // Unsteady: births in the first second alone are a burst at the
        // start; any other pattern crosses at its mean rate (P1.16), the
        // ledger saying so (`approximate`).
        out.why = "its births are not a steady rate";
        out.steady = true;
        if (total == 0) {
            return finite(30);
        } else {
            char line[120];
            std::snprintf(line, sizeof(line), "its births are not a steady rate: the mean, %.2f a second",
                          out.rate);
            out.approximate = line;
        }
    }
    // The rate, and the first birth M1 squirts, start where the source's
    // first births show: two frames into their step (B4).
    u32 firstStep = 0;
    while (atBirth == 0 && firstStep + 1 < births.size() && births[firstStep] == 0)
        ++firstStep;
    out.lead = (2.0 + static_cast<f64>(firstStep)) * dt;
    out.delay += out.lead;
    return out;
}

// The strip's life, width and colour over its points' age; `divisions` the
// points its births lay over a life; laying where its rate is on.
std::optional<cross::Sc2RibbonSpec> RibbonOf(const cross::Sc2ParticleSpec& spec, std::string& why,
                                             const std::function<void(std::string)>& ledger) {
    const m3::ParticleEmitter& p = spec.record;
    if (p.initialSpeed.initValue != 0.0f || p.initialSpeedRandom.initValue != 0.0f ||
        p.initialSpeed.animId != 0 || p.gravity != 0.0f || p.noiseAmplitude != 0.0f) {
        why = "ribbon: its points move once laid";
        return std::nullopt;
    }
    if (spec.spin != 0.0f) {
        why = "ribbon: laid off an orbit";
        return std::nullopt;
    }
    // One strip leaves one point: points laid over a shape are many heads'
    // (keyed paths, P3.3).
    if (p.emitterShape != m3::EmitterShape::Point) {
        why = "ribbon: its points are laid over a shape, not along one path";
        return std::nullopt;
    }
    cross::Sc2RibbonSpec out;
    out.look = spec.look;
    out.offset = spec.offset;
    out.keys = spec.keys;
    m3::RibbonEmitter& r = out.record;
    r = cross::Sc2RestRibbon();
    // Its side across the view, as PopcornFX's ViewPos strip lays it.
    r.emitterShape = static_cast<u32>(m3::RibbonType::Billboard);
    r.lifetime = p.lifetime;
    r.lifetimeRandom = p.lifetimeRandom;
    // A particle's size key is twice the point's half width and a ribbon's
    // four times it; the particle's half step of rounding (`Quant`) is its
    // own. Each point's own size is their mean.
    const auto width = [](f32 v) { return v > 0.0f ? 2.0f * (v - 1.0f / 256.0f) : 0.0f; };
    Vector3f size = p.sizeAnimation.initValue;
    if (p.sizeRandomEnable != 0) {
        const Vector3f& hi = p.sizeRandomAnimation.initValue;
        size = {0.5f * (size.x + hi.x), 0.5f * (size.y + hi.y), 0.5f * (size.z + hi.z)};
        ledger("ribbon: each point's own width, their mean");
    }
    r.sizeAnimation.initValue = {width(size.x), width(size.y), width(size.z)};
    r.sizeAnimation.animId = 0;
    r.sizeMidTime = p.sizeMidTime;
    r.sizeMidHoldTime = p.sizeMidHoldTime;
    r.sizeSmoothing = p.sizeSmoothing;
    r.colorStart = p.colorStart;
    r.colorMid = p.colorMid;
    r.colorEnd = p.colorEnd;
    r.colorMidTime = p.colorMidTime;
    r.alphaMidTime = p.alphaMidTime;
    r.colorMidHoldTime = p.colorMidHoldTime;
    r.alphaMidHoldTime = p.alphaMidHoldTime;
    r.colorSmoothing = p.colorSmoothing;
    if (p.colorRandomEnable != 0)
        ledger("ribbon: each point's own colour, their mean");
    if (p.flipbookColumns > 1 || p.flipbookRows > 1)
        ledger("ribbon: an atlas cell a point: the whole texture");
    // The points laid a second, at the most the rate keys reach, over a life.
    f32 rate = p.emissionRate.initValue;
    const cross::Sc2Keyed* rates =
        p.emissionRate.animId != 0 && p.emissionRate.animId <= spec.keys.size()
            ? &spec.keys[p.emissionRate.animId - 1]
            : nullptr;
    if (rates != nullptr)
        for (const auto& [clip, track] : *rates)
            for (std::size_t at = 0; at + sizeof(f32) <= track.values.size(); at += sizeof(f32)) {
                f32 v = 0.0f;
                std::memcpy(&v, track.values.data() + at, sizeof v);
                rate = std::max(rate, v);
            }
    constexpr f32 kMostDivisions = 128.0f;
    r.divisions = std::clamp(rate * p.lifetime.initValue, 1.0f, kMostDivisions);
    if (rate * p.lifetime.initValue > kMostDivisions)
        ledger("ribbon: its points as 128 a life");
    // Laying where the rate is on.
    r.active.initValue = p.emissionRate.initValue > 0.0f ? 1u : 0u;
    if (rates != nullptr) {
        cross::Sc2Keyed active;
        for (const auto& [clip, track] : *rates) {
            wem::SubTrack t = track;
            t.interp = wem::Interpolation::Step;
            for (std::size_t at = 0; at + sizeof(f32) <= t.values.size(); at += sizeof(f32)) {
                f32 v = 0.0f;
                std::memcpy(&v, t.values.data() + at, sizeof v);
                // WEM keys the flag as an f32 (`Sc2RibbonProperty::Active`).
                const f32 on = v > 0.0f ? 1.0f : 0.0f;
                std::memcpy(t.values.data() + at, &on, sizeof on);
            }
            active.emplace_back(clip, std::move(t));
        }
        out.keys.push_back(std::move(active));
        r.active.animId = static_cast<u32>(out.keys.size());
    }
    r.additionalFlags = m3::RibbonAdditionalFlag::None;
    if ((p.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) ==
        m3::ParticleAdditionalFlag::WorldSpace)
        r.additionalFlags |= m3::RibbonAdditionalFlag::WorldSpace;
    if ((p.additionalFlags & m3::ParticleAdditionalFlag::LifespanRandomize) ==
        m3::ParticleAdditionalFlag::LifespanRandomize)
        r.additionalFlags |= m3::RibbonAdditionalFlag::LifespanRandomize;
    return out;
}

std::optional<f64> RippleSpacing(const std::vector<f64>& profile) {
    if (profile.size() < 2)
        return std::nullopt;
    if (!(*std::max_element(profile.begin(), profile.end()) > 0.0))
        return std::nullopt;
    // The light r widths from the centre: linear between the samples, none
    // past the quad's edge at ½.
    const f64 last = static_cast<f64>(profile.size() - 1);
    const auto light = [&](f64 r) {
        const f64 x = r * 2.0 * last;
        if (x >= last)
            return x > last ? 0.0 : profile.back();
        const std::size_t i = static_cast<std::size_t>(x);
        return profile[i] + (profile[i + 1] - profile[i]) * (x - static_cast<f64>(i));
    };
    // Along a row spaced s apart, over one spacing: its swing over its peak.
    const auto ripple = [&](f64 s) {
        constexpr int kAlong = 48;
        const int reach = static_cast<int>(std::ceil(0.5 / s)) + 1;
        f64 lo = std::numeric_limits<f64>::infinity(), hi = 0.0;
        for (int j = 0; j < kAlong; ++j) {
            const f64 x = s * j / kAlong;
            f64 sum = 0.0;
            for (int k = -reach; k <= reach; ++k)
                sum += light(std::abs(x - k * s));
            lo = std::min(lo, sum);
            hi = std::max(hi, sum);
        }
        return hi > 0.0 ? (hi - lo) / hi : 1.0;
    };
    // The widest below which every spacing keeps within Rule A.
    constexpr f64 kStep = 0.01;
    f64 widest = kStep;
    for (int i = 1; i <= 200 && ripple(i * kStep) <= 0.1; ++i)
        widest = i * kStep;
    return widest;
}

namespace {

/// `RippleSpacing` of a soft round sprite: light falling off as a normal
/// curve a sixth of the width wide, near none at the quad's edge.
f64 SoftSpacing() {
    static const f64 spacing = [] {
        std::vector<f64> profile;
        for (int i = 0; i <= 32; ++i) {
            const f64 r = i / 64.0, sigma = 1.0 / 6.0;
            profile.push_back(std::exp(-r * r / (2.0 * sigma * sigma)));
        }
        return RippleSpacing(profile).value_or(0.25);
    }();
    return spacing;
}

} // namespace

Births::Stopped ReadStop(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                         std::string& why) {
    // The reader steps `effect.age` to its frame's end, and the runtime the
    // viewer plays is handed it at the frame's start: what the root's
    // timeline kicks comes a frame sooner here, so the runtime's stop on
    // frame S is the reader's on S − 1.
    constexpr u32 kStop = 59, kAfter = 150;
    Births::Stopped out;
    std::vector<u32> births = BirthFrames(model, layer, kStop + kAfter, why, nullptr, kStop);
    if (births.size() <= kStop)
        return out;
    births.erase(births.begin(), births.begin() + kStop);
    // A frame's births shown on that frame of the clip that stops it: keyed
    // half a frame into it, which the clip's first crossing takes (it starts
    // a frame behind its playhead).
    out.squirts = Bursts(births, 0.5 / 30.0);
    if (!out.squirts.empty())
        return out;
    u64 total = 0;
    std::size_t first = births.size(), last = 0;
    for (std::size_t f = 0; f < births.size(); ++f)
        if (births[f] != 0) {
            total += births[f];
            first = std::min(first, f);
            last = f;
        }
    if (total == 0)
        return out;
    // Births to the reading's last second run on to the clip's end.
    const f64 span = static_cast<f64>(last + 1 - first) / 30.0;
    out.rate = static_cast<f32>(static_cast<f64>(total) / span);
    out.delay = (0.5 + static_cast<f64>(first)) / 30.0;
    out.lasts = births.size() - last <= 30 ? 0.0 : span;
    return out;
}

std::vector<AttributeWrite> GameAttributes(const WeatherPatch& weather) {
    // A weather area is 512 game units, 5.12 simulation units, on a side.
    const f32 side = 5.12f * static_cast<f32>(weather.areas);
    const f32 rate = static_cast<f32>(weather.areas * weather.areas);
    return {
        {"Game.LifespanMultiplier", {1, 0, 0, 0}},
        {"Game.EmissionRateMultiplier", {1, 0, 0, 0}},
        {"Game.SpeedMultiplier", {1, 0, 0, 0}},
        {"Game.ColorMultiplier", {1, 1, 1, 1}},
        {"Game.TeamColor", {1.0f, 0.0118f, 0.0118f, 1.0f}},
        {"Game.TargetPosition", {0, 0, 0, 0}},
        {"Game.Scale", {1, 0, 0, 0}},
        {"Weather.TileCenter", {0, 0, weather.height, 0}},
        {"Weather.Size", {side, side, 0, 0}},
        {"Weather.EmissionRate", {rate, 0, 0, 0}},
    };
}

namespace {

// ---------------------------------------------------------------------------
// The bake (D§12.4): an immortal layer of few particles as quads on bones,
// keyed over a global loop, its children riding each particle.
// ---------------------------------------------------------------------------

/// The most particles a layer may keep to be baked.
constexpr u32 kBakeMost = 8;

/// A bake's reading in its frame bone's axes: the effect's frame, which that
/// bone is, as it is (a record's offset turns because its reading is turned
/// back, `TurnedBack`, which a bake's is not).
Vector3f BakeFramed(f64 x, f64 y, f64 z) {
    return Vector3f{static_cast<f32>(x), static_cast<f32>(y), static_cast<f32>(z)};
}

/// The fields one billboard renderer draws a particle with.
struct DrawnFields {
    std::string position, size, color, rotation, cell, axis0, axis1;
};

DrawnFields DrawnBy(const corn_read::Renderer& r) {
    DrawnFields f;
    f.position = InputField(r, 0);
    f.size = InputField(r, 1);
    f.color = InputField(r, 0, "Color");
    f.rotation = InputField(r, 6);
    f.cell = InputField(r, 0, "TextureID");
    f.axis0 = corn_dag::AxisField(r, 0);
    f.axis1 = corn_dag::AxisField(r, 1);
    return f;
}

/// The longest loop a baked stream may key, in frames: two minutes.
constexpr u64 kBakeLongest = 3600;

/// The frames a stream drawn from @p fields of particle @p i repeats every:
/// their loops' least common multiple (0: every one still).
u64 LoopOf(const corn_dag::BakeReading& reading, std::size_t i,
           std::initializer_list<const std::string*> fields) {
    u64 loop = 0;
    for (const std::string* name : fields)
        for (std::size_t f = 0; f < reading.fields.size(); ++f)
            if (!name->empty() && reading.fields[f] == *name) {
                const u64 own = reading.particles[i].loops[f];
                if (own != 0)
                    loop = loop == 0 ? own : std::lcm(loop, own);
            }
    return loop;
}

/// What the bake reads of a layer it takes.
struct BakePlan {
    u32 kept = 0;
    corn_dag::BakeReading reading;
    /// The reading with each colour field the team's times one of its own
    /// (P1.2) as that colour, which the material's team layer takes.
    std::optional<corn_dag::BakeReading> team;
    /// Per field: the team's times its colour, and that colour's miss over
    /// its peak (`TeamMiss`, 0 within 2%); none where it is not the team's.
    std::vector<std::optional<f64>> teamFields;
    /// A colour field reads the team other than as a factor.
    bool teamOther = false;
    /// Its spawner is born this late (seconds), which the loop loses.
    f64 late = 0.0;
    /// Of that step, the share its births live (`SpawnReading::share`).
    f64 share = 1.0;
    /// A head that draws nothing (D§12.3): the fields its kicks hand as
    /// places, which alone the reading keeps; its sprites draw nothing.
    bool carrier = false;
    std::vector<std::string> places;
    /// Its places keep the world's axes as the emitter turns
    /// (`KeepsWorldAxes`); `axesTurn`: they do, but its quads' axes turn.
    bool worldAxes = false, axesTurn = false;
};

/// @p fields of @p layer keep the world's axes as its emitter turns: born and
/// stepped a few frames with the emitter turned about z, each is where it is
/// with the emitter at rest, not turned with it (as `Classify` tells a
/// birth's frame, in a calm scene). @p still: fields that must not turn
/// either, which may lie on the axis (a plane's axes).
bool KeepsWorldAxes(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                    const std::vector<std::string>& fields,
                    const std::vector<std::string>& still = {}) {
    if (!layer.init || !layer.evolve || fields.empty())
        return false;
    // A push toward the camera keeps the world's axes as the emitter turns,
    // which says nothing of the place it pushes from: read without it, as the
    // bake reads (one such field at most).
    std::string nudged;
    {
        corn_dag::Evaluator init(model, layer, *layer.init), evolve(model, layer, *layer.evolve);
        for (const std::vector<std::string>* from : {&fields, &still})
            for (const std::string& f : *from)
                if (((init.StoreDepends(f) | evolve.StoreDepends(f)) & corn_dag::kCamera) != 0) {
                    if (!nudged.empty() && nudged != f)
                        return false;
                    nudged = f;
                }
    }
    const f64 c = std::cos(0.7), s = std::sin(0.7);
    const auto run = [&](bool turned) -> std::optional<corn_dag::Fields> {
        corn_dag::Evaluator init(model, layer, *layer.init), evolve(model, layer, *layer.evolve);
        corn_dag::Fields out;
        out["self.lifeRatio"] = corn_dag::Value{};
        corn_dag::Rng rng(0x5EEDull);
        corn_dag::Scene scene;
        scene.calm = true;
        scene.unnudged = nudged;
        if (turned)
            scene.emitter.r = {{{c, -s, 0.0}, {s, c, 0.0}, {0.0, 0.0, 1.0}}};
        if (!init.Run(out, scene, rng))
            return std::nullopt;
        for (u32 f = 1; f <= 4; ++f) {
            scene.dt = 1.0 / 30.0;
            scene.time = scene.effectAge = f / 30.0;
            if (!evolve.Run(out, scene, rng))
                return std::nullopt;
            // A place filed in a spatial layer, by the layer's name.
            for (const corn_dag::Evaluator::Filing& filing : evolve.Filed())
                out[filing.layer] = filing.place;
        }
        return out;
    };
    const std::optional<corn_dag::Fields> rest = run(false), turned = run(true);
    if (!rest || !turned)
        return false;
    const auto near = [](f64 a, f64 b) { return std::abs(a - b) <= 1e-6 * std::max({1.0, std::abs(a), std::abs(b)}); };
    const auto stays = [&](const std::string& name, bool off) {
        const auto a = rest->find(name), b = turned->find(name);
        if (a == rest->end() || b == turned->end())
            return false;
        const corn_dag::Lanes& p = a->second.v;
        const corn_dag::Lanes& q = b->second.v;
        // Off the axis, so a turn would show.
        return (!off || std::hypot(p[0], p[1]) >= 1e-3) && near(q[0], p[0]) && near(q[1], p[1]) &&
               near(q[2], p[2]);
    };
    return std::all_of(fields.begin(), fields.end(),
                       [&](const std::string& f) { return stays(f, true); }) &&
           std::all_of(still.begin(), still.end(),
                       [&](const std::string& f) { return stays(f, false); });
}

/// The bake of @p layer, when it takes it: every renderer a billboard facing
/// the camera or a plane, at most `kBakeMost` particles born once that never
/// die, and every field drawn repeating on a loop. What its particles kick
/// as they fly is read at @p speed sim units a second. A layer that draws
/// nothing is baked as a head (D§12.3): each field its kicks hand as a
/// place repeating on a loop. @p why: why it takes no head.
std::optional<BakePlan> PlanBake(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                                 const std::array<f32, 4>& playedTeam, f64 speed,
                                 std::string* why = nullptr) {
    const auto refuse = [&](std::string reason) -> std::optional<BakePlan> {
        if (why != nullptr)
            *why = std::move(reason);
        return std::nullopt;
    };
    std::vector<std::string> fields, angles;
    bool drawn = false;
    for (const corn_read::Renderer& r : layer.renderers) {
        if (!r.enabled)
            continue;
        // A capsule's caps are no quad.
        if (r.cls != corn_read::RendererClass::Billboard || r.billboardMode == 4 || r.billboardMode > 5)
            return std::nullopt;
        drawn = true;
        const DrawnFields f = DrawnBy(r);
        if ((r.billboardMode == 5 && (f.axis0.empty() || f.axis1.empty())) ||
            ((r.billboardMode == 2 || r.billboardMode == 3) && f.axis0.empty()))
            return std::nullopt;
        for (const std::string* s :
             {&f.position, &f.size, &f.color, &f.rotation, &f.cell, &f.axis0, &f.axis1})
            if (!s->empty() && std::find(fields.begin(), fields.end(), *s) == fields.end())
                fields.push_back(*s);
        if (!f.rotation.empty())
            angles.push_back(f.rotation);
    }
    if ((!drawn && layer.Drawn()) || !corn_dag::Immortal(model, layer))
        return refuse("it dies");
    const SpawnReading spawn = ReadSpawn(model, layer);
    const u32 kept =
        spawn.stops > 0.0 ? spawn.started : (spawn.burst > 0 ? spawn.burst : spawn.started);
    if (!spawn.steady || (spawn.rate > 0.0 && spawn.stops <= 0.0))
        return refuse("it is born at a rate");
    if (kept == 0 || kept > kBakeMost)
        return refuse(std::to_string(kept) + " are born");
    BakePlan plan;
    plan.kept = kept;
    // Born when its spawner first hands it out: a squirt's time carries the
    // two frames a kick from a step shows late (B4).
    plan.late = spawn.squirts.empty() ? spawn.delay : spawn.squirts.front().first;
    plan.share = spawn.share;
    if (!drawn) {
        // Its own fields read leniently, to find what its kicks hand.
        std::vector<std::string> own;
        for (const corn_read::Field& f : layer.fields)
            if (f.name.rfind("self.", 0) != 0)
                own.push_back(f.name);
        const corn_dag::BakeReading wide = corn_dag::ReadBake(
            model, layer, kept, own, {}, plan.late, plan.share, speed, 0x5EEDC0DEull, true);
        if (!wide.why.empty())
            return refuse(wide.why);
        for (const corn_dag::BakeReading::Particle& p : wide.particles)
            for (const auto& [event, field] : p.handsAt)
                if (std::find(plan.places.begin(), plan.places.end(), field) == plan.places.end())
                    plan.places.push_back(field);
        // Kicks that hand no place, only the key their spawn finds it by in
        // a spatial layer (P3.3, Definitive Lightning Shield's orbs): the
        // places it files there.
        if (plan.places.empty())
            plan.places = SpatialLayers(layer, "insert");
        if (plan.places.empty())
            return refuse("it hands no place");
        std::sort(plan.places.begin(), plan.places.end());
        // Read again for its places alone, which alone say its intro.
        plan.reading =
            corn_dag::ReadBake(model, layer, kept, plan.places, {}, plan.late, plan.share, speed);
        if (!plan.reading.why.empty())
            return refuse(plan.reading.why);
        plan.reading.followsEmitter = false;
        if (layer.evolve) {
            corn_dag::Evaluator evolve(model, layer, *layer.evolve);
            for (const std::string& place : plan.places)
                plan.reading.followsEmitter = plan.reading.followsEmitter ||
                                              (evolve.StoreDepends(place) & corn_dag::kEmitter) != 0;
        }
        plan.worldAxes = plan.reading.followsEmitter && KeepsWorldAxes(model, layer, plan.places);
        plan.carrier = true;
        return plan;
    }
    plan.reading =
        corn_dag::ReadBake(model, layer, kept, fields, angles, plan.late, plan.share, speed);
    if (!plan.reading.why.empty())
        return std::nullopt;
    // A stream two fields draw loops on both their loops.
    for (const corn_read::Renderer& r : layer.renderers) {
        if (!r.enabled)
            continue;
        const DrawnFields f = DrawnBy(r);
        for (std::size_t i = 0; i < plan.reading.particles.size(); ++i)
            for (const u64 loop : {LoopOf(plan.reading, i, {&f.size, &f.axis1}),
                                   LoopOf(plan.reading, i, {&f.axis0, &f.axis1})})
                if (loop > kBakeLongest)
                    return std::nullopt;
    }
    // A place that keeps the world's axes, as a head's (P3.3); a plane's or
    // an axis's axes must keep them too, or the quad would stop turning with
    // its host.
    if (plan.reading.followsEmitter) {
        std::vector<std::string> placed, axes;
        for (const corn_read::Renderer& r : layer.renderers) {
            if (!r.enabled)
                continue;
            const DrawnFields f = DrawnBy(r);
            placed.push_back(f.position);
            if (r.billboardMode == 2 || r.billboardMode == 3 || r.billboardMode == 5)
                for (const std::string* a : {&f.axis0, &f.axis1})
                    if (!a->empty())
                        axes.push_back(*a);
        }
        if (KeepsWorldAxes(model, layer, placed)) {
            plan.worldAxes = KeepsWorldAxes(model, layer, placed, axes);
            plan.axesTurn = !plan.worldAxes;
        }
    }
    // The team's colour, field by field (P1.2): read white and blue, a colour
    // is the team's times its own where each reading is the white one times
    // its team; otherwise read lane by lane, as `TeamTimes`.
    bool declared = false;
    for (const corn_read::Attribute& a : model.attributes)
        declared = declared || a.name == "Game.TeamColor";
    if (declared) {
        const std::size_t index = static_cast<std::size_t>(&layer - model.layers.data());
        const auto readAs = [&](const std::array<f32, 4>& team) {
            corn_read::EffectModel m = model;
            for (corn_read::Attribute& a : m.attributes)
                if (a.name == "Game.TeamColor")
                    a.value = team;
            return corn_dag::ReadBake(m, m.layers[index], kept, fields, angles, plan.late,
                                      plan.share, speed);
        };
        // Read as the played one is: its particles, and each field's values.
        const auto shaped = [&](const corn_dag::BakeReading& r) {
            if (!r.why.empty() || r.particles.size() != plan.reading.particles.size())
                return false;
            for (std::size_t i = 0; i < r.particles.size(); ++i)
                for (std::size_t f = 0; f < fields.size(); ++f)
                    if (r.particles[i].values[f].size() !=
                        plan.reading.particles[i].values[f].size())
                        return false;
            return true;
        };
        const corn_dag::BakeReading white = readAs(kTeamWhite);
        const corn_dag::BakeReading blue = readAs(kPlayerTwo);
        std::optional<corn_dag::BakeReading> lanes;
        bool readLanes = false;
        // A field the team reaches that no renderer colours keeps any from it.
        bool other = false;
        std::vector<std::optional<f64>> taken(fields.size());
        corn_dag::BakeReading team = plan.reading;
        const bool readable = shaped(white) && shaped(blue);
        for (std::size_t f = 0; f < fields.size() && readable && !other; ++f) {
            bool colour = false, reads = false;
            for (const corn_read::Renderer& r : layer.renderers)
                colour = colour || (r.enabled && DrawnBy(r).color == fields[f]);
            for (std::size_t i = 0; i < blue.particles.size(); ++i) {
                const auto& w = white.particles[i].values[f];
                const auto& b = blue.particles[i].values[f];
                for (std::size_t k = 0; k < w.size(); ++k)
                    for (std::size_t l = 0; l < 4; ++l)
                        reads = reads || std::abs(w[k][l] - b[k][l]) > 1e-6;
            }
            if (!reads)
                continue;
            if (!colour) {
                other = true;
                break;
            }
            const auto miss = [&](const corn_dag::BakeReading& c) {
                TeamMiss m;
                for (std::size_t i = 0; i < c.particles.size(); ++i) {
                    const auto& w = c.particles[i].values[f];
                    for (std::size_t k = 0; k < w.size(); ++k)
                        m.Add(w[k], plan.reading.particles[i].values[f][k],
                              blue.particles[i].values[f][k], playedTeam);
                }
                return m;
            };
            TeamMiss best = miss(white);
            const corn_dag::BakeReading* chosen = &white;
            if (!best.Exact()) {
                if (!readLanes) {
                    readLanes = true;
                    std::array<corn_dag::BakeReading, 3> by;
                    bool all = true;
                    for (std::size_t k = 0; k < 3 && all; ++k) {
                        by[k] = readAs(kTeamLanes[k]);
                        all = shaped(by[k]);
                    }
                    if (all) {
                        lanes = std::move(by[0]);
                        for (std::size_t i = 0; i < lanes->particles.size(); ++i)
                            for (std::size_t g = 0; g < fields.size(); ++g)
                                for (std::size_t k = 0; k < lanes->particles[i].values[g].size();
                                     ++k)
                                    for (std::size_t l = 1; l < 3; ++l)
                                        lanes->particles[i].values[g][k][l] =
                                            by[l].particles[i].values[g][k][l];
                    }
                }
                if (lanes)
                    if (const TeamMiss m = miss(*lanes); m.off / m.peak < best.off / best.peak) {
                        best = m;
                        chosen = &*lanes;
                    }
            }
            if (!best.Exact() && !best.Near()) {
                plan.teamOther = true;
                continue;
            }
            taken[f] = best.Lost();
            for (std::size_t i = 0; i < team.particles.size(); ++i) {
                team.particles[i].values[f] = chosen->particles[i].values[f];
                team.particles[i].loops[f] = chosen->particles[i].loops[f];
            }
        }
        if (other) {
            plan.teamOther = true;
        } else if (std::any_of(taken.begin(), taken.end(),
                               [](const std::optional<f64>& t) { return t.has_value(); })) {
            plan.team = std::move(team);
            plan.teamFields = std::move(taken);
        }
    }
    return plan;
}

/// The sprites of a layer @p plan takes, one per particle and renderer.
LayerFit BakeSprites(const corn_read::Layer& layer,
                     const std::vector<const corn_read::Renderer*>& billboards,
                     const BakePlan& plan, const std::function<void(std::string)>& ledger) {
    LayerFit fit;
    fit.layer = layer.name;
    const corn_dag::BakeReading& reading = plan.team ? *plan.team : plan.reading;
    const auto column = [&](const std::string& field) -> i32 {
        for (std::size_t f = 0; f < reading.fields.size(); ++f)
            if (!field.empty() && reading.fields[f] == field)
                return static_cast<i32>(f);
        return -1;
    };
    // In the world's axes, brought into the effect's frame as a head's is.
    const auto framed = [&](f64 x, f64 y, f64 z) {
        return plan.worldAxes ? BakeFramed(y, -x, z) : BakeFramed(x, y, z);
    };
    using V = std::array<f64, 3>;
    const auto cross3 = [](const V& a, const V& b) {
        return V{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    };
    const auto length = [](const V& a) {
        return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    };
    const auto unit = [&](const V& a) {
        const f64 l = length(a);
        return l > 1e-12 ? V{a[0] / l, a[1] / l, a[2] / l} : V{0.0, 0.0, 0.0};
    };
    // The rotation whose columns are @p x, @p y and @p z.
    const auto fromAxes = [](const Vector3f& x, const Vector3f& y, const Vector3f& z) {
        const f32 m00 = x.x, m10 = x.y, m20 = x.z, m01 = y.x, m11 = y.y, m21 = y.z, m02 = z.x,
                  m12 = z.y, m22 = z.z;
        const f32 trace = m00 + m11 + m22;
        Quaternion q{0.0f, 0.0f, 0.0f, 1.0f};
        if (trace > 0.0f) {
            const f32 s = 0.5f / std::sqrt(trace + 1.0f);
            q = {(m21 - m12) * s, (m02 - m20) * s, (m10 - m01) * s, 0.25f / s};
        } else if (m00 > m11 && m00 > m22) {
            const f32 s = 2.0f * std::sqrt(1.0f + m00 - m11 - m22);
            q = {0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
        } else if (m11 > m22) {
            const f32 s = 2.0f * std::sqrt(1.0f + m11 - m00 - m22);
            q = {(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
        } else {
            const f32 s = 2.0f * std::sqrt(1.0f + m22 - m00 - m11);
            q = {(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
        }
        return q;
    };
    std::vector<f32> periods;
    f64 hueOff = 0.0;
    bool cellMoves = false, clamped = false;
    for (const corn_read::Renderer* r : billboards) {
        const DrawnFields f = DrawnBy(*r);
        const i32 pos = column(f.position), size = column(f.size), color = column(f.color),
                  rotation = column(f.rotation), cell = column(f.cell), a0 = column(f.axis0),
                  a1 = column(f.axis1);
        const bool plane = r->billboardMode == 5;
        // An axis quad or a spheroid: its height along Axis0, turned about it
        // to the eye (a bone billboard of type 5).
        const bool axial = r->billboardMode == 2 || r->billboardMode == 3;
        const bool additive = r->blend == corn_read::Blend::Add;
        const bool inert = r->blend == corn_read::Blend::NoAlphaAdd;
        for (std::size_t i = 0; i < reading.particles.size(); ++i) {
            const corn_dag::BakeReading::Particle& p = reading.particles[i];
            const auto at = [&](i32 c, u64 frame) -> corn_dag::Lanes {
                return c < 0 ? corn_dag::Lanes{} : p.At(static_cast<std::size_t>(c), frame);
            };
            // Each stream over its own loop: the frames its fields repeat on.
            const auto keyed = [&](std::initializer_list<const std::string*> from, auto& loop,
                                   auto value) {
                const u64 frames = LoopOf(reading, i, from);
                loop.period = static_cast<f32>(static_cast<f64>(frames) * reading.step);
                if (frames > 0)
                    periods.push_back(loop.period);
                for (u64 k = 0; k < std::max<u64>(frames, 1); ++k)
                    loop.keys.push_back(value(k));
            };
            cross::Sc2BakedSprite s;
            s.worldAxes = plan.worldAxes;
            s.facing = plane                   ? cross::Sc2BakedSprite::Facing::Plane
                       : axial                 ? cross::Sc2BakedSprite::Facing::Axis
                       : r->billboardMode == 1 ? cross::Sc2BakedSprite::Facing::Eye
                                               : cross::Sc2BakedSprite::Facing::View;
            keyed({&f.position}, s.position, [&](u64 k) {
                const corn_dag::Lanes x = at(pos, k);
                return framed(x[0], x[1], x[2]);
            });
            if (pos >= 0 && static_cast<std::size_t>(pos) < p.orbit.size() && p.orbit[static_cast<std::size_t>(pos)] != 0.0) {
                const std::size_t c = static_cast<std::size_t>(pos);
                s.orbit = static_cast<f32>(p.orbit[c]);
                s.arm = framed(p.arm[c][0], p.arm[c][1], 0.0);
            }
            // A plane: its width normalize(Axis0 × Axis1), its height Axis1 ×
            // width at |Axis1| times the size, turned the other way
            // (`CPlanarBillboarderQuad::Align`).
            const auto planeAxes = [&](u64 k, V& w, V& h, f64& tall) {
                const corn_dag::Lanes l0 = at(a0, k), l1 = at(a1, k);
                const V v0{l0[0], l0[1], l0[2]}, v1{l1[0], l1[1], l1[2]};
                w = unit(cross3(v0, v1));
                if (length(w) < 0.5) {
                    const bool fromX = std::abs(v1[2]) > 0.9 * length(v1);
                    w = unit(cross3(v1, fromX ? V{1.0, 0.0, 0.0} : V{0.0, 0.0, 1.0}));
                }
                h = unit(cross3(v1, w));
                tall = length(v1);
            };
            const bool two = size >= 0 && reading.widths[static_cast<std::size_t>(size)] >= 2;
            keyed({&f.size, plane ? &f.axis1 : axial ? &f.axis0 : &f.size}, s.size, [&](u64 k) {
                const corn_dag::Lanes sz = at(size, k);
                f64 sy = std::max(two ? sz[1] : sz[0], 0.0);
                if (axial) {
                    // Half of Axis0, and a spheroid's caps a size beyond.
                    const corn_dag::Lanes a = at(a0, k);
                    const f64 half = 0.5 * length(V{a[0], a[1], a[2]});
                    return Vector2f{static_cast<f32>(std::max(sz[0], 0.0)),
                                    static_cast<f32>(half + (r->billboardMode == 3 ? std::max(sz[0], 0.0) : 0.0))};
                }
                if (plane) {
                    V w, h;
                    f64 tall = 1.0;
                    planeAxes(k, w, h, tall);
                    sy *= tall;
                }
                return Vector2f{static_cast<f32>(std::max(sz[0], 0.0)), static_cast<f32>(sy)};
            });
            // The axial billboarders read no rotation.
            keyed({axial ? &f.size : &f.rotation}, s.rotation, [&](u64 k) {
                const f64 turn = rotation >= 0 && !axial ? at(rotation, k)[0] : 0.0;
                return static_cast<f32>(plane ? -turn : turn);
            });
            if (axial)
                keyed({&f.axis0}, s.turn, [&](u64 k) {
                    // The bone's x onto minus the axis: type 5 lays the quad's
                    // height along minus the bone's x.
                    const corn_dag::Lanes a = at(a0, k);
                    const Vector3f e = framed(a[0], a[1], a[2]);
                    const V t = unit(V{-e.x, -e.y, -e.z});
                    Quaternion q{0.0f, static_cast<f32>(-t[2]), static_cast<f32>(t[1]),
                                 static_cast<f32>(1.0 + t[0])};
                    if (q.w < 1e-6f)
                        q = Quaternion{0.0f, 0.0f, 1.0f, 0.0f};
                    const f32 l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
                    return Quaternion{q.x / l, q.y / l, q.z / l, q.w / l};
                });
            if (plane)
                keyed({&f.axis0, &f.axis1}, s.turn, [&](u64 k) {
                    V w, h;
                    f64 tall = 1.0;
                    planeAxes(k, w, h, tall);
                    const V n = cross3(w, h);
                    return fromAxes(framed(n[0], n[1], n[2]), framed(w[0], w[1], w[2]),
                                    framed(h[0], h[1], h[2]));
                });
            // The colour as it shows: sRGB-encoded, an additive layer's alpha
            // too (D§10.6), a blended one's clamped; then the hue it keeps,
            // weighed by what shows, and its brightness along it.
            std::vector<V> shown;
            std::vector<f64> alpha;
            {
                cross::Sc2Loop<f32> frames;
                keyed({&f.color}, frames, [&](u64 k) {
                    const corn_dag::Lanes c =
                        color >= 0 ? at(color, k) : corn_dag::Lanes{1, 1, 1, 1};
                    shown.push_back({EncodeSrgb(c[0]), EncodeSrgb(c[1]), EncodeSrgb(c[2])});
                    alpha.push_back(inert      ? 1.0
                                    : additive ? EncodeSrgb(c[3])
                                               : std::clamp(c[3], 0.0, 1.0));
                    clamped = clamped || (!inert && !additive && c[3] > 1.0 + 1e-6);
                    return 0.0f;
                });
                s.brightness.period = s.alpha.period = frames.period;
            }
            V hue{0.0, 0.0, 0.0};
            for (std::size_t k = 0; k < shown.size(); ++k)
                for (std::size_t l = 0; l < 3; ++l)
                    hue[l] += shown[k][l] * std::max(alpha[k], 0.0);
            const f64 top = std::max({hue[0], hue[1], hue[2]});
            hue = top > 0.0 ? V{hue[0] / top, hue[1] / top, hue[2] / top} : V{1.0, 1.0, 1.0};
            const f64 hh = hue[0] * hue[0] + hue[1] * hue[1] + hue[2] * hue[2];
            f64 peak = 1e-9;
            for (std::size_t k = 0; k < shown.size(); ++k)
                for (std::size_t l = 0; l < 3; ++l)
                    peak = std::max(peak, shown[k][l] * alpha[k]);
            for (std::size_t k = 0; k < shown.size(); ++k) {
                const f64 m = std::max(
                    0.0, (shown[k][0] * hue[0] + shown[k][1] * hue[1] + shown[k][2] * hue[2]) / hh);
                for (std::size_t l = 0; l < 3; ++l)
                    hueOff = std::max(hueOff, std::abs(shown[k][l] - m * hue[l]) * alpha[k] / peak);
                s.brightness.keys.push_back(static_cast<f32>(m));
                s.alpha.keys.push_back(static_cast<f32>(alpha[k]));
            }
            s.color = {static_cast<f32>(hue[0]), static_cast<f32>(hue[1]),
                       static_cast<f32>(hue[2])};
            // The atlas cell: one held over its loop, or its first.
            if (r->atlas && r->atlasX > 0 && r->atlasY > 0 && cell >= 0) {
                const u32 cells = r->atlasX * r->atlasY;
                const auto index = [&](u64 k) {
                    const f64 v = std::abs(at(cell, k)[0]);
                    return static_cast<u32>(std::clamp(std::floor(v), 0.0, cells - 1.0));
                };
                const u32 c0 = index(0);
                for (u64 k = 1; k < p.loops[static_cast<std::size_t>(cell)]; ++k)
                    cellMoves = cellMoves || index(k) != c0;
                const f32 du = 1.0f / static_cast<f32>(r->atlasX),
                          dv = 1.0f / static_cast<f32>(r->atlasY);
                const f32 u0 = static_cast<f32>(c0 % r->atlasX) * du,
                          v0 = static_cast<f32>(c0 / r->atlasX) * dv;
                s.cell = {u0, v0, u0 + du, v0 + dv};
            }
            // Type 5 runs U across axis x the eye's direction, as a
            // SingleAxis does: the source's way per `AxialTiling`.
            if (axial && AxialTiling(r->billboardMode, m3::ParticleInstanceType::SingleAxis, 1.0).x < 0.0f)
                std::swap(s.cell.x, s.cell.z);
            // The look, as a record's (`FitEffect`).
            s.look.texture = r->diffuse;
            switch (r->blend) {
            case corn_read::Blend::Add:
                s.look.blend = m3::BlendMode::AlphaAdd;
                break;
            case corn_read::Blend::NoAlphaAdd:
                s.look.blend = m3::BlendMode::Add;
                break;
            case corn_read::Blend::Blend:
            case corn_read::Blend::BlendAdd:
                s.look.blend = m3::BlendMode::AlphaBlend;
                break;
            default:
                s.look.blend = m3::BlendMode::Opaque;
                break;
            }
            s.look.priority = r->drawOrder;
            s.look.softness = r->softParticles ? std::max(r->softDistance, 0.0f) : 0.0f;
            s.look.teamGlow = plan.team && color >= 0 &&
                              plan.teamFields[static_cast<std::size_t>(color)].has_value();
            fit.sprites.push_back(std::move(s));
        }
    }
    std::sort(periods.begin(), periods.end());
    periods.erase(std::unique(periods.begin(), periods.end(),
                              [](f32 a, f32 b) { return std::abs(a - b) < 1e-4f; }),
                  periods.end());
    std::string loops;
    for (const f32 period : periods) {
        char one[24];
        std::snprintf(one, sizeof(one), "%s%.2f s", loops.empty() ? "" : ", ", period);
        loops += one;
    }
    for (const corn_read::Renderer* r : billboards)
        if (r->billboardMode == 3) {
            ledger("billboard: a spheroid baked about its axis: seen down it, the quad is edge on, the "
                   "source's a disc");
            break;
        }
    ledger("lifetime: lives until killed: " + std::to_string(plan.kept) +
           (periods.empty()
                ? std::string(" baked as still quads on bones (D§12.4)")
                : " baked as quads on bones, keyed over global loops of " + loops + " (D§12.4)"));
    bool intro = false, killed = false;
    for (const corn_dag::BakeReading::Particle& p : reading.particles) {
        intro = intro || p.intro;
        killed = killed || p.killedOnStop;
    }
    if (intro)
        ledger("lifetime: its first seconds are not its loop: they are lost, the loop plays from "
               "the start");
    ledger(killed ? "lifetime: killed at the stop: hidden in the clips the guide has the effect "
                    "off in, its fade lost"
                  : "lifetime: never killed in the source: hidden in the clips the guide has the "
                    "effect off in");
    if (plan.late > 0.1)
        ledger("spawn timing: born late in the source: the bake shows it from the start");
    if (!reading.followsEmitter)
        ledger("position: the source's stay where they are born; the bake follows its host");
    if (plan.worldAxes)
        ledger("frame: its quads keep the world's axes: on a child keyed per clip to undo the "
               "host's turn, right while the host itself does not turn");
    if (plan.axesTurn)
        ledger("frame: its places keep the world's axes and its quads' axes turn: both turn with "
               "the host");
    if (plan.team) {
        f64 off = 0.0;
        for (const std::optional<f64>& t : plan.teamFields)
            off = std::max(off, t.value_or(0.0));
        ledger(TeamLine(off));
    }
    if (plan.teamOther)
        ledger("colour: reads the team colour other than as a factor: player one's");
    if (hueOff > 0.02) {
        char line[128];
        std::snprintf(line, sizeof(line),
                      "colour: its hue changes over the loop: one hue, off by %.2f of its peak",
                      hueOff);
        ledger(line);
    }
    if (clamped)
        ledger("alpha: above 1 on a blended layer, clamped");
    if (cellMoves)
        ledger("atlas: the cell changes over the loop: its first");
    return fit;
}

/// A head's bake (D§12.3): a sprite that draws nothing per place it hands
/// and particle, place by place, as `BakeSprites` goes renderer by renderer.
LayerFit HeadSprites(const corn_read::Layer& layer, const BakePlan& plan,
                     const std::function<void(std::string)>& ledger) {
    LayerFit fit;
    fit.layer = layer.name;
    const corn_dag::BakeReading& reading = plan.reading;
    // A place in the world's axes is brought into the effect's frame, the
    // world's turned +90° (as `TurnedBack` brings a record's).
    const auto framed = [&](f64 x, f64 y, f64 z) {
        return plan.worldAxes ? BakeFramed(y, -x, z) : BakeFramed(x, y, z);
    };
    std::vector<f32> periods;
    bool intro = false;
    for (std::size_t c = 0; c < reading.fields.size(); ++c)
        for (const corn_dag::BakeReading::Particle& p : reading.particles) {
            cross::Sc2BakedSprite s;
            s.draws = false;
            s.worldAxes = plan.worldAxes;
            const u32 frames = p.loops[c];
            s.position.period = static_cast<f32>(static_cast<f64>(frames) * reading.step);
            if (frames > 0)
                periods.push_back(s.position.period);
            for (u32 k = 0; k < std::max<u32>(frames, 1); ++k) {
                const corn_dag::Lanes& x = p.values[c][k];
                s.position.keys.push_back(framed(x[0], x[1], x[2]));
            }
            if (p.orbit[c] != 0.0) {
                s.orbit = static_cast<f32>(p.orbit[c]);
                s.arm = framed(p.arm[c][0], p.arm[c][1], 0.0);
            }
            intro = intro || p.intro;
            fit.sprites.push_back(std::move(s));
        }
    std::sort(periods.begin(), periods.end());
    periods.erase(std::unique(periods.begin(), periods.end(),
                              [](f32 a, f32 b) { return std::abs(a - b) < 1e-4f; }),
                  periods.end());
    std::string loops;
    for (const f32 period : periods) {
        char one[24];
        std::snprintf(one, sizeof(one), "%s%.2f s", loops.empty() ? "" : ", ", period);
        loops += one;
    }
    ledger("lifetime: lives until killed, drawing nothing: " + std::to_string(plan.kept) +
           " head(s) keyed as bones its riders ride" +
           (periods.empty() ? std::string(", still") : ", over global loops of " + loops) +
           " (D§12.3)");
    if (intro)
        ledger("lifetime: its first seconds are not its loop: they are lost, the loop plays from "
               "the start");
    if (plan.late > 0.1)
        ledger("spawn timing: born late in the source: the bake shows it from the start");
    if (!reading.followsEmitter)
        ledger("position: the source's stay where they are born; the bake follows its host");
    if (plan.worldAxes)
        ledger("frame: its place keeps the world's axes: on a child keyed per clip to undo the "
               "host's turn, right while the host itself does not turn");
    return fit;
}

/// What the effect's stop does to the records @p renderer draws (D§14.4): the
/// reading's factors as they show (the colour's sRGB-encoded, as the vertex
/// colour is; the coverage as the blend reads it, encoded where an additive
/// blend shows rgb·α, none where it never reads α), a key a step from the
/// stop, those a line through their neighbours draws within a byte's step
/// dropped.
Fade FadeOf(const corn_read::EffectModel& model, const corn_read::Layer& layer,
            const corn_read::Renderer& renderer, const std::string& field,
            const std::function<void(std::string)>& ledger) {
    Fade fade;
    const corn_dag::FadeReading reading = corn_dag::ReadFade(model, layer, field);
    if (reading.factor.empty())
        return fade;
    if (renderer.diffuse.empty()) {
        ledger("colour: fades as the effect stops, drawn untextured: no material layer to key, "
               "not carried (D§14.4)");
        return fade;
    }
    const bool additive = renderer.blend == corn_read::Blend::Add;
    const bool inert = renderer.blend == corn_read::Blend::NoAlphaAdd;
    std::vector<f64> times{0.0};
    std::vector<f32> colour{1.0f}, coverage{1.0f};
    f64 hue = 0.0;
    for (std::size_t k = 0; k < reading.factor.size(); ++k) {
        const corn_dag::Lanes& f = reading.factor[k];
        const f64 rgb = reading.width >= 3 ? (f[0] + f[1] + f[2]) / 3.0 : f[0];
        if (reading.width >= 3)
            for (std::size_t l = 0; l < 3; ++l)
                hue = std::max(hue, std::abs(f[l] - rgb));
        const f64 a = reading.width >= 4 ? std::clamp(f[3], 0.0, 1.0) : 1.0;
        times.push_back(static_cast<f64>(k + 1) * reading.step);
        colour.push_back(static_cast<f32>(EncodeSrgb(std::clamp(rgb, 0.0, 1.0))));
        coverage.push_back(static_cast<f32>(inert ? 1.0 : additive ? EncodeSrgb(a) : a));
    }
    constexpr f32 kByte = 1.0f / 255.0f;
    // When each has settled on its last value, and the keys to then.
    f64 lasts = 0.0;
    const auto keys = [&](const std::vector<f32>& v) {
        std::vector<std::pair<f64, f32>> out;
        std::size_t end = v.size() - 1;
        while (end > 0 && std::abs(v[end - 1] - v.back()) <= kByte)
            --end;
        if (end == 0)
            return out;
        lasts = std::max(lasts, times[end]);
        out.emplace_back(times[0], v[0]);
        for (std::size_t a = 0; a < end;) {
            std::size_t b = a + 1;
            for (std::size_t c = a + 2; c <= end; ++c) {
                bool fits = true;
                for (std::size_t m = a + 1; m < c && fits; ++m) {
                    const f64 t = (times[m] - times[a]) / (times[c] - times[a]);
                    fits = std::abs(v[a] + (v[c] - v[a]) * t - v[m]) <= kByte;
                }
                if (!fits)
                    break;
                b = c;
            }
            out.emplace_back(times[b], v[b]);
            a = b;
        }
        return out;
    };
    fade.colour = keys(colour);
    fade.coverage = keys(coverage);
    if (fade.colour.empty() && fade.coverage.empty())
        return fade;
    const f32 to = std::min(fade.colour.empty() ? 1.0f : fade.colour.back().second,
                            fade.coverage.empty() ? 1.0f : fade.coverage.back().second);
    char line[224];
    if (lasts <= reading.step + 1e-9 && to <= kByte)
        std::snprintf(line, sizeof line,
                      "colour: killed as the effect stops: its own material steps to 0 from the "
                      "start of each clip the guide has the effect off in (D§14.4)");
    else
        std::snprintf(line, sizeof line,
                      "colour: fades over %.2f s to %.2f as the effect stops: its own material "
                      "keyed from the start of each clip the guide has the effect off in (D§14.4)",
                      lasts, static_cast<f64>(to));
    ledger(line);
    if (hue > 0.02) {
        std::snprintf(line, sizeof line,
                      "colour: the stop changes its hue, off by %.2f: faded by its mean", hue);
        ledger(line);
    }
    if (reading.spread > 0.05) {
        std::snprintf(line, sizeof line,
                      "colour: the fade differs between particles, by up to %.2f: their mean",
                      reading.spread);
        ledger(line);
    }
    return fade;
}

/// Where a trail's speed comes from, for the ledger.
std::string SpeedSource(const TrailSpeed& trail) {
    char line[200];
    if (trail.played)
        std::snprintf(line, sizeof line, "%.1f units a second, as its node moves in the clips that play it",
                      trail.nominal);
    else if (trail.named.empty())
        std::snprintf(line, sizeof line, "the nominal %.0f units a second", trail.nominal);
    else
        std::snprintf(line, sizeof line,
                      "%.0f units a second, as the game's missile data flies it (%s)",
                      trail.nominal, trail.named.c_str());
    return line;
}

} // namespace

EffectFit FitEffect(const corn_read::EffectModel& source, const FitOptions& options) {
    // The effect as the game plays it: its attributes as the game writes them.
    corn_read::EffectModel model = source;
    for (const auto& [name, value] : options.attributes)
        for (corn_read::Attribute& a : model.attributes)
            if (a.name == name)
                a.value = value;
    // With the node's multiplier keyed, the effect with it at 0, where the
    // effect reads it.
    std::optional<corn_read::EffectModel> unrated;
    if (options.gated)
        for (const corn_read::Attribute& a : model.attributes)
            if (a.name == "Game.EmissionRateMultiplier") {
                unrated = model;
                for (corn_read::Attribute& b : unrated->attributes)
                    if (b.name == a.name)
                        b.value = {0.0f, 0.0f, 0.0f, 0.0f};
                break;
            }
    // Each drawn layer on its own (its fit reads the model alone), on threads,
    // then gathered in the effect's order.
    std::vector<EffectFit> each(model.layers.size());
    std::vector<std::size_t> drawn;
    for (std::size_t l = 0; l < model.layers.size(); ++l)
        if (model.layers[l].Drawn())
            drawn.push_back(l);
    const std::size_t threads = std::min<std::size_t>(
        drawn.size(),
        options.threads != 0 ? options.threads : std::max(1u, std::thread::hardware_concurrency()));
    const auto onEach = [&](const std::vector<std::size_t>& list, const auto& one) {
        std::atomic<std::size_t> next{0};
        const auto work = [&] {
            for (std::size_t k = next++; k < list.size(); k = next++)
                one(list[k]);
        };
        std::vector<std::thread> pool;
        for (std::size_t t = 1; t < std::min(threads, list.size()); ++t)
            pool.emplace_back(work);
        work();
        for (std::thread& t : pool)
            t.join();
    };
    const auto onThreads = [&](const auto& one) { onEach(drawn, one); };
    // The relays drawn layers are spawned through (P3.3), by event slot.
    std::vector<std::optional<Relayed>> relayed(model.eventSlots.size());
    {
        // Each slot's first drawn child, which a relay may hand no place.
        std::vector<std::size_t> slots, child(model.eventSlots.size());
        for (const std::size_t l : drawn)
            for (const i32 e : model.layers[l].parentEvents)
                if (e >= 0 && static_cast<std::size_t>(e) < model.eventSlots.size() &&
                    std::find(slots.begin(), slots.end(), static_cast<std::size_t>(e)) == slots.end()) {
                    slots.push_back(static_cast<std::size_t>(e));
                    child[static_cast<std::size_t>(e)] = l;
                }
        onEach(slots, [&](std::size_t e) {
            relayed[e] = RelayedBy(model, model.eventSlots[e], model.layers[child[e]]);
        });
    }
    // The layers the bake takes (D§12.4), before any is fitted: a layer one
    // of them spawns rides its particles.
    std::vector<std::optional<BakePlan>> bakes(model.layers.size());
    // Why it takes no head offered it.
    std::vector<std::string> bakeWhy(model.layers.size());
    {
        std::array<f32, 4> team{1.0f, 0.0118f, 0.0118f, 1.0f};
        for (const auto& [name, value] : options.attributes)
            if (name == "Game.TeamColor")
                team = value;
        onThreads([&](std::size_t l) {
            bakes[l] = PlanBake(model, model.layers[l], team, options.trail.nominal / 100.0);
        });
        // And the heads that draw nothing of a drawn layer (D§12.3), or of a
        // relay it is spawned through (P3.3).
        std::vector<std::size_t> heads;
        const auto head = [&](i32 h) {
            if (h >= 0 && static_cast<std::size_t>(h) < model.layers.size() &&
                !model.layers[static_cast<std::size_t>(h)].Drawn() &&
                std::find(heads.begin(), heads.end(), static_cast<std::size_t>(h)) == heads.end())
                heads.push_back(static_cast<std::size_t>(h));
        };
        for (const std::size_t l : drawn)
            for (const i32 e : model.layers[l].parentEvents) {
                if (e < 0 || static_cast<std::size_t>(e) >= model.eventSlots.size())
                    continue;
                head(model.eventSlots[static_cast<std::size_t>(e)].parentLayer);
                if (const std::optional<Relayed>& r = relayed[static_cast<std::size_t>(e)])
                    head(static_cast<i32>(r->head));
            }
        onEach(heads, [&](std::size_t h) {
            bakes[h] =
                PlanBake(model, model.layers[h], team, options.trail.nominal / 100.0, &bakeWhy[h]);
        });
    }
    // The host flies where the game's missile data names it, or where a
    // spawner has no rate standing (at most its start's burst) and one flying
    // (a trail by distance): its trails are then read flying at the nominal
    // speed (D§7.4). Otherwise it stands, as what an effect hangs on mostly
    // does.
    const f64 nominal = options.trail.nominal / 100.0;
    bool flies = !options.trail.named.empty() || options.trail.played;
    for (const std::size_t l : drawn) {
        if (flies || !BirthsFollowEmitter(model, model.layers[l]))
            continue;
        if (const SpawnReading still = ReadSpawn(model, model.layers[l]);
            still.steady && still.rate > 0.0)
            continue;
        const SpawnReading flown = ReadSpawn(model, model.layers[l], nominal);
        flies = flown.steady && flown.rate > 0.0;
    }
    // What a layer is fitted as: drawn; a head that draws nothing, fitted on
    // a renderer that reads nothing to carry a drawn layer's trail (P3.1); or
    // that trail, born at its head's place and nothing of its own (D§7.4).
    enum class Role { Drawn, Carrier, Trail };
    corn_read::Renderer carrierLook;
    carrierLook.blend = corn_read::Blend::Add;
    // @p ride: a layer baked ones spawn rides them; otherwise it is read as
    // its spawners were before the bake, where its heads are.
    const auto fitLayer = [&](const corn_read::Layer& layer, EffectFit& own,
                              Role role = Role::Drawn, bool ride = true) {
        const auto ledger = [&](std::string what) {
            own.ledger.push_back({layer.name, std::move(what)});
        };
        // Each enabled billboard renderer draws the layer's particles: its
        // own records over the one motion, its own inputs and material
        // (P1.15). Their draws are their own, where the source's renderers
        // share each particle's.
        // A ribbon renderer is fitted as one more billboard would be, and its
        // records restated as the strip they lay (D§13).
        std::vector<const corn_read::Renderer*> billboards;
        std::set<const corn_read::Renderer*> strips;
        for (const corn_read::Renderer& r : layer.renderers) {
            if (!r.enabled || role == Role::Carrier)
                continue;
            if (r.cls == corn_read::RendererClass::Billboard) {
                billboards.push_back(&r);
            } else if (r.cls == corn_read::RendererClass::Ribbon && role == Role::Drawn) {
                billboards.push_back(&r);
                strips.insert(&r);
            } else {
                ledger("not a billboard: not carried");
            }
        }
        if (role == Role::Carrier)
            billboards.push_back(&carrierLook);
        if (billboards.empty())
            return;
        // The game plays a weather effect only under its weather system; here
        // under the patch its attributes were given (P2.8).
        bool weathered = false;
        for (const std::optional<corn_read::Program>* p : {&layer.init, &layer.evolve})
            if (*p)
                for (const corn_read::External& e : (*p)->externals)
                    weathered = weathered || e.name.rfind("__a_Weather.", 0) == 0;
        if (weathered) {
            const WeatherPatch& w = options.weather;
            char centre[160] = "centred on the node: no weather in the game's data plays the model";
            if (!w.named.empty())
                std::snprintf(centre, sizeof centre, "centred %.2f above the node, the game's weather '%s'",
                              w.height, w.named.c_str());
            char line[320];
            std::snprintf(line, sizeof line,
                          "weather: played under %u × %u of the game's weather areas, %.2f on a side "
                          "at rate %u, %s",
                          w.areas, w.areas, 5.12 * w.areas, w.areas * w.areas, centre);
            ledger(line);
        }
        if (const std::optional<BakePlan>& bake =
                bakes[static_cast<std::size_t>(&layer - model.layers.data())];
            bake && role == Role::Drawn) {
            if (!strips.empty()) {
                ledger("ribbon: its points never die: not carried");
                std::erase_if(billboards, [&](const corn_read::Renderer* r) { return strips.count(r) > 0; });
                if (billboards.empty())
                    return;
            }
            LayerFit baked = BakeSprites(layer, billboards, *bake, ledger);
            // Read again with the node's multiplier at 0: a bake born fewer
            // times is born by it.
            if (unrated) {
                const SpawnReading on = ReadSpawn(model, layer);
                const SpawnReading off = ReadSpawn(*unrated, layer);
                baked.bornByMultiplier = !off.steady || off.burst < on.burst ||
                                         off.started < on.started || off.rate < on.rate;
            }
            own.layers.push_back(std::move(baked));
            return;
        }
        if (billboards.size() - strips.size() > 1)
            ledger("draws with " + std::to_string(billboards.size() - strips.size()) +
                   " billboards: a record set each, their draws apart");
        // Spawned by baked layers: it rides their sprites, each kick's on the
        // sprite whose place it hands (a renderer's), born there as that
        // particle kicks it as it lives, as it moves (a trail by distance)
        // or as it dies (D§7.4, D§7.3).
        enum class Ride { Lives, Moves, Dies };
        struct Rider {
            std::string layer;
            std::size_t sprite = 0;
            Ride ride = Ride::Lives;
            f64 rate = 0.0; ///< A second; as it dies, a count.
        };
        std::vector<Rider> riders;
        std::unordered_map<std::string, corn_dag::Value> handed;
        u32 baked = 0, unbaked = 0;
        // A sprite on an orbit turns its bone (F8): a rider that follows the
        // effect's emitter would follow the bone's turn instead.
        bool turning = false;
        // A rider laid by the distance its particle goes, which its host's
        // motion adds to.
        bool hostMoves = false;
        // Riding through relays (P3.3): their names, and the share they pass;
        // what finds its head in a spatial layer follows it.
        std::vector<std::string> relays;
        f64 relayShare = 1.0;
        bool follows = false;
        const auto isBaked = [&](i32 l) {
            return l >= 0 && static_cast<std::size_t>(l) < bakes.size() &&
                   bakes[static_cast<std::size_t>(l)].has_value();
        };
        for (const i32 e : layer.parentEvents) {
            if (e < 0 || static_cast<std::size_t>(e) >= model.eventSlots.size())
                continue;
            const corn_read::EventSlot* at = &model.eventSlots[static_cast<std::size_t>(e)];
            // Spawned through a relay a baked head spawns: on the head, at
            // the share the relay passes on.
            f64 share = 1.0;
            bool through = false;
            if (const std::optional<Relayed>& r = relayed[static_cast<std::size_t>(e)];
                ride && !isBaked(at->parentLayer) && r && isBaked(static_cast<i32>(r->head))) {
                relays.push_back(model.layers[static_cast<std::size_t>(at->parentLayer)].name);
                relayShare = share = r->share;
                through = true;
                follows = follows || r->follows;
                at = &model.eventSlots[r->headSlot];
            }
            const corn_read::EventSlot& slot = *at;
            if (!ride || !isBaked(slot.parentLayer)) {
                ++unbaked;
                continue;
            }
            ++baked;
            const BakePlan& bake = *bakes[static_cast<std::size_t>(slot.parentLayer)];
            const corn_read::Layer& parent =
                model.layers[static_cast<std::size_t>(slot.parentLayer)];
            const std::string kick =
                slot.name.rfind("__e_", 0) == 0 ? slot.name.substr(4) : slot.name;
            // Its sprites renderer by renderer, as `BakeSprites` makes them; a
            // head's place by place (`HeadSprites`).
            std::vector<std::string> places = bake.places;
            if (!bake.carrier)
                for (const corn_read::Renderer& r : parent.renderers)
                    if (r.enabled)
                        places.push_back(DrawnBy(r).position);
            const std::size_t n = bake.reading.particles.size();
            for (std::size_t i = 0; i < n; ++i) {
                const corn_dag::BakeReading::Particle& p = bake.reading.particles[i];
                turning = turning || std::any_of(p.orbit.begin(), p.orbit.end(),
                                                 [](f64 w) { return w != 0.0; });
                const auto rate = [&](const auto& kicks) {
                    const auto it = kicks.find(kick);
                    return it != kicks.end() ? static_cast<f64>(it->second) : 0.0;
                };
                Rider rider;
                rider.layer = parent.name;
                if (const f64 lives = rate(p.kicks); lives > 0.0) {
                    rider.rate = lives * share;
                    hostMoves = hostMoves || rate(p.movingKicks) > 1.1 * lives;
                } else if (const f64 moves = rate(p.movingKicks); moves > 0.0) {
                    rider.ride = Ride::Moves;
                    rider.rate = moves * share;
                } else if (const f64 dies = rate(p.deathKicks); dies > 0.0) {
                    rider.ride = Ride::Dies;
                    rider.rate = dies * share;
                } else {
                    continue;
                }
                std::size_t renderer = 0;
                if (const auto at = p.handsAt.find(kick); at != p.handsAt.end())
                    for (std::size_t k = 0; k < places.size(); ++k)
                        if (places[k] == at->second)
                            renderer = k;
                rider.sprite = renderer * n + i;
                riders.push_back(std::move(rider));
                // What the head hands the relay is not what the relay hands.
                if (!through)
                    if (const auto h = p.hands.find(kick); h != p.hands.end())
                        for (const auto& [element, value] : h->second)
                            handed[element] = value;
            }
        }
        // What a relay hands, at its mean over its kicks.
        if (!relays.empty())
            for (const auto& [element, value] : corn_dag::HandedDown(model, layer).means)
                handed.emplace(element, value);
        if (baked > 0 && riders.empty()) {
            ledger("spawn timing: its baked spawners kick it neither as they live nor as they die: "
                   "not carried");
            return;
        }
        if (!riders.empty() && unbaked > 0)
            ledger(
                "spawn timing: spawned by layers not baked too: only the baked spawners' births");
        corn_dag::ClassifyOptions classify = options.classify;
        classify.persist = true;
        classify.emitterAtRest = true;
        classify.calm = true;
        classify.riding = !riders.empty();
        classify.payload = handed;
        if (role == Role::Trail) {
            // Read at its head's place, with what the head hands at its mean.
            classify.riding = true;
            classify.payload = corn_dag::HandedDown(model, layer).means;
        }
        // A head that draws nothing names no position input: its position
        // field's (`Position`, `pPosition`), the shortest name that ends so.
        if (role == Role::Carrier && classify.position.empty())
            for (const corn_read::Field& f : layer.fields) {
                std::string name = f.name;
                for (char& ch : name)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                constexpr std::string_view kEnds = "position";
                if (name.size() >= kEnds.size() &&
                    name.compare(name.size() - kEnds.size(), kEnds.size(), kEnds) == 0 &&
                    (classify.position.empty() || f.name.size() < classify.position.size()))
                    classify.position = f.name;
            }
        corn_dag::LayerReading reading = corn_dag::Classify(model, layer, classify);
        for (const corn_dag::StreamReading& st : reading.streams)
            if (st.settles > 0.0) {
                char line[200];
                std::snprintf(line, sizeof line,
                              "%s: reads the effect's age until %.2f s at most, as it starts: "
                              "read past it",
                              st.field.c_str(), st.settles);
                ledger(line);
            }
        if (reading.handedMeans)
            ledger("payload: what its spawners hand it, read as its mean over their kicks: each "
                   "particle's own is lost");
        // A stream read with the emitter at rest stands only as a quad's
        // axis, whose plane turns with the node (Orient's ledger); any other
        // input reads it as one that depends on the emitter.
        {
            std::vector<std::string> axes;
            for (const corn_read::Renderer* r : billboards)
                for (const u32 which : {0u, 1u})
                    if (const corn_dag::StreamReading* s = AxisStream(*r, reading, which))
                        axes.push_back(s->field);
            for (corn_dag::StreamReading& s : reading.streams)
                if (s.atRest && std::find(axes.begin(), axes.end(), s.field) == axes.end()) {
                    s.form = Form::Unclassified;
                    s.why = "depends on the emitter";
                }
        }
        // A rider's births are its parents' kicks: a rate at their mean (each
        // sprite's own, `LayerFit::riding`), a burst at the stop at theirs.
        f64 rideMean = 0.0, rideMost = 0.0, dieMean = 0.0, dieMost = 0.0;
        u32 rates = 0, deaths = 0;
        for (const Rider& r : riders) {
            if (r.ride == Ride::Dies) {
                dieMean += r.rate;
                dieMost = std::max(dieMost, r.rate);
                ++deaths;
            } else {
                rideMean += r.rate;
                rideMost = std::max(rideMost, r.rate);
                ++rates;
            }
        }
        rideMean = rates > 0 ? rideMean / rates : 0.0;
        dieMean = deaths > 0 ? dieMean / deaths : 0.0;
        SpawnReading spawn;
        // A trail by distance: births a sim unit flown, and a second besides.
        f64 perUnit = 0.0, besides = 0.0;
        // What it births once the effect stops (D§7.3).
        Births::Stopped stopped;
        if (role == Role::Trail) {
            // Born of its heads alone (the trail link).
            spawn.steady = true;
        } else if (riders.empty()) {
            spawn = ReadSpawn(model, layer);
            // On a host that flies, its births as it flies at the nominal
            // speed, and how they grow with it (D§7.4).
            if (flies && BirthsFollowEmitter(model, layer)) {
                SpawnReading flown = ReadSpawn(model, layer, nominal);
                const SpawnReading faster = ReadSpawn(model, layer, 2.0 * nominal);
                if (flown.steady && faster.steady && faster.rate > flown.rate + 1e-6) {
                    perUnit = (faster.rate - flown.rate) / nominal;
                    besides = std::max(0.0, 2.0 * flown.rate - faster.rate);
                    spawn = std::move(flown);
                } else if (spawn.why == kSpawnsNothingStill && flown.why == kSpawnsNothingFlying) {
                    spawn.why = kSpawnsNothingEither;
                }
            }
            std::string stopWhy;
            stopped = ReadStop(model, layer, stopWhy);
            if (!stopWhy.empty())
                ledger("spawn timing: its births once the effect stops are not read (" + stopWhy +
                       ")");
            const bool atStop = !stopped.squirts.empty() || stopped.rate > 0.0f;
            // A spawner born only as the effect stops, or one that kicks only
            // as it stops or dies (B1): nothing while it runs.
            const bool idle = spawn.unborn || spawn.why == kSpawnsNothingStill ||
                              spawn.why == kSpawnsNothingEither;
            const bool only = idle && atStop;
            if (only) {
                spawn = SpawnReading{};
                spawn.steady = true;
            }
            if (atStop) {
                u64 burst = 0;
                for (const auto& [at, n] : stopped.squirts)
                    burst += n;
                char line[200];
                if (!stopped.squirts.empty())
                    std::snprintf(line, sizeof(line), "in bursts: %llu in %zu over %.2f s",
                                  static_cast<unsigned long long>(burst), stopped.squirts.size(),
                                  stopped.squirts.back().first);
                else if (stopped.lasts > 0.0)
                    std::snprintf(line, sizeof(line),
                                  "at a rate for a while: %.2f a second for %.2f s", stopped.rate,
                                  stopped.lasts);
                else
                    std::snprintf(line, sizeof(line), "at a rate to the clip's end: %.2f a second",
                                  stopped.rate);
                ledger(std::string("spawn timing: born ") +
                       (only ? "only once the effect stops, " : "once the effect stops too, ") +
                       line + ", keyed from the start of each clip that stops it (D§7.3)");
            }
        } else {
            spawn.steady = true;
            spawn.rate = rideMean;
            if (deaths > 0) {
                spawn.burst = std::max<u32>(1, static_cast<u32>(std::lround(dieMean)));
                spawn.started = spawn.burst;
            }
        }
        if (!spawn.steady) {
            ledger("spawn timing: " + spawn.why + ": not carried");
            return;
        }
        // What the node's keyed multiplier reaches (D§14.3): the births read
        // again with it at 0.
        bool rateReads = !options.gated, squirtsRead = !options.gated;
        if (unrated && riders.empty() && role != Role::Trail) {
            const SpawnReading off = ReadSpawn(*unrated, layer, perUnit > 0.0 ? nominal : 0.0);
            rateReads = !off.steady || std::abs(off.rate - spawn.rate) > 1e-6 * std::max(1.0, spawn.rate);
            squirtsRead = !off.steady || off.burst != spawn.burst || off.squirts != spawn.squirts;
        }
        if (!spawn.unread.empty())
            ledger("spawn timing: " + spawn.unread + ": taken at the effect's start");
        if (!spawn.approximate.empty())
            ledger("spawn timing: " + spawn.approximate);
        if (!riders.empty()) {
            std::vector<std::string> parents;
            u32 moving = 0;
            for (const Rider& r : riders) {
                if (std::find(parents.begin(), parents.end(), r.layer) == parents.end())
                    parents.push_back(r.layer);
                moving += r.ride == Ride::Moves ? 1 : 0;
            }
            std::string of;
            for (const std::string& name : parents)
                of += (of.empty() ? "" : ", ") + name;
            char line[256];
            if (rates > 0) {
                std::snprintf(
                    line, sizeof(line),
                    "spawn timing: rides %u baked particle(s) of %s where each kick hands its "
                    "place, %.1f a second each (D§7.4)",
                    rates, of.c_str(), rideMean);
                ledger(line);
            }
            if (!relays.empty()) {
                std::snprintf(line, sizeof(line),
                              "spawn timing: through %s, which draws nothing and passes on %.3f "
                              "of their kicks where they are (P3.3)",
                              relays.front().c_str(), relayShare);
                ledger(line);
            }
            if (hostMoves)
                ledger("spawn timing: laid by the distance its particle goes: read with the host "
                       "standing, the births its host's motion adds are lost");
            if (moving > 0) {
                own.bySpeed = true;
                ledger("spawn timing: a trail by distance: its rate at " +
                       SpeedSource(options.trail) + " (D§7.4, Q18)");
            }
            if (deaths > 0)
                ledger("spawn timing: born as baked particles of " + of +
                       " die at the stop: squirted where the guide has the effect off (D§7.3)");
        } else if (role != Role::Trail) {
            if (const std::string calmed = SpawnersCalmed(model, layer); !calmed.empty())
                ledger("spawn timing: a spawner on its way is read without " + calmed.substr(4) +
                       ", as in a calm scene");
            if (perUnit > 0.0) {
                own.bySpeed = true;
                char line[200];
                std::snprintf(line, sizeof(line),
                              "spawn timing: a trail by distance, a birth every %.1f units "
                              "flown: %.1f a second at ",
                              100.0 / perUnit, spawn.rate);
                ledger(line + SpeedSource(options.trail) + " (D§7.4, Q18)");
                if (besides > 0.05 * spawn.rate) {
                    std::snprintf(line, sizeof(line),
                                  "spawn timing: %.1f a second of them are born standing too: "
                                  "at that speed alone",
                                  besides);
                    ledger(line);
                }
            } else if (BirthsFollowEmitter(model, layer)) {
                ledger("spawn timing: a spawner births by the distance its emitter moves or turns, "
                       "and its host stands: the births of a still host (D§7.4)");
            }
        }
        if (spawn.delay - spawn.lead > 1e-9) {
            char line[120];
            std::snprintf(line, sizeof(line),
                          "spawn timing: its spawner is born at %.2f s: its births keyed from "
                          "then in each clip (P2.5)",
                          spawn.delay - spawn.lead);
            ledger(line);
        }
        const corn_dag::LifetimeReading& life = reading.lifetime;
        if (!life.classified) {
            ledger("lifetime: " + life.why + ": not carried");
            return;
        }
        // An immortal particle born at the start (D§12.4, the persist rung).
        // StarCraft II's particles are mortal, so the record keeps N alive:
        // its pool holds N, and a rate that asks for a birth every frame
        // refills a slot the frame it frees, from the first frame on and
        // through every clip, with no clip event to miss. Each lives one
        // period of its streams, read as its life.
        const bool persist = life.infinite;
        if (persist && role == Role::Trail) {
            ledger("lifetime: lives until killed: as a trail child, not carried");
            return;
        }
        const u32 kept =
            spawn.stops > 0.0 ? spawn.started : (spawn.burst > 0 ? spawn.burst : spawn.started);
        constexpr f64 kForever = 3600.0;
        if (persist) {
            std::string why = life.windowed ? std::string() : life.periodWhy;
            if (why.empty() && spawn.rate > 0.0 && spawn.stops <= 0.0)
                why = "more are born at a steady rate";
            if (why.empty() && kept == 0)
                why = "none is born at the start";
            if (!why.empty()) {
                ledger("lifetime: the particle lives until killed, and " + why + ": not carried");
                return;
            }
            char line[200];
            std::snprintf(line, sizeof(line),
                          "lifetime: lives until killed: %u kept alive, each living %s %.2f s; "
                          "lost: the intro and the phase (D§12.4)",
                          kept, life.period > 0.0 ? "one period of its streams," : "",
                          life.period > 0.0 ? life.period : kForever);
            ledger(line);
        }
        const f64 lifeLo = persist ? (life.period > 0.0 ? life.period : kForever) : life.lo;
        const f64 lifeHi = persist ? lifeLo : life.hi;
        for (const corn_dag::StreamReading& s : reading.streams)
            if (!s.loss.empty())
                ledger(s.field + ": " + s.loss);
        if (!reading.motion.classified) {
            ledger("motion: " + reading.motion.why + ": not carried");
            return;
        }
        // A drift read is the turbulence carried as noise (P2.7), below.
        std::string calmed = reading.motion.calmed;
        const corn_dag::MotionReading::Drift& drift = reading.motion.drift;
        if (!drift.rms.empty())
            calmed = calmed.find("collision") != std::string::npos
                         ? "its collision with the scene (P3.6)"
                         : "";
        if (const corn_dag::MotionReading::Collision& co = reading.motion.collision;
            !calmed.empty())
            ledger("motion: " + calmed + " is dropped" +
                   (drift.why.empty() ? "" : " (" + drift.why + ")") +
                   (co.collides && !co.read
                        ? (co.why.empty() ? "" : " (" + co.why + ")") +
                              std::string(": the particles pass through")
                        : ""));
        if (const f64 e = reading.motion.pathError; reading.motion.pathRead && e > 1e-3) {
            char line[192];
            std::snprintf(line, sizeof(line),
                          "motion: no field moves the position: its path as a launch under a drag "
                          "and a gravity, off by %.3f of its travel%s",
                          e, e > 0.1 ? " (no law within Rule A): carried" : "");
            ledger(line);
        }
        if (reading.motion.nudged)
            ledger("position: the push toward the camera is dropped (D§9.7)");
        if (reading.motion.spatial && follows)
            ledger("position: finds its head in a spatial layer as it goes: on its head's place "
                   "bone, moving with it (P3.3)");
        else if (reading.motion.spatial)
            ledger("position: the spatial-layer query is dropped (D§9.7)");
        if (reading.motion.positionFrame == corn_dag::FrameUse::Other ||
            reading.motion.velocityFrame == corn_dag::FrameUse::Other) {
            // A birth read off the parent's payload sits where its parent is
            // (P2.5, P3), which the reading has no parent for.
            const bool payload =
                ((reading.motion.birthPosition.depends | reading.motion.birthVelocity.depends) &
                 corn_dag::kPayload) != 0;
            if (payload) {
                ledger("frame: born where its parent particle is: not carried");
                return;
            }
            // Read in the emitter's frame: right while the host does not turn;
            // what follows its head is in its head's.
            if (!follows)
                ledger("frame: the birth neither turns with the emitter nor keeps the world's axes: "
                       "read in the emitter's, right while the host does not turn");
        }
        // A follower stepped in the world's axes, or births drawn in them and
        // none that turn, keep the world's axes on a child keyed to undo the
        // host's turn (`Sc2ParticleSpec::worldAxes`). Not under a quad whose
        // axes turn with the node.
        bool worldAxes = false;
        {
            const corn_dag::MotionReading& mo = reading.motion;
            const auto any = [&](corn_dag::FrameUse u) {
                return mo.positionFrame == u || mo.velocityFrame == u;
            };
            bool axesTurn = false;
            for (const corn_dag::StreamReading& s : reading.streams)
                axesTurn = axesTurn || (s.atRest && s.form != Form::Unclassified);
            const bool worldStep =
                mo.followsEmitter && mo.stepFrame == corn_dag::FrameUse::World;
            const bool worldBirths =
                any(corn_dag::FrameUse::World) && !any(corn_dag::FrameUse::Turns) &&
                !(mo.followsEmitter && mo.stepFrame == corn_dag::FrameUse::Turns);
            // An orbit turns about the emitter's z: its bones spin in the
            // emitter's frame.
            worldAxes = !axesTurn && !any(corn_dag::FrameUse::Other) && (worldStep || worldBirths) &&
                        mo.orbits.empty();
            // A follower whose births fill a shape that turns with the host
            // keeps that turn where the shape outweighs what it travels in the
            // world's axes over a life (F2): its shape placed, its motion
            // turned with the host instead.
            if (worldAxes && worldStep && mo.positionFrame == corn_dag::FrameUse::Turns &&
                !persist) {
                const f64 shape = BirthSpread(mo);
                const f64 travel = WorldTravel(mo, 0.5 * (lifeLo + lifeHi));
                if (shape > travel) {
                    worldAxes = false;
                    char line[256];
                    std::snprintf(line, sizeof line,
                                  "frame: steps in the world's axes as it follows the emitter: kept "
                                  "in the emitter's, its births' shape (%.3f across) outweighing "
                                  "what it travels (%.3f): its motion turns with the host",
                                  shape, travel);
                    ledger(line);
                }
            }
            if (worldAxes)
                ledger(std::string("frame: ") +
                       (worldStep ? "steps in the world's axes as it follows the emitter"
                                  : "drawn in the world's axes") +
                       ": on a child keyed per clip to undo the host's turn");
            else if (any(corn_dag::FrameUse::World))
                ledger("frame: drawn in the world's axes; right while the host does not turn");
            if (worldAxes && mo.positionFrame == corn_dag::FrameUse::Turns)
                ledger("shape: turns with the host in the source; keeps the world's axes");
        }
        const corn_dag::MotionReading motion = TurnedBack(
            TurnedBack(reading.motion, reading.motion.positionFrame == corn_dag::FrameUse::World,
                       reading.motion.velocityFrame == corn_dag::FrameUse::World),
            true, true);

        cross::Sc2ParticleSpec spec;
        m3::ParticleEmitter& p = spec.record;
        p = cross::Sc2RestParticle();

        // Spawn: the rate; each record's squirts and keys are its own
        // (`KeyBirths`, below). A kept layer asks for a birth per frame at
        // 60 Hz for each slot, so one freed on any frame is filled on it.
        constexpr f64 kRefill = 60.0;
        p.emissionRate.initValue = static_cast<f32>(persist ? kRefill * kept : spawn.rate);

        // Lifetime: a uniform range is exact (D§8.1).
        p.lifetime.initValue = static_cast<f32>(lifeLo);
        p.lifetimeRandom.initValue = static_cast<f32>(lifeHi);
        if (lifeHi > lifeLo)
            p.additionalFlags |= m3::ParticleAdditionalFlag::LifespanRandomize;
        p.maxParticles =
            persist ? kept
                    : static_cast<u32>(std::ceil(spawn.rate * (lifeHi + 4.0 / 30.0))) + 2 +
                          spawn.burst;

        // Space: a particle that reads the emitter every step follows it.
        if (!motion.followsEmitter)
            p.additionalFlags |= m3::ParticleAdditionalFlag::WorldSpace;

        // Shape and velocity: StarCraft II's laws, held to Rule B for the
        // particles one clip play shows.
        f64 longest = 0.0;
        for (const ClipPlay& c : options.clips)
            longest = std::max<f64>(longest, c.seconds);
        const f64 seen = persist ? std::max<f64>(1.0, kept)
                                 : std::max(1.0, spawn.rate * longest + spawn.burst);
        // An orbit about the emitter's z (F8, D§12.2): records on bones
        // spinning at its speeds, as few as keep each particle within a
        // twelfth of a turn of its own; their births round the ring the
        // spinning bones turn them through.
        std::vector<Spin> spins{Spin{}};
        const bool orbits = !motion.orbits.empty();
        const corn_dag::MotionReading ringed = orbits ? RoundTheRing(motion) : motion;
        if (orbits) {
            spins = OrbitSpins(motion, lifeHi);
            f64 lo = 1e300, hi = -1e300, drift = 0.0;
            std::string speeds;
            for (const f64 w : motion.orbits) {
                lo = std::min(lo, std::abs(w));
                hi = std::max(hi, std::abs(w));
            }
            for (const Spin& s : spins) {
                char at[24];
                std::snprintf(at, sizeof at, "%s%.0f", speeds.empty() ? "" : ", ",
                              s.speed / kDegToRad);
                speeds += at;
                drift = std::max(drift, s.drift);
            }
            char line[320];
            std::snprintf(line, sizeof line,
                          "motion: turns about the emitter's z at %.0f to %.0f degrees a second: on "
                          "%zu bone(s) spinning at %s degrees a second (D§12.2), each particle "
                          "within %.0f degrees of its own over its life",
                          lo / kDegToRad, hi / kDegToRad, spins.size(), speeds.c_str(),
                          drift / kDegToRad);
            ledger(line);
            std::snprintf(line, sizeof line,
                          "shape: born round the ring its bones spin, where the source's begin "
                          "within %.0f degrees",
                          BirthArc(motion) / kDegToRad);
            ledger(line);
        }
        ShapePlan shape = orbits ? RingOfBirths(ringed, seen) : FitShape(layer, motion, seen);
        if (!shape.why.empty()) {
            // No law of StarCraft II's: the box the births fill (P1.16).
            ShapePlan box = BoxOfBirths(motion);
            if (!box.why.empty()) {
                ledger("shape: " + shape.why + ": not carried");
                return;
            }
            ledger("shape: " + shape.why + ": the box its births fill, KS " +
                   std::to_string(box.ks));
            box.ks = 0.0;
            shape = std::move(box);
        }
        if (shape.ks > 0.0)
            ledger("shape: " + std::to_string(shape.shells.size()) + " record(s): KS " +
                   std::to_string(shape.ks));
        const VelocityPlan velocity = FitVelocity(ringed, shape, seen);
        if (!velocity.why.empty()) {
            ledger("velocity: " + velocity.why + ": not carried");
            return;
        }
        if (!velocity.miss.empty())
            ledger("velocity: " + velocity.miss + ": carried");
        else if (velocity.ks > 1e-3)
            ledger("velocity: " + velocity.law + ": KS " + std::to_string(velocity.ks));
        // A turn its spawner hands (often its own direction of travel) has no
        // record of its own: the birth as an unturned spawner gives it.
        if (reading.motion.handedTurns && motion.seeded > 0)
            ledger("velocity: turned by an orientation its spawner hands: carried unturned, as "
                   "a spawner at rest hands it");
        spec.worldAxes = worldAxes;
        // Under the world's axes, a birth velocity that turns with the host
        // turns by its cone's yaw and pitch, keyed per clip (the lib's).
        if (worldAxes && reading.motion.velocityFrame == corn_dag::FrameUse::Turns &&
            velocity.type == 0) {
            spec.coneTurns = true;
            ledger(std::string("velocity: turns with the host: the cone's yaw and pitch keyed "
                               "per clip") +
                   (velocity.horizontal > 1e-3 || velocity.vertical > 1e-3
                        ? "; its spread does not roll with it"
                        : ""));
        }
        p.velocityType = velocity.type;
        p.initialYaw.initValue = static_cast<f32>(velocity.yaw);
        p.initialPitch.initValue = static_cast<f32>(velocity.pitch);
        p.initialHorizontal.initValue = static_cast<f32>(velocity.horizontal);
        p.initialVertical.initValue = static_cast<f32>(velocity.vertical);
        // StarCraft II's drag is never under 0.01 on the GPU: a source with
        // less loses travel it should not, which a faster launch pays back.
        const f64 launch = FloorLaunch(motion.drag, 0.5 * (lifeLo + lifeHi));
        p.initialSpeed.initValue = static_cast<f32>(velocity.lo * launch);
        p.initialSpeedRandom.initValue = static_cast<f32>(velocity.hi * launch);
        if (velocity.hi != velocity.lo)
            p.additionalFlags |= m3::ParticleAdditionalFlag::EmitSpeedRandomize;
        if (std::abs(motion.gravity[0]) + std::abs(motion.gravity[1]) >
            1e-6 * (1.0 + std::abs(motion.gravity[2])))
            ledger("motion: a sideways acceleration is dropped");
        p.drag = static_cast<f32>(motion.drag);
        p.gravity = static_cast<f32>(motion.gravity[2]);
        p.mass = 1.0f;
        // Its bounce off the ground (D§9.6): StarCraft II's terrain response
        // is −bounce·v_n + friction·v_t, its `collisionDieBounce`-th hit kills.
        if (motion.collision.read) {
            p.flags |= m3::ParticleFlag::CollideTerrain;
            p.bounce = static_cast<f32>(motion.collision.restitution);
            p.friction = static_cast<f32>(motion.collision.friction);
            p.collisionDieBounce = motion.collision.dieOn;
            // H11: StarCraft II rests a bounce under √(3·dt) a second
            // (`kRestPerDt`), which is never hit again, while the source's
            // second hit comes within two frames of its first (2·e·v / g): one
            // killed by its second hit dies on its first, at the median launch
            // speed.
            if (motion.collision.dieOn == 2 && motion.seeded > 0) {
                std::vector<f64> speeds;
                for (std::size_t i = 0; i < motion.seeded && i < motion.birthVelocities.size(); ++i) {
                    const auto& v = motion.birthVelocities[i];
                    speeds.push_back(std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]));
                }
                std::nth_element(speeds.begin(), speeds.begin() + speeds.size() / 2, speeds.end());
                const f64 kRestSpeed = std::sqrt(3.0 / 30.0);
                if (!speeds.empty() &&
                    motion.collision.restitution * speeds[speeds.size() / 2] < kRestSpeed) {
                    p.collisionDieBounce = 1;
                    ledger("motion: killed by its second hit, on its first: StarCraft II rests the "
                           "bounce between them (H11)");
                }
            }
        }
        // Its turbulence as StarCraft II's noise (P2.7, D§9.5): an offset, so
        // the field's coherence between neighbours is lost.
        NoisePlan noise;
        if (!drift.rms.empty()) {
            std::vector<f64> lives = reading.lifetime.draws;
            for (int k = 0; lives.empty() && k < 8; ++k)
                lives.push_back(lifeLo + (lifeHi - lifeLo) * k / 7.0);
            noise = FitNoise(drift, lives);
            char line[200];
            if (!noise.fit.on || noise.amplitude < renderer::sc2::kGpuMotionGate) {
                f64 most = 0.0;
                for (const f64 r : drift.rms)
                    most = std::max(most, r);
                std::snprintf(line, sizeof(line),
                              "motion: its turbulence drifts it %.4f at most, under StarCraft "
                              "II's noise: dropped",
                              most);
                noise = {};
            } else {
                p.noiseAmplitude = noise.amplitude;
                p.noiseFrequency = noise.frequency;
                p.noiseCoherence = noise.coherence;
                p.noiseEdge = noise.edge;
                std::snprintf(line, sizeof(line),
                              "motion: its turbulence as noise, its drift off by %.2f of its "
                              "peak%s; lost: the field's coherence (D§9.5)",
                              noise.fit.error, noise.fit.error > 0.1 ? " (no fit within Rule A)" : "");
            }
            ledger(line);
        }
        std::vector<std::array<f64, 3>> masses{{1.0, 1.0, 1.0}};
        p.flags |= m3::ParticleFlag::MultiplyGravityByMass;
        if (!motion.drags.empty()) {
            const MassPlan mass = FitMass(motion, seen, 0.5 * (lifeLo + lifeHi));
            if (!mass.why.empty()) {
                ledger("motion: " + mass.why + ": not carried");
                return;
            }
            if (!mass.miss.empty())
                ledger("motion: " + mass.miss + ": carried");
            else if (mass.ks > 1e-3)
                ledger("motion: a random mass in " + std::to_string(mass.pieces.size()) +
                       " piece(s): KS " + std::to_string(mass.ks));
            p.drag = static_cast<f32>(mass.drag);
            p.gravity = static_cast<f32>(mass.gravity);
            p.additionalFlags |= m3::ParticleAdditionalFlag::MassRandomize;
            masses = mass.pieces;
        }

        LayerFit fit{layer.name, {}};
        fit.noise = noise.fit;
        // Each record's share of the layer's births, record by record.
        std::vector<f64> weights;
        const cross::Sc2ParticleSpec base = spec;
        for (const corn_read::Renderer* renderer : billboards) {
            const std::size_t firstRecord = fit.particles.size();
            // This renderer's look on the layer's motion.
            cross::Sc2ParticleSpec spec = base;
            m3::ParticleEmitter& p = spec.record;
            // Colour and alpha, as they show: sRGB-encoded RGB, the alpha as it
            // is. Each particle's colour over life, every form read so; their
            // mean is the keys, and the variation between them one random axis
            // (P1.10: StarCraft II lerps a node to its random key by one draw,
            // so the set is a segment, its ends the W2-optimal uniform's).
            const std::string colorField = InputField(*renderer, 0, "Color");
            const corn_dag::StreamReading* played =
                colorField.empty() ? nullptr : StreamOf(reading, colorField);
            std::optional<corn_dag::StreamReading> team;
            if (played != nullptr && (played->depends & corn_dag::kAttribute) != 0) {
                std::array<f32, 4> playedTeam{1.0f, 1.0f, 1.0f, 1.0f};
                bool declared = false;
                for (const corn_read::Attribute& a : model.attributes)
                    declared = declared || a.name == "Game.TeamColor";
                for (const auto& [name, value] : options.attributes)
                    if (name == "Game.TeamColor")
                        playedTeam = value;
                if (declared) {
                    std::optional<std::pair<f64, f64>> window;
                    if (life.windowed)
                        window = std::pair{life.period, life.windowStart};
                    TeamReading t =
                        TeamTimes(model, layer, classify, *played, playedTeam, window);
                    team = std::move(t.times);
                    if (team) {
                        spec.look.teamGlow = true;
                        ledger(TeamLine(t.off));
                    } else if (t.reads) {
                        ledger("colour: reads the team colour other than as a factor: player "
                               "one's");
                    }
                }
            }
            std::vector<f64> at;
            std::vector<std::vector<Lanes>> particles;
            if (const corn_dag::StreamReading* s = team ? &*team : played) {
                const auto scaled = [](std::vector<Lanes> rows, f64 f) {
                    for (Lanes& c : rows)
                        for (f64& x : c)
                            x *= f;
                    return rows;
                };
                switch (s->form) {
                case Form::Constant:
                    at = {0.0, 1.0};
                    particles = {{s->lo, s->lo}};
                    break;
                case Form::LifeCurve:
                    at = s->at;
                    particles = {s->table};
                    break;
                case Form::AffineRandom:
                    at = {0.0, 1.0};
                    for (const f64 d : s->draws) {
                        Lanes c{};
                        for (std::size_t k = 0; k < 4; ++k)
                            c[k] = s->lo[k] + (s->hi[k] - s->lo[k]) * d;
                        particles.push_back({c, c});
                    }
                    break;
                case Form::LifeTimesRandom:
                    at = s->at;
                    for (const f64 d : s->draws)
                        particles.push_back(scaled(s->table, s->lo[0] + (s->hi[0] - s->lo[0]) * d));
                    break;
                case Form::PerParticle:
                    at = s->at;
                    particles = s->rows;
                    break;
                default:
                    ledger(std::string("colour: ") +
                           (s->form == Form::Unclassified ? s->why : corn_dag::FormName(s->form)) +
                           ": white");
                    break;
                }
            }

            // Rule A weighs a size by the alpha it shows with (D§20.1): the
            // particles' mean alpha over life, as read.
            std::vector<f64> shownAlpha(at.size(), 0.0);
            for (const auto& rows : particles)
                for (std::size_t r = 0; r < at.size() && r < rows.size(); ++r)
                    shownAlpha[r] += std::max(rows[r][3], 0.0) / static_cast<f64>(particles.size());
            const auto alphaAt = [&](f64 x) {
                const auto it = std::lower_bound(at.begin(), at.end(), x);
                if (it == at.begin())
                    return shownAlpha.front();
                if (it == at.end())
                    return shownAlpha.back();
                const std::size_t i = static_cast<std::size_t>(it - at.begin());
                const f64 f = (x - at[i - 1]) / std::max(at[i] - at[i - 1], 1e-12);
                return shownAlpha[i - 1] + (shownAlpha[i] - shownAlpha[i - 1]) * f;
            };
            // What a particle shows over life, as drawn: an added layer's
            // brightest lane times its alpha, a blended one's alpha.
            std::vector<f64> shownLight(at.size(), 0.0);
            for (const auto& rows : particles)
                for (std::size_t r = 0; r < at.size() && r < rows.size(); ++r) {
                    const f64 a = std::max(rows[r][3], 0.0);
                    const f64 rgb = EncodeSrgb(std::max({rows[r][0], rows[r][1], rows[r][2], 0.0}));
                    shownLight[r] += (renderer->blend == corn_read::Blend::Add ? rgb * EncodeSrgb(a)
                                      : renderer->blend == corn_read::Blend::NoAlphaAdd ? rgb
                                                                                        : a) /
                                     static_cast<f64>(particles.size());
                }

            // Size: a full width (D§6); a curve times one draw is a random set
            // whose one draw lerps all three keys.
            const corn_dag::StreamReading* sized = nullptr;
            Keys3 sizeKeys;
            // The narrowest it is drawn while it shows (its light times its
            // area a tenth of their peak), as fitted: what a trail's gaps are
            // judged on.
            f64 narrowest = 0.0;
            f64 sizeSquare = 1.0; // The fit's draw's mean square.
            std::optional<corn_dag::StreamReading> scaledSize;
            const std::string sizeField = InputField(*renderer, 1);
            if (const corn_dag::StreamReading* s =
                    sizeField.empty() ? nullptr : StreamOf(reading, sizeField)) {
                if ((s->form == Form::PerParticle && !s->rows.empty() && !s->at.empty()) ||
                    (s->form == Form::LinePerParticle && !s->lines.empty())) {
                    // Each particle its own size (a line of its own, or a
                    // curve): their mean curve times a draw each (its
                    // least-squares scale), a curve times a draw.
                    corn_dag::StreamReading r = *s;
                    std::vector<std::vector<corn_dag::Lanes>> rows = s->rows;
                    if (s->form == Form::LinePerParticle) {
                        r.at.clear();
                        for (u32 i = 0; i <= 32; ++i)
                            r.at.push_back(i / 32.0);
                        for (const auto& [start, change] : s->lines) {
                            rows.emplace_back();
                            for (const f64 x : r.at)
                                rows.back().push_back({start + change * x, 0, 0, 0});
                        }
                    }
                    r.form = Form::LifeTimesRandom;
                    r.table.assign(r.at.size(), corn_dag::Lanes{});
                    for (const auto& row : rows)
                        for (std::size_t i = 0; i < r.table.size() && i < row.size(); ++i)
                            r.table[i][0] += row[i][0] / static_cast<f64>(rows.size());
                    f64 norm = 0.0, peak = 1e-12;
                    for (const corn_dag::Lanes& v : r.table) {
                        norm += v[0] * v[0];
                        peak = std::max(peak, std::abs(v[0]));
                    }
                    std::vector<f64> factors;
                    f64 miss = 0.0;
                    for (const auto& row : rows) {
                        f64 dot = 0.0;
                        for (std::size_t i = 0; i < r.table.size() && i < row.size(); ++i)
                            dot += row[i][0] * r.table[i][0];
                        factors.push_back(norm > 0.0 ? dot / norm : 1.0);
                        for (std::size_t i = 0; i < r.table.size() && i < row.size(); ++i)
                            miss = std::max(miss, std::abs(row[i][0] - factors.back() *
                                                                           r.table[i][0]));
                    }
                    const auto [least, most] = std::minmax_element(factors.begin(), factors.end());
                    r.lo = {*least, 0, 0, 0};
                    r.hi = {*most, 0, 0, 0};
                    r.draws.clear();
                    for (const f64 f : factors)
                        r.draws.push_back(*most > *least ? (f - *least) / (*most - *least) : 0.0);
                    r.rows.clear();
                    r.lines.clear();
                    if (constexpr f64 kTau = 0.1; miss > kTau * peak) {
                        char line[120];
                        std::snprintf(line, sizeof(line),
                                      "size: each particle its own: their mean curve times a "
                                      "draw, off by %.2f of its peak",
                                      miss / peak);
                        ledger(line);
                    }
                    scaledSize = std::move(r);
                    s = &*scaledSize;
                }
                // What the fit cannot follow, held at its mean.
                if (s->form == Form::Unclassified && s->held) {
                    char line[64];
                    std::snprintf(line, sizeof(line), ": held at its mean, %.3g", (*s->held)[0]);
                    ledger("size: " + s->why + line);
                    corn_dag::StreamReading r = *s;
                    r.form = Form::Constant;
                    r.lo = r.hi = *s->held;
                    scaledSize = std::move(r);
                    s = &*scaledSize;
                }
                Keys3 k;
                f64 lo = 1.0, hi = 1.0;
                bool read = true;
                switch (s->form) {
                case Form::Constant:
                case Form::AffineRandom:
                    k.start = k.mid = k.end = {s->lo[0], 0, 0, 0};
                    hi = s->lo[0] != 0.0 ? s->hi[0] / s->lo[0] : 1.0;
                    sized = s;
                    break;
                case Form::LifeCurve:
                case Form::LifeTimesRandom: {
                    std::vector<f64> byAlpha;
                    f64 top = 0.0;
                    for (const f64 x : s->at)
                        if (!at.empty()) {
                            byAlpha.push_back(alphaAt(x));
                            top = std::max(top, byAlpha.back());
                        }
                    if (top > 0.0)
                        for (f64& w : byAlpha)
                            w /= top;
                    k = FitKeys3(s->at, s->table, 1, true, top > 0.0 ? &byAlpha : nullptr);
                    sized = s;
                    if (s->form == Form::LifeTimesRandom) {
                        lo = s->lo[0];
                        hi = s->hi[0];
                    }
                    // Three keys hold less shape than the curve has: its gap
                    // over the curve's peak.
                    f64 peak = 1e-12;
                    for (const corn_dag::Lanes& v : s->table)
                        peak = std::max(peak, std::abs(v[0]));
                    if (constexpr f64 kTau = 0.1; k.error > kTau * peak) {
                        char line[80];
                        std::snprintf(line, sizeof(line),
                                      "size: its curve in three keys, off by %.2f of its peak",
                                      k.error / peak);
                        ledger(line);
                    }
                    break;
                }
                default:
                    ledger("size: " +
                           (s->why.empty() ? std::string(corn_dag::FormName(s->form)) : s->why) +
                           ": the rest size");
                    read = false;
                    break;
                }
                // StarCraft II lerps to the random keys by a uniform draw; the
                // source's draw may be none, so the uniform of its mean and
                // deviation, as the colour's.
                if ((s->form == Form::AffineRandom || s->form == Form::LifeTimesRandom) &&
                    !s->draws.empty()) {
                    f64 mu = 0.0, var = 0.0;
                    const f64 n = static_cast<f64>(s->draws.size());
                    for (const f64 d : s->draws) {
                        const f64 f = s->lo[0] + (s->hi[0] - s->lo[0]) * d;
                        mu += f / n;
                        var += f * f / n;
                    }
                    const f64 sigma = std::sqrt(std::max(0.0, var - mu * mu));
                    if (s->form == Form::AffineRandom)
                        k.start = k.mid = k.end = {1.0, 0, 0, 0};
                    lo = mu - std::sqrt(3.0) * sigma;
                    hi = mu + std::sqrt(3.0) * sigma;
                    if (s->lo[0] >= 0.0)
                        lo = std::max(lo, 0.0);
                }
                if (read) {
                    p.sizeAnimation.initValue = {static_cast<f32>(2.0 * k.start[0] * lo),
                                                 static_cast<f32>(2.0 * k.mid[0] * lo),
                                                 static_cast<f32>(2.0 * k.end[0] * lo)};
                    p.sizeMidTime = static_cast<f32>(k.midTime);
                    p.sizeMidHoldTime = static_cast<f32>(k.hold);
                    if (k.bezier)
                        p.sizeSmoothing = m3::InterpolationMode::Bezier;
                    else if (k.hold > 0.0)
                        p.sizeSmoothing = m3::InterpolationMode::LinearWithHold;
                    if (hi != lo) {
                        p.sizeRandomEnable = 1;
                        p.sizeRandomAnimation.initValue = {static_cast<f32>(2.0 * k.start[0] * hi),
                                                           static_cast<f32>(2.0 * k.mid[0] * hi),
                                                           static_cast<f32>(2.0 * k.end[0] * hi)};
                    }
                    sizeKeys = k;
                    sizeSquare = (lo * lo + lo * hi + hi * hi) / 3.0;
                    std::array<f64, 33> width{}, shows{};
                    f64 top = 0.0;
                    for (u32 i = 0; i <= 32; ++i) {
                        const f64 x = i / 32.0;
                        width[i] = 2.0 * lo * std::abs(k.At(x)[0]);
                        f64 light = 1.0;
                        if (!at.empty()) {
                            const auto it = std::lower_bound(at.begin(), at.end(), x);
                            const std::size_t j = std::min<std::size_t>(
                                static_cast<std::size_t>(it - at.begin()), at.size() - 1);
                            light = shownLight[j];
                        }
                        shows[i] = light * width[i] * width[i];
                        top = std::max(top, shows[i]);
                    }
                    narrowest = std::numeric_limits<f64>::infinity();
                    for (u32 i = 0; i <= 32; ++i)
                        if (top > 0.0 && shows[i] >= 0.1 * top)
                            narrowest = std::min(narrowest, width[i]);
                    if (!std::isfinite(narrowest))
                        narrowest = 0.0;
                }
            }
            // A trail by distance at the fewest births a second that leave no
            // gap at the fastest speed, each particle showing what the density
            // it lacks or has over the source's at the nominal speed showed
            // (I10, H5): its rate, and how much more each particle shows.
            f64 trailRate = spawn.rate, thick = 1.0;
            // A strip is as dense as its points at the fastest; no sprite's
            // gap thins it.
            const bool strip = strips.count(renderer) > 0;
            if (strip && perUnit > 0.0 && besides <= 0.05 * spawn.rate) {
                trailRate = perUnit * options.trail.fastest / 100.0;
            } else if (strip && flies && BirthsFollowEmitter(model, layer)) {
                // Riding a baked head: its points as the head flies.
                if (const SpawnReading fast = ReadSpawn(model, layer, options.trail.fastest / 100.0);
                    fast.steady && fast.rate > 0.0)
                    trailRate = fast.rate;
            }
            if (!strip && perUnit > 0.0 && narrowest > 0.0 && besides <= 0.05 * spawn.rate) {
                std::optional<std::vector<f64>> profile;
                if (options.sprite && !renderer->atlas && !renderer->diffuse.empty())
                    profile = options.sprite(renderer->diffuse, renderer->blend);
                const std::optional<f64> apart = profile ? RippleSpacing(*profile) : std::nullopt;
                const f64 gap = apart.value_or(SoftSpacing()) * narrowest;
                const f64 fastest = options.trail.fastest / 100.0;
                const f64 slowest = options.trail.slowest / 100.0;
                char line[260];
                // At the fastest, no further apart than the sprite allows, nor
                // than the source's own births stand where they stand further.
                const f64 spacing = 1.0 / perUnit;
                trailRate = fastest / std::max(gap, spacing);
                thick = perUnit * nominal / trailRate;
                if (spacing < gap)
                    std::snprintf(line, sizeof(line),
                                  "spawn timing: the trail at %.1f a second, as few as leave no "
                                  "gap at %.0f units a second (%.1f units apart, %.2f of its "
                                  "narrowest%s), each particle showing %.2f times as much (I10)",
                                  trailRate, options.trail.fastest, 100.0 * gap,
                                  apart.value_or(SoftSpacing()),
                                  apart ? "" : ", as a soft round sprite", thick);
                else
                    std::snprintf(line, sizeof(line),
                                  "spawn timing: the trail at %.1f a second, its births as far "
                                  "apart at %.0f units a second as the source's (%.1f units; its "
                                  "sprite %.1f wide where narrowest), each particle showing %.2f "
                                  "times as much (I10)",
                                  trailRate, options.trail.fastest, 100.0 * spacing,
                                  100.0 * narrowest, thick);
                ledger(line);
                if (fastest > slowest) {
                    std::snprintf(line, sizeof(line),
                                  "spawn timing: the trail's density is the source's at %.0f "
                                  "units a second, %.2f of it at %.0f and %.2f at %.0f (D§7.4)",
                                  options.trail.nominal, nominal / slowest, options.trail.slowest,
                                  nominal / fastest, options.trail.fastest);
                    ledger(line);
                }
            }
            // The quad's mean area at life x, the source's and the fit's: what
            // an additive layer's colour shows times.
            const auto area = [&](f64 x) -> std::pair<f64, f64> {
                if (sized == nullptr)
                    return {1.0, 1.0};
                const auto square = [&](f64 lo, f64 hi) {
                    if (sized->draws.empty())
                        return (lo * lo + lo * hi + hi * hi) / 3.0;
                    f64 sum = 0.0;
                    for (const f64 d : sized->draws)
                        sum += (lo + (hi - lo) * d) * (lo + (hi - lo) * d);
                    return sum / static_cast<f64>(sized->draws.size());
                };
                const f64 curve = sized->form == Form::LifeCurve ||
                                          sized->form == Form::LifeTimesRandom
                                      ? sized->At(x)[0] * sized->At(x)[0]
                                      : 1.0;
                const f64 draw = sized->form == Form::LifeCurve ? 1.0
                                                                : square(sized->lo[0], sized->hi[0]);
                const f64 fitted = sizeKeys.At(x)[0];
                return {curve * draw, fitted * fitted * sizeSquare};
            };

            if (!particles.empty() && !at.empty()) {
                // An additive layer shows only the product rgb·α, so its alpha
                // is encoded too (D§10.6); a NoAlphaAdd one never reads alpha.
                // A peak above what a byte holds goes to the material's gain
                // (P1.9), exact for one layer over black.
                const bool additive = renderer->blend == corn_read::Blend::Add;
                const bool inert = renderer->blend == corn_read::Blend::NoAlphaAdd;
                f64 peakRgb = 1.0, peakAlpha = 1.0;
                bool clamped = false;
                // A thinned trail's particle shows `thick` times as much: as
                // drawn, an added layer's light, a blended one's coverage as
                // that many over each other.
                for (auto& rows : particles)
                    for (Lanes& c : rows) {
                        for (std::size_t k = 0; k < 3; ++k) {
                            c[k] = EncodeSrgb(c[k]) * (inert ? thick : 1.0);
                            peakRgb = std::max(peakRgb, c[k]);
                        }
                        if (inert) {
                            c[3] = 1.0;
                        } else if (additive) {
                            c[3] = EncodeSrgb(c[3]) * thick;
                            peakAlpha = std::max(peakAlpha, c[3]);
                        } else {
                            clamped = clamped || c[3] > 1.0 + 1e-6;
                            c[3] = 1.0 - std::pow(1.0 - std::clamp(c[3], 0.0, 1.0), thick);
                        }
                    }
                for (auto& rows : particles)
                    for (Lanes& c : rows) {
                        for (std::size_t k = 0; k < 3; ++k)
                            c[k] /= peakRgb;
                        c[3] /= peakAlpha;
                    }
                spec.look.gain = static_cast<f32>(peakRgb * peakAlpha);
                if (clamped)
                    ledger("alpha: above 1 on a blended layer, clamped");
                const f64 n = static_cast<f64>(particles.size());
                std::vector<Lanes> mean(at.size(), Lanes{});
                for (const auto& rows : particles)
                    for (std::size_t r = 0; r < at.size() && r < rows.size(); ++r)
                        for (std::size_t k = 0; k < 4; ++k)
                            mean[r][k] += rows[r][k] / n;
                std::vector<Lanes> alpha;
                for (const Lanes& c : mean)
                    alpha.push_back({c[3], 0, 0, 0});
                // Each fitted for what of it shows (Rule A, D§20.1): the
                // colour as far as alpha lets it, and an additive layer's
                // alpha as far as its colour does; a blended layer's alpha
                // is drawn as it is.
                std::vector<f64> byAlpha, byColour;
                for (const Lanes& c : mean) {
                    byAlpha.push_back(std::max(c[3], 0.0));
                    byColour.push_back(std::max({c[0], c[1], c[2], 0.0}));
                }
                for (std::vector<f64>* w : {&byAlpha, &byColour}) {
                    const f64 top = *std::max_element(w->begin(), w->end());
                    for (f64& x : *w)
                        x = top > 0.0 ? x / top : 1.0;
                }
                // Each colour lane over the brightest lane's peak, as Rule A
                // judges it: a lane near black does not show.
                Lanes level{}, perLevel{};
                for (const Lanes& c : mean)
                    for (std::size_t k = 0; k < 4; ++k)
                        level[k] = std::max(level[k], c[k]);
                const f64 rgbLevel = std::max({level[0], level[1], level[2]});
                for (std::size_t k = 0; k < 3; ++k)
                    perLevel[k] = rgbLevel > 0.0 ? 1.0 / rgbLevel : 0.0;
                Keys3 kc = FitKeys3(at, mean, 3, false, &byAlpha, perLevel);
                const Keys3 ka = additive ? FitKeys3(at, alpha, 1, false, &byColour)
                                          : FitKeys3(at, alpha, 1);
                // An additive layer draws rgb·α·area, judged on the brightest
                // lane's peak: the colour fitted to that, given the alpha and
                // the size as fitted, where they show it.
                f64 shownError = 0.0;
                if (additive) {
                    std::vector<Lanes> drawn(at.size(), Lanes{}), target(at.size(), Lanes{});
                    std::vector<f64> under(at.size(), 0.0), weights;
                    Lanes cost{};
                    f64 peak = 0.0, top = 0.0;
                    for (std::size_t i = 0; i < at.size(); ++i) {
                        const auto [source, fitted] = area(at[i]);
                        for (const auto& rows : particles)
                            for (std::size_t k = 0; k < 3 && i < rows.size(); ++k)
                                drawn[i][k] += rows[i][k] * rows[i][3] * source / n;
                        under[i] = std::max(ka.At(at[i])[0], 0.0) * fitted;
                        top = std::max(top, under[i]);
                        for (std::size_t k = 0; k < 3; ++k)
                            peak = std::max(peak, drawn[i][k]);
                    }
                    const auto error = [&](const Keys3& keys) {
                        f64 e = 0.0;
                        for (std::size_t i = 0; i < at.size(); ++i) {
                            const Lanes v = keys.At(at[i]);
                            for (std::size_t k = 0; k < 3; ++k)
                                if (peak > 0.0)
                                    e = std::max(e, std::abs(v[k] * under[i] - drawn[i][k]) / peak);
                        }
                        return e;
                    };
                    if (top > 0.0) {
                        for (std::size_t i = 0; i < at.size(); ++i) {
                            weights.push_back(under[i] / top);
                            for (std::size_t k = 0; k < 3; ++k)
                                target[i][k] = under[i] > 1e-6 * top
                                                   ? std::clamp(drawn[i][k] / under[i], 0.0, 1.0)
                                                   : mean[i][k];
                        }
                        for (std::size_t k = 0; k < 3; ++k)
                            cost[k] = peak > 0.0 ? top / peak : 0.0;
                        const Keys3 shown = FitKeys3(at, target, 3, false, &weights, cost);
                        if (error(shown) < error(kc))
                            kc = shown;
                    }
                    shownError = error(kc);
                }
                // Each particle's offset from the mean over its life, and the
                // axis they spread along most (power iteration).
                std::vector<Lanes> offsets;
                for (const auto& rows : particles) {
                    Lanes e{};
                    for (std::size_t r = 0; r < at.size() && r < rows.size(); ++r)
                        for (std::size_t k = 0; k < 4; ++k)
                            e[k] += (rows[r][k] - mean[r][k]) / static_cast<f64>(at.size());
                    offsets.push_back(e);
                }
                std::array<std::array<f64, 4>, 4> cov{};
                for (const Lanes& e : offsets)
                    for (std::size_t i = 0; i < 4; ++i)
                        for (std::size_t j = 0; j < 4; ++j)
                            cov[i][j] += e[i] * e[j] / n;
                Lanes axis{0.5, 0.5, 0.5, 0.5};
                for (int it = 0; it < 32; ++it) {
                    Lanes next{};
                    for (std::size_t i = 0; i < 4; ++i)
                        for (std::size_t j = 0; j < 4; ++j)
                            next[i] += cov[i][j] * axis[j];
                    const f64 len = std::sqrt(next[0] * next[0] + next[1] * next[1] +
                                              next[2] * next[2] + next[3] * next[3]);
                    if (!(len > 1e-12))
                        break;
                    for (std::size_t i = 0; i < 4; ++i)
                        axis[i] = next[i] / len;
                }
                f64 mu = 0.0, var = 0.0, total = 0.0;
                for (const Lanes& e : offsets) {
                    const f64 u =
                        e[0] * axis[0] + e[1] * axis[1] + e[2] * axis[2] + e[3] * axis[3];
                    mu += u / n;
                    var += u * u / n;
                    total += (e[0] * e[0] + e[1] * e[1] + e[2] * e[2] + e[3] * e[3]) / n;
                }
                var -= mu * mu;
                const f64 sigma = std::sqrt(std::max(0.0, var));
                const auto bgra = [](const Lanes& c, f64 a) {
                    return m3::ColorBGRA{Byte(c[2]), Byte(c[1]), Byte(c[0]), Byte(a)};
                };
                // A spread under half a byte is no spread.
                const bool spread = sigma > 0.5 / 255.0;
                const f64 lo = spread ? mu - std::sqrt(3.0) * sigma : 0.0;
                const f64 hi = spread ? mu + std::sqrt(3.0) * sigma : 0.0;
                const auto at3 = [&](const Lanes& c, f64 a, f64 u) {
                    return bgra(
                        {c[0] + axis[0] * u, c[1] + axis[1] * u, c[2] + axis[2] * u, 0.0},
                        a + axis[3] * u);
                };
                // StarCraft II holds a colour in three keys; a curve with
                // more shape loses it, over the brightest lane's peak.
                const f64 alphaError = additive || level[3] <= 0.0 ? 0.0 : ka.error / level[3];
                if (constexpr f64 kTau = 0.1; additive && shownError > kTau) {
                    char line[120];
                    std::snprintf(line, sizeof(line),
                                  "colour: its curve in three keys, off by %.2f of its peak as "
                                  "it shows (times alpha and area)",
                                  shownError);
                    ledger(line);
                } else if (!additive && (kc.error > kTau || alphaError > kTau)) {
                    char line[120];
                    std::snprintf(line, sizeof(line),
                                  "colour: its curve in three keys, off by %.2f (colour) "
                                  "and %.2f (alpha) of its peak",
                                  kc.error, alphaError);
                    ledger(line);
                }
                p.colorStart.initValue = at3(kc.start, ka.start[0], lo);
                p.colorMid.initValue = at3(kc.mid, ka.mid[0], lo);
                p.colorEnd.initValue = at3(kc.end, ka.end[0], lo);
                if (spread) {
                    p.colorRandomEnable = 1;
                    p.colorStartRandom.initValue = at3(kc.start, ka.start[0], hi);
                    p.colorMidRandom.initValue = at3(kc.mid, ka.mid[0], hi);
                    p.colorEndRandom.initValue = at3(kc.end, ka.end[0], hi);
                    // What one axis leaves out, and that each node draws apart.
                    const f64 kept = total > 0.0 ? var / total : 1.0;
                    if (kept < 0.99 || at.size() > 2)
                        ledger("colour: each particle its own: one random axis (" +
                               std::to_string(kept) + " of the spread), a draw per key");
                }
                p.colorMidTime = static_cast<f32>(kc.midTime);
                p.alphaMidTime = static_cast<f32>(ka.midTime);
                // Colour and alpha share their interpolation; each its hold.
                p.colorMidHoldTime = static_cast<f32>(kc.hold);
                p.alphaMidHoldTime = static_cast<f32>(ka.hold);
                if (kc.hold > 0.0 || ka.hold > 0.0)
                    p.colorSmoothing = m3::InterpolationMode::LinearWithHold;
            }

            // Rotation: a fixed angle, or one draw; the rest record is relative,
            // so zero mid and end keys hold it for life (D§9.3). Radians on both
            // sides: the billboarder takes the stream's cosine as it is (G4's
            // turn sweep, where degrees miss by the 30 rad probe's 111°).
            const std::string rotationField = InputField(*renderer, 6);
            if (const corn_dag::StreamReading* s =
                    rotationField.empty() ? nullptr : StreamOf(reading, rotationField)) {
                if (s->form == Form::Constant || s->form == Form::AffineRandom) {
                    p.rotationAnimation.initValue = {static_cast<f32>(s->lo[0]), 0.0f, 0.0f};
                    if (s->form == Form::AffineRandom) {
                        p.rotationRandomEnable = 1;
                        p.rotationRandomAnimation.initValue = {static_cast<f32>(s->hi[0]), 0.0f,
                                                               0.0f};
                    }
                } else if (s->form == Form::LinePerParticle) {
                    // A spin (D§9.3): the relative keys add the change to the start,
                    // each drawn apart, and the mid past 0.9959 takes the end's
                    // place, so the path is one straight line over life.
                    const auto& r = s->lineRange;
                    p.rotationAnimation.initValue = {static_cast<f32>(r[0]), 0.0f,
                                                     static_cast<f32>(r[2])};
                    p.rotationRandomAnimation.initValue = {static_cast<f32>(r[1]), 0.0f,
                                                           static_cast<f32>(r[3])};
                    p.rotationRandomEnable = 1;
                    p.rotationMidTime = 0.996f;
                    std::vector<f64> starts, changes;
                    for (const auto& [start, change] : s->lines) {
                        starts.push_back(start);
                        changes.push_back(change);
                    }
                    const f64 ks =
                        std::max(KsUniform(starts, r[0], r[1]), KsUniform(changes, r[2], r[3]));
                    if (ks > 1e-3)
                        ledger("rotation: a spin: KS " + std::to_string(ks));
                } else {
                    ledger(std::string("rotation: ") +
                           (s->form == Form::Unclassified ? s->why : corn_dag::FormName(s->form)) +
                           ": none");
                }
            }

            // Atlas: a walk over life through the cells, start to end.
            if (renderer->atlas && renderer->atlasX > 0 && renderer->atlasY > 0) {
                const u32 cells = renderer->atlasX * renderer->atlasY;
                p.flipbookColumns = static_cast<u16>(renderer->atlasX);
                p.flipbookRows = static_cast<u16>(renderer->atlasY);
                p.flipbookColumnFraction = 1.0f / static_cast<f32>(renderer->atlasX);
                p.flipbookRowFraction = 1.0f / static_cast<f32>(renderer->atlasY);
                const auto cell = [cells](f64 v) {
                    return static_cast<u8>(
                        std::clamp<f64>(std::floor(v), 0.0, std::min<f64>(cells - 1, 255)));
                };
                const std::string idField = InputField(*renderer, 0, "TextureID");
                const corn_dag::StreamReading* s =
                    idField.empty() ? nullptr : StreamOf(reading, idField);
                if (s && s->form == Form::LifeCurve) {
                    const Keys3 k = FitKeys3(s->at, s->table, 1);
                    p.flipbookStartInitIndex = cell(k.start[0]);
                    p.flipbookStartStopIndex = cell(k.mid[0]);
                    p.flipbookEndInitIndex = cell(k.end[0]);
                    p.flipbookEndStopIndex = cell(k.end[0]);
                    p.flipbookMidTime = static_cast<f32>(k.midTime);
                } else if (s && s->form == Form::Constant) {
                    p.flipbookStartInitIndex = p.flipbookStartStopIndex = p.flipbookEndInitIndex =
                        p.flipbookEndStopIndex = cell(s->lo[0]);
                } else if (s &&
                           (s->form == Form::AffineRandom || s->form == Form::LinePerParticle)) {
                    // A start cell drawn: over the whole atlas it is StarCraft II's
                    // random start (a whole number of cells, `FlipbookCell`), and a
                    // walk from it a fixed run of cells; cornflakes clamps at the
                    // last cell where the random start wraps.
                    const bool line = s->form == Form::LinePerParticle;
                    const f64 lo = line ? s->lineRange[0] : std::min(s->lo[0], s->hi[0]);
                    const f64 hi = line ? s->lineRange[1] : std::max(s->lo[0], s->hi[0]);
                    const f64 walk = line ? 0.5 * (s->lineRange[2] + s->lineRange[3]) : 0.0;
                    const bool whole = lo <= 0.5 && hi >= static_cast<f64>(cells) - 1.0;
                    const bool steady = !line || std::abs(s->lineRange[3] - s->lineRange[2]) < 0.5;
                    if (whole && steady) {
                        p.flags |= m3::ParticleFlag::RandomFlipbookStart;
                        p.flipbookStartInitIndex = 0;
                        p.flipbookStartStopIndex = cell(0.5 * walk);
                        p.flipbookEndInitIndex = p.flipbookEndStopIndex = cell(walk);
                        p.flipbookMidTime = 0.5f;
                        if (walk > 0.0)
                            ledger("atlas: a walk from a random cell wraps where the source stops");
                    } else {
                        const f64 start = 0.5 * (lo + hi);
                        p.flipbookStartInitIndex = cell(start);
                        p.flipbookStartStopIndex = cell(start + 0.5 * walk);
                        p.flipbookEndInitIndex = p.flipbookEndStopIndex = cell(start + walk);
                        p.flipbookMidTime = 0.5f;
                        ledger("atlas: a cell drawn over part of the atlas, or a walk at a rate of "
                               "its own: the middle one");
                    }
                } else {
                    ledger("atlas: the cell is not a walk over life; the first cell");
                }
            }

            // A quad off the camera's axes (P1.13, D§10.4).
            if (renderer->billboardMode >= 2)
                Orient(*renderer, reading, spec, ledger, options.frame, own.framed);
            // The game's billboarder flips V alone where both flip bits are
            // set; a capsule's caps and an atlas no tiling reaches.
            if (renderer->flipV) {
                if (renderer->billboardMode == 4 || spec.record.flipbookColumns > 1 || spec.record.flipbookRows > 1)
                    ledger("billboard: it flips its texture's V, which its capsule or atlas does not");
                else
                    spec.look.uvTiling.y = -spec.look.uvTiling.y;
            }

            // Material.
            spec.look.texture = renderer->diffuse;
            switch (renderer->blend) {
            case corn_read::Blend::Add:
                spec.look.blend = m3::BlendMode::AlphaAdd;
                break;
            case corn_read::Blend::NoAlphaAdd:
                spec.look.blend = m3::BlendMode::Add;
                break;
            case corn_read::Blend::Blend:
            case corn_read::Blend::BlendAdd:
                spec.look.blend = m3::BlendMode::AlphaBlend;
                // Warcraft III sorts these two back to front (`pkBillboard
                // BatchKey`'s first flag; Q13), by the camera's distance unless
                // `Transparent.SortMode` names a key of the layer's own.
                p.flags |= m3::ParticleFlag::Sort;
                for (const corn_read::RendererProperty& prop : renderer->properties)
                    if (prop.name == "Transparent.SortMode" && prop.hasBits && prop.bits[0] == 1)
                        ledger("sort: by a key of its own: by the camera's distance");
                break;
            default:
                spec.look.blend = m3::BlendMode::Opaque;
                break;
            }
            spec.look.priority = renderer->drawOrder;
            // Soft particles: the same linear fade over the same distance.
            spec.look.softness =
                renderer->softParticles ? std::max(renderer->softDistance, 0.0f) : 0.0f;
            // A distortion renderer bends the scene by its map, at a strength
            // its colour scales (F5): a DIS_, its colour over life held at its
            // mean.
            if (renderer->distortion) {
                const corn_read::RendererProperty* map =
                    renderer->Property("Distortion.DistortionMap");
                spec.look.texture = map != nullptr ? map->text : std::string();
                f64 colour = 1.0, sum = 0.0;
                if (played != nullptr && !played->table.empty()) {
                    for (const corn_dag::Lanes& c : played->table)
                        sum += 0.5 * (c[0] + c[1]) * c[3] * c[3];
                    colour = sum / static_cast<f64>(played->table.size());
                } else if (played != nullptr && played->form == Form::Constant) {
                    const corn_dag::Lanes& c = played->lo;
                    colour = 0.5 * (c[0] + c[1]) * c[3] * c[3];
                }
                spec.look.displace = static_cast<f32>(DistortionStrength(colour));
                char line[200];
                std::snprintf(line, sizeof line,
                              "distortion: a DIS_ of strength %.3f, its pull Warcraft III's at the "
                              "game camera; it falls with depth as 1/z, the source's as 1/sqrt(z), "
                              "and its colour over life is held at its mean",
                              spec.look.displace);
                ledger(line);
            }

            // StarCraft II keeps a size key's half in 256ths, cut down at birth
            // (`Quant`): half a step more rounds it instead. Last, so what is
            // read off the size above reads the size.
            for (auto* keys : {&p.sizeAnimation.initValue, &p.sizeRandomAnimation.initValue})
                for (f32* v : {&keys->x, &keys->y, &keys->z})
                    if (*v > 0.0f)
                        *v += 1.0f / 256.0f;

            // What the stop does to its look (D§14.4).
            const Fade fade = FadeOf(model, layer, *renderer, colorField, ledger);
            if ((!fade.colour.empty() || !fade.coverage.empty()) &&
                (stopped.rate > 0.0f || std::any_of(stopped.squirts.begin(), stopped.squirts.end(),
                                                    [](const auto& s) { return s.first > 0.05; })))
                ledger("colour: what it births after the effect stops fades from the stop with "
                       "the material, not from its own birth");

            // A record per shell, the births split by weight; the first takes
            // the squirt. The centre goes to the lib in the effect's frame (the
            // document's basis, which the export turns with the model).

            f64 before = 0.0;
            const std::size_t each = shape.shells.size() * masses.size();
            for (std::size_t r = 0; r < each * spins.size(); ++r) {
                const std::size_t i = (r % each) / masses.size();
                const Shell& sh = shape.shells[i];
                const auto& [massLo, massHi, massWeight] = masses[r % masses.size()];
                const Spin& spin = spins[r / each];
                cross::Sc2ParticleSpec record = spec;
                record.spin = static_cast<f32>(spin.speed);
                const std::array<f64, 3> c{shape.centre[0] + sh.at[0], shape.centre[1] + sh.at[1],
                                           shape.centre[2] + sh.at[2]};
                record.offset = {static_cast<f32>(-c[1]), static_cast<f32>(c[0]),
                                 static_cast<f32>(c[2])};
                m3::ParticleEmitter& q = record.record;
                q.emitterShape = sh.shape;
                if (sh.cutout)
                    q.flags |= m3::ParticleFlag::EmitShapeCutout;
                q.innerRadius.initValue = sh.inner;
                q.outerRadius.initValue = sh.outer;
                q.shapeOuter.initValue = {sh.dims[0], sh.dims[1], sh.dims[2]};
                q.shapeInner.initValue = {sh.innerDims[0], sh.innerDims[1], sh.innerDims[2]};
                q.mass = static_cast<f32>(massLo);
                q.massRandom = static_cast<f32>(massHi);
                const f64 weight = sh.weight * massWeight * spin.weight;
                weights.push_back(weight);
                const f64 rate = trailRate * weight;
                // A burst splits by weight as the rate does, rounded on the
                // running sum so the shares add up to it.
                const u32 share = static_cast<u32>(std::lround(spawn.burst * (before + weight)) -
                                                   std::lround(spawn.burst * before));
                // What the stop births, split the same way.
                Births::Stopped stop;
                u32 stopBurst = 0;
                for (const auto& [at, n] : stopped.squirts) {
                    const u32 mine = static_cast<u32>(std::lround(n * (before + weight)) -
                                                      std::lround(n * before));
                    stop.squirts.emplace_back(at, mine);
                    stopBurst += mine;
                }
                stop.rate = static_cast<f32>(stopped.rate * weight);
                stop.delay = stopped.delay;
                stop.lasts = stopped.lasts;
                const f64 ahead = before;
                before += weight;
                q.emissionRate.initValue = static_cast<f32>(rate);
                q.maxParticles = static_cast<u32>(std::ceil(rate * (lifeHi + 4.0 / 30.0))) + 2 +
                                 share + stopBurst +
                                 static_cast<u32>(std::ceil(stop.rate * (lifeHi + 4.0 / 30.0)));
                // The spawner's birth and death start and stop the rate (a
                // kept pool's refill); a burst is squirted, and a rate alone
                // squirts its first birth where the source's carry starts
                // full and StarCraft II's empty (M1).
                Births births;
                // StarCraft II counts a rate from the frame its key is
                // reached; the source's carry, spent on the first birth,
                // from the frame after.
                births.delay = spawn.delay + (spawn.lead > 0.0 ? 1.0 / 30.0 : 0.0);
                births.lead = births.delay - (spawn.delay - spawn.lead);
                births.lasts = persist ? 0.0 : spawn.stops;
                births.rateReads = rateReads;
                births.squirtsRead = squirtsRead;
                if (persist) {
                    // The kept count split by weight, each record its own pool.
                    q.maxParticles = std::max<u32>(1, static_cast<u32>(std::lround(kept * weight)));
                    q.emissionRate.initValue = static_cast<f32>(kRefill * q.maxParticles);
                    births.rateReads = rateReads || squirtsRead;
                } else if (spawn.burst > 0 && (share > 0 || spawn.period > 0.0)) {
                    if (spawn.squirts.empty()) {
                        births.squirts = {{spawn.delay, share}};
                    } else {
                        births.squirts = spawn.squirts;
                        births.weight = weight;
                        births.before = ahead;
                        births.period = spawn.period;
                    }
                } else if (r == 0 && spawn.burst == 0 && spawn.rate > 0.0) {
                    births.squirts = {{spawn.delay, 1u}};
                    births.first = true;
                }
                births.rate = q.emissionRate.initValue;
                births.stopped = std::move(stop);
                KeyBirths(record, births, options.clips);
                fit.particles.push_back(std::move(record));
                fit.births.push_back(std::move(births));
                fit.fades.push_back(fade);
            }
            if (strips.count(renderer) > 0) {
                // Its records as the strips they lay, restated once their
                // births are keyed; laid where baked heads are, on their
                // bones (D§12.3).
                for (std::size_t r = firstRecord; r < fit.particles.size(); ++r) {
                    std::string why;
                    if (RibbonOf(fit.particles[r], why, ledger))
                        fit.strips.push_back({fit.particles[r], fit.births[r]});
                    else
                        ledger(why + ": not carried");
                }
                if (fit.particles.size() - firstRecord > 1)
                    ledger("ribbon: a strip per record");
                if (!fade.colour.empty() || !fade.coverage.empty())
                    ledger("ribbon: its fade as the effect stops: its points live out as they are");
                // StarCraft II lays the texture along the points' age; the
                // source along its own U, or once a segment without one.
                bool alongAge = false;
                const corn_read::RendererProperty* custom = renderer->Property("CustomTextureU");
                const std::string uField = InputField(*renderer, 0, "TextureU");
                if (custom != nullptr && custom->On() && !uField.empty())
                    if (const corn_dag::StreamReading* u = StreamOf(reading, uField);
                        u != nullptr && u->form == Form::LifeCurve && !u->at.empty()) {
                        alongAge = true;
                        for (std::size_t i = 0; i < u->at.size() && i < u->table.size(); ++i)
                            alongAge = alongAge && std::abs(u->table[i][0] - u->at[i]) < 0.02;
                    }
                if (!alongAge)
                    ledger("ribbon: its texture's U is not its points' age: laid along their age");
                if (renderer->billboardMode != 0)
                    ledger("ribbon: its side along an axis of its own: across the view");
                fit.particles.resize(firstRecord);
                fit.births.resize(firstRecord);
                fit.fades.resize(firstRecord);
                weights.resize(firstRecord);
            }
        }
        if (!riders.empty()) {
            // Each rider's births: the rate scaled to its particle's kicks,
            // or the burst at the stop as many as its particle kicks, each
            // record its share. The pool holds the most any of them asks.
            const f64 most = std::max(rideMean > 0.0 ? rideMost / rideMean : 1.0,
                                      dieMean > 0.0 ? dieMost / dieMean : 1.0);
            for (cross::Sc2ParticleSpec& record : fit.particles)
                record.record.maxParticles =
                    static_cast<u32>(std::ceil(record.record.maxParticles * most));
            bool kept = false;
            // What follows its head stays in the bone's space, as it goes.
            for (cross::Sc2ParticleSpec& record : fit.particles)
                if (follows)
                    record.record.additionalFlags &= ~m3::ParticleAdditionalFlag::WorldSpace;
                else if (turning && (record.record.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) !=
                                        m3::ParticleAdditionalFlag::WorldSpace) {
                    record.record.additionalFlags |= m3::ParticleAdditionalFlag::WorldSpace;
                    kept = true;
                }
            for (LayerFit::Strip& strip : fit.strips)
                if (turning && (strip.record.record.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) !=
                                   m3::ParticleAdditionalFlag::WorldSpace) {
                    strip.record.record.additionalFlags |= m3::ParticleAdditionalFlag::WorldSpace;
                    kept = true;
                }
            bool dying = false;
            if (kept)
                ledger("frame: rides a baked quad that turns on an orbit: left in the world where it is "
                       "born, right while the host does not move (F8)");
            for (const Rider& rider : riders) {
                LayerFit::Ride ride{rider.layer, rider.sprite, {}};
                for (std::size_t r = 0; r < fit.births.size(); ++r) {
                    Births b = fit.births[r];
                    if (!b.first)
                        b.squirts.clear();
                    if (rider.ride == Ride::Dies) {
                        b.squirts.clear();
                        b.first = false;
                        b.rate = 0.0f;
                        b.stopped.squirts = {
                            {0.0, static_cast<u32>(std::lround(
                                      rider.rate * (r < weights.size() ? weights[r] : 1.0)))}};
                    } else {
                        b.rate =
                            static_cast<f32>(rideMean > 0.0 ? b.rate * rider.rate / rideMean : 0.0);
                    }
                    ride.births.push_back(std::move(b));
                }
                // A strip is laid as its head lives or moves.
                dying = dying || (rider.ride == Ride::Dies && !fit.strips.empty());
                if (rider.ride != Ride::Dies)
                    for (const LayerFit::Strip& strip : fit.strips) {
                        Births b = strip.births;
                        if (!b.first)
                            b.squirts.clear();
                        b.rate =
                            static_cast<f32>(rideMean > 0.0 ? b.rate * rider.rate / rideMean : 0.0);
                        ride.strips.push_back(std::move(b));
                    }
                fit.riding.push_back(std::move(ride));
            }
            if (dying)
                ledger("ribbon: laid as its head dies: not carried");
            fit.births.clear();
        }
        // A ribbon layer none of whose strips cross does not.
        if (!strips.empty() && billboards.size() == strips.size() && fit.strips.empty())
            return;
        own.layers.push_back(std::move(fit));
    };
    onThreads([&](std::size_t l) { fitLayer(model.layers[l], each[l]); });
    // A layer riding heads that draw nothing whose riding reading does not
    // cross is read as before their bake (D§12.3): where its heads are.
    {
        std::vector<std::size_t> again;
        for (const std::size_t l : drawn) {
            if (!each[l].layers.empty())
                continue;
            bool onHeads = false;
            const auto carries = [&](i32 h) {
                return h >= 0 && static_cast<std::size_t>(h) < bakes.size() &&
                       bakes[static_cast<std::size_t>(h)] && bakes[static_cast<std::size_t>(h)]->carrier;
            };
            for (const i32 e : model.layers[l].parentEvents)
                if (e >= 0 && static_cast<std::size_t>(e) < model.eventSlots.size()) {
                    const std::optional<Relayed>& r = relayed[static_cast<std::size_t>(e)];
                    onHeads = onHeads || carries(model.eventSlots[static_cast<std::size_t>(e)].parentLayer) ||
                              (r && carries(static_cast<i32>(r->head)));
                }
            if (onHeads)
                again.push_back(l);
        }
        onEach(again, [&](std::size_t l) {
            EffectFit unridden;
            fitLayer(model.layers[l], unridden, Role::Drawn, false);
            if (unridden.layers.empty())
                return;
            std::string why = "its fit is empty";
            for (const LedgerLine& line : each[l].ledger)
                if (const std::size_t at = line.what.find(": not carried"); at != std::string::npos) {
                    why = line.what.substr(0, at);
                    break;
                }
            unridden.ledger.push_back({model.layers[l].name,
                                       "spawn timing: its heads are baked, but riding them does not cross (" +
                                           why + "): born where they are read to be"});
            each[l] = std::move(unridden);
        });
    }

    // Followers of heads that live and die (D§12.3, P3.3): a crossed layer
    // that finds its place in a spatial layer, which one head it descends
    // from files, rides that head's place bone in its space, its births its
    // own. The head is born at set times in each clip, its path the same over
    // seeds: its bone is keyed per clip over each life (Starfall's falling
    // star, Dispel Magic's), or up to where it comes to rest. Else, baked on
    // its loop, they ride that (mass teleport's, through spawners that live).
    std::vector<std::optional<LayerFit>> lived(model.layers.size());
    std::vector<std::vector<LedgerLine>> livedLedger(model.layers.size());
    {
        // The heads ridden already: their followers ride the same loop.
        std::set<std::string> riddenLoops;
        for (const EffectFit& e : each)
            for (const LayerFit& l : e.layers)
                for (const LayerFit::Ride& r : l.riding)
                    riddenLoops.insert(r.layer);
        constexpr std::string_view kDropped = "position: the spatial-layer query is dropped (D§9.7)";
        // The layers @p l descends from, through every spawner on its way.
        const auto ancestors = [&](std::size_t l) {
            std::vector<std::size_t> out, todo{l};
            while (!todo.empty() && out.size() < 32) {
                const std::size_t at = todo.back();
                todo.pop_back();
                for (const i32 e : model.layers[at].parentEvents) {
                    if (e < 0 || static_cast<std::size_t>(e) >= model.eventSlots.size())
                        continue;
                    const i32 p = model.eventSlots[static_cast<std::size_t>(e)].parentLayer;
                    if (p >= 0 && static_cast<std::size_t>(p) < model.layers.size() &&
                        std::find(out.begin(), out.end(), static_cast<std::size_t>(p)) == out.end()) {
                        out.push_back(static_cast<std::size_t>(p));
                        todo.push_back(static_cast<std::size_t>(p));
                    }
                }
            }
            return out;
        };
        struct Follower {
            std::size_t layer = 0, head = 0;
            std::string spatial;
        };
        std::vector<Follower> followers;
        for (const std::size_t l : drawn) {
            const corn_read::Layer& layer = model.layers[l];
            if (each[l].layers.size() != 1 || !each[l].layers.front().sprites.empty() ||
                !each[l].layers.front().riding.empty() || each[l].layers.front().particles.empty())
                continue;
            const std::vector<std::string> reads = SpatialLayers(layer, "closestF3");
            if (reads.size() != 1 ||
                std::none_of(each[l].ledger.begin(), each[l].ledger.end(),
                             [&](const LedgerLine& g) { return g.what == kDropped; }))
                continue;
            std::vector<std::size_t> heads;
            for (const std::size_t h : ancestors(l)) {
                const std::vector<std::string> files = SpatialLayers(model.layers[h], "insert");
                if (!model.layers[h].Drawn() && std::find(files.begin(), files.end(), reads[0]) != files.end())
                    heads.push_back(h);
            }
            if (heads.size() == 1)
                followers.push_back({l, heads[0], reads[0]});
        }
        // Each head's bone, read once: where the head is born, and its path.
        std::vector<std::size_t> heads;
        for (const Follower& f : followers)
            if (std::find(heads.begin(), heads.end(), f.head) == heads.end())
                heads.push_back(f.head);
        std::vector<std::string> whyNot(model.layers.size());
        std::vector<u8> follows(model.layers.size(), 0), settles(model.layers.size(), 0);
        onEach(heads, [&](std::size_t h) {
            const corn_read::Layer& head = model.layers[h];
            if (bakes[h] && riddenLoops.count(head.name) != 0)
                return;
            const SpawnReading spawn = ReadSpawn(model, head);
            if (!spawn.steady || spawn.rate > 0.0 || spawn.burst == 0) {
                whyNot[h] = "it is not born at set times";
                return;
            }
            LayerFit::Life life;
            life.births.squirts = spawn.squirts;
            if (life.births.squirts.empty())
                life.births.squirts = {{spawn.delay, spawn.burst}};
            life.births.period = spawn.period;
            // Heads born together share a bone where each takes one path.
            if (ReadsSpawnIndex(head) &&
                std::any_of(life.births.squirts.begin(), life.births.squirts.end(),
                            [](const auto& q) { return q.second > 1; })) {
                whyNot[h] = "heads born together read their index";
                return;
            }
            std::string spatial;
            for (const Follower& f : followers)
                if (f.head == h)
                    spatial = f.spatial;
            const HeadPath path = ReadHeadPath(model, head, spatial, life.births.squirts.front().first);
            if (!path.why.empty()) {
                whyNot[h] = path.why;
                if (path.why == "it never dies")
                    whyNot[h] += bakeWhy[h].empty() ? ", and the bake is offered it by nothing it spawns"
                                                    : ", and the bake refuses it: " + bakeWhy[h];
                return;
            }
            const f64 lives = static_cast<f64>(path.places.size()) * life.step;
            bool apart = life.births.period <= 0.0 || life.births.period >= lives - 1e-6;
            for (std::size_t q = 1; q < life.births.squirts.size(); ++q)
                apart = apart && life.births.squirts[q].first - life.births.squirts[q - 1].first >= lives - 1e-6;
            if (!apart) {
                whyNot[h] = "its lives overlap";
                return;
            }
            // As a head baked on a loop is framed (`HeadSprites`).
            for (const std::array<f64, 3>& p : path.places)
                life.places.push_back(path.worldAxes ? BakeFramed(p[1], -p[0], p[2])
                                                     : BakeFramed(p[0], p[1], p[2]));
            cross::Sc2BakedSprite sprite;
            sprite.draws = false;
            sprite.worldAxes = path.worldAxes;
            sprite.position.keys = {life.places.front()};
            KeyLife(sprite, life, options.clips);
            LayerFit fit;
            fit.layer = head.name;
            fit.sprites.push_back(std::move(sprite));
            fit.lives.push_back(std::move(life));
            lived[h] = std::move(fit);
            follows[h] = path.follows ? 1 : 0;
            settles[h] = path.settles ? 1 : 0;
            char line[200];
            std::snprintf(line, sizeof line,
                          path.settles
                              ? "lifetime: lives until killed and comes to rest, drawing nothing: a "
                                "bone keyed per clip over its way of %.2f s from each birth, still "
                                "after, its followers' (D§12.3)"
                              : "lifetime: lives and dies, drawing nothing: a bone keyed per clip over "
                                "its life of %.2f s from each birth, its followers' (D§12.3)",
                          lives);
            livedLedger[h].push_back({head.name, line});
            if (path.worldAxes)
                livedLedger[h].push_back({head.name, "frame: its place keeps the world's axes: on a "
                                                     "child keyed per clip to undo the host's turn, "
                                                     "right while the host itself does not turn"});
            if (path.spread > 0.0) {
                std::snprintf(
                    line, sizeof line,
                    "position: its place is a draw per instance, and its bone keys one: their "
                    "mean over seeds, the draws %.2f from it (RMS)",
                    path.spread);
                livedLedger[h].push_back({head.name, line});
            }
        });
        for (const Follower& f : followers) {
            const corn_read::Layer& layer = model.layers[f.layer];
            const corn_read::Layer& head = model.layers[f.head];
            std::vector<LedgerLine>& ledger = each[f.layer].ledger;
            const auto dropped = std::find_if(ledger.begin(), ledger.end(), [&](const LedgerLine& g) {
                return g.what == kDropped;
            });
            // Baked on its loop: the sprite of the place it files there.
            std::size_t sprite = 0;
            if (!lived[f.head] && bakes[f.head] && bakes[f.head]->carrier) {
                const corn_dag::BakeReading& reading = bakes[f.head]->reading;
                const auto place = std::find(reading.fields.begin(), reading.fields.end(), f.spatial);
                if (place == reading.fields.end()) {
                    whyNot[f.head] = "its bake keys no place it files there";
                } else if (reading.particles.size() != 1) {
                    whyNot[f.head] = std::to_string(reading.particles.size()) +
                                     " are baked, and which it finds is not read";
                } else {
                    sprite = static_cast<std::size_t>(place - reading.fields.begin());
                    whyNot[f.head].clear();
                }
            }
            const bool looped = !lived[f.head] && bakes[f.head] && bakes[f.head]->carrier &&
                                whyNot[f.head].empty();
            if (!lived[f.head] && !looped) {
                ledger.push_back({layer.name, "position: the head that files it there is no keyed bone: " +
                                                  whyNot[f.head] + " (" + head.name + ")"});
                continue;
            }
            if (looped) {
                dropped->what = "position: finds a head that never dies in a spatial layer as it goes: "
                                "on " + head.name + "'s place bone, on its loop (P3.3)";
                follows[f.head] = bakes[f.head]->reading.followsEmitter ? 1 : 0;
            } else if (settles[f.head]) {
                dropped->what = "position: finds a head that comes to rest in a spatial layer as it goes: "
                                "on " + head.name + "'s place bone, keyed per clip over its way (P3.3)";
            } else {
                dropped->what = "position: finds a head that lives and dies in a spatial layer as it goes: "
                                "on " + head.name + "'s place bone, keyed per clip over its life (P3.3)";
            }
            std::erase_if(ledger, [](const LedgerLine& g) {
                return g.what.rfind("frame: the birth neither turns with the emitter", 0) == 0 ||
                       g.what.rfind("spawn timing: its heads are baked, but riding them does not cross", 0) == 0;
            });
            // A place that stays where its head files it, the follower not
            // reading the emitter either: the bone follows the host.
            bool reads = false;
            for (const corn_read::Renderer& r : layer.renderers)
                for (const auto* program : {&layer.init, &layer.evolve})
                    if (r.enabled && *program && !DrawnBy(r).position.empty())
                        reads = reads || (corn_dag::Evaluator(model, layer, **program)
                                              .StoreDepends(DrawnBy(r).position) &
                                          corn_dag::kEmitter) != 0;
            if (!follows[f.head] && !reads)
                ledger.push_back({layer.name, "position: the source's stay where their head files "
                                              "them; its bone follows its host"});
            LayerFit& fit = each[f.layer].layers.front();
            LayerFit::Ride ride{head.name, sprite, std::move(fit.births), {}};
            for (const LayerFit::Strip& strip : fit.strips)
                ride.strips.push_back(strip.births);
            // Finding it each step, it finds nothing once its head is gone.
            if (!looped && !settles[f.head] && layer.evolve) {
                const corn_dag::Evaluator evolve(model, layer, *layer.evolve);
                for (const corn_read::Renderer& r : layer.renderers)
                    if (r.enabled && !DrawnBy(r).position.empty())
                        ride.vanishes = ride.vanishes || (evolve.StoreDepends(DrawnBy(r).position) &
                                                          corn_dag::kSpatial) != 0;
                if (ride.vanishes)
                    ledger.push_back({layer.name,
                                      "lifetime: once its head is gone it finds nothing there "
                                      "and draws nowhere: shown while the head lives, its "
                                      "material keyed per clip"});
            }
            fit.births.clear();
            fit.riding.push_back(std::move(ride));
            // In its head's bone's space, as it goes.
            for (cross::Sc2ParticleSpec& record : fit.particles)
                record.record.additionalFlags &= ~m3::ParticleAdditionalFlag::WorldSpace;
            for (LayerFit::Strip& strip : fit.strips)
                strip.record.record.additionalFlags &= ~m3::ParticleAdditionalFlag::WorldSpace;
        }
    }

    // Trail children (D§7.4, P2.5): a crossed layer that each particle of one
    // other kicks as it lives is laid behind each of them, as StarCraft II's
    // trail link lays it, where those heads move. A head that crosses lays it
    // itself; one that draws nothing, or lays another's already, has twins
    // that draw nothing.
    struct Trailing {
        std::size_t child = 0, head = 0;
        f64 rate = 0.0;
        EffectFit heads, trail;
        /// The relay it is spawned through (`RelayShare`), where one is, and
        /// the share of the head's kicks it passes on.
        std::string relay;
        f64 share = 0.0;
        bool first = false;
    };
    std::vector<Trailing> trailing;
    const auto crossedFit = [&](std::size_t l) -> LayerFit* {
        if (each[l].layers.empty())
            return nullptr;
        LayerFit& f = each[l].layers.front();
        return f.sprites.empty() && f.riding.empty() && !f.particles.empty() ? &f : nullptr;
    };
    for (const std::size_t l : drawn) {
        const corn_read::Layer& layer = model.layers[l];
        if (crossedFit(l) == nullptr || layer.parentEvents.size() != 1)
            continue;
        const i32 e = layer.parentEvents[0];
        if (e < 0 || static_cast<std::size_t>(e) >= model.eventSlots.size())
            continue;
        const corn_read::EventSlot& slot = model.eventSlots[static_cast<std::size_t>(e)];
        const i32 h = slot.parentLayer;
        if (h < 0 || static_cast<std::size_t>(h) >= model.layers.size() ||
            bakes[static_cast<std::size_t>(h)])
            continue;
        const corn_read::Layer& spawner = model.layers[static_cast<std::size_t>(h)];
        if (const f64 rate = TrailRate(model, spawner, slot); rate > 0.0) {
            trailing.push_back({l, static_cast<std::size_t>(h), rate, {}, {}});
            continue;
        }
        // Or through a relay its head's kicks spawn (P3.3).
        const std::optional<Relayed>& r = relayed[static_cast<std::size_t>(e)];
        if (!r || r->follows || bakes[r->head])
            continue;
        if (const f64 rate = TrailRate(model, model.layers[r->head], model.eventSlots[r->headSlot]);
            rate > 0.0)
            trailing.push_back(
                {l, r->head, rate * r->share, {}, {}, spawner.name, r->share, r->first});
    }
    // A head laid as a trail itself keeps its children where they cross: its
    // records are replaced as it is laid.
    {
        std::vector<bool> laid(model.layers.size(), false);
        for (const Trailing& t : trailing)
            laid[t.child] = true;
        std::erase_if(trailing, [&](const Trailing& t) { return laid[t.head]; });
    }
    {
        std::vector<std::size_t> which(trailing.size());
        for (std::size_t t = 0; t < which.size(); ++t)
            which[t] = t;
        onEach(which, [&](std::size_t t) {
            Trailing& tr = trailing[t];
            if (crossedFit(tr.head) == nullptr)
                fitLayer(model.layers[tr.head], tr.heads, Role::Carrier);
            fitLayer(model.layers[tr.child], tr.trail, Role::Trail);
        });
    }
    for (const Trailing& tr : trailing) {
        each[tr.child].framed = each[tr.child].framed || tr.trail.framed || tr.heads.framed;
        each[tr.child].bySpeed = each[tr.child].bySpeed || tr.trail.bySpeed || tr.heads.bySpeed;
    }
    std::vector<bool> laying(model.layers.size(), false);
    for (Trailing& tr : trailing) {
        const corn_read::Layer& layer = model.layers[tr.child];
        const std::string& headName = model.layers[tr.head].name;
        std::vector<LedgerLine>& lines = each[tr.child].ledger;
        const auto note = [&](std::string what) { lines.push_back({layer.name, std::move(what)}); };
        LayerFit* own = crossedFit(tr.head);
        const LayerFit* head = own != nullptr            ? own
                               : tr.heads.layers.empty() ? nullptr
                                                         : &tr.heads.layers.front();
        // Why a fit did not cross, without its "not carried": the child still
        // crosses, as it did.
        const auto whyNot = [](const std::vector<LedgerLine>& from) {
            for (const LedgerLine& l : from)
                if (const std::size_t at = l.what.find(": not carried"); at != std::string::npos)
                    return l.what.substr(0, at);
            return std::string("its fit is empty");
        };
        if (head == nullptr) {
            note("spawn timing: born where its heads are read to be, as they do not cross "
                 "(D§7.4): " +
                 headName + ", " + whyNot(tr.heads.ledger));
            continue;
        }
        // Heads that stand lay it where they stand: as it crosses already.
        bool moves = false;
        for (const cross::Sc2ParticleSpec& s : head->particles)
            moves = moves || s.record.initialSpeed.initValue > 0.0f ||
                    s.record.initialSpeedRandom.initValue > 0.0f || s.record.gravity != 0.0f;
        if (!moves)
            continue;
        std::size_t billboards = 0;
        for (const corn_read::Renderer& r : layer.renderers)
            billboards += r.enabled && r.cls == corn_read::RendererClass::Billboard ? 1 : 0;
        const LayerFit* kid = tr.trail.layers.empty() ? nullptr : &tr.trail.layers.front();
        if (kid == nullptr || kid->particles.size() != billboards) {
            note("spawn timing: born where its heads are read to be, as laid behind them it does "
                 "not cross (D§7.4): " +
                 (kid == nullptr ? whyNot(tr.trail.ledger)
                                 : std::string("its shape takes more than a record a billboard")));
            continue;
        }
        // A record per billboard and head record, where the head record is:
        // the trail takes each head's place in its record's space.
        const std::size_t m = head->particles.size();
        LayerFit out{kid->layer, {}};
        f64 off = 0.0;
        bool spaces = false, turned = false;
        f64 asked = 0.0;
        for (std::size_t b = 0; b < kid->particles.size(); ++b)
            for (std::size_t r = 0; r < m; ++r) {
                const cross::Sc2ParticleSpec& h = head->particles[r];
                cross::Sc2ParticleSpec c = kid->particles[b];
                off =
                    std::max<f64>(off, std::sqrt(c.offset.x * c.offset.x + c.offset.y * c.offset.y +
                                                 c.offset.z * c.offset.z));
                c.offset = h.offset;
                c.worldAxes = h.worldAxes;
                c.coneTurns = c.coneTurns && h.worldAxes;
                m3::ParticleEmitter& q = c.record;
                const auto world = [](const m3::ParticleEmitter& p) {
                    return (p.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) !=
                           m3::ParticleAdditionalFlag::None;
                };
                spaces = spaces || world(q) != world(h.record);
                if (world(h.record))
                    q.additionalFlags |= m3::ParticleAdditionalFlag::WorldSpace;
                else
                    q.additionalFlags &= ~m3::ParticleAdditionalFlag::WorldSpace;
                turned = turned || q.initialSpeed.initValue > 0.0f ||
                         q.initialSpeedRandom.initValue > 0.0f;
                q.emissionRate.initValue = 0.0f;
                q.emissionRate.animId = 0;
                const f64 life = std::max(q.lifetime.initValue, q.lifetimeRandom.initValue);
                q.maxParticles = static_cast<u32>(std::ceil(tr.rate * h.record.maxParticles *
                                                            (life + 4.0 / 30.0))) +
                                 2;
                if (b == 0)
                    asked += tr.rate * h.record.maxParticles;
                out.particles.push_back(std::move(c));
                out.births.emplace_back();
                out.fades.push_back(b < kid->fades.size() ? kid->fades[b] : Fade{});
                out.trails.emplace_back();
            }
        const auto lay = [&](cross::Sc2ParticleSpec& h) {
            h.record.flags |= m3::ParticleFlag::SpawnTrailingParticles;
            h.record.trailEmissionRate.initValue = static_cast<f32>(tr.rate);
            h.record.trailChance = 1.0f;
        };
        // The heads that cross lay the first billboard's; twins the rest.
        u32 twins = 0;
        const bool itself = own != nullptr && !laying[tr.head];
        for (std::size_t b = 0; b < kid->particles.size(); ++b)
            for (std::size_t r = 0; r < m; ++r) {
                const LayerFit::Trail link{kid->layer, b * m + r};
                if (b == 0 && itself) {
                    own->trails.resize(own->particles.size());
                    lay(own->particles[r]);
                    own->trails[r] = link;
                    continue;
                }
                cross::Sc2ParticleSpec twin = head->particles[r];
                Hide(twin);
                lay(twin);
                out.particles.push_back(std::move(twin));
                out.births.push_back(r < head->births.size() ? head->births[r] : Births{});
                out.fades.emplace_back();
                out.trails.push_back(link);
                ++twins;
            }
        laying[tr.head] = laying[tr.head] || itself;
        // Its own reading's lines, and the trail's.
        lines = std::move(tr.trail.ledger);
        char line[260];
        std::snprintf(line, sizeof line,
                      "spawn timing: laid behind each of its heads as they move, StarCraft II's "
                      "trail children: %.1f a second a head, their mean over its life (%s); "
                      "what one step births stands together (D§7.4)",
                      tr.rate, headName.c_str());
        note(line);
        if (!tr.relay.empty()) {
            std::snprintf(line, sizeof line,
                          "spawn timing: spawned through %s, which draws nothing and passes on "
                          "%.3f of %s's kicks where they are (P3.3)",
                          tr.relay.c_str(), tr.share, headName.c_str());
            note(line);
            // StarCraft II's trail count starts at 0 and lays one past 1.
            if (tr.first) {
                std::snprintf(line, sizeof line,
                              "spawn timing: the head's first kick, as it is born, is passed on: "
                              "StarCraft II's trail lays its first %.2f s after its head's birth",
                              1.0 / tr.rate);
                note(line);
            }
        }
        if (twins > 0) {
            std::snprintf(line, sizeof line, "%u record(s) that draw nothing, twins of %s's", twins,
                          headName.c_str());
            note(std::string(own != nullptr
                                 ? "spawn timing: its heads lay another trail too: they are "
                                 : "spawn timing: its heads draw nothing: they are ") +
                 line + (own != nullptr ? ", on draws of their own" : " (P3.1)"));
        }
        if (off > 1e-3) {
            std::snprintf(line, sizeof line,
                          "shape: born %.3f off its head's place: at it, the head's records' "
                          "place",
                          off);
            note(line);
        }
        if (spaces)
            note("frame: laid in its heads' space, which is not its own in the source");
        if (turned)
            note("velocity: StarCraft II scales a trail child's launch axis by axis by a random "
                 "direction");
        // StarCraft II queues at most 128 for a child between its updates.
        if (asked / 30.0 > 128.0) {
            std::snprintf(line, sizeof line,
                          "spawn timing: its heads ask for up to %.0f a frame at 30 a second, "
                          "past the 128 StarCraft II queues: the rest are dropped",
                          asked / 30.0);
            note(line);
        }
        each[tr.child].layers.front() = std::move(out);
    }

    // Last, on every record as it is now: what StarCraft II steps by Euler
    // (a sort, a bounce, a trail it lays) is set for that step (D§9.1, H6).
    onEach(drawn, [&](std::size_t l) {
        for (LayerFit& f : each[l].layers) {
            f.euler.assign(f.particles.size(), {});
            std::size_t on = 0, first = 0;
            for (std::size_t r = 0; r < f.particles.size(); ++r) {
                f.euler[r] = MeetEuler(f.particles[r]);
                if (f.euler[r].on && on++ == 0)
                    first = r;
            }
            if (on == 0) {
                f.euler.clear();
                continue;
            }
            const LayerFit::Euler& e = f.euler[first];
            char line[320];
            const int n = std::snprintf(
                line, sizeof line,
                "motion: stepped by Euler on the CPU, as %s: off %.1f%% / %.1f%% / %.1f%% of its "
                "travel at 60 / 30 / 15 Hz, %.1f%% / %.1f%% / %.1f%% as fitted",
                EulerCause(f.particles[first].record).c_str(), 100.0 * e.after[0],
                100.0 * e.after[1], 100.0 * e.after[2], 100.0 * e.before[0], 100.0 * e.before[1],
                100.0 * e.before[2]);
            std::string what(line, static_cast<std::size_t>(std::max(n, 0)));
            if (e.step > 0.0)
                what += "; its drag and gravity set for a 1/" +
                        std::to_string(static_cast<int>(std::lround(1.0 / e.step))) +
                        " s step, between them (D§9.1, H6)";
            if (on > 1)
                what += " (the first of " + std::to_string(on) + " records)";
            each[l].ledger.push_back({f.layer, std::move(what)});
        }
    });

    EffectFit out;
    std::set<std::string> ridden;
    for (EffectFit& e : each) {
        for (LayerFit& l : e.layers) {
            for (const LayerFit::Ride& r : l.riding)
                ridden.insert(r.layer);
            out.layers.push_back(std::move(l));
        }
        for (LedgerLine& l : e.ledger)
            out.ledger.push_back(std::move(l));
        out.framed = out.framed || e.framed;
        out.bySpeed = out.bySpeed || e.bySpeed;
    }
    // The heads ridden, as bones that draw nothing (D§12.3): on loops, or
    // keyed per clip where they live and die.
    for (std::size_t h = 0; h < model.layers.size(); ++h) {
        if (ridden.count(model.layers[h].name) == 0)
            continue;
        if (lived[h]) {
            out.heads.push_back(std::move(*lived[h]));
            for (LedgerLine& l : livedLedger[h])
                out.ledger.push_back(std::move(l));
        } else if (bakes[h] && bakes[h]->carrier) {
            const std::string& name = model.layers[h].name;
            out.heads.push_back(HeadSprites(model.layers[h], *bakes[h], [&](std::string what) {
                out.ledger.push_back({name, std::move(what)});
            }));
        }
    }
    return out;
}

namespace {

/// The effect a `CORN` node names: its source (`.pkfx`) or its build (`.pkb`);
/// the game ships the build. Either is tried, as the viewer does.
std::optional<std::vector<u8>> ReadCornEffect(const std::string& path, const ReadFn& read) {
    std::optional<std::vector<u8>> bytes = read(path);
    if (const std::size_t dot = path.find_last_of('.');
        (!bytes || bytes->empty()) && dot != std::string::npos) {
        std::string ext = path.substr(dot);
        for (char& c : ext)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext == ".pkfx" || ext == ".pkb")
            bytes = read(path.substr(0, dot) + (ext == ".pkb" ? ".pkfx" : ".pkb"));
    }
    if (bytes && bytes->empty())
        bytes.reset();
    return bytes;
}

/// Whether a clip's name starts with @p kind (lower case), case ignored: how
/// the host census sorts clips (D§14.2).
bool ClipIs(const std::string& name, std::string_view kind) {
    std::size_t i = 0;
    while (i < name.size() && std::isspace(static_cast<unsigned char>(name[i])))
        ++i;
    if (name.size() - i < kind.size())
        return false;
    for (std::size_t k = 0; k < kind.size(); ++k)
        if (std::tolower(static_cast<unsigned char>(name[i + k])) != kind[k])
            return false;
    return true;
}

/// The name the game knew @p clip by, before the export renumbered it.
const std::string& Wc3Name(const wem::Clip& clip) {
    const std::string& kept = clip.native.text(kWc3ClipName);
    return kept.empty() ? clip.name : kept;
}

/// The clip a host plays first: its Birth, else its first Stand, else its
/// first (D§14.2).
u32 FirstPlayed(const wem::Document& document) {
    for (const std::string_view kind : {"birth", "stand", ""})
        for (u32 c = 0; c < document.clips.size(); ++c)
            if (document.clips[c].model == 0 && !wem::IsGlobalLoop(document.clips[c]) &&
                ClipIs(Wc3Name(document.clips[c]), kind))
                return c;
    return wem::kInvalidIndex;
}

/// The frame node @p n plays its effect in, as rows (`FitOptions::frame`):
/// its turn averaged over the clips @p guide has the effect on, after the +90°
/// about z the game spawns every effect with. A node no clip plays it in
/// stands at rest.
std::array<std::array<f64, 3>, 3> PlayedFrame(const wem::Document& staged, u32 n,
                                              const renderer::corn_effects::CornGuide& guide) {
    f64 sum[4] = {0.0, 0.0, 0.0, 0.0};
    Quaternion first{};
    bool any = false;
    for (u32 c = 0; c < staged.clips.size(); ++c) {
        const wem::Clip& clip = staged.clips[c];
        if (clip.model != 0 || wem::IsGlobalLoop(clip) || !guide.Allows(Wc3Name(clip)))
            continue;
        const wem::ClipPose pose(staged, 0, c);
        if (pose.empty())
            continue;
        constexpr int kSamples = 8;
        for (int k = 0; k < kSamples; ++k) {
            const f32 t = clip.duration * (static_cast<f32>(k) + 0.5f) / kSamples;
            const Quaternion q = wem::FromMatrix(pose.frame(n, t)).rotation;
            if (!any)
                first = q;
            any = true;
            const f64 sign = q.x * first.x + q.y * first.y + q.z * first.z + q.w * first.w < 0.0f
                                 ? -1.0
                                 : 1.0;
            sum[0] += sign * q.x;
            sum[1] += sign * q.y;
            sum[2] += sign * q.z;
            sum[3] += sign * q.w;
        }
    }
    const f64 len = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2] + sum[3] * sum[3]);
    const Quaternion q = len > 1e-9 ? Quaternion{static_cast<f32>(sum[0] / len),
                                                 static_cast<f32>(sum[1] / len),
                                                 static_cast<f32>(sum[2] / len),
                                                 static_cast<f32>(sum[3] / len)}
                                    : Quaternion{0.0f, 0.0f, 0.0f, 1.0f};
    // Rows of Rz(90°)·R, the spawn's turn first, a direction being d·frame.
    // `rotation` is the column-vector form: its transpose is R's rows.
    const Matrix44f r = Matrix44f::rotation(q);
    std::array<std::array<f64, 3>, 3> out{};
    for (std::size_t j = 0; j < 3; ++j) {
        out[0][j] = r.data[j][1];
        out[1][j] = -r.data[j][0];
        out[2][j] = r.data[j][2];
    }
    return out;
}

/// How fast node @p n moves in the clips @p guide has its effect on, in
/// Warcraft III units a second: its path's length over their time, sampled
/// at 30 Hz.
f64 PlayedSpeed(const wem::Document& staged, u32 n, const renderer::corn_effects::CornGuide& guide) {
    f64 path = 0.0, time = 0.0;
    for (u32 c = 0; c < staged.clips.size(); ++c) {
        const wem::Clip& clip = staged.clips[c];
        if (clip.model != 0 || wem::IsGlobalLoop(clip) || !guide.Allows(Wc3Name(clip)) ||
            !(clip.duration > 0.0f))
            continue;
        const wem::ClipPose pose(staged, 0, c);
        if (pose.empty())
            continue;
        const int steps = std::max(2, static_cast<int>(std::ceil(clip.duration * 30.0f)));
        Vector3f last = wem::FromMatrix(pose.frame(n, 0.0f)).translation;
        for (int k = 1; k <= steps; ++k) {
            const Vector3f p =
                wem::FromMatrix(pose.frame(n, clip.duration * static_cast<f32>(k) / steps)).translation;
            path += std::sqrt(static_cast<f64>((p.x - last.x) * (p.x - last.x) + (p.y - last.y) * (p.y - last.y) +
                                               (p.z - last.z) * (p.z - last.z)));
            last = p;
        }
        time += clip.duration;
    }
    // The staged document is in StarCraft II's units, a hundredth of Warcraft
    // III's.
    return time > 0.0 ? 100.0 * path / time : 0.0;
}

/// How long what @p fit births once the effect stops shows past the stop
/// (D§7.3): its last birth and the longest life after it; an endless rate
/// counts from its start. Negative when it births nothing then.
f64 StopLength(const EffectFit& fit) {
    f64 out = -1.0;
    const auto add = [&](const Births& b, const cross::Sc2ParticleSpec& spec) {
        const Births::Stopped& s = b.stopped;
        if (s == Births::Stopped{})
            return;
        f64 end = s.rate > 0.0f ? s.delay + s.lasts : 0.0;
        for (const auto& [at, n] : s.squirts)
            end = std::max(end, at);
        out = std::max(out, end + std::max<f64>(spec.record.lifetime.initValue,
                                                spec.record.lifetimeRandom.initValue));
    };
    for (const LayerFit& layer : fit.layers) {
        for (std::size_t k = 0; k < layer.births.size() && k < layer.particles.size(); ++k)
            add(layer.births[k], layer.particles[k]);
        for (const LayerFit::Ride& ride : layer.riding)
            for (std::size_t k = 0; k < ride.births.size() && k < layer.particles.size(); ++k)
                add(ride.births[k], layer.particles[k]);
    }
    return out;
}

/// How long @p fit's records fade once the effect stops (D§14.4): until the
/// last settles. Negative when none fades.
f64 FadeLength(const EffectFit& fit) {
    f64 out = -1.0;
    for (const LayerFit& layer : fit.layers)
        for (const Fade& f : layer.fades)
            for (const auto* keys : {&f.colour, &f.coverage})
                if (!keys->empty())
                    out = std::max(out, keys->back().first);
    return out;
}

/// Adds to @p document a Death for the game's removal of the model (Q19),
/// played once and @p seconds long (whole frames, at most 30 s): the model's
/// sections and its other emitters keyed off in it, as the game removes them.
/// Posed and bounded as @p like. Returns its index.
u32 AddRemoval(wem::Document& document, f64 seconds, u32 like) {
    wem::Clip clip;
    clip.name = "Death";
    clip.model = 0;
    clip.looping = false;
    clip.duration =
        static_cast<f32>(std::clamp(std::ceil(seconds * 30.0 - 1e-6), 1.0, 900.0) / 30.0);
    clip.native.setText(kWc3ClipName, "Death");
    if (like < document.clips.size()) {
        clip.readRule = document.clips[like].readRule;
        clip.bounds = document.clips[like].bounds;
    }
    wem::SubTrackContainer& container = clip.containers.emplace_back();
    wem::Model& model = document.models.front();
    // A step to 0 on the target's visibility, or on its alpha where it keys
    // one; a visibility of rest 1 where it keys neither.
    const auto off = [&](wem::TrackTarget target, bool alpha) {
        u32 id = wem::kInvalidIndex;
        for (const wem::AnimChannel& c : model.animChannels.channels) {
            const wem::TrackTarget& t = c.target;
            if (t.kind == target.kind && t.node == target.node && t.mesh == target.mesh &&
                t.sub == target.sub && c.valueType == wem::geom::AttrType::F32 &&
                (t.channel == wem::Channel::Visibility ||
                 (alpha && t.channel == wem::Channel::Alpha))) {
                id = c.id;
                break;
            }
        }
        if (id == wem::kInvalidIndex) {
            wem::AnimChannel c;
            c.id = std::max(1u, model.animChannels.nextFreeId());
            target.channel = wem::Channel::Visibility;
            c.target = target;
            c.valueType = wem::geom::AttrType::F32;
            const f32 one = 1.0f;
            c.initValue.assign(reinterpret_cast<const u8*>(&one),
                               reinterpret_cast<const u8*>(&one) + sizeof one);
            id = model.animChannels.add(c);
        }
        wem::SubTrack track;
        track.channel = id;
        StepKey(track, 0.0, 0.0f);
        container.subTracks.push_back(std::move(track));
    };
    for (u32 m = 0; m < model.meshes.size(); ++m)
        for (u32 s = 0; s < model.meshes[m].sections.size(); ++s) {
            wem::TrackTarget t;
            t.kind = wem::TrackTarget::Kind::Section;
            t.mesh = m;
            t.sub = s;
            off(t, true);
        }
    // A squirting emitter's visibility does not cross (§A9): it squirts
    // nothing where no key says so.
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const wem::Node& node = model.nodes.nodes[n];
        const auto* pe = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload);
        if (node.kind == wem::NodeKind::Wc3ParticleEmitter1 ||
            node.kind == wem::NodeKind::Wc3RibbonEmitter ||
            (node.kind == wem::NodeKind::Wc3ParticleEmitter2 && pe != nullptr && !pe->squirt)) {
            wem::TrackTarget t;
            t.kind = wem::TrackTarget::Kind::Node;
            t.node = n;
            off(t, false);
        }
    }
    document.clips.push_back(std::move(clip));
    return static_cast<u32>(document.clips.size() - 1);
}

/// A node's emission-rate multiplier (`KPPE`) over each clip of @p document,
/// as the game writes it (`SetPopcornValues`): in a clip that keys it, its
/// keys at 60 Hz, a step where the value changes; in one that does not, 1.
/// Empty when the node keys it nowhere: its static value stands.
std::vector<std::vector<std::pair<f32, f32>>> Multiplier(const wem::Document& document, u32 node) {
    std::vector<std::vector<std::pair<f32, f32>>> out;
    const wem::AnimChannel* channel = nullptr;
    for (const wem::AnimChannel& c : document.models.front().animChannels.channels)
        if (c.target.kind == wem::TrackTarget::Kind::Node && c.target.node == node &&
            c.target.channel == wem::Channel::EmitterProperty &&
            c.target.sub ==
                wem::EmitterPropertySub(static_cast<u32>(wem::Wc3CornProperty::EmissionRate)) &&
            c.valueType == decltype(c.valueType)::F32)
            channel = &c;
    if (channel == nullptr)
        return out;
    const f32 one = 1.0f;
    const std::span<const u8> fallback(reinterpret_cast<const u8*>(&one), sizeof one);
    for (const wem::Clip& clip : document.clips) {
        const wem::SubTrack* track =
            clip.model == 0 ? wem::FindSubTrack(clip, channel->id) : nullptr;
        std::vector<std::pair<f32, f32>>& steps = out.emplace_back();
        if (track == nullptr || track->times.empty() || !track->wellSized(channel->valueType)) {
            steps = {{0.0f, 1.0f}};
            continue;
        }
        std::vector<i32> ms;
        const u32 end = wem::ClipMs(clip);
        for (u32 frame = 0; frame * 1000 / 60 < end; ++frame)
            ms.push_back(static_cast<i32>(frame * 1000 / 60));
        ms.push_back(static_cast<i32>(end));
        const std::vector<u8> read =
            wem::SampleSubTrackBatch(clip, *track, channel->valueType, ms, fallback);
        for (std::size_t i = 0; i < ms.size() && (i + 1) * sizeof(f32) <= read.size(); ++i) {
            f32 v = 0.0f;
            std::memcpy(&v, read.data() + i * sizeof v, sizeof v);
            if (steps.empty() || steps.back().second != v)
                steps.emplace_back(static_cast<f32>(ms[i]) / 1000.0f, v);
        }
    }
    return out;
}

} // namespace

TrailSpeed TrailSpeedOf(const ReadFn& read, const std::string& name) {
    TrailSpeed out;
    const auto lower = [](std::string s) {
        for (char& c : s)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    const std::string want = lower(name);
    if (want.empty() || !read)
        return out;
    // Each section's missile keys over the profile files: a unit's weapons
    // name theirs in its race's UnitFunc; an ability's speed is in its
    // AbilityFunc, its art there too in Classic and in AbilitySkin since
    // Reforged. The first a section gives a key holds.
    std::map<std::string, std::map<std::string, std::string>> sections;
    for (const char* file :
         {"HumanUnitFunc", "OrcUnitFunc", "NightElfUnitFunc", "UndeadUnitFunc", "NeutralUnitFunc",
          "CampaignUnitFunc", "HumanAbilityFunc", "OrcAbilityFunc", "NightElfAbilityFunc",
          "UndeadAbilityFunc", "NeutralAbilityFunc", "CampaignAbilityFunc", "CommonAbilityFunc",
          "ItemAbilityFunc", "AbilitySkin"}) {
        const std::optional<std::vector<u8>> bytes = read(std::string("Units\\") + file + ".txt");
        if (!bytes)
            continue;
        std::map<std::string, std::string>* section = nullptr;
        std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
        while (!text.empty()) {
            const std::size_t end = text.find('\n');
            std::string_view line = text.substr(0, end);
            text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                line.remove_suffix(1);
            if (line.size() > 2 && line.front() == '[' && line.back() == ']') {
                section = &sections[std::string(line.substr(1, line.size() - 2))];
            } else if (const std::size_t eq = line.find('=');
                       section != nullptr && eq != std::string_view::npos) {
                const std::string key = lower(std::string(line.substr(0, eq)));
                if (key.rfind("missile", 0) == 0)
                    section->emplace(key, std::string(line.substr(eq + 1)));
            }
        }
    }
    // A comma list per weapon; a model names a missile by its file name.
    const auto items = [](const std::string& list) {
        std::vector<std::string> out;
        std::size_t from = 0;
        while (from <= list.size()) {
            const std::size_t comma = std::min(list.find(',', from), list.size());
            out.push_back(list.substr(from, comma - from));
            from = comma + 1;
        }
        return out;
    };
    std::vector<f64> speeds;
    std::vector<std::string> ids;
    for (const auto& [id, keys] : sections) {
        const auto speedIt = keys.find("missilespeed");
        if (speedIt == keys.end())
            continue;
        const std::vector<std::string> each = items(speedIt->second);
        bool named = false;
        for (const char* key : {"missileart", "missileart:hd"}) {
            const auto art = keys.find(key);
            if (art == keys.end())
                continue;
            const std::vector<std::string> arts = items(art->second);
            for (std::size_t w = 0; w < arts.size(); ++w) {
                std::string stem = lower(arts[w]);
                stem = stem.substr(stem.find_last_of("\\/") + 1);
                stem = stem.substr(0, stem.rfind('.'));
                const f64 speed = std::atof(each[std::min(w, each.size() - 1)].c_str());
                if (stem == want && speed > 0.0) {
                    speeds.push_back(speed);
                    named = true;
                }
            }
        }
        if (named)
            ids.push_back(id);
    }
    if (speeds.empty())
        return out;
    std::sort(speeds.begin(), speeds.end());
    out.slowest = speeds.front();
    out.fastest = speeds.back();
    out.nominal = speeds[speeds.size() / 2];
    for (std::size_t i = 0; i < ids.size() && i < 4; ++i)
        out.named += (i > 0 ? ", " : "") + ids[i];
    if (ids.size() > 4)
        out.named += " and " + std::to_string(ids.size() - 4) + " more";
    return out;
}

WeatherPatch WeatherOf(const ReadFn& read, const std::string& name) {
    WeatherPatch out;
    const auto stem = [](std::string_view s) {
        std::string l(s.substr(s.find_last_of("\\/") + 1));
        for (char& c : l)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return l.substr(0, l.rfind('.'));
    };
    const std::string want = stem(name);
    if (want.empty() || !read)
        return out;
    const std::optional<std::vector<u8>> bytes = read("TerrainArt\\Weather.slk");
    if (!bytes)
        return out;
    const io::SlkTable table = io::ParseSlk(std::span<const u8>(*bytes));
    const i32 model = table.FindColumn("modelFile");
    const i32 height = table.FindColumn("height");
    const i32 id = table.FindColumn("effectID");
    if (model < 0 || height < 0)
        return out;
    for (usize row = 1; row < table.RowCount(); ++row)
        if (stem(table.Cell(row, model)) == want) {
            out.height = static_cast<f32>(std::atof(std::string(table.Cell(row, height)).c_str()) / 100.0);
            out.named = id >= 0 ? std::string(table.Cell(row, id)) : want;
            break;
        }
    return out;
}

std::vector<std::string> CornTextures(const wem::Document& document, const ReadFn& read) {
    std::vector<std::string> out;
    if (document.models.empty())
        return out;
    for (const wem::Node& node : document.models.front().nodes.nodes) {
        const auto* corn = std::get_if<wem::Wc3CornEmitterPayload>(&node.payload);
        if (node.kind != wem::NodeKind::Wc3CornEmitter || corn == nullptr)
            continue;
        const std::optional<std::vector<u8>> bytes = ReadCornEffect(corn->effect.path, read);
        if (!bytes)
            continue;
        const corn_read::ReadResult effect = corn_read::ReadEffect(*bytes);
        if (!effect.model)
            continue;
        for (const corn_read::Layer& layer : effect.model->layers)
            if (layer.Drawn())
                for (const corn_read::Renderer& r : layer.renderers)
                    if (r.enabled && !r.diffuse.empty() &&
                        std::find(out.begin(), out.end(), r.diffuse) == out.end())
                        out.push_back(r.diffuse);
    }
    return out;
}

std::vector<std::string> CornDistortionMaps(const wem::Document& document, const ReadFn& read) {
    std::vector<std::string> out;
    if (document.models.empty())
        return out;
    for (const wem::Node& node : document.models.front().nodes.nodes) {
        const auto* corn = std::get_if<wem::Wc3CornEmitterPayload>(&node.payload);
        if (node.kind != wem::NodeKind::Wc3CornEmitter || corn == nullptr)
            continue;
        const std::optional<std::vector<u8>> bytes = ReadCornEffect(corn->effect.path, read);
        if (!bytes)
            continue;
        const corn_read::ReadResult effect = corn_read::ReadEffect(*bytes);
        if (!effect.model)
            continue;
        for (const corn_read::Layer& layer : effect.model->layers)
            if (layer.Drawn())
                for (const corn_read::Renderer& r : layer.renderers)
                    if (const corn_read::RendererProperty* map =
                            r.Property("Distortion.DistortionMap");
                        r.enabled && r.distortion && map != nullptr && !map->text.empty() &&
                        std::find(out.begin(), out.end(), map->text) == out.end())
                        out.push_back(map->text);
    }
    return out;
}

std::vector<cross::Sc2CornCrossing> CrossCorn(wem::Document& staged, const ReadFn& read,
                                              wem::Diagnostics& diagnostics,
                                              const TextureName& texture,
                                              std::vector<CornNodeFate>* fates,
                                              const TrailSpeed& trail,
                                              const SpriteProfile& sprite,
                                              const WeatherPatch& weather) {
    std::vector<cross::Sc2CornCrossing> out;
    if (staged.models.empty())
        return out;
    const auto& nodes = staged.models.front().nodes.nodes;
    FitOptions base;
    base.trail = trail;
    base.sprite = sprite;
    base.weather = weather;
    base.attributes = GameAttributes(weather);
    for (const wem::Clip& clip : staged.clips)
        base.clips.push_back({clip.duration});

    // Each node's effect fitted, before the clips are settled: what it does
    // once decides where its host's first lap plays (D§14.2).
    struct Plan {
        u32 node = 0;
        CornNodeFate fate;
        const EffectFit* fit = nullptr;
        renderer::corn_effects::CornGuide guide;
        /// `Multiplier`'s steps over the value fitted at; empty: none.
        std::vector<std::vector<std::pair<f32, f32>>> rate;
        /// A burst, or a spawner born late or dying.
        bool once = false;
    };
    std::vector<Plan> plans;
    // One read per effect, and one fit per effect and node values: a model
    // hangs one effect on many nodes (the pit lord's six back fires).
    std::map<std::string, std::optional<corn_read::ReadResult>> effects;
    std::map<std::tuple<std::string, std::vector<AttributeWrite>, bool>, EffectFit> fitted;
    // Fits again in a node's own frame, for an effect whose quads' axes read
    // at rest (F2), and at its node's own speed, for one whose trails are
    // laid by distance (F7).
    std::map<std::tuple<std::string, std::vector<AttributeWrite>, bool,
                        std::array<std::array<f64, 3>, 3>, f64, bool>,
             EffectFit>
        framedFits;
    for (u32 n = 0; n < nodes.size(); ++n) {
        const wem::Node& node = nodes[n];
        const auto* corn = std::get_if<wem::Wc3CornEmitterPayload>(&node.payload);
        if (node.kind != wem::NodeKind::Wc3CornEmitter || corn == nullptr)
            continue;
        Plan& plan = plans.emplace_back();
        plan.node = n;
        plan.fate.node = node.name;
        plan.fate.effect = corn->effect.path;
        auto effect = effects.find(corn->effect.path);
        if (effect == effects.end()) {
            std::optional<corn_read::ReadResult> result;
            if (const std::optional<std::vector<u8>> bytes = ReadCornEffect(corn->effect.path, read))
                result = corn_read::ReadEffect(*bytes);
            effect = effects.emplace(corn->effect.path, std::move(result)).first;
        }
        if (!effect->second) {
            plan.fate.stop = "its effect '" + corn->effect.path + "' does not read";
            continue;
        }
        if (!effect->second->model) {
            plan.fate.stop = "its effect does not read: " + effect->second->error;
            continue;
        }
        for (const corn_read::Layer& l : effect->second->model->layers)
            plan.fate.drawn += l.Drawn() ? 1 : 0;
        // The node's own values, where `PushAttributes` sends them. A keyed
        // multiplier is fitted at its peak and keyed over it per clip: every
        // keyed change the corpus holds is a step between 0 and 1 (D§14.3).
        FitOptions options = base;
        f32 rate = corn->emissionRate;
        plan.rate = Multiplier(staged, n);
        if (!plan.rate.empty()) {
            f32 peak = 0.0f;
            for (const auto& steps : plan.rate)
                for (const auto& [at, v] : steps)
                    peak = std::max(peak, v);
            for (auto& steps : plan.rate)
                for (auto& [at, v] : steps)
                    v = peak > 0.0f ? v / peak : 0.0f;
            rate = peak > 0.0f ? peak : 1.0f;
            options.gated = true;
        }
        for (AttributeWrite& a : options.attributes) {
            if (a.first == "Game.LifespanMultiplier")
                a.second = {corn->lifespan, 0, 0, 0};
            else if (a.first == "Game.EmissionRateMultiplier")
                a.second = {rate, 0, 0, 0};
            else if (a.first == "Game.SpeedMultiplier")
                a.second = {corn->speed, 0, 0, 0};
            else if (a.first == "Game.ColorMultiplier")
                a.second = {corn->color.x, corn->color.y, corn->color.z, corn->alpha};
        }
        auto memo = fitted.find({corn->effect.path, options.attributes, options.gated});
        if (memo == fitted.end())
            memo = fitted
                       .emplace(std::tuple{corn->effect.path, options.attributes, options.gated},
                                FitEffect(*effect->second->model, options))
                       .first;
        plan.fit = &memo->second;
        plan.guide = renderer::corn_effects::CornGuide::Parse(corn->animVisibilityGuide);
        bool again = plan.fit->framed &&
                     (options.frame = PlayedFrame(staged, n, plan.guide)) != FitOptions{}.frame;
        // A host no missile data names stands: a node that moves in the clips
        // that play its effect lays its trails at that speed, the hands of a
        // tree as they sway. One that stands keeps the nominal, as a missile
        // the data misses flies (D§7.4).
        constexpr f64 kMoves = 1.0;
        if (plan.fit->bySpeed && options.trail.named.empty())
            if (const f64 speed = PlayedSpeed(staged, n, plan.guide); speed > kMoves) {
                options.trail.nominal = options.trail.slowest = options.trail.fastest = speed;
                options.trail.played = again = true;
            }
        if (again) {
            const auto key = std::tuple{corn->effect.path, options.attributes, options.gated,
                                        options.frame, options.trail.nominal, options.trail.played};
            auto framed = framedFits.find(key);
            if (framed == framedFits.end())
                framed = framedFits.emplace(key, FitEffect(*effect->second->model, options)).first;
            plan.fit = &framed->second;
        }
        // A spawner born a frame or two after its root (B4) is no delay a
        // clip that runs it on would miss.
        constexpr f64 kLate = 0.1;
        for (const LayerFit& layer : plan.fit->layers)
            for (const Births& b : layer.births)
                plan.once = plan.once || (!b.squirts.empty() && !b.first) || b.delay - b.lead > kLate ||
                            b.lasts > 0.0;
    }

    // An effect the guide has on from the model's start runs through every
    // clip after, and what it does once plays on the first lap alone: where
    // the clip played first loops, it plays once and holds when it is the
    // host's only clip or its Birth (R4a), and a Birth is added as its first
    // lap otherwise (R4b).
    const u32 first = FirstPlayed(staged);
    u32 starter = first;
    if (first != wem::kInvalidIndex && staged.clips[first].looping) {
        bool once = false;
        for (const Plan& plan : plans)
            once = once || (plan.fit != nullptr && plan.once && plan.guide.defaultOn &&
                            plan.guide.Allows(Wc3Name(staged.clips[first])));
        u32 clips = 0;
        for (const wem::Clip& clip : staged.clips)
            clips += clip.model == 0 && !wem::IsGlobalLoop(clip) ? 1 : 0;
        const std::string name = staged.clips[first].name;
        if (once && (clips == 1 || ClipIs(Wc3Name(staged.clips[first]), "birth"))) {
            staged.clips[first].looping = false;
            diagnostics.info(wem::DiagCode::AnimClipRetimed,
                             "clip '" + name +
                                 "' plays once and holds: what a PopcornFX effect does once "
                                 "plays once (D§14.2)",
                             wem::ElementRef());
        } else if (once) {
            wem::Clip birth = staged.clips[first];
            birth.name = "Birth";
            birth.native.setText(kWc3ClipName, Wc3Name(staged.clips[first]));
            birth.looping = false;
            staged.clips.push_back(std::move(birth));
            starter = static_cast<u32>(staged.clips.size() - 1);
            for (Plan& plan : plans)
                if (!plan.rate.empty())
                    plan.rate.push_back(plan.rate[first]);
            diagnostics.info(wem::DiagCode::AnimClipRetimed,
                             "a Birth is added, the first lap of '" + name +
                                 "': what a PopcornFX effect does once plays in it, once (D§14.2)",
                             wem::ElementRef());
        }
    }

    // An effect the guide never turns off stops as the game removes the
    // model (D§7.3, I11). A host with no Death gains one for it (Q19), as
    // long as what is born then shows; a Death of the host's own is kept as
    // it is.
    u32 removal = wem::kInvalidIndex;
    if (first != wem::kInvalidIndex) {
        bool death = false;
        for (const wem::Clip& clip : staged.clips)
            death = death ||
                    (clip.model == 0 && !wem::IsGlobalLoop(clip) && ClipIs(Wc3Name(clip), "death"));
        f64 lasts = -1.0;
        for (const Plan& plan : plans) {
            if (plan.fit == nullptr || !plan.guide.defaultOn)
                continue;
            bool stopped = false;
            for (const wem::Clip& clip : staged.clips)
                stopped = stopped || (clip.model == 0 && !wem::IsGlobalLoop(clip) &&
                                      !plan.guide.Allows(Wc3Name(clip)));
            if (!stopped)
                lasts = std::max({lasts, StopLength(*plan.fit), FadeLength(*plan.fit)});
        }
        if (!death && lasts >= 0.0) {
            removal = AddRemoval(staged, lasts, first);
            for (Plan& plan : plans)
                if (!plan.rate.empty())
                    plan.rate.emplace_back();
            char seconds[32];
            std::snprintf(seconds, sizeof seconds, "%.2f", staged.clips[removal].duration);
            diagnostics.info(
                wem::DiagCode::AnimClipRetimed,
                std::string("a Death of ") + seconds +
                    " s is added, the game's removal of the model: a PopcornFX "
                    "effect its guide never turns off stops then, and what it births or "
                    "fades once it stops plays in it, the model's own drawing hidden (D§7.3)",
                wem::ElementRef());
        }
    }

    for (Plan& plan : plans) {
        const wem::Node& node = nodes[plan.node];
        const auto warn = [&](const std::string& what) {
            diagnostics.warn(wem::DiagCode::FeatureDropped, node.name + ": " + what,
                             wem::ElementRef());
        };
        const auto stop = [&](const std::string& why) {
            warn(why);
            plan.fate.stop = why;
            if (fates != nullptr)
                fates->push_back(plan.fate);
        };
        if (plan.fit == nullptr) {
            stop(plan.fate.stop);
            continue;
        }
        // Each clip: on as the guide has it (an added Birth as the clip it is
        // the first lap of), keyed by the node's multiplier; started once in
        // the first clip played where the guide has the effect on from the
        // model's start, else at each clip it turns the effect on in.
        std::vector<ClipPlay> plays(staged.clips.size());
        bool on = false;
        for (u32 c = 0; c < staged.clips.size(); ++c) {
            const wem::Clip& clip = staged.clips[c];
            ClipPlay& play = plays[c];
            play.seconds = clip.duration;
            play.global = wem::IsGlobalLoop(clip);
            play.on =
                c != removal && clip.model == 0 && !play.global && plan.guide.Allows(Wc3Name(clip));
            if (c < plan.rate.size())
                play.rate = plan.rate[c];
            on = on || play.on;
        }
        if (!on) {
            stop("its guide has the effect on in no clip: not carried");
            continue;
        }
        // The game stops an effect on from the model's start as a clip the
        // guide has it off in starts: Death, or Decay where Death leaves it on,
        // or the added Death of its removal (D§7.3). One the guide turns on
        // clip by clip stops as that clip ends, in whatever clip comes next,
        // which no clip can key.
        bool deathOff = false;
        for (u32 c = 0; c < plays.size(); ++c)
            deathOff = deathOff ||
                       (c != removal && !plays[c].on && !plays[c].global &&
                        staged.clips[c].model == 0 && ClipIs(Wc3Name(staged.clips[c]), "death"));
        bool stopped = false;
        for (u32 c = 0; c < plays.size(); ++c) {
            ClipPlay& play = plays[c];
            play.stops = plan.guide.defaultOn && !play.on && !play.global &&
                         staged.clips[c].model == 0 &&
                         !(deathOff && ClipIs(Wc3Name(staged.clips[c]), "decay"));
            stopped = stopped || play.stops;
        }
        const f64 stopLength = StopLength(*plan.fit);
        if (!stopped && stopLength >= 0.0)
            warn(plan.guide.defaultOn
                     ? "spawn timing: what is born once the effect stops: no clip stops it, and "
                       "the game stops it as it removes the model once its Death has played, "
                       "which no clip keys: not carried (D§7.3)"
                     : "spawn timing: what is born once the effect stops: its guide turns it "
                       "on clip by clip, and it stops in whatever clip comes next: not carried "
                       "(D§7.3)");
        // A clip that stops it ends before what is born or fades then has
        // shown: cut there if StarCraft II removes the model as that clip ends
        // (U4). The host's clip keeps its length.
        const f64 shows = std::max(stopLength, FadeLength(*plan.fit));
        if (stopped && shows >= 0.0) {
            std::string shorter;
            bool lasts = false;
            for (u32 c = 0; c < plays.size(); ++c) {
                if (!plays[c].stops)
                    continue;
                if (plays[c].seconds + 1e-4 >= shows) {
                    lasts = true;
                    break;
                }
                char buf[32];
                std::snprintf(buf, sizeof buf, " (%.2f s)", plays[c].seconds);
                shorter += (shorter.empty() ? "'" : ", '") + staged.clips[c].name + "'" + buf;
            }
            if (!lasts) {
                char buf[32];
                std::snprintf(buf, sizeof buf, "%.2f", shows);
                warn(std::string("spawn timing: what is born or fades once the effect stops "
                                 "shows for ") +
                     buf + " s, longer than " + shorter +
                     ", which stops it: cut short there if StarCraft II removes the model as it "
                     "ends (D§7.3, U4)");
            }
        }
        // An effect that does nothing once runs on through a looping clip, so
        // its rate's first birth and its spawners' birth frames do not come
        // back each lap.
        const bool once = plan.guide.defaultOn && starter != wem::kInvalidIndex && plays[starter].on;
        std::string laps;
        for (u32 c = 0; c < plays.size(); ++c) {
            plays[c].starts =
                (once ? c == starter : plays[c].on) && (plan.once || !staged.clips[c].looping);
            if (plan.once && plays[c].starts && staged.clips[c].looping)
                laps += (laps.empty() ? "'" : ", '") + staged.clips[c].name + "'";
        }
        // A missile lives for its flight, Birth then Stand: what the effect
        // does once past a short Birth plays in its Stand, which wraps its
        // keys each lap (D§14.2).
        if (once && plan.once && !trail.named.empty() &&
            ClipIs(Wc3Name(staged.clips[starter]), "birth"))
            for (u32 c = 0; c < plays.size(); ++c)
                if (c != starter && plays[c].on && !plays[c].starts &&
                    ClipIs(Wc3Name(staged.clips[c]), "stand")) {
                    plays[c].after = plays[starter].seconds;
                    if (staged.clips[c].looping)
                        laps += (laps.empty() ? "'" : ", '") + staged.clips[c].name + "'";
                }
        const EffectFit& fit = *plan.fit;
        for (const LedgerLine& line : fit.ledger) {
            warn(line.layer + ": " + line.what);
            if (plan.fate.stop.empty() && line.what.find("not carried") != std::string::npos)
                plan.fate.stop = line.layer + ": " + line.what;
        }
        if (!laps.empty())
            warn("spawn timing: what the effect does once plays on every lap of " + laps +
                 ", which its guide turns it on in (D§14.2)");
        plan.fate.crossed = static_cast<u32>(fit.layers.size());
        cross::Sc2CornCrossing crossing;
        crossing.node = plan.node;
        // A baked layer's sprites hide where the guide has the effect off;
        // the first of each, by layer, for its riders.
        std::vector<u32> hidden;
        for (u32 c = 0; c < plays.size(); ++c)
            if (!plays[c].on && !plays[c].global && staged.clips[c].model == 0)
                hidden.push_back(c);
        // A clip whose multiplier holds 0 throughout births nothing that reads
        // it: a bake born by it is absent there, its riders with it (F6).
        std::vector<u32> starved;
        std::vector<ClipPlay> starvedPlays = plays;
        for (u32 c = 0; c < plays.size(); ++c) {
            const auto& rate = plays[c].rate;
            if (!plays[c].on || rate.empty() || rate.front().first > 1e-4f ||
                std::any_of(rate.begin(), rate.end(), [](const auto& s) { return s.second > 0.0f; }))
                continue;
            starved.push_back(c);
            starvedPlays[c].on = starvedPlays[c].starts = starvedPlays[c].stops = false;
        }
        std::set<std::string> multiplied;
        std::map<std::string, std::size_t> spritesOf;
        // Each layer's first record, for the trail links (D§7.4).
        std::map<std::string, std::size_t> firstOf;
        std::vector<std::pair<std::size_t, LayerFit::Trail>> links;
        u32 records = 0;
        // The heads that draw nothing, for their riders (D§12.3).
        for (const LayerFit& head : fit.heads) {
            spritesOf.emplace(head.layer, crossing.sprites.size());
            for (std::size_t k = 0; k < head.sprites.size(); ++k) {
                cross::Sc2BakedSprite sprite = head.sprites[k];
                // One that lives and dies, keyed in the clips the host plays.
                if (k < head.lives.size())
                    KeyLife(sprite, head.lives[k], plays);
                crossing.sprites.push_back(std::move(sprite));
            }
        }
        for (const LayerFit& layer : fit.layers) {
            if (!layer.riding.empty())
                continue;
            firstOf.emplace(layer.layer, crossing.particles.size());
            for (std::size_t k = 0; k < layer.particles.size(); ++k) {
                if (k < layer.trails.size() && !layer.trails[k].layer.empty())
                    links.emplace_back(crossing.particles.size(), layer.trails[k]);
                cross::Sc2ParticleSpec spec = layer.particles[k];
                if (k < layer.births.size())
                    KeyBirths(spec, layer.births[k], plays);
                if (k < layer.fades.size())
                    KeyFade(spec, layer.fades[k], plays, plan.guide.defaultOn);
                if (texture && !spec.look.texture.empty())
                    spec.look.texture = texture(spec.look.texture);
                crossing.particles.push_back(std::move(spec));
                ++records;
            }
            if (!layer.sprites.empty())
                spritesOf.emplace(layer.layer, crossing.sprites.size());
            if (layer.bornByMultiplier && !starved.empty())
                multiplied.insert(layer.layer);
            for (cross::Sc2BakedSprite sprite : layer.sprites) {
                sprite.hidden = hidden;
                if (layer.bornByMultiplier) {
                    sprite.hidden.insert(sprite.hidden.end(), starved.begin(), starved.end());
                    std::sort(sprite.hidden.begin(), sprite.hidden.end());
                }
                if (texture && !sprite.look.texture.empty())
                    sprite.look.texture = texture(sprite.look.texture);
                crossing.sprites.push_back(std::move(sprite));
            }
        }
        for (const auto& [at, trail] : links)
            if (const auto it = firstOf.find(trail.layer); it != firstOf.end())
                crossing.particles[at].trailChild = static_cast<i32>(it->second + trail.record);
        // Each layer's strips, their births keyed (D§13); a rider's ride its
        // sprites, below.
        for (const LayerFit& layer : fit.layers)
            for (const LayerFit::Strip& strip : layer.strips) {
                if (!layer.riding.empty())
                    break;
                cross::Sc2ParticleSpec spec = strip.record;
                KeyBirths(spec, strip.births, plays);
                std::string why;
                if (std::optional<cross::Sc2RibbonSpec> ribbon =
                        RibbonOf(spec, why, [](std::string) {})) {
                    if (texture && !ribbon->look.texture.empty())
                        ribbon->look.texture = texture(ribbon->look.texture);
                    crossing.ribbons.push_back(std::move(*ribbon));
                    ++records;
                }
            }
        // Each rider on the sprite whose place it is handed, keyed with its
        // births.
        for (const LayerFit& layer : fit.layers)
            for (const LayerFit::Ride& ride : layer.riding) {
                const auto first = spritesOf.find(ride.layer);
                if (first == spritesOf.end() ||
                    first->second + ride.sprite >= crossing.sprites.size())
                    continue;
                cross::Sc2BakedSprite& sprite = crossing.sprites[first->second + ride.sprite];
                const std::vector<ClipPlay>& ridePlays =
                    multiplied.count(ride.layer) != 0 ? starvedPlays : plays;
                const LayerFit::Life* life = nullptr;
                for (const LayerFit& head : fit.heads)
                    if (ride.vanishes && head.layer == ride.layer &&
                        ride.sprite < head.lives.size())
                        life = &head.lives[ride.sprite];
                for (std::size_t k = 0; k < layer.particles.size(); ++k) {
                    cross::Sc2ParticleSpec spec = layer.particles[k];
                    if (k < ride.births.size())
                        KeyBirths(spec, ride.births[k], ridePlays);
                    if (k < layer.fades.size())
                        KeyFade(spec, layer.fades[k], plays, plan.guide.defaultOn);
                    if (life != nullptr)
                        KeyVanish(spec, *life, plays);
                    if (texture && !spec.look.texture.empty())
                        spec.look.texture = texture(spec.look.texture);
                    sprite.riders.push_back(std::move(spec));
                    ++records;
                }
                for (std::size_t k = 0; k < layer.strips.size() && k < ride.strips.size(); ++k) {
                    cross::Sc2ParticleSpec spec = layer.strips[k].record;
                    KeyBirths(spec, ride.strips[k], ridePlays);
                    std::string why;
                    if (std::optional<cross::Sc2RibbonSpec> ribbon =
                            RibbonOf(spec, why, [](std::string) {})) {
                        if (texture && !ribbon->look.texture.empty())
                            ribbon->look.texture = texture(ribbon->look.texture);
                        sprite.ribbons.push_back(std::move(*ribbon));
                        ++records;
                    }
                }
            }
        plan.fate.records = records;
        if (fates != nullptr)
            fates->push_back(plan.fate);
        if (!crossing.particles.empty() || !crossing.sprites.empty() || !crossing.ribbons.empty())
            out.push_back(std::move(crossing));
    }
    return out;
}

} // namespace whiteout::flakes::corn_fit

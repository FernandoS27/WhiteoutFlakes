#include "corn_fit.h"
#include "wc3_to_sc2_export.h"

#include "renderer/corn_effects/corn_guide.h"

#include <whiteout/models/wem/anim/track_read.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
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
template <class Ledger>
void Orient(const corn_read::Renderer& r, const corn_dag::LayerReading& reading,
            cross::Sc2ParticleSpec& spec, const Ledger& ledger) {
    static constexpr const char* kModes[] = {"screen", "view position", "axis",
                                             "spheroid", "capsule", "plane"};
    m3::ParticleEmitter& p = spec.record;
    const u32 mode = std::min<u32>(r.billboardMode, 5);
    const corn_dag::StreamReading* axis = AxisStream(r, reading, 0);
    const corn_dag::StreamReading* normal = AxisStream(r, reading, 1);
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
        const V a0{axis->lo[0], axis->lo[1], axis->lo[2]};
        const V a1{normal->lo[0], normal->lo[1], normal->lo[2]};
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
    // Along the velocity: centred on the particle (Tail), or behind it where
    // the motion is read at the point the quad trails (Trail, which draws
    // from its particle back along v). What stands off it is a loss.
    const auto tail = [&] {
        const bool anchored = !reading.motion.anchorAxis.empty();
        const bool trails = anchored && axis->ahead < -0.25;
        p.instanceType = trails ? m3::ParticleInstanceType::Trail : m3::ParticleInstanceType::Tail;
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
        const std::array<f64, 3> a{axis->lo[0], axis->lo[1], axis->lo[2]};
        const f64 l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        if (l > 1e-9) {
            const f64 k = (l + caps) / (key * l);
            p.instanceType = m3::ParticleInstanceType::SingleAxis;
            p.instanceAngle = {static_cast<f32>(a[0] * k), static_cast<f32>(a[1] * k),
                               static_cast<f32>(a[2] * k)};
            p.rotationAnimation.initValue = {0.0f, 0.0f, 0.0f};
            p.rotationRandomAnimation.initValue = {0.0f, 0.0f, 0.0f};
            p.rotationRandomEnable = 0;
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
        tail();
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
        tail();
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
            tail();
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

        // Squirts from the start where the effect starts; where it runs on,
        // only a periodic one goes on (its phase lost). Each is the record's
        // share of the births so far less its share before them, so a layer's
        // records sum to each; StarCraft II fires each key the playhead
        // crosses.
        std::vector<std::pair<f64, u32>> fired;
        if (play.on && play.starts)
            fired = births.squirts;
        else if (play.on && births.period > 0.0 && !births.squirts.empty())
            fired = {{0.0, births.squirts.back().second}};
        if (births.period > 0.0 && !fired.empty())
            for (f64 t = fired.back().first + births.period; t < play.seconds && fired.size() < 4096;
                 t += births.period)
                fired.emplace_back(t, births.squirts.back().second);
        wem::SubTrack squirt;
        const auto share = [&](u64 total) {
            const f64 t = static_cast<f64>(total);
            return std::llround(t * (births.before + births.weight)) - std::llround(t * births.before);
        };
        u64 so = 0;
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
/// kick hands it @p index (`Scene::spawnIndex`).
constexpr u32 kNeverStops = ~0u;
SpawnerKicks StepSpawner(const corn_read::EffectModel& model, const corn_read::Layer& spawner,
                         const corn_read::EventSlot& slot, u32 born, u32 last, u64 seed = 0x5EEDull,
                         f64 share = 1.0, u32 stop = kNeverStops, f64 speed = 0.0,
                         std::optional<f64> index = std::nullopt) {
    SpawnerKicks out;
    // The evaluator names a kicked event as the program does (`__e_` first).
    const auto named = [](const std::string& event, const std::string& name) {
        return event == name || event == "__e_" + name;
    };
    const f64 dt = 1.0 / 30.0;
    bool kicked = false;
    const auto ours = [&](const corn_dag::Evaluator& e) {
        u32 n = 0;
        for (const auto& [event, count] : e.Kicked()) {
            // A name no slot holds: a lone one is taken as this slot's.
            bool known = false;
            for (const corn_read::EventSlot& s : model.eventSlots)
                known = known || named(event, s.name);
            if (named(event, slot.name) || (!known && e.Kicked().size() == 1)) {
                n += count;
                if (const auto it = e.KickTimes().find(event);
                    !kicked && count > 0 && it != e.KickTimes().end()) {
                    out.share = it->second / dt;
                    kicked = true;
                }
            }
        }
        return n;
    };
    corn_dag::Fields fields;
    fields["self.lifeRatio"] = corn_dag::Value{};
    corn_dag::Rng rng(seed);
    corn_dag::Scene scene;
    scene.time = born * dt;
    scene.effectAge = std::min(born, stop) * dt;
    scene.running = born < stop;
    scene.emitter.t = {speed * scene.time, 0.0, 0.0};
    scene.spawnIndex = index;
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
        fields["self.lifeRatio"] = corn_dag::Value{{lifeRatio, 0.0, 0.0, 0.0}};
        if (!evolve.Run(fields, scene, rng)) {
            out.why = "its spawner runs an operation the evaluator does not";
            for (const std::string& u : evolve.Unsupported())
                out.why += ": " + u;
            return out;
        }
        out.frames.push_back(ours(evolve));
        if (writesLife)
            lifeRatio = static_cast<f32>(std::min(fields["self.lifeRatio"].v[0], 1.0));
        if (evolve.Killed() || !(lifeRatio < 1.0f))
            out.dies = true;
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
        // over those born on it.
        constexpr u32 kIndices = 120;
        const bool indexed = ReadsSpawnIndex(parent);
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
                                  : kIndices;
            for (u32 s = 0; s < runs; ++s) {
                std::optional<f64> index;
                if (indexed)
                    index = seeds == 1 ? std::floor(before) + s : static_cast<f64>(s);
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

std::vector<AttributeWrite> GameAttributes() {
    // A 5 × 5 patch of 128-unit tiles is 6.4 simulation units on a side.
    return {
        {"Game.LifespanMultiplier", {1, 0, 0, 0}},
        {"Game.EmissionRateMultiplier", {1, 0, 0, 0}},
        {"Game.SpeedMultiplier", {1, 0, 0, 0}},
        {"Game.ColorMultiplier", {1, 1, 1, 1}},
        {"Game.TeamColor", {1.0f, 0.0118f, 0.0118f, 1.0f}},
        {"Game.TargetPosition", {0, 0, 0, 0}},
        {"Game.Scale", {1, 0, 0, 0}},
        {"Weather.TileCenter", {0, 0, 0, 0}},
        {"Weather.Size", {6.4f, 6.4f, 0, 0}},
        {"Weather.EmissionRate", {1, 0, 0, 0}},
    };
}

namespace {

// ---------------------------------------------------------------------------
// The bake (D§12.4): an immortal layer of few particles as quads on bones,
// keyed over a global loop, its children riding each particle.
// ---------------------------------------------------------------------------

/// The most particles a layer may keep to be baked.
constexpr u32 kBakeMost = 8;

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
};

/// The bake of @p layer, when it takes it: every renderer a billboard facing
/// the camera or a plane, at most `kBakeMost` particles born once that never
/// die, and every field drawn repeating on a loop. What its particles kick
/// as they fly is read at @p speed sim units a second.
std::optional<BakePlan> PlanBake(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                                 const std::array<f32, 4>& playedTeam, f64 speed) {
    std::vector<std::string> fields, angles;
    bool drawn = false;
    for (const corn_read::Renderer& r : layer.renderers) {
        if (!r.enabled)
            continue;
        if (r.cls != corn_read::RendererClass::Billboard ||
            (r.billboardMode != 0 && r.billboardMode != 1 && r.billboardMode != 5))
            return std::nullopt;
        drawn = true;
        const DrawnFields f = DrawnBy(r);
        if (r.billboardMode == 5 && (f.axis0.empty() || f.axis1.empty()))
            return std::nullopt;
        for (const std::string* s :
             {&f.position, &f.size, &f.color, &f.rotation, &f.cell, &f.axis0, &f.axis1})
            if (!s->empty() && std::find(fields.begin(), fields.end(), *s) == fields.end())
                fields.push_back(*s);
        if (!f.rotation.empty())
            angles.push_back(f.rotation);
    }
    if (!drawn || !corn_dag::Immortal(model, layer))
        return std::nullopt;
    const SpawnReading spawn = ReadSpawn(model, layer);
    const u32 kept =
        spawn.stops > 0.0 ? spawn.started : (spawn.burst > 0 ? spawn.burst : spawn.started);
    if (!spawn.steady || (spawn.rate > 0.0 && spawn.stops <= 0.0) || kept == 0 || kept > kBakeMost)
        return std::nullopt;
    BakePlan plan;
    plan.kept = kept;
    // Born when its spawner first hands it out: a squirt's time carries the
    // two frames a kick from a step shows late (B4).
    plan.late = spawn.squirts.empty() ? spawn.delay : spawn.squirts.front().first;
    plan.reading = corn_dag::ReadBake(model, layer, kept, fields, angles, plan.late, speed);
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
            return corn_dag::ReadBake(m, m.layers[index], kept, fields, angles, plan.late, speed);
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
    // In the effect's frame, which the sprite's frame bone is: the reading
    // as it is (a record's offset turns because its reading is turned back,
    // `TurnedBack`, which a bake's is not).
    const auto framed = [](f64 x, f64 y, f64 z) {
        return Vector3f{static_cast<f32>(x), static_cast<f32>(y), static_cast<f32>(z)};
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
            s.facing = plane                   ? cross::Sc2BakedSprite::Facing::Plane
                       : r->billboardMode == 1 ? cross::Sc2BakedSprite::Facing::Eye
                                               : cross::Sc2BakedSprite::Facing::View;
            keyed({&f.position}, s.position, [&](u64 k) {
                const corn_dag::Lanes x = at(pos, k);
                return framed(x[0], x[1], x[2]);
            });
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
            keyed({&f.size, plane ? &f.axis1 : &f.size}, s.size, [&](u64 k) {
                const corn_dag::Lanes sz = at(size, k);
                f64 sy = std::max(two ? sz[1] : sz[0], 0.0);
                if (plane) {
                    V w, h;
                    f64 tall = 1.0;
                    planeAxes(k, w, h, tall);
                    sy *= tall;
                }
                return Vector2f{static_cast<f32>(std::max(sz[0], 0.0)), static_cast<f32>(sy)};
            });
            keyed({&f.rotation}, s.rotation, [&](u64 k) {
                const f64 turn = rotation >= 0 ? at(rotation, k)[0] : 0.0;
                return static_cast<f32>(plane ? -turn : turn);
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
    if (trail.named.empty())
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
    const auto onThreads = [&](const auto& one) {
        std::atomic<std::size_t> next{0};
        const auto work = [&] {
            for (std::size_t k = next++; k < drawn.size(); k = next++)
                one(drawn[k]);
        };
        std::vector<std::thread> pool;
        for (std::size_t t = 1; t < threads; ++t)
            pool.emplace_back(work);
        work();
        for (std::thread& t : pool)
            t.join();
    };
    // The layers the bake takes (D§12.4), before any is fitted: a layer one
    // of them spawns rides its particles.
    std::vector<std::optional<BakePlan>> bakes(model.layers.size());
    {
        std::array<f32, 4> team{1.0f, 0.0118f, 0.0118f, 1.0f};
        for (const auto& [name, value] : options.attributes)
            if (name == "Game.TeamColor")
                team = value;
        onThreads([&](std::size_t l) {
            bakes[l] = PlanBake(model, model.layers[l], team, options.trail.nominal / 100.0);
        });
    }
    // The host flies where the game's missile data names it, or where a
    // spawner has no rate standing (at most its start's burst) and one flying
    // (a trail by distance): its trails are then read flying at the nominal
    // speed (D§7.4). Otherwise it stands, as what an effect hangs on mostly
    // does.
    const f64 nominal = options.trail.nominal / 100.0;
    bool flies = !options.trail.named.empty();
    for (const std::size_t l : drawn) {
        if (flies || !BirthsFollowEmitter(model, model.layers[l]))
            continue;
        if (const SpawnReading still = ReadSpawn(model, model.layers[l]);
            still.steady && still.rate > 0.0)
            continue;
        const SpawnReading flown = ReadSpawn(model, model.layers[l], nominal);
        flies = flown.steady && flown.rate > 0.0;
    }
    const auto fitLayer = [&](const corn_read::Layer& layer, EffectFit& own) {
        const auto ledger = [&](std::string what) {
            own.ledger.push_back({layer.name, std::move(what)});
        };
        // Each enabled billboard renderer draws the layer's particles: its
        // own records over the one motion, its own inputs and material
        // (P1.15). Their draws are their own, where the source's renderers
        // share each particle's.
        std::vector<const corn_read::Renderer*> billboards;
        for (const corn_read::Renderer& r : layer.renderers) {
            if (!r.enabled)
                continue;
            if (r.cls == corn_read::RendererClass::Billboard)
                billboards.push_back(&r);
            else
                ledger("not a billboard: not carried");
        }
        if (billboards.empty())
            return;
        if (const std::optional<BakePlan>& bake =
                bakes[static_cast<std::size_t>(&layer - model.layers.data())]) {
            own.layers.push_back(BakeSprites(layer, billboards, *bake, ledger));
            return;
        }
        if (billboards.size() > 1)
            ledger("draws with " + std::to_string(billboards.size()) +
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
        for (const i32 e : layer.parentEvents) {
            if (e < 0 || static_cast<std::size_t>(e) >= model.eventSlots.size())
                continue;
            const corn_read::EventSlot& slot = model.eventSlots[static_cast<std::size_t>(e)];
            if (slot.parentLayer < 0 ||
                static_cast<std::size_t>(slot.parentLayer) >= bakes.size() ||
                !bakes[static_cast<std::size_t>(slot.parentLayer)]) {
                ++unbaked;
                continue;
            }
            ++baked;
            const BakePlan& bake = *bakes[static_cast<std::size_t>(slot.parentLayer)];
            const corn_read::Layer& parent =
                model.layers[static_cast<std::size_t>(slot.parentLayer)];
            const std::string kick =
                slot.name.rfind("__e_", 0) == 0 ? slot.name.substr(4) : slot.name;
            // Its sprites renderer by renderer, as `BakeSprites` makes them.
            std::vector<std::string> places;
            for (const corn_read::Renderer& r : parent.renderers)
                if (r.enabled)
                    places.push_back(DrawnBy(r).position);
            const std::size_t n = bake.reading.particles.size();
            for (std::size_t i = 0; i < n; ++i) {
                const corn_dag::BakeReading::Particle& p = bake.reading.particles[i];
                const auto rate = [&](const auto& kicks) {
                    const auto it = kicks.find(kick);
                    return it != kicks.end() ? static_cast<f64>(it->second) : 0.0;
                };
                Rider rider;
                rider.layer = parent.name;
                if (const f64 lives = rate(p.kicks); lives > 0.0) {
                    rider.rate = lives;
                } else if (const f64 moves = rate(p.movingKicks); moves > 0.0) {
                    rider.ride = Ride::Moves;
                    rider.rate = moves;
                } else if (const f64 dies = rate(p.deathKicks); dies > 0.0) {
                    rider.ride = Ride::Dies;
                    rider.rate = dies;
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
                if (const auto h = p.hands.find(kick); h != p.hands.end())
                    for (const auto& [element, value] : h->second)
                        handed[element] = value;
            }
        }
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
        corn_dag::LayerReading reading = corn_dag::Classify(model, layer, classify);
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
        if (riders.empty()) {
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
                    spawn.why = "its spawner spawns nothing, still or flying";
                }
            }
            std::string stopWhy;
            stopped = ReadStop(model, layer, stopWhy);
            if (!stopWhy.empty())
                ledger("spawn timing: its births once the effect stops are not read (" + stopWhy +
                       ")");
            const bool atStop = !stopped.squirts.empty() || stopped.rate > 0.0f;
            // A spawner born only as the effect stops: nothing while it runs.
            const bool only = spawn.unborn && atStop;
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
        if (unrated && riders.empty()) {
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
                    "spawn timing: rides %u baked quad(s) of %s where each kick hands its "
                    "place, %.1f a second each (D§7.4)",
                    rates, of.c_str(), rideMean);
                ledger(line);
            }
            if (moving > 0)
                ledger("spawn timing: a trail by distance: its rate at " +
                       SpeedSource(options.trail) + " (D§7.4, Q18)");
            if (deaths > 0)
                ledger("spawn timing: born as baked particles of " + of +
                       " die at the stop: squirted where the guide has the effect off (D§7.3)");
        } else {
            if (const std::string calmed = SpawnersCalmed(model, layer); !calmed.empty())
                ledger("spawn timing: a spawner on its way is read without " + calmed.substr(4) +
                       ", as in a calm scene");
            if (perUnit > 0.0) {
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
        if (const corn_dag::MotionReading::Collision& co = reading.motion.collision;
            !reading.motion.calmed.empty())
            ledger("motion: " + reading.motion.calmed + " is dropped" +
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
        if (reading.motion.spatial)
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
            // Read in the emitter's frame: right while the host does not turn.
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
            worldAxes = !axesTurn && !any(corn_dag::FrameUse::Other) && (worldStep || worldBirths);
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
        ShapePlan shape = FitShape(layer, motion, seen);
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
        const VelocityPlan velocity = FitVelocity(motion, shape, seen);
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
        // StarCraft II's drag is never under 0.01 (`kDragFloor`): a source
        // with less loses travel it should not, which a faster launch pays
        // back, the travel matched at the middle of the mean life's error.
        f64 launch = 1.0;
        if (constexpr f64 kDragFloor = 0.01; motion.drag < kDragFloor) {
            const f64 mean = 0.5 * (lifeLo + lifeHi);
            const auto travel = [](f64 k, f64 t) {
                return k > 1e-12 ? (1.0 - std::exp(-k * t)) / k : t;
            };
            const f64 end = mean > 0.0 ? travel(kDragFloor, mean) / travel(motion.drag, mean) : 1.0;
            launch = 2.0 / (1.0 + end);
        }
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
        // Each record's share of the layer's births, record by record.
        std::vector<f64> weights;
        const cross::Sc2ParticleSpec base = spec;
        for (const corn_read::Renderer* renderer : billboards) {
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
            if (perUnit > 0.0 && narrowest > 0.0 && besides <= 0.05 * spawn.rate) {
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
                Orient(*renderer, reading, spec, ledger);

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
                break;
            default:
                spec.look.blend = m3::BlendMode::Opaque;
                break;
            }
            spec.look.priority = renderer->drawOrder;
            // Soft particles: the same linear fade over the same distance.
            spec.look.softness =
                renderer->softParticles ? std::max(renderer->softDistance, 0.0f) : 0.0f;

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
            for (std::size_t r = 0; r < shape.shells.size() * masses.size(); ++r) {
                const std::size_t i = r / masses.size();
                const Shell& sh = shape.shells[i];
                const auto& [massLo, massHi, massWeight] = masses[r % masses.size()];
                cross::Sc2ParticleSpec record = spec;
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
                const f64 weight = sh.weight * massWeight;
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
                fit.riding.push_back(std::move(ride));
            }
            fit.births.clear();
        }
        own.layers.push_back(std::move(fit));
    };
    onThreads([&](std::size_t l) { fitLayer(model.layers[l], each[l]); });
    EffectFit out;
    for (EffectFit& e : each) {
        for (LayerFit& l : e.layers)
            out.layers.push_back(std::move(l));
        for (LedgerLine& l : e.ledger)
            out.ledger.push_back(std::move(l));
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

std::vector<cross::Sc2CornCrossing> CrossCorn(wem::Document& staged, const ReadFn& read,
                                              wem::Diagnostics& diagnostics,
                                              const TextureName& texture,
                                              std::vector<CornNodeFate>* fates,
                                              const TrailSpeed& trail,
                                              const SpriteProfile& sprite) {
    std::vector<cross::Sc2CornCrossing> out;
    if (staged.models.empty())
        return out;
    const auto& nodes = staged.models.front().nodes.nodes;
    FitOptions base;
    base.trail = trail;
    base.sprite = sprite;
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
        std::map<std::string, std::size_t> spritesOf;
        u32 records = 0;
        for (const LayerFit& layer : fit.layers) {
            if (!layer.riding.empty())
                continue;
            for (std::size_t k = 0; k < layer.particles.size(); ++k) {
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
            for (cross::Sc2BakedSprite sprite : layer.sprites) {
                sprite.hidden = hidden;
                if (texture && !sprite.look.texture.empty())
                    sprite.look.texture = texture(sprite.look.texture);
                crossing.sprites.push_back(std::move(sprite));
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
                for (std::size_t k = 0; k < layer.particles.size(); ++k) {
                    cross::Sc2ParticleSpec spec = layer.particles[k];
                    if (k < ride.births.size())
                        KeyBirths(spec, ride.births[k], plays);
                    if (k < layer.fades.size())
                        KeyFade(spec, layer.fades[k], plays, plan.guide.defaultOn);
                    if (texture && !spec.look.texture.empty())
                        spec.look.texture = texture(spec.look.texture);
                    sprite.riders.push_back(std::move(spec));
                    ++records;
                }
            }
        plan.fate.records = records;
        if (fates != nullptr)
            fates->push_back(plan.fate);
        if (!crossing.particles.empty() || !crossing.sprites.empty())
            out.push_back(std::move(crossing));
    }
    return out;
}

} // namespace whiteout::flakes::corn_fit

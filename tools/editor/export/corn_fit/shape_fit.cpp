// A layer's birth places as StarCraft II emitter shapes (D§8.2).

#include "shape_fit.h"

#include "fit_stats.h"

#include <cstdlib>

namespace whiteout::flakes::corn_fit {

namespace {

/// The most shells a radius law is split into (`SplitRadius`).
constexpr u32 kMostShells = 3;

} // namespace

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
    const corn_read::Shape& shape = layer.FindSampler(map.sampler)->shape;
    // Two of the map's lengths, or an entry and zero, are the same within
    // this share of their size.
    constexpr f64 kMapTolerance = 1e-6;
    // What the sampler's axes became: a sphere may turn any way, a cylinder
    // about its own axis, a box onto its axes; each scaled.
    f64 largest = 0.0;
    for (const auto& row : map.a)
        for (const f64 v : row)
            largest = std::max(largest, std::abs(v));
    const f64 tolerance = kMapTolerance * (1.0 + largest);
    const auto column = [&](int c) {
        return std::array<f64, 3>{map.a[0][c], map.a[1][c], map.a[2][c]};
    };
    const auto dot = [](const std::array<f64, 3>& x, const std::array<f64, 3>& y) {
        return x[0] * y[0] + x[1] * y[1] + x[2] * y[2];
    };
    const auto same = [](f64 x, f64 y) {
        return std::abs(x - y) <= kMapTolerance * std::max({1.0, std::abs(x), std::abs(y)});
    };
    // Columns @p from..@p to orthogonal and of one length @p scale.
    const auto turnedAndScaled = [&](int from, int to, f64& scale) {
        scale = std::sqrt(dot(column(from), column(from)));
        for (int i = from; i <= to; ++i) {
            if (!same(std::sqrt(dot(column(i), column(i))), scale))
                return false;
            for (int j = i + 1; j <= to; ++j)
                if (std::abs(dot(column(i), column(j))) > tolerance * (1.0 + scale * scale))
                    return false;
        }
        return true;
    };
    out.centre = map.c;
    const bool volume = shape.dimensionality == corn_read::Dimensionality::Volume;
    const f64 critical = Critical(seen);
    // A map scaled per particle by a draw: the radius is the shape's times
    // the scale, a sample of the reader's births.
    const std::vector<f64>& scales = map.scales;
    const std::size_t sampled = std::min(motion.seeded, scales.size());
    f64 scaleLo = 1.0, scaleHi = 1.0;
    if (!scales.empty()) {
        scaleLo = *std::min_element(scales.begin(), scales.end());
        scaleHi = *std::max_element(scales.begin(), scales.end());
    }
    // A round shape's radius over [r0, r1]: @p F its law in a volume.
    const auto round = [&](Shell base, f64 r0, f64 r1, f64 dims, auto F) {
        base.cutout = true;
        // A round shape of no size births at its centre (a cylinder along
        // its height): one shell of radius 0, where its area weighs nothing.
        if (!(r1 * scaleHi > 0.0)) {
            base.inner = base.outer = 0.0f;
            base.weight = 1.0;
            out.shells.push_back(base);
            return;
        }
        // Either shell, by its area, when an inner one is set (trap 6).
        const f64 w1 = std::pow(r1, dims - 1.0);
        const f64 w0 = r0 > 0.0 ? std::pow(r0, dims - 1.0) : 0.0;
        if (!volume && scales.empty()) {
            for (const auto& [r, w] : {std::pair{r1, w1}, std::pair{r0, w0}})
                if (w > 0.0) {
                    Shell shell = base;
                    shell.inner = shell.outer = static_cast<f32>(r);
                    shell.weight = w / (w0 + w1);
                    out.shells.push_back(shell);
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
        const f64 lo = r0 * scaleLo, hi = r1 * scaleHi;
        const f64 limit = scales.empty() ? critical : Critical(seen, static_cast<f64>(sampled));
        auto split = SplitRadius(lo, hi, 1, law);
        for (u32 k = 2; k <= kMostShells && split.second > limit; ++k)
            split = SplitRadius(lo, hi, k, law);
        out.ks = split.second;
        for (const auto& [from, to, w] : split.first) {
            Shell shell = base;
            shell.inner = static_cast<f32>(from);
            shell.outer = static_cast<f32>(to);
            shell.weight = w;
            out.shells.push_back(shell);
        }
    };
    switch (shape.type) {
    case corn_read::ShapeType::Sphere:
    case corn_read::ShapeType::ComplexEllipsoid: {
        if (shape.hemisphere && shape.type == corn_read::ShapeType::ComplexEllipsoid) {
            out.why = "a hemisphere (a dome mesh, P4.3)";
            return out;
        }
        f64 scale = 0.0;
        if (!turnedAndScaled(0, 2, scale)) {
            out.why = "an ellipsoid";
            return out;
        }
        Shell base;
        base.shape = m3::EmitterShape::Sphere;
        const f64 r0 = std::min(shape.innerRadius, shape.radius) * scale,
                  r1 = std::max(shape.innerRadius, shape.radius) * scale;
        round(base, r0, r1, 3.0,
              [&](f64 r) { return (r * r * r - r0 * r0 * r0) / (r1 * r1 * r1 - r0 * r0 * r0); });
        break;
    }
    case corn_read::ShapeType::Cylinder: {
        f64 scale = 0.0;
        const bool upright =
            std::abs(map.a[0][2]) <= tolerance && std::abs(map.a[1][2]) <= tolerance &&
            std::abs(map.a[2][0]) <= tolerance && std::abs(map.a[2][1]) <= tolerance;
        if (!upright) {
            out.why = "the shape is turned off the vertical";
            return out;
        }
        if (!turnedAndScaled(0, 1, scale)) {
            out.why = "an elliptic cylinder";
            return out;
        }
        if (!scales.empty() && shape.height != 0.0f && map.a[2][2] != 0.0) {
            out.why = "a cylinder scaled by a draw (its height with its radius)";
            return out;
        }
        Shell base;
        base.shape = m3::EmitterShape::Cylinder;
        base.dims = {0.0f, 0.0f, static_cast<f32>(shape.height * std::abs(map.a[2][2]))};
        // cornflakes: r = u^e (r1 − r0) + r0, e = (r0/r1 + 1) / 2.
        const f64 r0 = shape.innerRadius * scale, r1 = shape.radius * scale;
        const f64 e = 0.5 * ((r1 > 0.0 ? r0 / r1 : 0.0) + 1.0);
        round(base, r0, r1, 2.0, [&](f64 r) { return std::pow((r - r0) / (r1 - r0), 1.0 / e); });
        break;
    }
    case corn_read::ShapeType::Box: {
        if (!scales.empty()) {
            out.why = "a box scaled by a draw";
            return out;
        }
        // A surface's shell is a hair thick: its inner box this share of its
        // outer. A face pair's share this far over the least asks no more.
        constexpr f32 kHairThin = 0.9999f;
        constexpr f64 kNoExtra = 1e-9;
        // Each axis onto one axis: a scaled signed permutation. The
        // dimensions are the box's full size.
        Shell box;
        box.shape = m3::EmitterShape::Box;
        std::array<int, 3> rows{}, columns{};
        std::array<int, 3> from{};
        for (std::size_t r = 0; r < 3; ++r)
            for (std::size_t c = 0; c < 3; ++c)
                if (std::abs(map.a[r][c]) > tolerance) {
                    ++rows[r];
                    ++columns[c];
                    from[r] = static_cast<int>(c);
                    box.dims[r] = static_cast<f32>(shape.box[c] * std::abs(map.a[r][c]));
                }
        for (std::size_t i = 0; i < 3; ++i)
            if (rows[i] > 1 || columns[i] > 1) {
                out.why = "the shape is turned off its axes";
                return out;
            }
        if (volume) {
            out.shells.push_back(box);
            break;
        }
        // The surface: a shell a hair thick, either face of an axis picked a
        // third of the time; the face pairs whose area asks for more join it
        // as faces of their own.
        std::array<f64, 3> share{};
        const f64 total = f64(box.dims[1]) * box.dims[2] + f64(box.dims[2]) * box.dims[0] +
                          f64(box.dims[0]) * box.dims[1];
        if (!(total > 0.0)) {
            out.shells.push_back(box);
            break;
        }
        for (int r = 0; r < 3; ++r)
            share[r] = f64(box.dims[(r + 1) % 3]) * box.dims[(r + 2) % 3] / total;
        Shell shell = box;
        for (std::size_t i = 0; i < 3; ++i)
            shell.innerDims[i] = shell.dims[i] * kHairThin;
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
            if (extra <= kNoExtra)
                continue;
            for (const f64 side : {-0.5, 0.5}) {
                Shell face = box;
                face.dims[r] = 0.0f;
                face.at[r] = side * box.dims[r];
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

ShapePlan BoxOfBirths(const corn_dag::MotionReading& motion) {
    ShapePlan out;
    const std::vector<std::array<f64, 3>>& points = motion.birthPoints;
    if (points.empty()) {
        out.why = "no births";
        return out;
    }
    std::array<f64, 3> lo{kHuge, kHuge, kHuge}, hi{-kHuge, -kHuge, -kHuge};
    for (const auto& point : points)
        for (std::size_t k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], point[k]);
            hi[k] = std::max(hi[k], point[k]);
        }
    Shell box;
    box.shape = m3::EmitterShape::Box;
    for (std::size_t k = 0; k < 3; ++k) {
        out.centre[k] = 0.5 * (lo[k] + hi[k]);
        box.dims[k] = static_cast<f32>(hi[k] - lo[k]);
    }
    const std::size_t seeded = std::min(motion.seeded, points.size());
    for (std::size_t k = 0; k < 3; ++k) {
        if (!(hi[k] > lo[k]))
            continue;
        std::vector<f64> v;
        for (std::size_t i = 0; i < seeded; ++i)
            v.push_back(points[i][k]);
        out.ks = std::max(out.ks, KsUniform(v, lo[k], hi[k]));
    }
    if (box.dims[0] <= 0.0f && box.dims[1] <= 0.0f && box.dims[2] <= 0.0f)
        box.shape = m3::EmitterShape::Point;
    out.shells.push_back(box);
    return out;
}

std::vector<Spin> OrbitSpins(const corn_dag::MotionReading& motion, f64 life) {
    // A particle stays within a turn over this of its bone, over a life no
    // shorter than `kLeastLife` seconds.
    constexpr f64 kTurnParts = 12.0;
    constexpr f64 kLeastLife = 1e-3;
    std::vector<f64> all = motion.orbits;
    std::sort(all.begin(), all.end());
    const f64 width = 2.0 * (2.0 * std::numbers::pi / kTurnParts) / std::max(life, kLeastLife);
    std::vector<Spin> out;
    const std::size_t seeded = std::min(motion.seeded, motion.orbits.size());
    for (std::size_t i = 0; i < all.size();) {
        std::size_t j = i;
        while (j + 1 < all.size() && all[j + 1] - all[i] <= width)
            ++j;
        Spin spin;
        spin.speed = 0.5 * (all[i] + all[j]);
        spin.drift = 0.5 * (all[j] - all[i]) * life;
        std::size_t in = 0;
        for (std::size_t k = 0; k < seeded; ++k)
            in += motion.orbits[k] >= all[i] && motion.orbits[k] <= all[j] ? 1 : 0;
        spin.weight = seeded > 0 ? static_cast<f64>(in) / static_cast<f64>(seeded) : 1.0;
        if (spin.weight > 0.0 || out.empty())
            out.push_back(spin);
        i = j + 1;
    }
    return out;
}

corn_dag::MotionReading RoundTheRing(corn_dag::MotionReading m) {
    constexpr f64 kGolden = 0.6180339887498949;
    for (std::size_t i = 0; i < m.birthPoints.size(); ++i) {
        const f64 a = 2.0 * std::numbers::pi * std::fmod(static_cast<f64>(i) * kGolden, 1.0);
        const f64 c = std::cos(a), s = std::sin(a);
        for (auto* v :
             {&m.birthPoints[i], i < m.birthVelocities.size() ? &m.birthVelocities[i] : nullptr})
            if (v != nullptr) {
                const f64 x = (*v)[0];
                (*v)[0] = c * x - s * (*v)[1];
                (*v)[1] = s * x + c * (*v)[1];
            }
    }
    return m;
}

ShapePlan RingOfBirths(const corn_dag::MotionReading& motion, f64 seen) {
    ShapePlan out;
    const std::vector<std::array<f64, 3>>& points = motion.birthPoints;
    if (points.empty()) {
        out.why = "no births";
        return out;
    }
    f64 r0 = kHuge, r1 = 0.0, z0 = kHuge, z1 = -kHuge;
    std::vector<f64> radii;
    const std::size_t seeded = std::min(motion.seeded, points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
        const f64 r = std::hypot(points[i][0], points[i][1]);
        r0 = std::min(r0, r);
        r1 = std::max(r1, r);
        z0 = std::min(z0, points[i][2]);
        z1 = std::max(z1, points[i][2]);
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
    for (u32 k = 2; k <= kMostShells && split.second > limit; ++k)
        split = SplitRadius(r0, r1, k, law);
    out.ks = split.second;
    out.centre = {0.0, 0.0, 0.5 * (z0 + z1)};
    for (const auto& [from, to, w] : split.first) {
        Shell shell = base;
        shell.inner = static_cast<f32>(from);
        shell.outer = static_cast<f32>(to);
        shell.weight = w;
        out.shells.push_back(shell);
    }
    std::stable_sort(out.shells.begin(), out.shells.end(),
                     [](const Shell& x, const Shell& y) { return x.weight > y.weight; });
    return out;
}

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

} // namespace whiteout::flakes::corn_fit

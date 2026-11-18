// A layer's launch as one of StarCraft II's velocity laws (D§8.3).

#include "velocity_fit.h"

#include "fit_stats.h"
#include "shape_fit.h"

#include <cstdlib>
#include <tuple>

namespace whiteout::flakes::corn_fit {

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
    const std::vector<std::array<f64, 3>>& velocities = motion.birthVelocities;
    const std::vector<std::array<f64, 3>>& points = motion.birthPoints;
    const std::size_t seeded = std::min(motion.seeded, velocities.size());
    if (velocities.empty() || seeded == 0) {
        out.why = "no births";
        return out;
    }
    const auto length = [](const std::array<f64, 3>& v) {
        return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    };
    // The speed: fixed, or uniform within the range the corners reach.
    std::vector<f64> speeds;
    f64 speedLo = kHuge, speedHi = -kHuge;
    for (std::size_t i = 0; i < velocities.size(); ++i) {
        const f64 speed = length(velocities[i]);
        if (i < seeded)
            speeds.push_back(speed);
        speedLo = std::min(speedLo, speed);
        speedHi = std::max(speedHi, speed);
    }
    std::tie(speedLo, speedHi) = W2Uniform(speeds, speedLo, speedHi);
    const f64 speedKs = KsUniform(speeds, speedLo, speedHi);
    const f64 critical = Critical(seen, static_cast<f64>(seeded));

    // The cone: the yaw that centres the vertical spread on the mean
    // direction, then each direction's two angles.
    VelocityPlan cone;
    {
        std::array<f64, 3> directionSum{};
        f64 moving = 0.0;
        for (std::size_t i = 0; i < seeded; ++i) {
            const f64 speed = length(velocities[i]);
            for (int k = 0; k < 3; ++k)
                directionSum[k] += speed > 0.0 ? velocities[i][k] / speed : 0.0;
            moving += speed > 0.0 ? 1.0 : 0.0;
        }
        const f64 yaw = std::atan2(-directionSum[1], directionSum[2]);
        const f64 cosYaw = std::cos(yaw), sinYaw = std::sin(yaw);
        std::vector<f64> hs, vs;
        f64 hLo = kHuge, hHi = -kHuge, vMax = 0.0;
        for (std::size_t i = 0; i < velocities.size(); ++i) {
            const f64 speed = length(velocities[i]);
            if (!(speed > 0.0))
                continue;
            const std::array<f64, 3> u{velocities[i][0] / speed, velocities[i][1] / speed,
                                       velocities[i][2] / speed};
            const std::array<f64, 3> w{u[0], cosYaw * u[1] + sinYaw * u[2],
                                       -sinYaw * u[1] + cosYaw * u[2]};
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
        cone.yaw = yaw / kDegToRad;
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
        // An angle under which sinc is 1, a spread, radians, that is none,
        // and the halvings the scale is searched by.
        constexpr f64 kSmallAngle = 1e-9;
        constexpr f64 kNoSpread = 1e-6;
        constexpr int kHalvings = 60;
        // Uniform angles shorten the mean direction by sinc(H)·sinc(V), not
        // as the source's spread does (one near the horizon, say): both
        // spreads scale until the mean direction is the source's, which the
        // mean path, and so the rise, follows. H may pass the horizon; V
        // stops at the pole.
        const auto shortening = [&](f64 scale) {
            const auto sinc = [](f64 x) { return x > kSmallAngle ? std::sin(x) / x : 1.0; };
            return sinc(std::min(scale * cone.horizontal, std::numbers::pi)) *
                   sinc(std::min(scale * cone.vertical, 0.5 * std::numbers::pi));
        };
        if (const f64 spread = std::max(cone.horizontal, cone.vertical);
            !wraps && moving > 0.0 && spread > kNoSpread) {
            const f64 target = std::min(1.0, length(directionSum) / moving);
            f64 lo = 0.0, hi = (cone.horizontal > kNoSpread ? std::numbers::pi / cone.horizontal
                                                            : 0.5 * std::numbers::pi / spread);
            if (shortening(hi) >= target) {
                lo = hi;
            } else {
                for (int it = 0; it < kHalvings; ++it) {
                    const f64 scale = 0.5 * (lo + hi);
                    (shortening(scale) > target ? lo : hi) = scale;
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

    // `VelocityPlan::type`'s laws past the cone, and a KS distance no law has.
    constexpr u32 kRadialLaw = 1, kRandomLaw = 3;
    constexpr f64 kNoLaw = 2.0;
    // Radial: every velocity along its position from the shape's centre.
    VelocityPlan radial;
    radial.law = "radial";
    radial.type = kRadialLaw;
    radial.ks = kNoLaw;
    if (shape.shells.size() >= 1 && shape.shells.front().shape != m3::EmitterShape::Point &&
        points.size() == velocities.size()) {
        // A birth this near the centre has no direction from it; a velocity
        // this share of its speed (of 1, if slower) across its place is along it.
        constexpr f64 kAtCentre = 1e-9;
        constexpr f64 kAlongTolerance = 1e-4;
        std::vector<f64> signedSpeeds;
        f64 lo = kHuge, hi = -kHuge;
        bool along = true;
        for (std::size_t i = 0; i < velocities.size() && along; ++i) {
            std::array<f64, 3> fromCentre{points[i][0] - shape.centre[0],
                                          points[i][1] - shape.centre[1],
                                          points[i][2] - shape.centre[2]};
            const f64 radius = length(fromCentre), speed = length(velocities[i]);
            if (!(radius > kAtCentre))
                continue;
            const f64 dot = (velocities[i][0] * fromCentre[0] + velocities[i][1] * fromCentre[1] +
                             velocities[i][2] * fromCentre[2]) /
                            radius;
            const std::array<f64, 3> across{
                velocities[i][1] * fromCentre[2] - velocities[i][2] * fromCentre[1],
                velocities[i][2] * fromCentre[0] - velocities[i][0] * fromCentre[2],
                velocities[i][0] * fromCentre[1] - velocities[i][1] * fromCentre[0]};
            along = length(across) / radius <= kAlongTolerance * std::max(1.0, speed);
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
    random.type = kRandomLaw;
    {
        std::vector<f64> zs, azimuths;
        for (std::size_t i = 0; i < seeded; ++i) {
            const f64 speed = length(velocities[i]);
            if (!(speed > 0.0))
                continue;
            zs.push_back(velocities[i][2] / speed);
            azimuths.push_back(std::atan2(velocities[i][1], velocities[i][0]));
        }
        random.ks = std::max({speedKs, KsUniform(zs, -1.0, 1.0),
                              KsUniform(azimuths, -std::numbers::pi, std::numbers::pi)});
        if (zs.size() < 2)
            random.ks = kNoLaw;
    }

    // KS distances this near are a tie.
    constexpr f64 kTie = 1e-9;
    // Radial keeps each velocity on its birth's place, which neither other
    // law can: it wins a tie (its speeds the others' mirrored, to a rounding).
    out = random.ks < cone.ks ? random : cone;
    if (radial.ks <= out.ks + kTie)
        out = radial;
    if (out.type != kRadialLaw) {
        out.lo = speedLo;
        out.hi = speedHi;
    }
    // Past Rule B the best law still crosses, its distance in the ledger: a
    // layer drawn near beats one left out (P1.16). A distance of 1 or more is
    // no law at all (a cone past a half turn, too few births).
    if (out.ks > critical) {
        const std::string what = "no law within Rule B (" + out.law + ", KS " +
                                 std::to_string(out.ks) + " over " + std::to_string(critical) + ")";
        (out.ks < 1.0 ? out.miss : out.why) = what;
    }
    return out;
}

} // namespace whiteout::flakes::corn_fit

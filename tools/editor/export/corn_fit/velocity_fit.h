#pragma once

// A layer's launch as one of StarCraft II's velocity laws (D§8.3).

#include "fit_common.h"
#include "shape_fit.h"

namespace whiteout::flakes::corn_fit {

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

VelocityPlan FitVelocity(const corn_dag::MotionReading& motion, const ShapePlan& shape, f64 seen);

} // namespace whiteout::flakes::corn_fit

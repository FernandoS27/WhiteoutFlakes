#pragma once

// A drag and gravity that differ between particles, as a random mass (D§9.2).

#include "fit_common.h"

namespace whiteout::flakes::corn_fit {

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

MassPlan FitMass(const corn_dag::MotionReading& motion, f64 seen, f64 life);

} // namespace whiteout::flakes::corn_fit

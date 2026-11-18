#pragma once

// Rule B's distances: a sample against a uniform law (D§20.2).

#include "fit_common.h"

namespace whiteout::flakes::corn_fit {

/// Rule B's critical KS distance (α = 0.05) for @p n particles seen, against
/// an exact law; with @p sampled, against the reader's births, a sample too.
f64 Critical(f64 n, f64 sampled = 0.0);

/// @p v against a uniform draw over [lo, hi]; 0 for a constant.
f64 KsUniform(const std::vector<f64>& v, f64 lo, f64 hi);

/// The uniform closest to @p v in W2, its mean ± √3σ (D§10.5), kept within
/// the extremes [lo, hi]: the mean is what a law's mean path follows.
std::pair<f64, f64> W2Uniform(const std::vector<f64>& v, f64 lo, f64 hi);

} // namespace whiteout::flakes::corn_fit

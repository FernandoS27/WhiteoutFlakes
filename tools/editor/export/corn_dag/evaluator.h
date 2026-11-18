#pragma once

// A resolved program run one particle at a time (D§3.2): its nodes, and what
// each depends on.

#include "../corn_dag.h"

namespace whiteout::flakes::corn_dag {

std::array<f64, 3> RotateEuler(const std::array<f64, 3>& p, const std::array<f32, 3>& e);

/// A point of @p shape in its own frame (axis z), and false for a shape this
/// evaluator does not sample (a mesh).
bool SampleShape(const corn_read::Shape& s, Rng& rng, std::array<f64, 3>& out);

std::array<f64, 3> ApplyFrame(const Frame& f, const std::array<f64, 3>& in, u32 filter, bool point,
                              bool inverse);

} // namespace whiteout::flakes::corn_dag

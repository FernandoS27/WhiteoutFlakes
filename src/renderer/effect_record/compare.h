#pragma once

// ============================================================================
// Two recordings compared (WC3_CORN_TO_SC2_PLAN.md §3, D§20.1): distributions
// by Rule B (Kolmogorov–Smirnov at 1.36·√(2/n_view)), curves by Rule A (the
// displayed value's error weighted by visibility, within τ of the peak),
// births by the cumulative count. Every verdict carries the noise floor: the
// same distance between two runs of the source with different seeds.
// ============================================================================

#include "renderer/effect_record/recording.h"

#include <optional>
#include <vector>

namespace whiteout::flakes::effect_record {

/// The two-sample Kolmogorov–Smirnov distance (the largest gap between the
/// empirical distribution functions). 1 when either sample is empty.
f64 KsDistance(std::vector<f64> a, std::vector<f64> b);

/// Rule B's critical value for @p nView particles in view in one play.
f64 RuleBCritical(f64 nView);

/// Cumulative birth counts, frame by frame: the largest and the mean gap.
struct BirthGap {
    f64 max = 0.0;
    f64 mean = 0.0;
};
BirthGap CompareBirths(const std::vector<u32>& a, const std::vector<u32>& b);

/// A value against life fraction, the mean in each of @p bins equal bins, and
/// the weight (the summed visibility) each bin holds.
struct LifeCurve {
    std::vector<f64> mean;
    std::vector<f64> weight;
};
LifeCurve BinByLife(const std::vector<f64>& life, const std::vector<f64>& value, const std::vector<f64>& visibility,
                    std::size_t bins);

/// The largest magnitude among @p c's filled bins.
f64 Peak(const LifeCurve& c);

/// Rule A's error: the largest visibility-weighted gap between two curves,
/// over the source's peak, or over @p peak where given (a colour lane over its
/// brightest lane's). Bins either side left empty do not count.
f64 RuleAError(const LifeCurve& source, const LifeCurve& candidate, f64 peak = 0.0);

struct Verdict {
    f64 distance = 0.0;
    f64 threshold = 0.0;
    /// The same distance between two runs of the source; negative when not taken.
    f64 floor = -1.0;
    bool pass = false;
    /// False when the floor is itself above the threshold: a pass there is
    /// "not measured", not green.
    bool measured = true;
};
Verdict Judge(f64 distance, f64 threshold, f64 floor = -1.0);

/// Every value of @p stream's lane @p lane over all particles of @p layer as
/// first seen, for a distribution check.
std::vector<f64> BirthValues(const Recording& r, std::size_t layer, Stream stream, u32 lane);

/// The particles' lifetimes as first seen (infinite ones left out).
std::vector<f64> Lifetimes(const Recording& r, std::size_t layer);

} // namespace whiteout::flakes::effect_record

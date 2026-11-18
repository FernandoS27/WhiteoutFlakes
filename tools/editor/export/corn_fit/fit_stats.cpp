// Rule B's distances: a sample against a uniform law (D§20.2).

#include "fit_stats.h"

#include <cstdlib>

namespace whiteout::flakes::corn_fit {

f64 Critical(f64 n, f64 sampled) {
    // The KS distance's coefficient at α = 0.05.
    constexpr f64 kKsCoefficient = 1.358;
    n = std::max(1.0, n);
    return sampled > 0.0 ? kKsCoefficient * std::sqrt((n + sampled) / (n * sampled))
                         : kKsCoefficient / std::sqrt(n);
}

namespace {

/// The one-sample KS distance of @p v against the CDF @p cdf.
template <class Cdf>
f64 KsAgainst(std::vector<f64> v, Cdf cdf) {
    std::sort(v.begin(), v.end());
    f64 distance = 0.0;
    const f64 n = static_cast<f64>(v.size());
    for (std::size_t i = 0; i < v.size(); ++i) {
        const f64 f = std::clamp(cdf(v[i]), 0.0, 1.0);
        distance =
            std::max({distance, f - static_cast<f64>(i) / n, static_cast<f64>(i + 1) / n - f});
    }
    return distance;
}

} // namespace

f64 KsUniform(const std::vector<f64>& v, f64 lo, f64 hi) {
    // A range this share of its ends' size or less is a constant.
    constexpr f64 kNoRange = 1e-9;
    if (v.empty() || !(hi - lo > kNoRange * std::max({1.0, std::abs(lo), std::abs(hi)})))
        return 0.0;
    return KsAgainst(v, [&](f64 x) { return (x - lo) / (hi - lo); });
}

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

} // namespace whiteout::flakes::corn_fit

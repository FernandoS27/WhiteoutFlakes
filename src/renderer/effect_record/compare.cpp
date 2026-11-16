#include "renderer/effect_record/compare.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::effect_record {

f64 KsDistance(std::vector<f64> a, std::vector<f64> b) {
    if (a.empty() || b.empty())
        return 1.0;
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    std::size_t i = 0, j = 0;
    f64 d = 0.0;
    while (i < a.size() && j < b.size()) {
        const f64 x = std::min(a[i], b[j]);
        while (i < a.size() && a[i] <= x)
            ++i;
        while (j < b.size() && b[j] <= x)
            ++j;
        d = std::max(d, std::abs(static_cast<f64>(i) / a.size() - static_cast<f64>(j) / b.size()));
    }
    return d;
}

f64 RuleBCritical(f64 nView) {
    return nView > 0.0 ? 1.36 * std::sqrt(2.0 / nView) : 1.0;
}

BirthGap CompareBirths(const std::vector<u32>& a, const std::vector<u32>& b) {
    BirthGap g;
    const std::size_t n = std::max(a.size(), b.size());
    f64 ca = 0.0, cb = 0.0, sum = 0.0;
    for (std::size_t k = 0; k < n; ++k) {
        ca += k < a.size() ? a[k] : 0u;
        cb += k < b.size() ? b[k] : 0u;
        const f64 d = std::abs(ca - cb);
        g.max = std::max(g.max, d);
        sum += d;
    }
    g.mean = n > 0 ? sum / static_cast<f64>(n) : 0.0;
    return g;
}

LifeCurve BinByLife(const std::vector<f64>& life, const std::vector<f64>& value, const std::vector<f64>& visibility,
                    std::size_t bins) {
    LifeCurve c;
    c.mean.assign(bins, 0.0);
    c.weight.assign(bins, 0.0);
    std::vector<f64> count(bins, 0.0);
    for (std::size_t i = 0; i < life.size() && i < value.size(); ++i) {
        const std::size_t k = std::min<std::size_t>(bins - 1, static_cast<std::size_t>(std::clamp(life[i], 0.0, 1.0) * bins));
        c.mean[k] += value[i];
        count[k] += 1.0;
        c.weight[k] += i < visibility.size() ? visibility[i] : 1.0;
    }
    for (std::size_t k = 0; k < bins; ++k)
        c.mean[k] = count[k] > 0.0 ? c.mean[k] / count[k] : std::nan("");
    return c;
}

f64 Peak(const LifeCurve& c) {
    f64 peak = 0.0;
    for (const f64 v : c.mean)
        if (std::isfinite(v))
            peak = std::max(peak, std::abs(v));
    return peak;
}

f64 RuleAError(const LifeCurve& source, const LifeCurve& candidate, f64 peak) {
    if (peak <= 0.0)
        peak = Peak(source);
    f64 wmax = 0.0;
    for (const f64 w : source.weight)
        wmax = std::max(wmax, w);
    if (peak <= 0.0 || wmax <= 0.0)
        return 0.0;
    f64 err = 0.0;
    for (std::size_t k = 0; k < source.mean.size() && k < candidate.mean.size(); ++k) {
        if (!std::isfinite(source.mean[k]) || !std::isfinite(candidate.mean[k]))
            continue;
        err = std::max(err, (source.weight[k] / wmax) * std::abs(source.mean[k] - candidate.mean[k]) / peak);
    }
    return err;
}

Verdict Judge(f64 distance, f64 threshold, f64 floor) {
    Verdict v;
    v.distance = distance;
    v.threshold = threshold;
    v.floor = floor;
    v.pass = distance <= threshold;
    v.measured = floor < 0.0 || floor <= threshold;
    return v;
}

std::vector<f64> BirthValues(const Recording& r, std::size_t layer, Stream stream, u32 lane) {
    std::vector<f64> out;
    for (const Particle& p : FirstSeen(r, layer))
        if (p.Has(stream))
            out.push_back(p[stream][lane & 3u]);
    return out;
}

std::vector<f64> Lifetimes(const Recording& r, std::size_t layer) {
    std::vector<f64> out;
    for (const Particle& p : FirstSeen(r, layer))
        if (std::isfinite(p.life))
            out.push_back(p.life);
    return out;
}

} // namespace whiteout::flakes::effect_record

// A curve over life as StarCraft II's three keys (D§8.4).

#include "fit_common.h"

#include <cstdlib>
#include <limits>

namespace whiteout::flakes::corn_fit {

Lanes Keys3::At(f64 x) const {
    Lanes v{};
    // A key's time stays this far inside a life's ends.
    constexpr f64 kTimeMargin = 1e-6;
    // `InterpolateValue` mode 3 (mode 0 at no hold).
    const f64 m = std::clamp(midTime, kTimeMargin, 1.0 - kTimeMargin);
    if (bezier) {
        // Mode 2 on the control point `M3_ConvertColorNode` solves for.
        for (std::size_t k = 0; k < 4; ++k) {
            const f64 c = (mid[k] - (1.0 - m) * (1.0 - m) * start[k] - m * m * end[k]) /
                          (2.0 * m * (1.0 - m));
            v[k] = (1.0 - x) * (1.0 - x) * start[k] + 2.0 * x * (1.0 - x) * c + x * x * end[k];
        }
        return v;
    }
    const f64 t0 = std::max(m - hold, kTimeMargin), t1 = std::min(m + hold, 1.0 - kTimeMargin);
    for (std::size_t k = 0; k < 4; ++k)
        v[k] = x < t0   ? start[k] + (mid[k] - start[k]) * (x / t0)
               : x < t1 ? mid[k]
                        : mid[k] + (end[k] - mid[k]) * ((x - t1) / (1.0 - t1));
    return v;
}

Keys3 FitKeys3(const std::vector<f64>& at, const std::vector<Lanes>& samples, u8 width, bool bezier,
               const std::vector<f64>* weights, const Lanes& cost) {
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
    // The mid times tried: each step of this many over life, and the samples' own.
    constexpr u32 kMidTimeSteps = 50;
    std::vector<f64> times;
    for (u32 k = 1; k < kMidTimeSteps; ++k)
        times.push_back(k / static_cast<f64>(kMidTimeSteps));
    for (const f64 a : at)
        if (a > 0.0 && a < kMidTimeCap)
            times.push_back(a);
    // A hold, where one helps: the mid value over [m − h, m + h].
    constexpr f64 kHolds[] = {0.0, 0.02, 0.05, 0.1, 0.15, 0.2, 0.25, 0.3, 0.35, 0.4, 0.45};
    // A hold's span stays within these of life.
    constexpr f64 kHoldEarliest = 0.01, kHoldLatest = 0.99;
    // What a hold or a quadratic must do better by, in the curve's units.
    constexpr f64 kBetterBy = 1e-3;
    for (const f64 m : times)
        for (const f64 h : kHolds) {
            if (h > 0.0 && (m - h < kHoldEarliest || m + h > kHoldLatest))
                continue;
            Keys3 trial;
            trial.midTime = m;
            trial.hold = h;
            trial.start = samples.front();
            trial.end = samples.back();
            const f64 t0 = m - h, t1 = m + h;
            for (std::size_t k = 0; k < width; ++k) {
                f64 num = 0.0, den = 0.0;
                for (std::size_t i = 0; i < at.size(); ++i) {
                    const f64 x = at[i];
                    // Each sample's value as a + b·mid.
                    const f64 b = x < t0 ? x / t0 : x < t1 ? 1.0 : 1.0 - (x - t1) / (1.0 - t1);
                    const f64 a = x < t0   ? trial.start[k] * (1.0 - x / t0)
                                  : x < t1 ? 0.0
                                           : trial.end[k] * ((x - t1) / (1.0 - t1));
                    num += b * (samples[i][k] - a);
                    den += b * b;
                }
                trial.mid[k] = den > 0.0 ? num / den : samples[samples.size() / 2][k];
            }
            const auto score = [&](Keys3& keys) {
                keys.error = 0.0;
                for (std::size_t i = 0; i < at.size(); ++i) {
                    const Lanes v = keys.At(at[i]);
                    for (std::size_t k = 0; k < width; ++k)
                        keys.error = std::max(keys.error,
                                              weight(i) * cost[k] * std::abs(v[k] - samples[i][k]));
                }
            };
            score(trial);
            // A hold only where it does better by a thousandth of the curve.
            if (trial.error < best.error - (h > 0.0 ? kBetterBy : 0.0))
                best = trial;
            if (!weighted)
                continue;
            // Weighted, the three keys together as well, each sample p·start +
            // q·mid + r·end; a key the weights say nothing of stays where the
            // curve puts it.
            Keys3 loose = trial;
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
                const f64 pinned[3] = {trial.start[k], trial.mid[k], trial.end[k]};
                // The pull to the pinned keys: this share of the system's
                // diagonal, and this much besides.
                constexpr f64 kRidgeShare = 1e-6, kRidgeLeast = 1e-12;
                const f64 ridge = kRidgeShare * (A[0][0] + A[1][1] + A[2][2]) + kRidgeLeast;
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
            if (loose.error < best.error - (h > 0.0 ? kBetterBy : 0.0))
                best = loose;
        }
    if (!bezier)
        return best;
    // The quadratic through the mid at m: each sample A + B·mid as well.
    for (const f64 m : times) {
        Keys3 trial;
        trial.midTime = m;
        trial.bezier = true;
        trial.start = samples.front();
        trial.end = samples.back();
        const f64 w = 2.0 * m * (1.0 - m);
        for (std::size_t k = 0; k < width; ++k) {
            f64 num = 0.0, den = 0.0;
            for (std::size_t i = 0; i < at.size(); ++i) {
                const f64 x = at[i];
                const f64 b = 2.0 * x * (1.0 - x) / w;
                const f64 a = (1.0 - x) * (1.0 - x) * trial.start[k] + x * x * trial.end[k] -
                              b * ((1.0 - m) * (1.0 - m) * trial.start[k] + m * m * trial.end[k]);
                num += b * (samples[i][k] - a);
                den += b * b;
            }
            trial.mid[k] = den > 0.0 ? num / den : samples[samples.size() / 2][k];
        }
        for (std::size_t i = 0; i < at.size(); ++i) {
            const Lanes v = trial.At(at[i]);
            for (std::size_t k = 0; k < width; ++k)
                trial.error =
                    std::max(trial.error, weight(i) * cost[k] * std::abs(v[k] - samples[i][k]));
        }
        if (trial.error < best.error - kBetterBy)
            best = trial;
    }
    return best;
}

std::vector<Keys3> FitSuperposed(const std::vector<f64>& at, const std::vector<Lanes>& samples,
                                 u8 width, u32 count, const std::vector<f64>& weights,
                                 const Lanes& cost) {
    const std::size_t rows = std::min(at.size(), samples.size());
    // Each record's keys as a byte holds them.
    const auto held = [&](Keys3 keys) {
        for (Lanes* key : {&keys.start, &keys.mid, &keys.end})
            for (std::size_t k = 0; k < width; ++k)
                (*key)[k] = std::clamp((*key)[k], 0.0, 1.0);
        return keys;
    };
    // How far the sum is off, as `FitKeys3` scores one record.
    const auto error = [&](const std::vector<Keys3>& records) {
        f64 worst = 0.0;
        for (std::size_t i = 0; i < rows; ++i)
            for (std::size_t k = 0; k < width; ++k) {
                f64 sum = 0.0;
                for (const Keys3& keys : records)
                    sum += keys.At(at[i])[k];
                const f64 weight = i < weights.size() ? weights[i] : 1.0;
                worst = std::max(worst, weight * cost[k] * std::abs(sum - samples[i][k]));
            }
        return worst;
    };
    // Rounds of each record fitted to what the others leave.
    constexpr int kRounds = 6;
    const auto backfit = [&](std::vector<Keys3> records) {
        for (int round = 0; round < kRounds; ++round)
            for (u32 r = 0; r < count; ++r) {
                std::vector<Lanes> left(samples.size(), Lanes{});
                for (std::size_t i = 0; i < rows; ++i)
                    for (std::size_t k = 0; k < width; ++k) {
                        f64 rest = samples[i][k];
                        for (u32 q = 0; q < count; ++q)
                            if (q != r)
                                rest -= records[q].At(at[i])[k];
                        left[i][k] = std::clamp(rest, 0.0, 1.0);
                    }
                records[r] = held(FitKeys3(at, left, width, false, &weights, cost));
            }
        return records;
    };
    // Where the rounds start: from nothing, and from each record fitted to a
    // span of life of its own, its ends on this grid (two records: a tenth of
    // life apart; three: a fifth).
    constexpr f64 kTwoGrid = 0.1, kThreeGrid = 0.2;
    std::vector<std::vector<f64>> splits{{}};
    const f64 grid = count == 2 ? kTwoGrid : kThreeGrid;
    const u32 steps = static_cast<u32>(std::lround(1.0 / grid));
    if (count == 2)
        for (u32 a = 1; a < steps; ++a)
            splits.push_back({a * grid});
    else if (count == 3)
        for (u32 a = 1; a < steps; ++a)
            for (u32 b = a + 1; b < steps; ++b)
                splits.push_back({a * grid, b * grid});
    std::vector<Keys3> best;
    f64 bestError = std::numeric_limits<f64>::infinity();
    for (const std::vector<f64>& split : splits) {
        std::vector<Keys3> records(count);
        if (!split.empty())
            for (u32 r = 0; r < count; ++r) {
                const f64 from = r == 0 ? 0.0 : split[r - 1];
                const f64 to = r < split.size() ? split[r] : 1.0;
                std::vector<f64> span(rows, 0.0);
                for (std::size_t i = 0; i < rows; ++i)
                    if (at[i] >= from && (at[i] < to || r + 1 == count))
                        span[i] = i < weights.size() ? weights[i] : 1.0;
                records[r] = held(FitKeys3(at, samples, width, false, &span, cost));
            }
        records = backfit(std::move(records));
        if (const f64 e = error(records); e < bestError) {
            bestError = e;
            best = std::move(records);
        }
    }
    return best;
}

} // namespace whiteout::flakes::corn_fit

// An axial quad along its velocity at a length of its own (D§10.4): the one
// tail nearest it, and a streak's size on its length's curve.

#include "orient.h"

#include "fit_stats.h"
#include "stream_use.h"

#include <cstdio>

namespace whiteout::flakes::corn_fit {

namespace {

/// A mid time stays this far inside a life's ends.
constexpr f64 kTimeMargin = 1e-6;

/// @p record's size key at life fraction @p t, the mean with its random set's.
f64 KeyAt(const m3::ParticleEmitter& record, f64 t) {
    const f64 midTime = std::clamp<f64>(record.sizeMidTime, kTimeMargin, 1.0 - kTimeMargin);
    const auto at = [&](const auto& k) {
        return t < midTime ? k.x + (k.y - k.x) * (t / midTime)
                           : k.y + (k.z - k.y) * ((t - midTime) / (1.0 - midTime));
    };
    const f64 a = at(record.sizeAnimation.initValue);
    return record.sizeRandomEnable ? 0.5 * (a + at(record.sizeRandomAnimation.initValue)) : a;
}

/// What the source draws a row @p length of its axis long: a spheroid's and a
/// capsule's caps reach a size of @p sized past it.
f64 Drawn(u32 mode, f64 length, const m3::ParticleEmitter& sized, f64 t) {
    return length + (mode == corn_read::kBillboardAxisQuad ? 0.0 : KeyAt(sized, t));
}

/// The tail of @p record nearest @p axis's rows, by least squares against
/// `key(t)·T·max(1, |v|)`, and its miss over them (RMS, of their length).
/// None where the rows hold no length. @p sized: the record its caps are of.
std::optional<std::pair<f64, f64>> NearestTail(const corn_dag::StreamReading& axis, u32 mode,
                                               const m3::ParticleEmitter& record,
                                               const m3::ParticleEmitter& sized) {
    f64 num = 0.0, den = 0.0, sum = 0.0;
    const auto eachRow = [&](const auto& visit) {
        for (const auto& [t, k, speed] : axis.alongRows)
            visit(Drawn(mode, std::abs(k) * speed, sized, t),
                  KeyAt(record, t) * std::max(1.0, speed));
    };
    eachRow([&](f64 source, f64 unit) {
        num += source * unit;
        den += unit * unit;
        sum += source * source;
    });
    if (!(den > 0.0) || !(sum > 0.0))
        return std::nullopt;
    const f64 length = num / den;
    f64 miss = 0.0;
    eachRow(
        [&](f64 source, f64 unit) { miss += (length * unit - source) * (length * unit - source); });
    return std::pair{length, std::sqrt(miss / sum)};
}

/// The longest @p axis's quad is drawn over the births' mean, at any row of
/// its life.
f64 LongestMean(const corn_dag::StreamReading& axis, std::size_t grid) {
    std::vector<f64> mean(grid, 0.0);
    const std::size_t births = axis.alongRows.size() / grid;
    for (std::size_t row = 0; row < axis.alongRows.size(); ++row)
        mean[row % grid] +=
            std::abs(axis.alongRows[row][1]) * axis.alongRows[row][2] / static_cast<f64>(births);
    return *std::max_element(mean.begin(), mean.end());
}

/// @p record's size on the curve @p axis's length follows, at the mean size
/// it had where that curve is longest: the births' mean of what a tail of 1
/// asks the size to be at each life fraction, each birth its own share of it.
/// False where the rows are not the births' over one grid, or the quad is no
/// streak (`kLengthFirst`).
bool SizeByLength(const corn_dag::StreamReading& axis, u32 mode, m3::ParticleEmitter& record) {
    const std::vector<std::array<f64, 3>>& rows = axis.alongRows;
    // A birth's rows run up its life: the next birth's start where they go back.
    std::size_t grid = 1;
    while (grid < rows.size() && rows[grid][0] >= rows[grid - 1][0])
        ++grid;
    const m3::ParticleEmitter was = record;
    const f64 key = MeanSizeKey(was);
    if (grid < 2 || rows.size() % grid != 0 || !(LongestMean(axis, grid) > kLengthFirst * key))
        return false;
    const std::size_t births = rows.size() / grid;
    const auto asked = [&](std::size_t row) {
        const auto& [t, k, speed] = rows[row];
        return Drawn(mode, std::abs(k) * speed, was, t) / std::max(1.0, speed);
    };
    std::vector<f64> at(grid);
    std::vector<Lanes> curve(grid, Lanes{});
    for (std::size_t row = 0; row < rows.size(); ++row) {
        at[row % grid] = rows[row][0];
        curve[row % grid][0] += asked(row) / static_cast<f64>(births);
    }
    f64 norm = 0.0;
    for (const Lanes& v : curve)
        norm += v[0] * v[0];
    if (!(norm > 0.0))
        return false;
    // Each birth's share of the curve, by least squares: the size's draw.
    std::vector<f64> shares(births, 0.0);
    for (std::size_t row = 0; row < rows.size(); ++row)
        shares[row / grid] += asked(row) * curve[row % grid][0] / norm;
    const auto [least, most] = std::minmax_element(shares.begin(), shares.end());
    const auto [lo, hi] = W2Uniform(shares, *least, *most);
    const Keys3 keys = FitKeys3(at, curve, 1, true);
    const auto keyed = [&](f64 by) {
        return Vector3f{static_cast<f32>(keys.start[0] * by), static_cast<f32>(keys.mid[0] * by),
                        static_cast<f32>(keys.end[0] * by)};
    };
    record.sizeMidTime = static_cast<f32>(keys.midTime);
    record.sizeMidHoldTime = static_cast<f32>(keys.hold);
    record.sizeSmoothing = keys.bezier       ? m3::InterpolationMode::Bezier
                           : keys.hold > 0.0 ? m3::InterpolationMode::LinearWithHold
                                             : m3::InterpolationMode::Linear;
    record.sizeRandomEnable = hi > lo ? 1 : 0;
    // Its mean width where it is longest, and narrower as it shortens: the
    // tail's length makes up for the rest.
    const f64 longest = std::max({keys.start[0], keys.mid[0], keys.end[0]}) * 0.5 * (lo + hi);
    if (!(longest > 0.0)) {
        record = was;
        return false;
    }
    record.sizeAnimation.initValue = keyed(lo * key / longest);
    record.sizeRandomAnimation.initValue = keyed(hi * key / longest);
    return true;
}

} // namespace

std::optional<OwnLength> FitOwnLength(const corn_dag::StreamReading& axis, u32 mode,
                                      m3::ParticleEmitter& record) {
    const m3::ParticleEmitter was = record;
    std::optional<std::pair<f64, f64>> tail = NearestTail(axis, mode, record, was);
    if (!tail)
        return std::nullopt;
    OwnLength own;
    for (const auto& row : axis.alongRows)
        own.along += row[1];
    char line[320];
    std::snprintf(line, sizeof line,
                  "billboard: a tail whose length follows a curve of its own: one tail, RMS %f of "
                  "the length",
                  tail->second);
    own.said = line;
    // A streak shows its length before its width: its size takes the curve.
    if (const f64 alone = tail->second; alone > kTau && SizeByLength(axis, mode, record)) {
        const std::optional<std::pair<f64, f64>> sized = NearestTail(axis, mode, record, was);
        if (sized && sized->second < alone) {
            tail = sized;
            std::snprintf(line, sizeof line,
                          "billboard: a streak whose length follows a curve of its own: its size "
                          "takes that curve, its mean width where it is longest, the tail RMS %f "
                          "of the length (one tail alone: %f); its width's own curve and draw lost",
                          sized->second, alone);
            own.said = line;
        } else {
            record = was;
        }
    }
    record.tailLength = static_cast<f32>(tail->first);
    return own;
}

} // namespace whiteout::flakes::corn_fit

// A colour over life baked into a flipbook (P4.6, D§10.2): keys an upper
// envelope of the curve, so each cell of the particle's walk holds a multiply
// within [0, 1], what of the keys shows while the walk is there.

#include "../corn_fit.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::corn_fit {

namespace {

using corn_dag::Lanes;

/// The life fractions a bake is fitted and judged at: the rows', and this
/// many evenly over life, the rows' curve between them linear.
constexpr u32 kFine = 256;
/// A lane shows where its weight times what draws it is above this.
constexpr f64 kShows = 1e-3;
/// The mid times keys and a walk are tried at, a step apart, inside life.
constexpr f64 kMidStep = 0.05;
constexpr u32 kMidTimes = 19;
/// The mid key values an envelope tries over [0, 1], a step apart.
constexpr u32 kMidValues = 64;
/// Under this, a sum of weights holds nothing to fit.
constexpr f64 kNothing = 1e-12;

/// The target at the fractions of life it is fitted at.
struct Fine {
    std::vector<f64> t, under;
    std::vector<Lanes> drawn, weights;
};

Fine Resample(const FlipbookTarget& target) {
    Fine f;
    const std::vector<f64>& at = target.at;
    std::vector<f64> fractions;
    for (u32 i = 0; i < kFine; ++i)
        fractions.push_back(static_cast<f64>(i) / (kFine - 1));
    for (const f64 x : at)
        fractions.push_back(std::clamp(x, 0.0, 1.0));
    std::sort(fractions.begin(), fractions.end());
    fractions.erase(std::unique(fractions.begin(), fractions.end()), fractions.end());
    for (const f64 t : fractions) {
        std::size_t j = 0;
        while (j + 2 < at.size() && at[j + 1] < t)
            ++j;
        const f64 span = at[j + 1] - at[j];
        const f64 u = span > 0.0 ? std::clamp((t - at[j]) / span, 0.0, 1.0) : 0.0;
        const auto lerp = [u](f64 a, f64 b) { return a + (b - a) * u; };
        Lanes drawn{}, weights{};
        for (std::size_t k = 0; k < 4; ++k) {
            drawn[k] = lerp(target.drawn[j][k], target.drawn[j + 1][k]);
            weights[k] = lerp(target.weights[j][k], target.weights[j + 1][k]);
        }
        f.t.push_back(t);
        f.under.push_back(lerp(target.under[j], target.under[j + 1]));
        f.drawn.push_back(drawn);
        f.weights.push_back(weights);
    }
    return f;
}

/// The lanes a bake fits: colour, and the alpha with `FlipbookTarget::alpha`.
std::size_t LanesOf(const FlipbookTarget& target) {
    return target.alpha ? 4 : 3;
}

/// What lane @p k of the keys must draw at fine fraction @p i for the cells to
/// reach it with a multiply of at most 1, and whether it shows there.
bool Wanted(const Fine& f, const FlipbookTarget& target, std::size_t i, std::size_t k,
            f64& wanted) {
    const f64 under = k < 3 ? f.under[i] : 1.0;
    if (!(f.weights[i][k] * under * target.cost[k] > kShows))
        return false;
    wanted = std::min(f.drawn[i][k] / under, 1.0);
    return true;
}

/// One lane's three keys, its mid at @p mid: the line over life that stands at
/// or above `wanted` where it shows, under the least area (an LP solved over
/// the mid key; the end keys follow from it), each key within [0, 1]. What it
/// still falls short by, and its area.
struct Line {
    f64 start = 0.0, mid = 0.0, end = 0.0;
    f64 shortBy = 0.0, area = 0.0;
};

Line EnvelopeOf(const Fine& f, const FlipbookTarget& target, std::size_t k, f64 mid) {
    Line best;
    bool any = false;
    for (u32 v = 0; v <= kMidValues; ++v) {
        Line line;
        line.mid = static_cast<f64>(v) / kMidValues;
        for (std::size_t i = 0; i < f.t.size(); ++i) {
            f64 wanted = 0.0;
            if (!Wanted(f, target, i, k, wanted))
                continue;
            const f64 t = f.t[i];
            if (t < mid) {
                const f64 u = t / mid;
                line.start = std::max(line.start, (wanted - line.mid * u) / (1.0 - u));
            } else if (t > mid) {
                const f64 u = (t - mid) / (1.0 - mid);
                line.end = std::max(line.end, (wanted - line.mid * (1.0 - u)) / u);
            }
        }
        line.start = std::clamp(line.start, 0.0, 1.0);
        line.end = std::clamp(line.end, 0.0, 1.0);
        for (std::size_t i = 0; i < f.t.size(); ++i) {
            f64 wanted = 0.0;
            if (!Wanted(f, target, i, k, wanted))
                continue;
            const f64 t = f.t[i];
            const f64 at = t <= mid ? line.start + (line.mid - line.start) * (t / mid)
                                    : line.mid + (line.end - line.mid) * ((t - mid) / (1.0 - mid));
            line.shortBy = std::max(line.shortBy, wanted - at);
        }
        line.area = 0.5 * mid * (line.start + line.mid) + 0.5 * (1.0 - mid) * (line.mid + line.end);
        // The least shortfall first (a byte cannot reach above 1), then the least area.
        constexpr f64 kSameShort = 1e-9;
        if (!any || line.shortBy < best.shortBy - kSameShort ||
            (line.shortBy <= best.shortBy + kSameShort && line.area < best.area)) {
            best = line;
            any = true;
        }
    }
    return best;
}

/// The envelope keys of lanes @p from to @p to, one mid time between them.
Keys3 Envelope(const Fine& f, const FlipbookTarget& target, std::size_t from, std::size_t to) {
    Keys3 best;
    f64 bestShort = 0.0, bestArea = 0.0;
    for (u32 m = 1; m <= kMidTimes; ++m) {
        const f64 mid = kMidStep * m;
        Keys3 keys;
        keys.midTime = mid;
        f64 shortfall = 0.0, area = 0.0;
        for (std::size_t k = from; k < to; ++k) {
            const Line line = EnvelopeOf(f, target, k, mid);
            keys.start[k - from] = line.start;
            keys.mid[k - from] = line.mid;
            keys.end[k - from] = line.end;
            shortfall = std::max(shortfall, line.shortBy);
            area += line.area;
        }
        constexpr f64 kSameShort = 1e-9;
        if (m == 1 || shortfall < bestShort - kSameShort ||
            (shortfall <= bestShort + kSameShort && area < bestArea)) {
            best = keys;
            bestShort = shortfall;
            bestArea = area;
        }
    }
    return best;
}

/// What lane @p k of the keys draws at fine fraction @p i.
f64 KeyAt(const Fine& f, const FlipbookFit& b, std::size_t i, std::size_t k) {
    return k < 3 ? b.colour.At(f.t[i])[k] * f.under[i] : b.alpha.At(f.t[i])[0];
}

/// Each cell's multiply on @p b's walk, by least squares over the fractions
/// the walk holds it at (a cell it never holds takes its neighbour's), and
/// the error as it shows.
void CellsOn(const Fine& f, const FlipbookTarget& target, u32 cells, FlipbookFit& b) {
    const std::size_t lanes = LanesOf(target);
    std::vector<Lanes> num(cells, Lanes{}), den(cells, Lanes{});
    for (std::size_t i = 0; i < f.t.size(); ++i) {
        const u32 c = std::min(b.walk.At(f.t[i]), cells - 1);
        for (std::size_t k = 0; k < lanes; ++k) {
            const f64 w = f.weights[i][k] * target.cost[k];
            const f64 shown = KeyAt(f, b, i, k);
            num[c][k] += w * w * shown * f.drawn[i][k];
            den[c][k] += w * w * shown * shown;
        }
    }
    b.multiply.assign(cells, {1.0f, 1.0f, 1.0f, 1.0f});
    for (std::size_t k = 0; k < lanes; ++k) {
        std::vector<bool> held(cells, false);
        for (u32 c = 0; c < cells; ++c)
            if (den[c][k] > kNothing) {
                b.multiply[c][k] = static_cast<f32>(std::clamp(num[c][k] / den[c][k], 0.0, 1.0));
                held[c] = true;
            }
        // A cell the walk never holds, or nothing shows in: its neighbour's.
        for (u32 c = 1; c < cells; ++c)
            if (!held[c] && held[c - 1]) {
                b.multiply[c][k] = b.multiply[c - 1][k];
                held[c] = true;
            }
        for (u32 c = cells - 1; c-- > 0;)
            if (!held[c] && held[c + 1]) {
                b.multiply[c][k] = b.multiply[c + 1][k];
                held[c] = true;
            }
    }
    b.error = 0.0;
    for (std::size_t i = 0; i < f.t.size(); ++i) {
        const u32 c = std::min(b.walk.At(f.t[i]), cells - 1);
        for (std::size_t k = 0; k < lanes; ++k)
            b.error = std::max(b.error,
                               f.weights[i][k] * target.cost[k] *
                                   std::abs(KeyAt(f, b, i, k) * b.multiply[c][k] - f.drawn[i][k]));
    }
}

/// How far into its turning the curve is at each fine fraction, from 0 to 1:
/// where cells pay, the share of a walk's cells due by then.
std::vector<f64> Turning(const Fine& f, const FlipbookTarget& target, const FlipbookFit& b) {
    const std::size_t lanes = LanesOf(target);
    std::vector<f64> turned(f.t.size(), 0.0);
    Lanes last{};
    std::vector<bool> seen(lanes, false);
    for (std::size_t i = 0; i < f.t.size(); ++i) {
        f64 step = 0.0;
        for (std::size_t k = 0; k < lanes; ++k) {
            const f64 shown = KeyAt(f, b, i, k);
            if (!(shown > kNothing))
                continue;
            const f64 share = f.drawn[i][k] / shown;
            if (seen[k])
                step += f.weights[i][k] * target.cost[k] * shown * std::abs(share - last[k]);
            last[k] = share;
            seen[k] = true;
        }
        turned[i] = (i > 0 ? turned[i - 1] : 0.0) + step;
    }
    if (turned.back() > kNothing)
        for (f64& x : turned)
            x /= turned.back();
    else
        for (std::size_t i = 0; i < f.t.size(); ++i)
            turned[i] = f.t[i];
    return turned;
}

} // namespace

u32 FlipbookWalk::At(f64 life) const {
    // As StarCraft II's `FlipbookCell`, in its single precision: each leg's
    // cells rounded half up.
    const f32 x = static_cast<f32>(std::clamp(life, 0.0, 1.0));
    const f32 m = static_cast<f32>(midTime);
    const f32 first = static_cast<f32>(start), middle = static_cast<f32>(mid);
    f32 cell = first;
    if (x <= m) {
        if (m > 0.0f)
            cell = first + std::floor((middle - first) * (x / m) + 0.5f);
    } else {
        cell =
            middle + std::floor((static_cast<f32>(end) - middle) * ((x - m) / (1.0f - m)) + 0.5f);
    }
    return static_cast<u32>(std::max(0.0f, std::trunc(cell)));
}

FlipbookFit FitFlipbook(const FlipbookTarget& target, u32 cells, const FlipbookWalk* walk) {
    FlipbookFit best;
    if (cells == 0 || target.at.size() < 2 || target.drawn.size() != target.at.size() ||
        target.weights.size() != target.at.size() || target.under.size() != target.at.size())
        return best;
    const Fine f = Resample(target);
    FlipbookFit keys;
    keys.colour = Envelope(f, target, 0, 3);
    if (target.alpha)
        keys.alpha = Envelope(f, target, 3, 4);
    if (walk != nullptr) {
        best = keys;
        best.walk = *walk;
        CellsOn(f, target, cells, best);
        return best;
    }
    // The walk: its mid time tried a step apart, its mid cell where the
    // curve has turned as far as the cells before it are of all, its
    // neighbours, and an even walk's.
    const std::vector<f64> turned = Turning(f, target, keys);
    bool any = false;
    for (u32 m = 1; m <= kMidTimes; ++m) {
        const f64 midTime = kMidStep * m;
        const std::size_t i = std::min<std::size_t>(
            static_cast<std::size_t>(std::lower_bound(f.t.begin(), f.t.end(), midTime) -
                                     f.t.begin()),
            f.t.size() - 1);
        const f64 last = static_cast<f64>(cells - 1);
        const auto at = [&](f64 share) {
            return static_cast<u32>(std::clamp(std::round(last * share), 0.0, last));
        };
        const u32 turnedMid = at(turned[i]);
        for (const u32 mid : {turnedMid, turnedMid > 0 ? turnedMid - 1 : 0u,
                              std::min(turnedMid + 1, cells - 1), at(midTime)}) {
            FlipbookFit b = keys;
            b.walk = {0, mid, cells - 1, midTime};
            CellsOn(f, target, cells, b);
            if (!any || b.error < best.error) {
                best = std::move(b);
                any = true;
            }
        }
    }
    return best;
}

} // namespace whiteout::flakes::corn_fit

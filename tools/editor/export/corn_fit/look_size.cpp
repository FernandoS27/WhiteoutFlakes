// A renderer's size as StarCraft II's three keys and their random set (D§6).

#include "look_draft.h"

#include "stream_use.h"

#include <cstdio>
#include <cstdlib>
#include <limits>

namespace whiteout::flakes::corn_fit {

std::pair<f64, f64> SizePlan::Area(f64 x) const {
    if (sized == nullptr)
        return {1.0, 1.0};
    const auto square = [&](f64 lo, f64 hi) {
        if (sized->draws.empty())
            return (lo * lo + lo * hi + hi * hi) / 3.0;
        f64 sum = 0.0;
        for (const f64 d : sized->draws)
            sum += (lo + (hi - lo) * d) * (lo + (hi - lo) * d);
        return sum / static_cast<f64>(sized->draws.size());
    };
    const f64 curve = sized->form == Form::LifeCurve || sized->form == Form::LifeTimesRandom
                          ? sized->At(x)[0] * sized->At(x)[0]
                          : 1.0;
    const f64 draw = sized->form == Form::LifeCurve ? 1.0 : square(sized->lo[0], sized->hi[0]);
    const f64 fitted = sizeKeys.At(x)[0];
    return {curve * draw, fitted * fitted * sizeSquare};
}

void FitSize(LookDraft& d) {
    const corn_read::Renderer* const renderer = d.renderer;
    m3::ParticleEmitter& record = d.spec.record;
    const std::vector<f64>& at = d.colour.at;
    const std::vector<f64>& shownLight = d.colour.shownLight;
    const auto alphaAt = [&](f64 x) { return d.colour.AlphaAt(x); };
    const corn_dag::StreamReading*& sized = d.size.sized;
    Keys3& sizeKeys = d.size.sizeKeys;
    f64& narrowest = d.size.narrowest;
    f64& sizeSquare = d.size.sizeSquare;
    std::optional<corn_dag::StreamReading>& scaledSize = d.size.scaledSize;
    const Ledger& ledger = d.l.ledger;
    const corn_dag::LayerReading& reading = d.l.reading;
    // The least a curve's peak counts as, where a gap is taken over it.
    constexpr f64 kLeastPeak = 1e-12;
    // Size: a full width (D§6); a curve times one draw is a random set
    // whose one draw lerps all three keys.
    const std::string sizeField = SizeField(*renderer);
    if (sizeField.empty())
        ledger("size: its renderer binds none: the rest size");
    if (const corn_dag::StreamReading* stream =
            sizeField.empty() ? nullptr : StreamOf(reading, sizeField)) {
        // Two extents (EnableSize2D): StarCraft II's quad is square, at the
        // width; an axial quad reads the width alone, its length its axis's.
        const bool axial = renderer->billboardMode == corn_read::kBillboardAxisQuad ||
                           renderer->billboardMode == corn_read::kBillboardAxisSpheroid ||
                           renderer->billboardMode == corn_read::kBillboardAxisCapsule;
        if (sizeField != InputField(*renderer, corn_read::kInputSize) && !axial) {
            f64 apart =
                std::abs(stream->hi[1] - stream->hi[0]) + std::abs(stream->lo[1] - stream->lo[0]);
            f64 peak = std::max({std::abs(stream->hi[0]), std::abs(stream->lo[0]), kLeastPeak});
            for (const corn_dag::Lanes& v : stream->table) {
                apart = std::max(apart, std::abs(v[1] - v[0]));
                peak = std::max(peak, std::abs(v[0]));
            }
            if (apart > kTau * peak) {
                char line[96];
                std::snprintf(
                    line, sizeof(line),
                    "size: two extents, drawn square at the width (its height off by %.2f)",
                    apart / peak);
                ledger(line);
            }
        }
        if ((stream->form == Form::PerParticle && !stream->rows.empty() && !stream->at.empty()) ||
            (stream->form == Form::LinePerParticle && !stream->lines.empty())) {
            // Each particle its own size (a line of its own, or a
            // curve): their mean curve times a draw each (its
            // least-squares scale), a curve times a draw.
            corn_dag::StreamReading scaled = *stream;
            std::vector<std::vector<corn_dag::Lanes>> rows = stream->rows;
            if (stream->form == Form::LinePerParticle) {
                // The steps over life each particle's line is read at.
                constexpr u32 kLineSteps = 32;
                scaled.at.clear();
                for (u32 i = 0; i <= kLineSteps; ++i)
                    scaled.at.push_back(i / static_cast<f64>(kLineSteps));
                for (const auto& [start, change] : stream->lines) {
                    rows.emplace_back();
                    for (const f64 x : scaled.at)
                        rows.back().push_back({start + change * x, 0, 0, 0});
                }
            }
            scaled.form = Form::LifeTimesRandom;
            scaled.table.assign(scaled.at.size(), corn_dag::Lanes{});
            for (const auto& row : rows)
                for (std::size_t i = 0; i < scaled.table.size() && i < row.size(); ++i)
                    scaled.table[i][0] += row[i][0] / static_cast<f64>(rows.size());
            f64 norm = 0.0, peak = kLeastPeak;
            for (const corn_dag::Lanes& v : scaled.table) {
                norm += v[0] * v[0];
                peak = std::max(peak, std::abs(v[0]));
            }
            std::vector<f64> factors;
            f64 miss = 0.0;
            for (const auto& row : rows) {
                f64 dot = 0.0;
                for (std::size_t i = 0; i < scaled.table.size() && i < row.size(); ++i)
                    dot += row[i][0] * scaled.table[i][0];
                factors.push_back(norm > 0.0 ? dot / norm : 1.0);
                for (std::size_t i = 0; i < scaled.table.size() && i < row.size(); ++i)
                    miss =
                        std::max(miss, std::abs(row[i][0] - factors.back() * scaled.table[i][0]));
            }
            const auto [least, most] = std::minmax_element(factors.begin(), factors.end());
            scaled.lo = {*least, 0, 0, 0};
            scaled.hi = {*most, 0, 0, 0};
            scaled.draws.clear();
            for (const f64 f : factors)
                scaled.draws.push_back(*most > *least ? (f - *least) / (*most - *least) : 0.0);
            scaled.rows.clear();
            scaled.lines.clear();
            if (miss > kTau * peak) {
                char line[120];
                std::snprintf(line, sizeof(line),
                              "size: each particle its own: their mean curve times a "
                              "draw, off by %.2f of its peak",
                              miss / peak);
                ledger(line);
            }
            scaledSize = std::move(scaled);
            stream = &*scaledSize;
        }
        // What the fit cannot follow, held at its mean.
        if (stream->form == Form::Unclassified && stream->held) {
            char line[64];
            std::snprintf(line, sizeof(line), ": held at its mean, %.3g", (*stream->held)[0]);
            ledger("size: " + stream->why + line);
            corn_dag::StreamReading constant = *stream;
            constant.form = Form::Constant;
            constant.lo = constant.hi = *stream->held;
            scaledSize = std::move(constant);
            stream = &*scaledSize;
        }
        Keys3 keys;
        f64 lo = 1.0, hi = 1.0;
        bool read = true;
        switch (stream->form) {
        case Form::Constant:
        case Form::AffineRandom:
            keys.start = keys.mid = keys.end = {stream->lo[0], 0, 0, 0};
            hi = stream->lo[0] != 0.0 ? stream->hi[0] / stream->lo[0] : 1.0;
            sized = stream;
            break;
        case Form::LifeCurve:
        case Form::LifeTimesRandom: {
            std::vector<f64> byAlpha;
            f64 top = 0.0;
            for (const f64 x : stream->at)
                if (!at.empty()) {
                    byAlpha.push_back(alphaAt(x));
                    top = std::max(top, byAlpha.back());
                }
            if (top > 0.0)
                for (f64& w : byAlpha)
                    w /= top;
            keys = FitKeys3(stream->at, stream->table, 1, true, top > 0.0 ? &byAlpha : nullptr);
            sized = stream;
            if (stream->form == Form::LifeTimesRandom) {
                lo = stream->lo[0];
                hi = stream->hi[0];
            }
            // Three keys hold less shape than the curve has: its gap
            // over the curve's peak.
            f64 peak = kLeastPeak;
            for (const corn_dag::Lanes& v : stream->table)
                peak = std::max(peak, std::abs(v[0]));
            if (keys.error > kTau * peak) {
                char line[80];
                std::snprintf(line, sizeof(line),
                              "size: its curve in three keys, off by %.2f of its peak",
                              keys.error / peak);
                ledger(line);
            }
            break;
        }
        default:
            ledger("size: " +
                   (stream->why.empty() ? std::string(corn_dag::FormName(stream->form))
                                        : stream->why) +
                   ": the rest size");
            read = false;
            break;
        }
        // StarCraft II lerps to the random keys by a uniform draw; the
        // source's draw may be none, so the uniform of its mean and
        // deviation, as the colour's.
        if ((stream->form == Form::AffineRandom || stream->form == Form::LifeTimesRandom) &&
            !stream->draws.empty()) {
            f64 mu = 0.0, var = 0.0;
            const f64 n = static_cast<f64>(stream->draws.size());
            for (const f64 draw : stream->draws) {
                const f64 f = stream->lo[0] + (stream->hi[0] - stream->lo[0]) * draw;
                mu += f / n;
                var += f * f / n;
            }
            const f64 sigma = std::sqrt(std::max(0.0, var - mu * mu));
            if (stream->form == Form::AffineRandom)
                keys.start = keys.mid = keys.end = {1.0, 0, 0, 0};
            lo = mu - std::sqrt(3.0) * sigma;
            hi = mu + std::sqrt(3.0) * sigma;
            if (stream->lo[0] >= 0.0)
                lo = std::max(lo, 0.0);
        }
        if (read) {
            record.sizeAnimation.initValue = {static_cast<f32>(2.0 * keys.start[0] * lo),
                                              static_cast<f32>(2.0 * keys.mid[0] * lo),
                                              static_cast<f32>(2.0 * keys.end[0] * lo)};
            record.sizeMidTime = static_cast<f32>(keys.midTime);
            record.sizeMidHoldTime = static_cast<f32>(keys.hold);
            if (keys.bezier)
                record.sizeSmoothing = m3::InterpolationMode::Bezier;
            else if (keys.hold > 0.0)
                record.sizeSmoothing = m3::InterpolationMode::LinearWithHold;
            if (hi != lo) {
                record.sizeRandomEnable = 1;
                record.sizeRandomAnimation.initValue = {static_cast<f32>(2.0 * keys.start[0] * hi),
                                                        static_cast<f32>(2.0 * keys.mid[0] * hi),
                                                        static_cast<f32>(2.0 * keys.end[0] * hi)};
            }
            sizeKeys = keys;
            sizeSquare = (lo * lo + lo * hi + hi * hi) / 3.0;
            // The steps over life its width is read at, and the share of the
            // most its light times its area is where it shows.
            constexpr u32 kWidthSteps = 32;
            constexpr f64 kShownShare = 0.1;
            std::array<f64, kWidthSteps + 1> width{}, shows{};
            f64 top = 0.0;
            for (u32 i = 0; i <= kWidthSteps; ++i) {
                const f64 x = i / static_cast<f64>(kWidthSteps);
                width[i] = 2.0 * lo * std::abs(keys.At(x)[0]);
                f64 light = 1.0;
                if (!at.empty()) {
                    const auto it = std::lower_bound(at.begin(), at.end(), x);
                    const std::size_t j = std::min<std::size_t>(
                        static_cast<std::size_t>(it - at.begin()), at.size() - 1);
                    light = shownLight[j];
                }
                shows[i] = light * width[i] * width[i];
                top = std::max(top, shows[i]);
            }
            narrowest = std::numeric_limits<f64>::infinity();
            for (u32 i = 0; i <= kWidthSteps; ++i)
                if (top > 0.0 && shows[i] >= kShownShare * top)
                    narrowest = std::min(narrowest, width[i]);
            if (!std::isfinite(narrowest))
                narrowest = 0.0;
        }
    }
}

void RoundSizeKeys(LookDraft& d) {
    m3::ParticleEmitter& record = d.spec.record;
    // StarCraft II keeps a size key's half in 256ths, cut down at birth
    // (`Quant`): half a step more rounds it instead. Last, so what is
    // read off the size above reads the size.
    constexpr f32 kQuantHalfStep = 1.0f / 256.0f;
    for (auto* keys : {&record.sizeAnimation.initValue, &record.sizeRandomAnimation.initValue})
        for (f32* v : {&keys->x, &keys->y, &keys->z})
            if (*v > 0.0f)
                *v += kQuantHalfStep;
}

} // namespace whiteout::flakes::corn_fit

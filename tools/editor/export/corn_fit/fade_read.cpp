// What the effect's stop does to a record's look (D§14.4).

#include "fade_read.h"

#include "stream_use.h"

#include <cstdio>
#include <cstdlib>

namespace whiteout::flakes::corn_fit {

Fade FadeOf(const corn_read::EffectModel& model, const corn_read::Layer& layer,
            const corn_read::Renderer& renderer, const std::string& field,
            const std::function<void(std::string)>& ledger) {
    Fade fade;
    const corn_dag::FadeReading reading = corn_dag::ReadFade(model, layer, field);
    if (reading.factor.empty())
        return fade;
    if (renderer.diffuse.empty()) {
        ledger("colour: fades as the effect stops, drawn untextured: no material layer to key, "
               "not carried (D§14.4)");
        return fade;
    }
    const bool additive = renderer.blend == corn_read::Blend::Add;
    const bool inert = renderer.blend == corn_read::Blend::NoAlphaAdd;
    std::vector<f64> times{0.0};
    std::vector<f32> colour{1.0f}, coverage{1.0f};
    f64 hue = 0.0;
    for (std::size_t k = 0; k < reading.factor.size(); ++k) {
        const corn_dag::Lanes& factor = reading.factor[k];
        const f64 rgb = reading.width >= 3 ? (factor[0] + factor[1] + factor[2]) / 3.0 : factor[0];
        if (reading.width >= 3)
            for (std::size_t l = 0; l < 3; ++l)
                hue = std::max(hue, std::abs(factor[l] - rgb));
        const f64 alpha = reading.width >= 4 ? std::clamp(factor[3], 0.0, 1.0) : 1.0;
        times.push_back(static_cast<f64>(k + 1) * reading.step);
        colour.push_back(static_cast<f32>(EncodeSrgb(std::clamp(rgb, 0.0, 1.0))));
        coverage.push_back(static_cast<f32>(inert ? 1.0 : additive ? EncodeSrgb(alpha) : alpha));
    }
    constexpr f32 kByte = 1.0f / 255.0f;
    // When each has settled on its last value, and the keys to then.
    f64 lasts = 0.0;
    const auto keys = [&](const std::vector<f32>& values) {
        std::vector<std::pair<f64, f32>> out;
        std::size_t end = values.size() - 1;
        while (end > 0 && std::abs(values[end - 1] - values.back()) <= kByte)
            --end;
        if (end == 0)
            return out;
        lasts = std::max(lasts, times[end]);
        out.emplace_back(times[0], values[0]);
        for (std::size_t start = 0; start < end;) {
            std::size_t reach = start + 1;
            for (std::size_t candidate = start + 2; candidate <= end; ++candidate) {
                bool fits = true;
                for (std::size_t mid = start + 1; mid < candidate && fits; ++mid) {
                    const f64 along =
                        (times[mid] - times[start]) / (times[candidate] - times[start]);
                    fits = std::abs(values[start] + (values[candidate] - values[start]) * along -
                                    values[mid]) <= kByte;
                }
                if (!fits)
                    break;
                reach = candidate;
            }
            out.emplace_back(times[reach], values[reach]);
            start = reach;
        }
        return out;
    };
    fade.colour = keys(colour);
    fade.coverage = keys(coverage);
    if (fade.colour.empty() && fade.coverage.empty())
        return fade;
    const f32 to = std::min(fade.colour.empty() ? 1.0f : fade.colour.back().second,
                            fade.coverage.empty() ? 1.0f : fade.coverage.back().second);
    // Rounding's slack on a fade that lasts one step.
    constexpr f64 kStepSlack = 1e-9;
    // A hue this far off, and a fade that differs this much between
    // particles, are in the ledger.
    constexpr f64 kHueOffSaid = 0.02;
    constexpr f64 kSpreadSaid = 0.05;
    char line[224];
    if (lasts <= reading.step + kStepSlack && to <= kByte)
        std::snprintf(line, sizeof line,
                      "colour: killed as the effect stops: its own material steps to 0 from the "
                      "start of each clip the guide has the effect off in (D§14.4)");
    else
        std::snprintf(line, sizeof line,
                      "colour: fades over %.2f s to %.2f as the effect stops: its own material "
                      "keyed from the start of each clip the guide has the effect off in (D§14.4)",
                      lasts, static_cast<f64>(to));
    ledger(line);
    if (hue > kHueOffSaid) {
        std::snprintf(line, sizeof line,
                      "colour: the stop changes its hue, off by %.2f: faded by its mean", hue);
        ledger(line);
    }
    if (reading.spread > kSpreadSaid) {
        std::snprintf(line, sizeof line,
                      "colour: the fade differs between particles, by up to %.2f: their mean",
                      reading.spread);
        ledger(line);
    }
    return fade;
}

} // namespace whiteout::flakes::corn_fit

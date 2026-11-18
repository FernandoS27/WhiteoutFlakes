// A layer's turbulence as StarCraft II's noise (P2.7, D§9.5).

#include "noise_fit.h"

#include "renderer/sc2/sc2_constants.h"
#include "renderer/sc2/sc2_element.h"

#include <cstdlib>
#include <limits>

namespace whiteout::flakes::corn_fit {

NoisePlan FitNoise(const corn_dag::MotionReading::Drift& drift, const std::vector<f64>& lives) {
    NoisePlan out;
    const std::size_t rows = drift.at.size();
    f64 peak = 0.0, ratePeak = 0.0;
    for (std::size_t k = 0; k < rows; ++k) {
        peak = std::max(peak, drift.rms[k]);
        ratePeak = std::max(ratePeak, drift.rate[k]);
    }
    if (rows < 3 || peak <= 0.0 || lives.empty())
        return out;
    constexpr std::size_t kBirths = 96;
    constexpr f64 kTau = 0.1;
    // The golden ratio's fraction, which spreads the births' phases evenly.
    constexpr f64 kGolden = 0.6180339887498949;
    // The edges tried: each step of this many over life.
    constexpr int kEdgeSteps = 50;
    f64 meanLife = 0.0;
    for (const f64 l : lives)
        meanLife += l / static_cast<f64>(lives.size());
    const renderer::sc2::NoiseTable& table = renderer::sc2::GlobalNoiseTable();
    bool bestPass = false;
    f64 bestKey = std::numeric_limits<f64>::infinity();
    for (const f64 cells : {0.0, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0})
        for (const f64 coherence : {0.0, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0}) {
            if (cells == 0.0 && coherence == 0.0)
                continue;
            const f64 frequency = cells / meanLife;
            // Per row, over StarCraft II's births: the mean |N|², and the
            // rate's mean square in three terms, |N_k|², N_k·N_k−1 and
            // |N_k−1|² over the row's span in seconds squared.
            std::vector<f64> n2(rows, 0.0), a(rows, 0.0), b(rows, 0.0), c(rows, 0.0);
            std::array<f64, 3> endSum{};
            f64 endSquares = 0.0;
            for (std::size_t m = 0; m < kBirths; ++m) {
                const f64 life = lives[m % lives.size()];
                const f64 u = 0.5 + kGolden * static_cast<f64>(m);
                const f64 phase = coherence * (u - std::floor(u));
                f32 prev[3] = {};
                for (std::size_t k = 0; k < rows; ++k) {
                    f32 sample[3];
                    table.Sample(static_cast<f32>(drift.at[k] * life * frequency),
                                 static_cast<f32>(drift.at[k] * coherence + phase), sample);
                    const f64 square = f64(sample[0]) * sample[0] + f64(sample[1]) * sample[1] +
                                       f64(sample[2]) * sample[2];
                    n2[k] += square / kBirths;
                    if (k > 0) {
                        const f64 span = life * (drift.at[k] - drift.at[k - 1]);
                        const f64 w = 1.0 / (span * span * kBirths);
                        a[k] += square * w;
                        b[k] += (f64(sample[0]) * prev[0] + f64(sample[1]) * prev[1] +
                                 f64(sample[2]) * prev[2]) *
                                w;
                        c[k] += (f64(prev[0]) * prev[0] + f64(prev[1]) * prev[1] +
                                 f64(prev[2]) * prev[2]) *
                                w;
                    }
                    std::copy(sample, sample + 3, prev);
                }
                for (int l = 0; l < 3; ++l)
                    endSum[l] += prev[l];
                endSquares +=
                    f64(prev[0]) * prev[0] + f64(prev[1]) * prev[1] + f64(prev[2]) * prev[2];
            }
            const f64 ours = endSquares > 0.0 ? (endSum[0] * endSum[0] + endSum[1] * endSum[1] +
                                                 endSum[2] * endSum[2] - endSquares) /
                                                    (static_cast<f64>(kBirths - 1) * endSquares)
                                              : 0.0;
            for (int e = 1; e <= kEdgeSteps; ++e) {
                const f64 edge = e / static_cast<f64>(kEdgeSteps);
                const auto ramp = [&](f64 q) { return q < edge ? q / edge : 1.0; };
                f64 gr = 0.0, gg = 0.0;
                for (std::size_t k = 0; k < rows; ++k) {
                    const f64 g = ramp(drift.at[k]) * std::sqrt(n2[k]);
                    gr += g * drift.rms[k];
                    gg += g * g;
                }
                if (gg <= 0.0)
                    continue;
                const f64 amplitude = gr / gg;
                f64 error = 0.0, rateError = 0.0;
                for (std::size_t k = 0; k < rows; ++k) {
                    const f64 d = amplitude * ramp(drift.at[k]) * std::sqrt(n2[k]) - drift.rms[k];
                    error += d * d;
                    if (k == 0)
                        continue;
                    const f64 r1 = ramp(drift.at[k]), r0 = ramp(drift.at[k - 1]);
                    const f64 r2 = r1 * r1 * a[k] - 2.0 * r1 * r0 * b[k] + r0 * r0 * c[k];
                    const f64 dr = amplitude * std::sqrt(std::max(r2, 0.0)) - drift.rate[k];
                    rateError += dr * dr;
                }
                error = std::sqrt(error / static_cast<f64>(rows)) / peak;
                rateError = ratePeak > 0.0
                                ? std::sqrt(rateError / static_cast<f64>(rows - 1)) / ratePeak
                                : 0.0;
                const bool pass = error <= kTau;
                const f64 key =
                    pass ? error + rateError + std::abs(ours - drift.correlation) : error;
                if ((pass && !bestPass) || (pass == bestPass && key < bestKey)) {
                    bestPass = pass;
                    bestKey = key;
                    out.amplitude = static_cast<f32>(amplitude);
                    out.frequency = static_cast<f32>(frequency);
                    out.coherence = static_cast<f32>(coherence);
                    out.edge = static_cast<f32>(edge);
                    out.fit = {true, error,    rateError, drift.correlation,
                               ours, drift.at, drift.rms};
                }
            }
        }
    return out;
}

} // namespace whiteout::flakes::corn_fit

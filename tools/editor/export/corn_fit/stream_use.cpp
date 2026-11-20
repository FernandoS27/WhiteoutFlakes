// How the fit reads a renderer's streams and a layer's motion.

#include "stream_use.h"

#include <string_view>

namespace whiteout::flakes::corn_fit {

std::string InputField(const corn_read::Renderer& renderer, u32 semantic,
                       std::string_view additional) {
    for (const corn_read::RendererInput& input : renderer.inputs)
        if (additional.empty() ? (input.semantic == semantic && input.additional.empty())
                               : input.additional == additional)
            return input.field;
    return {};
}

std::string SizeField(const corn_read::Renderer& r) {
    std::string field = InputField(r, corn_read::kInputSize);
    if (field.empty() && r.size2d)
        field = InputField(r, corn_read::kInputSize2);
    return field;
}

const corn_dag::StreamReading* StreamOf(const corn_dag::LayerReading& reading,
                                        const std::string& field) {
    for (const corn_dag::StreamReading& stream : reading.streams)
        if (stream.field == field)
            return &stream;
    return nullptr;
}

f64 EncodeSrgb(f64 c) {
    c = std::max(c, 0.0);
    return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
}

u8 Byte(f64 v) {
    return static_cast<u8>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0));
}

f64 BirthSpread(const corn_dag::MotionReading& motion) {
    // The fewest sampled births that say a spread.
    constexpr std::size_t kLeastBirths = 4;
    // At or under this the births spread the same every way.
    constexpr f64 kEvenSpread = 1e-12;
    const std::size_t n = std::min(motion.seeded, motion.birthPoints.size());
    if (n < kLeastBirths)
        return 0.0;
    std::array<f64, 3> mean{};
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t k = 0; k < 3; ++k)
            mean[k] += motion.birthPoints[i][k] / static_cast<f64>(n);
    std::array<std::array<f64, 3>, 3> covariance{};
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t a = 0; a < 3; ++a)
            for (std::size_t b = 0; b < 3; ++b)
                covariance[a][b] += (motion.birthPoints[i][a] - mean[a]) *
                                    (motion.birthPoints[i][b] - mean[b]) / static_cast<f64>(n);
    // The eigenvalues of a symmetric 3×3 (the trigonometric solution).
    const f64 p1 = covariance[0][1] * covariance[0][1] + covariance[0][2] * covariance[0][2] +
                   covariance[1][2] * covariance[1][2];
    const f64 q = (covariance[0][0] + covariance[1][1] + covariance[2][2]) / 3.0;
    const f64 p2 = (covariance[0][0] - q) * (covariance[0][0] - q) +
                   (covariance[1][1] - q) * (covariance[1][1] - q) +
                   (covariance[2][2] - q) * (covariance[2][2] - q) + 2.0 * p1;
    const f64 p = std::sqrt(p2 / 6.0);
    f64 lo = q, hi = q;
    if (p > kEvenSpread) {
        std::array<std::array<f64, 3>, 3> b{};
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t j = 0; j < 3; ++j)
                b[i][j] = (covariance[i][j] - (i == j ? q : 0.0)) / p;
        const f64 det = b[0][0] * (b[1][1] * b[2][2] - b[1][2] * b[2][1]) -
                        b[0][1] * (b[1][0] * b[2][2] - b[1][2] * b[2][0]) +
                        b[0][2] * (b[1][0] * b[2][1] - b[1][1] * b[2][0]);
        const f64 phi = std::acos(std::clamp(det / 2.0, -1.0, 1.0)) / 3.0;
        hi = q + 2.0 * p * std::cos(phi);
        lo = q + 2.0 * p * std::cos(phi + 2.0 * std::numbers::pi / 3.0);
    }
    const auto width = [](f64 variance) { return 2.0 * std::sqrt(3.0 * std::max(variance, 0.0)); };
    return width(hi) - width(lo);
}

f64 WorldTravel(const corn_dag::MotionReading& motion, f64 life) {
    const std::size_t n = std::min(motion.seeded, motion.birthVelocities.size());
    f64 speed = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& v = motion.birthVelocities[i];
        speed += std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) / static_cast<f64>(n);
    }
    const f64 g =
        std::sqrt(motion.gravity[0] * motion.gravity[0] + motion.gravity[1] * motion.gravity[1] +
                  motion.gravity[2] * motion.gravity[2]);
    return speed * life + 0.5 * g * life * life;
}

const corn_dag::StreamReading* AxisStream(const corn_read::Renderer& renderer,
                                          const corn_dag::LayerReading& reading, u32 which) {
    const std::string field = corn_dag::AxisField(renderer, which);
    return field.empty() ? nullptr : StreamOf(reading, field);
}

f64 MeanSizeKey(const m3::ParticleEmitter& record) {
    const f64 midTime = record.sizeMidTime;
    const auto mean = [midTime](const auto& k) {
        return 0.5 * (k.x + k.y) * midTime + 0.5 * (k.y + k.z) * (1.0 - midTime);
    };
    const f64 key = mean(record.sizeAnimation.initValue);
    return record.sizeRandomEnable ? 0.5 * (key + mean(record.sizeRandomAnimation.initValue)) : key;
}

} // namespace whiteout::flakes::corn_fit

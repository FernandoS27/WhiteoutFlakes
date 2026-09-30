#include "m2_lod.h"

#include <whiteout/models/m2/m2.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::profiles::wow {
namespace {

f32 Saturate(f32 v) {
    return std::clamp(v, 0.0f, 1.0f);
}

// `entityLodDist` and `entityLodOffset`, both "10" by default.
constexpr f32 kLodDist = 10.0f;
constexpr f32 kLodOffset = 10.0f;

} // namespace

f32 M2LodCameraFactor(f32 fovY, f32 viewportHeight) {
    return 1.0f / std::clamp(2.0f * std::tan(fovY * 0.5f), 0.01f, 4.0f) *
           std::clamp(viewportHeight / 1080.0f, 1.0f, 2.0f);
}

u32 M2RequestedLod(const M2LodInputs& in) {
    const f32 sigma = in.scale;
    u32 lod = 0;
    if (in.flags & 4) { // the size path
        const f32 d1 = in.distance - sigma * in.radius;
        const f32 k = in.lodDistance / sigma;
        const auto g = [](f32 v) { return v > 1.0f ? (v - 1.0f) * 0.33f + 1.0f : v; };
        const f32 a = d1 - kLodOffset <= 0.0f
                          ? 0.0f
                          : (d1 - kLodOffset) /
                                ((std::max)(0.5f, g(740.0f / in.lodDistance)) * kLodDist *
                                 (std::max)(in.cameraFactor * in.lambda * sigma, 0.01f));
        const f32 v8 = (std::max)(in.lambda * in.cameraFactor, 0.01f);
        const f32 u = Saturate((k - 20.0f) * 0.02f);
        const f32 d2 = d1 - ((1.0f - u * u) * 30.0f + 20.0f) * v8;
        const f32 s = Saturate((k - 1.0f) / 35.0f);
        const f32 t = Saturate((k - 1.0f) * -1.111111f);
        const f32 m = k > 1.0f ? (1.0f - s * s) * 0.85f + 0.15f : t * t * 4.0f + 1.0f;
        const f32 b = d2 <= 0.0f ? 0.0f : d2 / (m * 150.0f * v8);
        const f32 f = k >= 150.0f ? a : k <= 25.0f ? b : b + (a - b) * Saturate((k - 25.0f) * 0.008f);
        // `(u8)(i64)trunc(f)`: a far model wraps past 255.
        lod = static_cast<u32>(static_cast<u8>(static_cast<i64>(std::trunc(f))));
    } else if (in.distance - kLodOffset > 0.0f) {
        const f32 f = (in.distance - kLodOffset) / (in.cameraFactor * kLodDist * (std::max)(sigma, 0.01f));
        lod = static_cast<u32>((std::min)(static_cast<i32>(f), 7));
    }
    return (std::min)(lod, 7u);
}

u32 M2BoneTierMask(const ::whiteout::m2::Model& model, u32 lod) {
    if (lod == 0)
        return 0;
    u32 shift = lod - 1;
    if (model.lodProfile) {
        const auto& tiers = model.lodProfile->particleBoneLod;
        shift = tiers[(std::min)(lod, 3u)];
    }
    return shift < 16 ? 0x10000u << shift : 0u;
}

} // namespace whiteout::flakes::renderer::profiles::wow

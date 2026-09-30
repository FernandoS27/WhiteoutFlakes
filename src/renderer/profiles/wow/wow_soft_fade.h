#pragma once

// World of Warcraft 12.1's soft fade against the scene depth copy
// (M2_FLAGS_RE.md §3.9a, §3.9b): the CPU twin of what particle_multitex.slang,
// refraction_mask.slang and m2_combiners.slang compute per pixel.

#include "whiteout/flakes/types.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief The view-angle weight between the particle fade's two curves: 0 while
///        the camera looks no more than 45° below the horizon, 1 from 75°.
///        @p forwardZ is the view axis's world z.
inline f32 WowSoftViewWeight(f32 forwardZ) {
    return std::clamp((-forwardZ - 0.70710677f) * 3.8637033f, 0.0f, 1.0f);
}

/// @brief A soft particle's alpha multiplier, `f` being
///        `saturate((sceneDepth - depth) * p.w)`.
inline f32 WowSoftParticleFade(f32 f, f32 weight) {
    const f32 lo = std::pow(f, 1.2f);
    return lo + weight * (std::pow(f, 0.7f) - lo);
}

/// @brief The far clip 12.1's particle camera fade divides by: the world's
///        `farclip`, 1000 yards by default and never less.
inline constexpr f32 kWowParticleFarClip = 1000.0f;

/// @brief 12.1's particle camera fade (`cb0[6]` in `particle_mod` and the
///        three-texture program): out over the far clip's last fifth, and in
///        toward the camera from 16.5 yards as `(z / 16.5)^0.6`. @p depth is in
///        yards; an @p invFarClip of 0 switches it off.
inline f32 WowParticleCameraFade(f32 depth, f32 invFarClip) {
    if (!(invFarClip > 0.0f))
        return 1.0f;
    const f32 far = std::clamp(5.0f - 5.0f * depth * invFarClip, 0.0f, 1.0f);
    const f32 near = std::clamp(depth * 0.0606060624f, 0.0f, 1.0f);
    return far * std::exp2(0.6f * std::log2(near));
}

/// @brief Material 0x1000's alpha multiplier on geometry, from its DBOC entry.
inline f32 WowSoftEdgeFade(f32 sceneDepth, f32 depth, f32 scale, f32 exponent) {
    const f32 f = std::clamp((sceneDepth - depth) * scale, 0.0f, 1.0f);
    return std::exp2(exponent * std::log2(f));
}

} // namespace whiteout::flakes::renderer::profiles::wow

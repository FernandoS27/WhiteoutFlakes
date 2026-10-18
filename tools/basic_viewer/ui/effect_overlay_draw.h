#pragma once

// ============================================================================
// What the Effects overlay's files draw with: its palette and its two line
// helpers, shared by `effect_overlay.cpp` and its StarCraft II arms
// (`effect_overlay_sc2.cpp`). Internal to the overlay.
// ============================================================================

#include "renderer/scene_overlay.h"
#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::effect_draw {

inline constexpr f32 kPi = 3.14159265358979323846f;
inline constexpr f32 kDegrees = 180.0f / kPi;
inline const Vector4f kShape{240.0f / 255.0f, 150.0f / 255.0f, 70.0f / 255.0f, 1.0f};
inline const Vector4f kFaint{240.0f / 255.0f, 150.0f / 255.0f, 70.0f / 255.0f, 0.45f};
/// The sphere a spread is read against: dim, since the overlay draws opaque.
inline const Vector4f kGuide{0.34f, 0.36f, 0.42f, 1.0f};

inline void Polyline(renderer::SceneOverlay& overlay, const std::vector<Vector3f>& points, const Vector4f& colour) {
    for (usize i = 1; i < points.size(); ++i)
        overlay.AddLine(points[i - 1], points[i], colour);
}

inline void Dashed(renderer::SceneOverlay& overlay, const Vector3f& a, const Vector3f& b, const Vector4f& colour) {
    constexpr int kDashes = 12;
    for (int i = 0; i < kDashes; i += 2)
        overlay.AddLine(a + (b - a) * (static_cast<f32>(i) / kDashes), a + (b - a) * (static_cast<f32>(i + 1) / kDashes),
                        colour);
}

} // namespace whiteout::flakes::effect_draw

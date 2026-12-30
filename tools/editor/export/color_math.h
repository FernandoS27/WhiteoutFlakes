#pragma once

// ============================================================================
// The colour arithmetic the bakes share: the sRGB transfer both ways, Rec. 709
// luminance, CIELAB, and the clamp-and-quantise back to a byte.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::color {

inline f32 SrgbToLinear(f32 v) {
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

/// Clamped to [0, 1] first: a bake's arithmetic overshoots.
inline f32 LinearToSrgb(f32 v) {
    v = std::clamp(v, 0.0f, 1.0f);
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}

/// How steeply the linear light an effect has to add rises with the value its
/// own game adds to the screen, for both to show alike over the scenes an
/// effect is seen on: fitted for StarCraft II's (SC2_CORN_EXPORT_DESIGN.md
/// §7.3), and World of Warcraft adds the same way.
inline constexpr f32 kAddedLightPower = 1.4f;

inline f32 Rec709Luminance(f32 r, f32 g, f32 b) {
    return 0.2126f * r + 0.7152f * g + 0.0722f * b;
}
inline f32 Luminance(const Vector3f& c) {
    return Rec709Luminance(c.x, c.y, c.z);
}
inline f32 Peak(const Vector3f& c) {
    return std::max({c.x, c.y, c.z});
}

/// CIELAB (D65) of a linear colour: where distances are what an eye sees.
inline Vector3f LinearToLab(const Vector3f& c) {
    const auto f = [](f32 t) { return t > 0.008856f ? std::cbrt(t) : 7.787f * t + 16.0f / 116.0f; };
    const f32 x = f((0.4124f * c.x + 0.3576f * c.y + 0.1805f * c.z) / 0.95047f);
    const f32 y = f(Luminance(c));
    const f32 z = f((0.0193f * c.x + 0.1192f * c.y + 0.9505f * c.z) / 1.08883f);
    return {116.0f * y - 16.0f, 500.0f * (x - y), 200.0f * (y - z)};
}

/// [0, 1] to a byte, rounded; out-of-range values clamp.
inline u8 UnitToByte(f32 v) {
    return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

} // namespace whiteout::flakes::color

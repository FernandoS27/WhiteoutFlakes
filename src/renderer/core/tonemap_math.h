#pragma once

// The display side of the HD frame, device-free: the ACES filmic curve the
// tonemap pass applies (Narkowicz's fit, x(2.51x + .03) / (x(2.43x + .59) + .14)
// on colour times exposure), inverted, and the sRGB transfer it ends in. For a
// host colour that has to come OUT of the tonemap as itself: the HDR clear
// behind a user's background colour, and the mesh overlay's marks in HD.

#include "whiteout/flakes/types.h"

#include <cmath>

namespace whiteout::flakes::renderer::core {

inline f32 SrgbToLinear(f32 f) {
    return (f <= 0.04045f) ? (f / 12.92f) : std::pow((f + 0.055f) / 1.055f, 2.4f);
}

// The curve itself, on a value already multiplied by exposure.
inline f32 AcesFilmic(f32 x) {
    return (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f);
}

// The scene value the curve maps onto `y`, before exposure. The curve never
// reaches 1, so a white target is taken at 0.9999.
inline f32 AcesFilmicInverse(f32 y) {
    if (y <= 0.0f)
        return 0.0f;
    if (y >= 1.0f)
        y = 0.9999f;
    const f32 A = 2.43f * y - 2.51f;
    const f32 B = 0.59f * y - 0.03f;
    const f32 C = 0.14f * y;
    if (std::abs(A) < 1e-6f) {
        return (std::abs(B) > 1e-6f) ? -C / B : 0.0f;
    }
    const f32 disc = B * B - 4.0f * A * C;
    if (disc < 0.0f)
        return 0.0f;
    const f32 r = std::sqrt(disc);
    const f32 x = (-B - r) / (2.0f * A);
    return x > 0.0f ? x : 0.0f;
}

// The linear scene value that tonemaps, at `exposure`, onto display value `d`.
inline f32 HdrForDisplay(f32 d, f32 exposure) {
    const f32 invExp = (exposure > 1e-6f) ? 1.0f / exposure : 1.0f;
    return AcesFilmicInverse(SrgbToLinear(d)) * invExp;
}

// A display colour as the linear scene colour that tonemaps, at `exposure`,
// back onto its hue: for a line or a mark drawn INTO the HDR scene. The curve
// only approaches 1, so a display channel of 1 needs a scene value near 7,
// which dominates every blended fringe pixel and blooms. The colour is scaled
// down, in linear, until its brightest channel needs a scene value of 1: under
// the bloom's cutoff, and the same hue.
inline void HdrSceneColorFor(f32 rgb[3], f32 exposure) {
    const f32 peak = AcesFilmic(exposure);
    f32 linear[3];
    f32 brightest = 0.0f;
    for (i32 k = 0; k < 3; ++k) {
        linear[k] = SrgbToLinear(rgb[k]);
        brightest = brightest > linear[k] ? brightest : linear[k];
    }
    const f32 scale = brightest > peak ? peak / brightest : 1.0f;
    for (i32 k = 0; k < 3; ++k)
        rgb[k] = AcesFilmicInverse(linear[k] * scale) / exposure;
}

} // namespace whiteout::flakes::renderer::core

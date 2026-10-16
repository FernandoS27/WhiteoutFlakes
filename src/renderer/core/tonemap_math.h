#pragma once

// The display side of the HD frame, device-free: the ACES filmic curve the
// tonemap pass applies (Narkowicz's fit, x(2.51x + .03) / (x(2.43x + .59) + .14)
// on colour times exposure), inverted, and the sRGB transfer it ends in. For a
// host colour that has to come OUT of the tonemap as itself: the HDR clear
// behind a user's background colour, and the mesh overlay's marks in HD.
//
// And StarCraft II's (sc2_tonemap.slang): pstonemap.fx's five operators on the
// luminance, in the game's gamma space, then colour × mapped / source. Being on
// luminance, its inverse is exact for any colour: d · T⁻¹(L_d) / L_d.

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

// ---- StarCraft II ----------------------------------------------------------

inline constexpr f32 kSc2LumR = 0.35f, kSc2LumG = 0.5f, kSc2LumB = 0.125f;
inline constexpr f32 kSc2Gamma = 2.2f;

// pstonemap.fx Tonemap() on a gamma-space luminance, with p_fContrast 1.
inline f32 Sc2Tonemap(f32 L, u8 op, f32 exposure, f32 whitePoint) {
    switch (op) {
    case 0: {
        const f32 t = L * exposure;
        const f32 w2 = whitePoint * whitePoint > 1e-6f ? whitePoint * whitePoint : 1e-6f;
        return t * (1.0f + t / w2) / (1.0f + t);
    }
    case 1:
        return 1.0f - std::exp(-exposure * L);
    case 2:
        return std::log(L + 1.0f) / std::log(exposure + 1.0f);
    case 3:
        return L;
    default: {
        const f32 x = std::pow(L, kSc2Gamma) * exposure;
        return (x * (12.3f * x + 0.5f)) / (x * (12.3f * x + 4.0f) + 0.02f);
    }
    }
}

// The luminance Sc2Tonemap maps onto @p y. The exponential and Filmic curves
// only approach 1, so y is held under it.
inline f32 Sc2TonemapInverse(f32 y, u8 op, f32 exposure, f32 whitePoint) {
    if (y <= 0.0f)
        return 0.0f;
    if (op == 1 || op == 4)
        y = y < 0.9999f ? y : 0.9999f;
    switch (op) {
    case 0: {
        // t² / W² + t (1 − y) − y = 0.
        const f32 w2 = whitePoint * whitePoint > 1e-6f ? whitePoint * whitePoint : 1e-6f;
        const f32 b = 1.0f - y;
        const f32 t = (-b + std::sqrt(b * b + 4.0f * y / w2)) * 0.5f * w2;
        return t / exposure;
    }
    case 1:
        return -std::log(1.0f - y) / exposure;
    case 2:
        return std::exp(y * std::log(exposure + 1.0f)) - 1.0f;
    case 3:
        return y;
    default: {
        // 12.3 (1 − y) x² + (0.5 − 4y) x − 0.02 y = 0, its positive root.
        const f32 a = 12.3f * (1.0f - y);
        const f32 b = 0.5f - 4.0f * y;
        const f32 x = (-b + std::sqrt(b * b + 0.08f * a * y)) / (2.0f * a);
        return std::pow(x / exposure, 1.0f / kSc2Gamma);
    }
    }
}

// The curve a frame's tonemap applies: the HD frame's ACES at an exposure, or
// StarCraft II's operator at its rig's constants.
struct DisplayCurve {
    enum class Kind : u8 { Aces, Sc2 };
    Kind kind = Kind::Aces;
    f32 exposure = 1.0f;
    u8 sc2Operator = 1;
    f32 sc2WhitePoint = 1.0f;
    /// The scene holds linear light, raised to 1/2.2 before the operator. The
    /// game's, and so the Sc2 profile's, is gamma-space light (false).
    bool sc2SceneLinear = false;

    static DisplayCurve Aces(f32 exposure) {
        DisplayCurve c;
        c.exposure = exposure;
        return c;
    }
};

namespace detail {
// The gamma-space colour Sc2's tonemap maps onto display colour @p d, as the
// scene holds it.
inline void Sc2SceneFor(const DisplayCurve& c, const f32 d[3], f32 out[3]) {
    const f32 L = kSc2LumR * d[0] + kSc2LumG * d[1] + kSc2LumB * d[2];
    const f32 k = L > 1e-6f ? Sc2TonemapInverse(L, c.sc2Operator, c.exposure, c.sc2WhitePoint) / L : 0.0f;
    for (i32 i = 0; i < 3; ++i) {
        const f32 g = d[i] * k;
        out[i] = c.sc2SceneLinear ? std::pow(g, kSc2Gamma) : g;
    }
}
} // namespace detail

// The scene colour that tonemaps exactly onto display colour @p rgb: the HDR
// clear behind a background colour.
inline void HdrClearColorFor(const DisplayCurve& c, f32 rgb[3]) {
    if (c.kind == DisplayCurve::Kind::Aces) {
        for (i32 k = 0; k < 3; ++k)
            rgb[k] = HdrForDisplay(rgb[k], c.exposure);
        return;
    }
    const f32 d[3] = {rgb[0], rgb[1], rgb[2]};
    detail::Sc2SceneFor(c, d, rgb);
}

// HdrSceneColorFor through @p c: a mark's colour, dimmed (same hue) until no
// channel needs a scene value past 1.
inline void HdrMarkColorFor(const DisplayCurve& c, f32 rgb[3]) {
    if (c.kind == DisplayCurve::Kind::Aces) {
        HdrSceneColorFor(rgb, c.exposure);
        return;
    }
    const f32 d[3] = {rgb[0], rgb[1], rgb[2]};
    auto brightest = [&](f32 s) {
        const f32 ds[3] = {d[0] * s, d[1] * s, d[2] * s};
        f32 out[3];
        detail::Sc2SceneFor(c, ds, out);
        return out[0] > out[1] ? (out[0] > out[2] ? out[0] : out[2]) : (out[1] > out[2] ? out[1] : out[2]);
    };
    f32 scale = 1.0f;
    if (brightest(1.0f) > 1.0f) {
        f32 lo = 0.0f, hi = 1.0f;
        for (i32 i = 0; i < 24; ++i) {
            const f32 mid = 0.5f * (lo + hi);
            (brightest(mid) > 1.0f ? hi : lo) = mid;
        }
        scale = lo;
    }
    const f32 ds[3] = {d[0] * scale, d[1] * scale, d[2] * scale};
    detail::Sc2SceneFor(c, ds, rgb);
}

} // namespace whiteout::flakes::renderer::core

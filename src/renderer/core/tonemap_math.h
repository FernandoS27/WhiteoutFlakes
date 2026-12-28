#pragma once

// The display side of the HD frame, device-free: the ACES filmic curve the
// tonemap pass applies (Narkowicz's fit, x(2.51x + .03) / (x(2.43x + .59) + .14)
// on colour times exposure), inverted, and the sRGB transfer it ends in. For a
// host colour that has to come OUT of the tonemap as itself: the HDR clear
// behind a user's background colour, and the mesh overlay's marks in HD.
//
// And StarCraft II's (sc2_tonemap.slang): pstonemap.fx's five operators on the
// luminance, in the game's gamma space, then colour × mapped / source, then the
// light's colour map (core/sc2_display.h). On luminance the curve's inverse is
// exact for any colour; the map's is a search.

#include "core/d4_display.h"
#include "core/sc2_display.h"
#include "whiteout/flakes/types.h"

#include <algorithm>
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
/// The luminance past which every operator but Reinhard turns a colour to its
/// grey (hdr.fx's b_iWhiteShift), by how far past it lies.
inline constexpr f32 kSc2WhiteShift = 1.5f;

// pstonemap.fx Tonemap() on a gamma-space luminance. Filmic takes no contrast.
inline f32 Sc2Tonemap(f32 L, u8 op, f32 exposure, f32 whitePoint, f32 contrast = 1.0f) {
    if (op < 4 && contrast != 1.0f)
        L = std::pow(L, contrast);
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
inline f32 Sc2TonemapInverse(f32 y, u8 op, f32 exposure, f32 whitePoint, f32 contrast = 1.0f) {
    if (y <= 0.0f)
        return 0.0f;
    if (op < 4 && contrast != 1.0f && contrast > 0.0f)
        return std::pow(Sc2TonemapInverse(y, op, exposure, whitePoint), 1.0f / contrast);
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

// ---- Diablo II Resurrected ------------------------------------------------

namespace detail {
inline f32 D2rPqEncode(f32 y) {
    const f32 p = std::pow(std::abs(y), 0.159302f);
    return std::pow((p * 18.851562f + 0.835938f) / (p * 18.6875f + 1.0f), 78.84375f);
}
inline f32 D2rPqDecode(f32 e) {
    const f32 p = std::pow(std::abs(e), 0.012683f);
    const f32 n = p - 0.835938f;
    return std::pow((n > 0.0f ? n : 0.0f) / (18.851562f - p * 18.6875f), 6.277395f);
}
inline f32 D2rShoulder(f32 i) {
    if (i >= 1.0f)
        return 0.602558f;
    if (i <= 0.0f)
        return 0.000001f;
    const f32 t = (i - 0.403838f) * 1.677395f;
    const f32 t2 = t * t, t3 = t2 * t;
    f32 e = i >= 0.403838f ? (2.0f * t3 - 3.0f * t2 + 1.0f) * 0.403838f + (t3 - 2.0f * t2 + t) * 0.596162f +
                                 (3.0f * t2 - 2.0f * t3) * 0.602558f
                           : i;
    const f32 k = (1.0f - e) * (1.0f - e);
    return e + k * k * 0.000001f;
}
inline void Mul3(const f32 m[9], const f32 v[3], f32 out[3]) {
    for (i32 r = 0; r < 3; ++r)
        out[r] = m[r * 3] * v[0] + m[r * 3 + 1] * v[1] + m[r * 3 + 2] * v[2];
}
} // namespace detail

// d2r_tonemap.slang's D2rDisplay on the CPU: linear Rec.709 scene in, linear
// display colour out (before sRGB), clamped to [0, 1].
inline void D2rDisplay(const f32 in[3], f32 out[3]) {
    static constexpr f32 kToAp1[9] = {0.613191f, 0.339512f, 0.047366f, 0.070207f, 0.916336f,
                                      0.013450f, 0.020619f, 0.109567f, 0.869607f};
    static constexpr f32 kWide[9] = {1.370413f, -0.329291f, -0.063683f, -0.083434f, 1.097091f,
                                     -0.010862f, -0.025793f, -0.098626f, 1.203694f};
    static constexpr f32 kAp1To2020[9] = {1.025799f, -0.020053f, -0.005771f, -0.002235f, 1.004583f,
                                          -0.002352f, -0.005014f, -0.025293f, 1.030440f};
    static constexpr f32 kToLms[9] = {0.412109f, 0.523926f, 0.063965f, 0.166748f, 0.720459f,
                                      0.112793f, 0.024170f, 0.075439f, 0.900391f};
    static constexpr f32 kFromLms[9] = {3.436610f, -2.506450f, 0.069845f, -0.791330f, 1.983600f,
                                        -0.192271f, -0.025950f, -0.098914f, 1.124860f};
    static constexpr f32 kTo709[9] = {1.660532f, -0.587643f, -0.072840f, -0.124554f, 1.132903f,
                                      -0.008348f, -0.018151f, -0.100579f, 1.118581f};
    f32 ap1[3], wide[3], c[3], c2020[3], lms[3], p[3];
    detail::Mul3(kToAp1, in, ap1);
    const f32 y = ap1[0] * 0.272229f + ap1[1] * 0.674082f + ap1[2] * 0.053690f;
    const f32 inv = 1.0f / (y > 0.00001f ? y : 0.00001f);
    f32 dd = 0.0f;
    for (i32 k = 0; k < 3; ++k)
        dd += (ap1[k] * inv - 1.0f) * (ap1[k] * inv - 1.0f);
    const f32 w = (1.0f - std::exp2(-4.0f * y * y)) * (1.0f - std::exp2(-4.0f * dd));
    detail::Mul3(kWide, ap1, wide);
    for (i32 k = 0; k < 3; ++k)
        c[k] = ap1[k] + w * (wide[k] - ap1[k]);
    detail::Mul3(kAp1To2020, c, c2020);
    detail::Mul3(kToLms, c2020, lms);
    for (i32 k = 0; k < 3; ++k)
        p[k] = detail::D2rPqEncode(lms[k] * 0.008f);
    const f32 i = 0.5f * (p[0] + p[1]);
    const f32 e = detail::D2rShoulder(i);
    const f32 r = std::min(i / e, e / i);
    const f32 s = r * r * r * r * std::abs(r);
    const f32 ct = s * (1.613770f * p[0] - 3.323486f * p[1] + 1.709717f * p[2]);
    const f32 cp = s * (4.378174f * p[0] - 4.245605f * p[1] - 0.132568f * p[2]);
    const f32 q[3] = {e + 0.008609f * ct + 0.111030f * cp, e - 0.008609f * ct - 0.111030f * cp,
                      e + 0.560031f * ct - 0.320627f * cp};
    f32 l[3], back[3];
    for (i32 k = 0; k < 3; ++k)
        l[k] = detail::D2rPqDecode(q[k]) * 125.0f;
    detail::Mul3(kFromLms, l, back);
    detail::Mul3(kTo709, back, out);
    for (i32 k = 0; k < 3; ++k)
        out[k] = out[k] < 0.0f ? 0.0f : (out[k] > 1.0f ? 1.0f : out[k]);
}

// The scene colour D2rDisplay maps onto display colour @p d (linear). The
// transform is close to the identity below its knee, so a few corrections from
// the display colour itself converge; past white (1) nothing maps, and the
// colour is held under it.
inline void D2rDisplayInverse(const f32 d[3], f32 out[3]) {
    f32 target[3];
    for (i32 k = 0; k < 3; ++k) {
        target[k] = d[k] < 0.0f ? 0.0f : (d[k] > 0.995f ? 0.995f : d[k]);
        out[k] = target[k];
    }
    for (i32 it = 0; it < 24; ++it) {
        f32 got[3];
        D2rDisplay(out, got);
        for (i32 k = 0; k < 3; ++k) {
            out[k] += target[k] - got[k];
            out[k] = out[k] < 0.0f ? 0.0f : out[k];
        }
    }
}

// Hable's filmic curve scaled so that `white` maps onto 1, then a gamma of 2.2
// and `power` over that: ow_tonemap.slang's, one channel at a time.
struct FilmicCurve {
    f32 a = 0.1f, b = 0.3f, c = 0.1f, d = 0.3f, e = 0.01f, f = 0.3f;
    f32 white = 2.5f;
    f32 power = 1.0f;

    f32 Raw(f32 x) const {
        return (x * (a * x + c * b) + d * e) / (x * (a * x + b) + d * f) - e / f;
    }
    /// @brief sRGB display colour of an exposed scene value.
    f32 Display(f32 x) const {
        const f32 mapped = std::clamp(Raw(std::max(x, 0.0f)) / Raw(white), 0.0f, 1.0f);
        return std::pow(mapped, power / 2.2f);
    }
    /// @brief The scene value Display maps onto @p shown.
    f32 Scene(f32 shown) const {
        const f32 y = std::pow(std::clamp(shown, 0.0f, 1.0f), 2.2f / power) * Raw(white) + e / f;
        // y = (a x² + c b x + d e) / (a x² + b x + d f), solved for x.
        const f32 qa = a * (y - 1.0f), qb = b * (y - c), qc = d * (f * y - e);
        if (std::abs(qa) < 1e-9f)
            return std::abs(qb) < 1e-9f ? 0.0f : std::max(-qc / qb, 0.0f);
        const f32 root = std::sqrt(std::max(qb * qb - 4.0f * qa * qc, 0.0f));
        return std::max((-qb - root) / (2.0f * qa), 0.0f);
    }
};

// The curve a frame's tonemap applies: the HD frame's ACES at an exposure,
// StarCraft II's operator at its rig's constants, or Diablo II Resurrected's
// or Diablo IV's display transform at an exposure (core/d4_display.h),
// Overwatch's filmic curve at an exposure, or Warcraft III's none at one.
struct DisplayCurve {
    enum class Kind : u8 { Aces, Sc2, D2r, D4, Ow, Linear };
    Kind kind = Kind::Aces;
    f32 exposure = 1.0f;
    u8 sc2Operator = 1;
    f32 sc2WhitePoint = 1.0f;
    f32 sc2Contrast = 1.0f;
    /// The light's colour map, which the pipeline keeps; null for none.
    const Sc2GradeTable* sc2Grade = nullptr;
    /// The scene holds linear light, raised to 1/2.2 before the operator. The
    /// game's, and so the Sc2 profile's, is gamma-space light (false).
    bool sc2SceneLinear = false;
    FilmicCurve filmic; ///< Overwatch's.
    /// Diablo IV's: its weather's white level, and its display table while it
    /// grades; null is D4Clut.
    f32 d4WhiteLevel = kD4WhiteLevel;
    const std::vector<u16>* d4Clut = nullptr;

    static DisplayCurve Aces(f32 exposure) {
        DisplayCurve c;
        c.exposure = exposure;
        return c;
    }
};

namespace detail {
inline f32 SrgbEncode(f32 f) {
    return f <= 0.0031308f ? 12.92f * f : 1.055f * std::pow(f, 1.0f / 2.4f) - 0.055f;
}

// What goes into Sc2's colour map to come out as display colour @p d.
inline void Sc2Ungrade(const DisplayCurve& c, const f32 d[3], f32 out[3]) {
    if (c.sc2Grade)
        c.sc2Grade->Invert(d, out);
    else
        std::copy(d, d + 3, out);
}

// The gamma-space colour Sc2's tone curve maps onto @p p, as the scene holds it.
inline void Sc2SceneFor(const DisplayCurve& c, const f32 p[3], f32 out[3]) {
    const f32 mapped = kSc2LumR * p[0] + kSc2LumG * p[1] + kSc2LumB * p[2];
    if (mapped <= 1e-6f) {
        out[0] = out[1] = out[2] = 0.0f;
        return;
    }
    const auto source = [&](f32 y) {
        return Sc2TonemapInverse(y, c.sc2Operator, c.exposure, c.sc2WhitePoint, c.sc2Contrast);
    };
    // The grey a bright colour shifts to is a little darker than it, the
    // weights' sum being under 1, so the shift moves the luminance too.
    constexpr f32 kLost = 1.0f - (kSc2LumR + kSc2LumG + kSc2LumB);
    f32 L = source(mapped), shift = 0.0f;
    if (c.sc2Operator != 0 && L > kSc2WhiteShift) {
        for (i32 it = 0; it < 8; ++it) {
            shift = (L - kSc2WhiteShift) / L;
            L = source(mapped / (1.0f - kLost * shift));
        }
        shift = (L - kSc2WhiteShift) / L;
    }
    const f32 k = L * (1.0f - kLost * shift) / mapped;
    for (i32 i = 0; i < 3; ++i) {
        const f32 g = std::max((p[i] * k - shift * L) / (1.0f - shift), 0.0f);
        out[i] = c.sc2SceneLinear ? std::pow(g, kSc2Gamma) : g;
    }
}

// Through a display transform on exposed colour and its inverse: the scene
// colour for sRGB display colour @p rgb, dimmed first (same hue) under @p dim
// until no channel needs an exposed value past 1.
template <class Display, class Inverse>
inline void SceneThroughDisplay(const Display& display, const Inverse& inverse, f32 exposure, bool dim,
                                f32 rgb[3]) {
    f32 lin[3] = {SrgbToLinear(rgb[0]), SrgbToLinear(rgb[1]), SrgbToLinear(rgb[2])};
    if (dim) {
        f32 peak[3];
        const f32 one[3] = {1.0f, 1.0f, 1.0f};
        display(one, peak);
        const f32 brightest = std::max({lin[0], lin[1], lin[2]});
        const f32 scale = brightest > peak[0] ? peak[0] / brightest : 1.0f;
        for (i32 k = 0; k < 3; ++k)
            lin[k] *= scale;
    }
    inverse(lin, rgb);
    const f32 inv = exposure > 1e-6f ? 1.0f / exposure : 1.0f;
    for (i32 k = 0; k < 3; ++k)
        rgb[k] *= inv;
}

// Where no curve bends the scene: the display colour in linear light over the
// exposure, dimmed as SceneThroughDisplay dims.
inline void LinearSceneFor(f32 exposure, bool dim, f32 rgb[3]) {
    f32 scale = 1.0f / std::max(exposure, 1e-6f);
    for (i32 k = 0; k < 3; ++k)
        rgb[k] = SrgbToLinear(rgb[k]);
    if (dim)
        scale = std::min(scale, 1.0f / std::max({rgb[0], rgb[1], rgb[2], 1e-6f}));
    for (i32 k = 0; k < 3; ++k)
        rgb[k] *= scale;
}

inline void D4SceneFor(const DisplayCurve& c, bool dim, f32 rgb[3]) {
    const std::span<const u16> table = c.d4Clut ? *c.d4Clut : D4Clut();
    SceneThroughDisplay([&](const f32 x[3], f32 out[3]) { D4Display(table, x, out, c.d4WhiteLevel); },
                        [&](const f32 d[3], f32 out[3]) { D4DisplayInverse(table, d, out, c.d4WhiteLevel); },
                        c.exposure, dim, rgb);
}
} // namespace detail

// The scene colour that tonemaps exactly onto display colour @p rgb: the HDR
// clear behind a background colour.
inline void HdrClearColorFor(const DisplayCurve& c, f32 rgb[3]) {
    if (c.kind == DisplayCurve::Kind::Linear) {
        detail::LinearSceneFor(c.exposure, false, rgb);
        return;
    }
    if (c.kind == DisplayCurve::Kind::Aces) {
        for (i32 k = 0; k < 3; ++k)
            rgb[k] = HdrForDisplay(rgb[k], c.exposure);
        return;
    }
    if (c.kind == DisplayCurve::Kind::D2r) {
        detail::SceneThroughDisplay(D2rDisplay, D2rDisplayInverse, c.exposure, false, rgb);
        return;
    }
    if (c.kind == DisplayCurve::Kind::D4) {
        detail::D4SceneFor(c, false, rgb);
        return;
    }
    if (c.kind == DisplayCurve::Kind::Ow) {
        for (i32 k = 0; k < 3; ++k)
            rgb[k] = c.filmic.Scene(rgb[k]) / std::max(c.exposure, 1e-6f);
        return;
    }
    f32 p[3];
    detail::Sc2Ungrade(c, rgb, p);
    detail::Sc2SceneFor(c, p, rgb);
}

// HdrSceneColorFor through @p c: a mark's colour, dimmed (same hue) until no
// channel needs a scene value past 1.
inline void HdrMarkColorFor(const DisplayCurve& c, f32 rgb[3]) {
    if (c.kind == DisplayCurve::Kind::Linear) {
        detail::LinearSceneFor(c.exposure, true, rgb);
        return;
    }
    if (c.kind == DisplayCurve::Kind::Aces) {
        HdrSceneColorFor(rgb, c.exposure);
        return;
    }
    if (c.kind == DisplayCurve::Kind::D2r) {
        detail::SceneThroughDisplay(D2rDisplay, D2rDisplayInverse, c.exposure, true, rgb);
        return;
    }
    if (c.kind == DisplayCurve::Kind::D4) {
        detail::D4SceneFor(c, true, rgb);
        return;
    }
    if (c.kind == DisplayCurve::Kind::Ow) {
        const f32 inv = 1.0f / std::max(c.exposure, 1e-6f);
        f32 lin[3], brightest = 0.0f;
        for (i32 k = 0; k < 3; ++k) {
            lin[k] = SrgbToLinear(rgb[k]);
            brightest = std::max(brightest, lin[k]);
        }
        const f32 peak = SrgbToLinear(c.filmic.Display(1.0f));
        const f32 scale = brightest > peak ? peak / brightest : 1.0f;
        for (i32 k = 0; k < 3; ++k)
            rgb[k] = c.filmic.Scene(detail::SrgbEncode(lin[k] * scale)) * inv;
        return;
    }
    f32 d[3];
    detail::Sc2Ungrade(c, rgb, d);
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

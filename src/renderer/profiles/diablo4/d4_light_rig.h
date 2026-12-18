#pragma once

// D4LightRig — the lights route A shades a Diablo IV model with (P3.5).
//
// `weather_default`'s sun and hero direct lights (design §3.8): the sun at
// azimuth 355°, altitude 50°, intensity 12; the hero lights at -59°, 47°,
// intensity 20 and at 0°, 0°, intensity 5 (the file sets no angles for the
// second; the descriptors' zeros [inferred]); unexposed, as the game's scene
// is (the tone map applies the exposure). The hero lights reach only the
// actors D4SurfaceTable::HeroLights names. Their colours are code defaults
// the files do not carry, so white. The placement is the viewer's: azimuth
// turns from the direction back toward the camera, about Z, as D2R's rig sits
// relative to the camera, because the side facing the viewer is the side that
// has to read. The ambient is a sky/ground hemisphere: its irradiance is
// linear in the normal's Z, so the game's L1 projection of it is the same.

#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::renderer::profiles::diablo4 {

struct D4LightRig {
    Vector3f sunDir{0.0f, 0.0f, 1.0f}; ///< Toward the light, world space, unit length.
    Vector3f sunColor{0.0f, 0.0f, 0.0f}; ///< Linear radiance, unexposed: sunTint × sunIntensity.
    /// The weather's split of it, which CBStatic 67 and 62 carry:
    /// `pathSunColor` (linear) and `pathSunIntensity`.
    Vector3f sunTint{0.0f, 0.0f, 0.0f};
    f32 sunIntensity = 0.0f;
    Vector3f heroDir{0.0f, 0.0f, 1.0f};
    Vector3f heroColor{0.0f, 0.0f, 0.0f};
    Vector3f hero2Dir{0.0f, 0.0f, 1.0f};
    Vector3f hero2Color{0.0f, 0.0f, 0.0f};
    Vector3f skyColor{0.0f, 0.0f, 0.0f};    ///< Ambient from +Z.
    Vector3f groundColor{0.0f, 0.0f, 0.0f}; ///< Ambient from -Z.
};

/// @brief The toward-light direction at @p azimuthDeg and @p altitudeDeg,
///        the azimuth turned about +Z from @p back (horizontal, unit length).
Vector3f D4LightDirection(const Vector3f& back, f32 azimuthDeg, f32 altitudeDeg);

/// @brief The rig for a camera at @p eye looking at @p target, Z up.
D4LightRig D4ViewerLightRig(const Vector3f& eye, const Vector3f& target);

/// The sun's shadow map (`gbuffer_light_dir_shadow_cascade` reads one cascade
/// at a time): an orthographic view along the sun, left-handed and
/// row-vector, depth 0..1.
struct D4KeyShadow {
    Matrix44f view = Matrix44f::identity();
    Matrix44f proj = Matrix44f::identity();
    f32 halfExtent = 0.0f; ///< World units.
    f32 texel = 0.0f;      ///< World units per texel.
};

/// @brief One cascade over a sphere at @p center of @p radius, lit from
///        @p sunDir (toward the light), @p resolution texels a side. The view
///        snaps to whole texels, so a still light does not crawl. The game's
///        cascade extents are not read: the map fits the models [inferred].
D4KeyShadow D4KeyShadowFrame(const Vector3f& center, f32 radius, const Vector3f& sunDir, i32 resolution);

inline constexpr i32 kD4SplitSumSize = 64;

/// @brief `ibl_splitsum_generate`'s 256^2 table (UE4's split sum over 1024
///        Hammersley samples, k = max(r^2, 0.001) / 2), read with the game's
///        linear clamp at 64 x 64 points: roughness across, sqrt(n.v) down,
///        which keeps a read within 0.005 of the game's in a constant buffer
///        every backend has room for. A in the low half, B in the high, x
///        fastest.
const std::vector<u32>& D4SplitSumTable();

/// @brief The table's (A, B) at @p roughness and @p nov, as d4_standard.slang
///        reads it.
void D4SplitSumRead(f32 roughness, f32 nov, f32 out[2]);

} // namespace whiteout::flakes::renderer::profiles::diablo4

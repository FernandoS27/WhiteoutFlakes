#pragma once

// D4LightRig — a weather's lights placed for the viewer's camera (design §3.8).
//
// The game looks at every place from one side, back toward azimuth 45°, and
// its weathers are lit for that. The viewer's camera turns, so the whole rig
// turns with it: each light, and the sky, keeps the angle to the picture that
// it has in the game, whichever side of a model is seen. Its colours are
// unexposed, as the game's scene is (the tone map applies the exposure).

#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <vector>

namespace whiteout::flakes::renderer::profiles::diablo4 {

struct D4SkyCube;
struct D4WeatherLight;

struct D4LightRig {
    struct Direct {
        Vector3f dir{0.0f, 0.0f, 1.0f}; ///< Toward the light, world space, unit length.
        Vector3f color{0.0f, 0.0f, 0.0f};
    };
    Vector3f sunDir{0.0f, 0.0f, 1.0f}; ///< Toward the light, world space, unit length.
    Vector3f sunColor{0.0f, 0.0f, 0.0f}; ///< Linear radiance, unexposed: sunTint × sunIntensity.
    /// The weather's split of it, which CBStatic 67 and 62 carry:
    /// `pathSunColor` (linear) and `pathSunIntensity`.
    Vector3f sunTint{0.0f, 0.0f, 0.0f};
    f32 sunIntensity = 0.0f;
    f32 timeOfDay = 0.0f; ///< D4WeatherLight's.
    /// The direct lights that reach only the heroes, and only the monsters
    /// (D4SurfaceTable::ActorStencil).
    std::array<Direct, 2> hero, monster;
    /// The sky's light on a normal, turned and scaled (D4SkyCube::sh).
    std::array<Vector4f, 3> ambient{};
    /// The sky's cube, which the ambient's specular reads: the world's
    /// direction turned by -skyTurn about +Z, times skyScale.
    std::shared_ptr<const D4SkyCube> sky;
    f32 skyTurn = 0.0f;
    Vector3f skyScale{0.0f, 0.0f, 0.0f};
};

/// @brief The toward-light direction at @p azimuthDeg and @p altitudeDeg,
///        the azimuth turned about +Z from @p back (horizontal, unit length).
Vector3f D4LightDirection(const Vector3f& back, f32 azimuthDeg, f32 altitudeDeg);

/// @brief @p weather's rig for a camera at @p eye looking at @p target, Z up.
D4LightRig D4ViewerLightRig(const Vector3f& eye, const Vector3f& target, const D4WeatherLight& weather);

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

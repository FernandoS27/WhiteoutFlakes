#pragma once

// D4SkyCube — the light a Diablo IV weather's sky gives, as the game's ambient
// programs read it: a radiance cube blurred by roughness down its mips, and
// the first two bands of its spherical harmonics (CBCommon 45..47).
//
// A weather that names a `snoSkylightTex` lights with that picture. The others
// light with what the game captures around the player, its sky and its ground;
// a viewer has no ground, so D4ScatteredSky draws the game's own sky program
// over a grey one.
//
// Both are in the game's world axes; D4ViewerLightRig turns them to the camera.

#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer::profiles::diablo4 {

struct D4SkyCube {
    /// The programs read roughness r at mip 7r (kCubeRoughestMip).
    static constexpr i32 kSize = 128;
    static constexpr i32 kMips = 8;
    /// RGBA halves: D3D's faces +X, -X, +Y, -Y, +Z, -Z, each its whole mip
    /// chain before the next one's.
    std::vector<u16> texels;
    /// Red, green and blue's (L0, L1y, L1z, L1x) in the signs `ibl_env_sh`
    /// takes: irradiance = (0.886228, -1.02333 n.y, 1.02333 n.z, -1.02333 n.x) · row.
    std::array<Vector4f, 3> sh{};
};

/// @brief The cube of @p faces: @p size² RGB texels a face, the faces in
///        D4SkyCube's order. Null when @p faces is short.
std::shared_ptr<const D4SkyCube> D4MakeSkyCube(std::span<const Vector3f> faces, i32 size);

/// @brief The sky under a white sun of intensity 1 in direction @p toSun, by
///        `sky::scatter` (d4_shaders nodes/sky/atmosphere.slang) under the
///        constants FillD4GameStatic writes, over a ground of 0.18 grey that
///        sun and sky light [my call: the game's is the zone's terrain].
///        A sun of any colour and strength scales it.
std::shared_ptr<const D4SkyCube> D4ScatteredSky(const Vector3f& toSun);

/// @brief @p sh turned by @p angle about +Z and scaled per channel by @p scale.
std::array<Vector4f, 3> D4TurnedSh(const std::array<Vector4f, 3>& sh, f32 angle, const Vector3f& scale);

} // namespace whiteout::flakes::renderer::profiles::diablo4

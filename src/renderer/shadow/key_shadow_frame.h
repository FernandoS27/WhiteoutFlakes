#pragma once

// The view of a key light's shadow map over a sphere: orthographic along the
// light, left-handed and row-vector, depth 0..1.

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer {

struct KeyShadowFrame {
    Matrix44f view = Matrix44f::identity();
    Matrix44f proj = Matrix44f::identity();
    f32 halfExtent = 0.0f; ///< World units.
    f32 texel = 0.0f;      ///< World units per texel.
};

/// @brief The map over a sphere at @p center of @p radius, lit from @p keyDir
///        (toward the light), @p resolution texels a side and none finer than
///        @p minTexel: a game fits its map to the whole view, so a lone model
///        is not drawn sharper than it would stand in the game. The view snaps
///        to whole texels, so a still light does not crawl.
KeyShadowFrame FitKeyShadow(const Vector3f& center, f32 radius, const Vector3f& keyDir,
                            i32 resolution, f32 minTexel);

} // namespace whiteout::flakes::renderer

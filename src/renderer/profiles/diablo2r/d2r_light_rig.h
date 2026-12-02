#pragma once

// D2rLightRig — the lights the plain PBR shades a Diablo II Resurrected model
// with: a key, a fill, a back light and a sky/ground ambient.
//
// The powers and colours are the game's daylight (`env/vis/1_default_day.json`)
// for a monster (light mask 19): `global_key_light`, `monster_fill_light` and
// `monster_back_light`, exposed at the file's exposureValue. The placement is
// the viewer's: relative to the camera, as UnlitShading's key is, because the
// side facing the viewer is the side that has to read. D2R's light grid,
// atmosphere and skin and hair tables are not modelled; the hemisphere stands
// for the grid's ambient.

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::profiles::diablo2r {

struct D2rLightRig {
    Vector3f keyDir{0.0f, 0.0f, 1.0f}; ///< Toward the light, world space, unit length.
    Vector3f keyColor{1.0f, 1.0f, 1.0f}; ///< Linear radiance.
    Vector3f fillDir{0.0f, 0.0f, 1.0f};
    Vector3f fillColor{0.0f, 0.0f, 0.0f};
    Vector3f backDir{0.0f, 0.0f, 1.0f};
    Vector3f backColor{0.0f, 0.0f, 0.0f};
    Vector3f skyColor{0.0f, 0.0f, 0.0f};    ///< Ambient from +Z.
    Vector3f groundColor{0.0f, 0.0f, 0.0f}; ///< Ambient from -Z.
};

/// @brief The rig for a camera at @p eye looking at @p target, Z up: the key
///        above and to the left of the view, the fill low on the right, the
///        back light behind the model and above it.
D2rLightRig D2rViewerLightRig(const Vector3f& eye, const Vector3f& target);

/// The key light's shadow map (`global_key_light`, the one shadow caster of
/// the vis file): an orthographic view along the key, left-handed and
/// row-vector, depth 0..1.
struct D2rKeyShadow {
    Matrix44f view = Matrix44f::identity();
    Matrix44f proj = Matrix44f::identity();
    f32 halfExtent = 0.0f; ///< World units.
    f32 texel = 0.0f;      ///< World units per texel.
};

/// @brief The map over a sphere at @p center of @p radius, lit from @p keyDir
///        (toward the light), @p resolution texels a side and none finer than
///        @p minTexel: the game fits its map to the whole view, so a lone
///        model is not drawn sharper than it would stand in the game. The
///        view snaps to whole texels, so a still light does not crawl.
D2rKeyShadow D2rKeyShadowFrame(const Vector3f& center, f32 radius, const Vector3f& keyDir, i32 resolution,
                               f32 minTexel);

} // namespace whiteout::flakes::renderer::profiles::diablo2r

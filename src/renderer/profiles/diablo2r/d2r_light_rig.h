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

} // namespace whiteout::flakes::renderer::profiles::diablo2r

#pragma once

// D2rLightRig — the lights the plain PBR shades a Diablo II Resurrected model
// with: a key, a fill and a sky/ground ambient.
//
// Not the game's. D2R lights a model from a light grid, an atmosphere and
// precomputed skin and hair tables (D2R_MODELS_PLAN.md §6, Q1), none of which a
// model viewer has. So the rig is an inspection rig: placed relative to the
// camera, as UnlitShading's key is, because the side facing the viewer is the
// side that has to read, and a fixed world light leaves it dark from half the
// orbit. Milestone 2 keeps this interface and changes what fills it.

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::profiles::diablo2r {

struct D2rLightRig {
    Vector3f keyDir{0.0f, 0.0f, 1.0f}; ///< Toward the light, world space, unit length.
    Vector3f keyColor{1.0f, 1.0f, 1.0f}; ///< Linear radiance.
    Vector3f fillDir{0.0f, 0.0f, 1.0f};
    Vector3f fillColor{0.0f, 0.0f, 0.0f};
    Vector3f skyColor{0.0f, 0.0f, 0.0f};    ///< Ambient from +Z.
    Vector3f groundColor{0.0f, 0.0f, 0.0f}; ///< Ambient from -Z.
};

/// @brief The rig for a camera at @p eye looking at @p target, Z up: the key
///        above and to the left of the view, the fill low on the right.
D2rLightRig D2rViewerLightRig(const Vector3f& eye, const Vector3f& target);

} // namespace whiteout::flakes::renderer::profiles::diablo2r

#pragma once

// ============================================================================
// How StarCraft II's full-screen passes (the shadow and AO mask, the local
// lights, the mirror's blur) put a pixel back in the left-handed view space
// from its linear depth: xy = ndc * (x, y) * (reach > 0 ? reach : depth).
//
// A perspective view is as wide as the pixel is deep. An orthographic one is as
// wide everywhere, so it is measured at one depth, its reach, whatever that is.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::sc2 {

struct Sc2Unproject {
    f32 x = 1.0f;     ///< Half the view's width at depth 1.
    f32 y = 1.0f;     ///< Half its height there.
    f32 reach = 0.0f; ///< 0 for a perspective view.
};

/// @p reach is the depth to measure an orthographic @p proj at: 1 where only
/// positions are wanted, the orbit's distance where a pass scales by depth too.
inline Sc2Unproject Sc2UnprojectOf(const Matrix44f& proj, f32 reach = 1.0f) {
    const f32 at = proj.data[3][3] != 0.0f ? reach : 0.0f;
    const auto half = [at](f32 scale) { return scale != 0.0f ? 1.0f / (at > 0.0f ? scale * at : scale) : 1.0f; };
    return {half(proj.data[0][0]), half(proj.data[1][1]), at};
}

} // namespace whiteout::flakes::renderer::sc2

#pragma once

// ============================================================================
// §6's one formula: a point in the document's space, on screen.
//
//   p_render = worldTransform
//            · scale(actor.worldScale)
//            · BasisChange(Document::space -> kDefaultCoordSpace)
//            · p_document
//
// written below in this tree's ROW-vector order, so a point goes `p * B * S * W`.
//
// **`Actor::ScaledWorldTransform()` must not be used for this.** It is built for
// the NATIVE geometry's basis — `Sc2` for an `.m3`, because `toM3` rebased
// canonical -> SC2 on the way out and the actor rebases SC2 -> renderer on the
// way back — so feeding it a canonical-space point applies a rotation the point
// never needed. On a symmetric model the result looks plausible.
//
// In the Warcraft III scope every term here is the identity: `worldScale` is
// 1.0, `Document::space` is Blizzard, the actor's `sourceSpace` is Blizzard, and
// the right formula and three wrong ones all agree on everything this build can
// edit. That is the argument for writing it down in one place and gating it
// against a synthetic SC2-space, non-unit-scale document (§15, G4) rather than
// against what can be loaded.
// ============================================================================

#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/coordinate_system.h"

#include <whiteout/models/wem/profile.h>

namespace whiteout::flakes::edit {

/// `wem::CoordSpace` as the renderer names the same basis.
inline renderer::CoordSpace RendererSpace(::whiteout::models::wem::CoordSpace space) {
    return space == ::whiteout::models::wem::CoordSpace::Sc2 ? renderer::CoordSpace::Sc2
                                                             : renderer::CoordSpace::Blizzard;
}

/// The matrix that takes a point from @p documentSpace to render space.
///
/// @p worldTransform and @p worldScale are the actor's. @p documentSpace is
/// `Document::space` — the DOCUMENT's basis, never the native model's.
inline Matrix44f DocumentToRender(const Matrix44f& worldTransform, f32 worldScale,
                                  ::whiteout::models::wem::CoordSpace documentSpace) {
    const renderer::CoordSpace from = RendererSpace(documentSpace);
    Matrix44f m = Matrix44f::scaling({worldScale, worldScale, worldScale});
    if (from != renderer::kDefaultCoordSpace)
        m = renderer::CoordinateSystem::BasisChange(from, renderer::kDefaultCoordSpace) * m;
    return m * worldTransform;
}

} // namespace whiteout::flakes::edit

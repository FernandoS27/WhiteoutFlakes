#pragma once

// ============================================================================
// What the Mesh workspace shows, per document (`EditSession::MeshView`).
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

/// What the Mesh workspace shows, per document, beside the selection.
struct MeshViewOptions {
    /// Show ▸ Hidden Meshes (§2.5): the meshes the model hides at rest are drawn
    /// as ghosts and can be picked. On by default, because a mesh editor that
    /// cannot show a sheathed sword cannot edit one.
    bool hiddenMeshes = true;
};

} // namespace whiteout::flakes::edit

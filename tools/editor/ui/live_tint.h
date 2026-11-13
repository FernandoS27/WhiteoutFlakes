#pragma once

// ============================================================================
// The live tint (EDIT_MODE_MESH_DESIGN.md §6.5): while a colour or alpha drag
// writes the selected meshes, the view follows it before the rebuild, because
// each geoset those meshes became is handed to the actor as an override of its
// evaluated colour and alpha (`Actor::geosetTintOverrides`).
//
// The old live mesh's shape: the drag writes on every frame it changes the value; after
// the release the overrides are held until the rebuild replaces the actor, so
// the colour does not snap back first, and let go sooner when the document
// moves past the drag or the workspace is left. The release is Commit and
// MarkWritten first, then Hold, so the held generation is the committed one.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::edit {
class EditSession;
}
namespace whiteout::flakes::renderer::model {
struct Actor;
}

namespace whiteout::flakes {

class ViewerApp;

class LiveTint {
public:
    /// Each frame the drag writes: @p meshes' colour and alpha as the document
    /// now holds them, handed to the actor through the on-screen numbering.
    void Write(ViewerApp& app, const edit::EditSession& session, const std::vector<u32>& meshes);
    /// Release: held until the rebuild, or until the document moves past
    /// @p session's generation.
    void Hold(const edit::EditSession& session);
    /// The overrides dropped now.
    void Clear(ViewerApp& app);
    /// Once a frame: held overrides let go when they no longer show the
    /// document. @p shown is whether the Mesh workspace is.
    void Tick(ViewerApp& app, const edit::EditSession* session, bool shown);

private:
    bool dragging_ = false;
    const renderer::model::Actor* overridden_ = nullptr;
    u32 heldGeneration_ = 0;
};

} // namespace whiteout::flakes

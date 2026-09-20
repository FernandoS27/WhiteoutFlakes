#pragma once

// ============================================================================
// The live mesh (EDIT_MODE_ANIMATIONS_DESIGN.md §5.5; EDIT_MODE_CURVE_EDITOR
// plan C4): while a drag writes a node's transform keys, the skin follows it
// before the rebuild, because each node the drag writes is handed to the actor
// as a `replace` override of its posed matrix.
//
// One owner for every drag that writes transforms — the gizmo, the right
// panel's fields, a curve window — since a held override is cleared the
// moment the document is written, and each of them writes it. A drag hands the
// nodes it writes on its press, the pose on every frame it writes, and is
// released or cancelled; after a release the overrides are held until the
// rebuild replaces the actor, so the mesh does not snap back first, and let go
// sooner when the document or the playhead moves.
// ============================================================================

#include "edit/anim_sample.h"
#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::edit {
class EditSession;
}
namespace whiteout::flakes::renderer::model {
struct Actor;
}

namespace whiteout::flakes {

class ViewerApp;

class LiveMesh {
public:
    /// A drag's press: the document nodes whose transforms it writes, resolved
    /// to the actor's hierarchy through the export's own numbering.
    void Begin(ViewerApp& app, const edit::EditSession& session, std::span<const u32> nodes);
    /// Each frame the drag writes: its nodes' posed skinning matrices from
    /// @p pose, handed to the actor.
    void Write(ViewerApp& app, const edit::EditSession& session, const edit::NodePose& pose);
    /// Release: the overrides held until the rebuild, or until the document
    /// moves past @p session's generation or the playhead leaves @p at.
    void Hold(const edit::EditSession& session, const edit::PoseTime& at);
    /// Esc, or a drag that moved nothing: the overrides dropped now.
    void Clear(ViewerApp& app);
    /// Once a frame, before anything draws: held overrides let go when they no
    /// longer show the document. @p shown is whether the Animations workspace is.
    void Tick(ViewerApp& app, const edit::EditSession* session, bool shown);

    bool Dragging() const {
        return dragging_;
    }

private:
    /// Take this drag's own overrides off @p actor, leaving every other
    /// writer's in place — the Skin workspace's hand-posed bones share the
    /// vector (EDIT_MODE_SKIN_DESIGN.md §11.2).
    void Forget(renderer::model::Actor& actor);

    std::vector<u32> nodes_;
    /// Each node's index in the actor's hierarchy; -1 where it has none.
    std::vector<i32> targets_;
    bool dragging_ = false;
    /// The actor the overrides were written on. A rebuilt actor never had them.
    const renderer::model::Actor* overridden_ = nullptr;
    u32 heldGeneration_ = 0;
    edit::PoseTime heldAt_;
};

} // namespace whiteout::flakes

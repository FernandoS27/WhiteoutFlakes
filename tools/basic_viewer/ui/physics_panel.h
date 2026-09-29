#pragma once

// ============================================================================
// The Physics workspace's right-edge panel (WEM_PHYSICS_DESIGN.md §9): every
// rig, body, joint, collider and cloth of the model, the picked one's fields,
// and what *Make cloth* and *Make rig from stage* are aimed at. A field writes
// a draft until it lets go, which is the one entry it commits.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/physics/physics.h>

#include <string>

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

class PhysicsPanel {
public:
    explicit PhysicsPanel(UiContext& ctx);

    void Build();

private:
    void BuildList(edit::EditSession& session);
    void BuildNodes(edit::EditSession& session);
    void BuildTargets(edit::EditSession& session);
    void BuildInspector(edit::EditSession& session);
    void BuildBody(edit::EditSession& session, bool& editing);
    void BuildJoint(edit::EditSession& session, bool& editing);
    void BuildCollider(edit::EditSession& session, bool& editing);
    void BuildCloth(edit::EditSession& session, bool& editing);
    void BuildRig(edit::EditSession& session, bool& editing);

    UiContext& ctx_;
    std::string nodeFilter_;
    /// The picked record as the fields have it: re-read from the document
    /// unless a field is being edited.
    u32 draftId_ = 0;
    bool draftEditing_ = false;
    ::whiteout::models::wem::PhysicsBody body_;
    ::whiteout::models::wem::PhysicsJoint joint_;
    ::whiteout::models::wem::ClothCollider collider_;
    ::whiteout::models::wem::Cloth cloth_;
    ::whiteout::models::wem::PhysicsRig rig_;
};

} // namespace whiteout::flakes

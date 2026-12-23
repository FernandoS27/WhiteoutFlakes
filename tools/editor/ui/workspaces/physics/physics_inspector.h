#pragma once

// ============================================================================
// The picked physics record's fields, and the Problems list
// (EDIT_MODE_PHYSICS_REDESIGN.md §11, §15): what the Physics panel shows for a
// pick in every mode. A field writes a draft until it lets go, which is the one
// entry it commits.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/fields.h>
#include <whiteout/models/wem/physics/physics.h>

#include <optional>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class PhysicsListWindow;
class PhysicsPanel;
class PhysicsRibbon;

namespace edit {
class EditSession;
enum class ProblemArea : u8; // physics_problems.h
} // namespace edit

class PhysicsInspector {
public:
    PhysicsInspector(UiContext& ctx, PhysicsListWindow& list, PhysicsRibbon& ribbon, PhysicsPanel& panel);

    void BuildInspector(edit::EditSession& session);
    /// `A`: the picked body hung from its anchor (§5.5).
    void AnchorPicked(edit::EditSession& session);
    /// §15's list: @p area's rows, or every row.
    void BuildProblems(edit::EditSession& session, std::optional<edit::ProblemArea> area = std::nullopt);
    /// One part of cloth @p id's fields, for a step of Cloth's panel
    /// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §6.3), drafted as the pick's are:
    /// Hang's rule, Collide's checklist, Feel's tuning, *Simulation mesh*.
    enum class ClothPart : u8 { Hang, Collide, Feel, Mesh };
    void BuildClothPart(edit::EditSession& session, u32 id, ClothPart part);
    /// *In the game* (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §2): what this game
    /// does with what is made, at the foot of Rig's, Cloth's and Test's panels.
    /// Under Warcraft III a click opens Simulate; under StarCraft II and Heroes
    /// it lists what the export changes.
    void BuildGameLine(edit::EditSession& session);

private:
    /// The picked record's name, each part a link, and its lock (§11.1).
    void BuildHeader(edit::EditSession& session, u32 id);
    void BuildBody(edit::EditSession& session, bool& editing);
    /// The joint that holds the picked body, edited where the body is, in Rig
    /// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.4); nothing holding it, *Join
    /// to…* and the anchor where one is needed (§5.5).
    void BuildHeldBy(edit::EditSession& session, const ::whiteout::models::wem::PhysicsBody& body);
    /// The picked body's shapes, one tab each, and +.
    void BuildShape(edit::EditSession& session, bool& editing);
    /// A bone with no body: what can be made on it (§11.5).
    void BuildBone(edit::EditSession& session, u32 bone);
    void BuildJoint(edit::EditSession& session, bool& editing);
    /// The joint's pivot and axes as numbers, and what to do when an imported
    /// joint's two frames disagree at rest (§11.3).
    void BuildJointFrame(edit::EditSession& session, bool& editing);
    void BuildCollider(edit::EditSession& session, bool& editing);
    void BuildCloth(edit::EditSession& session, bool& editing);
    void BuildRig(edit::EditSession& session, bool& editing);
    /// Force field @p node, and every other picked field with it.
    void BuildForce(edit::EditSession& session, u32 node);

    UiContext& ctx_;
    PhysicsListWindow& list_;
    PhysicsRibbon& ribbon_;
    PhysicsPanel& panel_;
    /// *From animation*'s clips, per clip index, and its margin.
    std::vector<u8> clipChecks_;
    f32 marginDegrees_ = 10.0f;
    /// The picked record as the fields have it: re-read from the document
    /// unless a field is being edited.
    u32 draftId_ = 0;
    bool draftEditing_ = false;
    /// The Edit tab's own switches: the twist kept symmetric, the material
    /// typed rather than a preset's, a hull's budget, and a shape's turn as
    /// typed, kept while it is edited so it never flips.
    bool symmetric_ = false;
    bool customMaterial_ = false;
    u32 hullPoints_ = 8;
    Vector3f rotation_{0, 0, 0};
    /// The picked joint's axes as typed, in degrees, while a field is held.
    Vector3f jointRotation_{0, 0, 0};
    ::whiteout::models::wem::PhysicsBody body_;
    ::whiteout::models::wem::PhysicsJoint joint_;
    ::whiteout::models::wem::ClothCollider collider_;
    ::whiteout::models::wem::Cloth cloth_;
    ::whiteout::models::wem::PhysicsRig rig_;
    /// Cloth's steps' draft, apart from the pick's: a collider's fields can
    /// show beside them.
    ::whiteout::models::wem::Cloth part_;
    u32 partId_ = 0;
    int partFrame_ = -1;
    bool partEditing_ = false;
    /// The picked field as the fields have it, by node, while one is edited.
    u32 forceNode_ = ~0u;
    bool forceEditing_ = false;
    ::whiteout::models::wem::ForceFieldPayload force_;
};

} // namespace whiteout::flakes

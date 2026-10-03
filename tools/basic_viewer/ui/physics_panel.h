#pragma once

// ============================================================================
// The Physics workspace's right-edge panel (EDIT_MODE_PHYSICS_REDESIGN.md
// §7.1), three tabs as the Nodes inspector's are:
//
//  - Create: a body of each kind, each joint kind, the setups and the force
//    fields, and the form they are made with;
//  - Ragdoll: the ragdoll made from the figure;
//  - Edit: the picked record's fields, and what *Make cloth* and *Make rig
//    from stage* are aimed at.
//
// Leaving the Create tab puts its armed tool down. A field writes a draft
// until it lets go, which is the one entry it commits.
// ============================================================================

#include "edit/physics_ragdoll.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/physics/physics.h>

#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class PhysicsListWindow;
class PhysicsOverlay;
class PhysicsRibbon;

namespace edit {
class EditSession;
}

class PhysicsPanel {
public:
    /// Set up's first three; Simulate's Clip and Edit.
    enum class Tab : u8 { Create, Ragdoll, Edit, Clip };

    PhysicsPanel(UiContext& ctx, PhysicsListWindow& list, PhysicsOverlay& overlay, PhysicsRibbon& ribbon);

    void Build();
    /// Bring @p tab up: the wheel's and the shots' way to it.
    void ShowTab(Tab tab) {
        wanted_ = tab;
    }
    /// The Create tab, at its Setups: the empty ring's *Setups…*.
    void ShowSetups();
    /// Whether the Ragdoll tab showed last frame, where the points are the
    /// plan and a right click leaves them be (R§9.1).
    bool RagdollShowing() const {
        return ragdollShowing_;
    }
    /// The Ragdoll tab's Apply, Enter (R§8.1): Build into a new rig, else
    /// Update the chosen one, from the points and the form.
    void ApplyRagdoll();

private:
    /// Simulate's Clip and Edit (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §3.1).
    void BuildSimulateTabs(edit::EditSession& session);
    void BuildClipTab(edit::EditSession& session);
    /// The primary body's or rig's state at the playhead, and why (§5.6).
    void BuildAtPlayhead(edit::EditSession& session);
    void BuildCreateTab(edit::EditSession& session);
    void BuildBodyForm(edit::EditSession& session);
    void BuildJointForm(edit::EditSession& session);
    void BuildSetups(edit::EditSession& session);
    /// The force fields' kinds and volumes (R§25.3).
    void BuildForceForm(edit::EditSession& session);
    /// Create ▸ Cloth (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §4.2): *Choose faces*,
    /// the ways to choose, the readout and *Make cloth*'s options.
    void BuildClothForm(edit::EditSession& session);
    /// The Clip tab's cloths: each one's *Bake into* and how well its bones
    /// would fit (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §10.2).
    void BuildClipCloths(edit::EditSession& session);
    void BuildRagdollTab(edit::EditSession& session);
    /// §15's list, at the Edit tab's foot.
    void BuildProblems(edit::EditSession& session);
    void BuildInspector(edit::EditSession& session);
    /// The picked record's name, each part a link, and its lock (§11.1).
    void BuildHeader(edit::EditSession& session, u32 id);
    void BuildBody(edit::EditSession& session, bool& editing);
    /// The picked body's shapes, one tab each, and +.
    void BuildShape(edit::EditSession& session, bool& editing);
    /// A bone with no body: what can be made on it (§11.5).
    void BuildBone(edit::EditSession& session, u32 bone);
    void BuildJoint(edit::EditSession& session, bool& editing);
    void BuildCollider(edit::EditSession& session, bool& editing);
    void BuildCloth(edit::EditSession& session, bool& editing);
    void BuildRig(edit::EditSession& session, bool& editing);
    /// Force field @p node, and every other picked field with it.
    void BuildForce(edit::EditSession& session, u32 node);

    UiContext& ctx_;
    PhysicsListWindow& list_;
    PhysicsOverlay& overlay_;
    PhysicsRibbon& ribbon_;
    /// A tab asked for comes up the frame after, so it is asked for until it does.
    std::optional<Tab> wanted_;
    /// The Create tab's category: bodies, joints, setups, forces or cloth.
    u8 category_ = 0;
    /// *Choose faces* was armed last frame: arming it brings Create ▸ Cloth up.
    bool choosingSeen_ = false;
    // The Ragdoll tab: its form, read from the ragdoll it was chosen on, and
    // its plan, made again when the points, the form or the document move.
    bool ragdollShowing_ = false;
    ::whiteout::models::wem::RagdollRecipe recipe_;
    ::whiteout::models::wem::RigStart start_ = ::whiteout::models::wem::RigStart::OnDeath;
    u32 recipeRig_ = ~0u;
    bool applyAsClick_ = false;
    std::vector<u32> applied_;
    /// The points last frame, which Symmetric mirrors the change against.
    std::vector<u32> pointsSeen_;
    /// *From animation*'s clips, per clip index, and its margin.
    std::vector<u8> clipChecks_;
    f32 marginDegrees_ = 10.0f;
    struct PlanKey {
        u64 session = 0;
        u32 generation = ~0u;
        u32 rig = ~0u;
        std::vector<u32> bones;
        std::vector<u8> recipe;
        bool operator==(const PlanKey&) const = default;
    } planKey_;
    edit::RagdollPlan plan_;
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
    /// The picked field as the fields have it, by node, while one is edited.
    u32 forceNode_ = ~0u;
    bool forceEditing_ = false;
    ::whiteout::models::wem::ForceFieldPayload force_;
    /// The Clip tab's settings as its fields have them, while one is edited;
    /// and the clips *Apply these settings to…* has ticked, while its menu is
    /// open.
    ::whiteout::models::wem::ClipPhysics clip_;
    u32 clipDraftFor_ = ~0u;
    bool clipEditing_ = false;
    std::vector<u32> applyTo_;
};

} // namespace whiteout::flakes

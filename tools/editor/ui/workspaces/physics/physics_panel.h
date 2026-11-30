#pragma once

// ============================================================================
// The Physics workspace's right-edge panel, one per mode
// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4). Rig's has three tabs as the Nodes
// inspector's are (EDIT_MODE_PHYSICS_REDESIGN.md §7.1):
//
//  - Create: a body of each kind, each joint kind, the setups and the force
//    fields, and the form they are made with;
//  - Ragdoll: the ragdoll made from the figure;
//  - Edit: the picked record's fields (`PhysicsInspector`) and Problems.
//
// Cloth's and Test's are one column; Simulate's are its Clip and Edit tabs.
// Leaving the Create tab puts its armed tool down; a change of mode puts down
// what `ModeChangeOf` says.
// ============================================================================

#include "edit/physics_mode.h"
#include "edit/physics_ragdoll.h"
#include "ui/workspaces/physics/physics_cloth_panel.h"
#include "ui/workspaces/physics/physics_inspector.h"
#include "ui/workspaces/physics/physics_rig_panel.h"
#include "ui/workspaces/physics/physics_test_panel.h"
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
    /// Simulate's Clip and Edit; Ragdoll lights Rig's Auto ragdoll, Create
    /// shows Rig as it is.
    enum class Tab : u8 { Create, Ragdoll, Edit, Clip };

    PhysicsPanel(UiContext& ctx, PhysicsListWindow& list, PhysicsOverlay& overlay, PhysicsRibbon& ribbon);

    void Build();
    /// Bring @p tab up: the wheel's and the shots' way to it.
    void ShowTab(Tab tab);
    /// Tune ▸ Setups ▾, opened: the empty ring's *Setups…*.
    void ShowSetups();
    /// Rig's: whether Auto ragdoll's section showed last frame, and its Apply.
    bool RagdollShowing() const;
    void ApplyRagdoll();
    PhysicsRigPanel& Rig() {
        return rigPanel_;
    }
    PhysicsClothPanel& Cloth() {
        return clothPanel_;
    }
    PhysicsOverlay& Overlay() {
        return overlay_;
    }
    /// `A`: the picked body hung from its anchor.
    void AnchorPicked(edit::EditSession& session) {
        inspector_.AnchorPicked(session);
    }

private:
    /// Simulate's Clip and Edit (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §3.1).
    void BuildSimulateTabs(edit::EditSession& session);
    void BuildClipTab(edit::EditSession& session);
    /// The clip tab for one frame, and its sections in their order.
    struct ClipTabFrame;
    void BuildClipBake(const ClipTabFrame& tab);
    /// Returns whether the clip loops, which Match asks too.
    bool BuildClipPlays(const ClipTabFrame& tab);
    void BuildClipMatch(const ClipTabFrame& tab, bool loops);
    void BuildClipAccuracy(const ClipTabFrame& tab);
    void BuildClipWorld(const ClipTabFrame& tab);
    void BuildClipMore(const ClipTabFrame& tab);
    void BuildClipResult(const ClipTabFrame& tab);
    /// The primary body's or rig's state at the playhead, and why (§5.6).
    void BuildAtPlayhead(edit::EditSession& session);
    /// The Clip tab's cloths: each one's *Bake into* and how well its bones
    /// would fit (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §10.2).
    void BuildClipCloths(edit::EditSession& session);

    UiContext& ctx_;
    PhysicsListWindow& list_;
    PhysicsOverlay& overlay_;
    PhysicsRibbon& ribbon_;
    PhysicsInspector inspector_;
    PhysicsRigPanel rigPanel_;
    PhysicsClothPanel clothPanel_;
    PhysicsTestPanel testPanel_;
    /// A tab asked for comes up the frame after, so it is asked for until it does.
    std::optional<Tab> wanted_;
    /// *Choose faces* was armed last frame: arming it enters Cloth.
    bool choosingSeen_ = false;
    /// The mode last frame, and whose tab it was: a change is acted on once.
    edit::PhysicsMode modeSeen_ = edit::PhysicsMode::Rig;
    u64 modeSession_ = 0;
    /// The Clip tab's settings as its fields have them, while one is edited;
    /// and the clips *Apply these settings to…* has ticked, while its menu is
    /// open.
    ::whiteout::models::wem::ClipPhysics clip_;
    u32 clipDraftFor_ = ~0u;
    bool clipEditing_ = false;
    std::vector<u32> applyTo_;
};

} // namespace whiteout::flakes

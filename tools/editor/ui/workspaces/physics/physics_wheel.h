#pragma once

// ============================================================================
// The Physics wheel (EDIT_MODE_PHYSICS_REDESIGN.md §9): a quick right click
// over the view in the Physics workspace opens the primary's ring.
//
// The rings are `edit/physics_wheel_commands`', the popup `ui/wheel_popup`'s,
// and every verb the one the ribbon button or the panel of that name runs.
//
// It is last in the right button's queue (§9.1): ImGui, a left drag, and the
// Create tool, whose right click is its own step back, all come first. A right
// click on something not picked picks it first, as the node wheel's does.
// ============================================================================

#include "edit/physics_wheel_commands.h"
#include "ui/wheel_popup.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

class PhysicsListWindow;
class PhysicsOverlay;
class PhysicsPanel;
class PhysicsRibbon;
struct UiContext;

namespace edit {
class EditSession;
}
namespace shots {
struct PhysicsShots;
}

class PhysicsWheel {
public:
    PhysicsWheel(UiContext& ctx, PhysicsOverlay& overlay, PhysicsListWindow& list, PhysicsPanel& panel,
                 PhysicsRibbon& ribbon);

    /// One frame, after the physics overlay: it reads what the overlay has
    /// claimed on the right button this frame.
    void Build();
    /// Every frame Physics is not shown: closed, and the shot's hold let go.
    void StandDown();
    bool IsOpen() const {
        return popup_.IsOpen();
    }
    /// @p submenu's rows as menu items, inside an open popup: the ribbon's ▾
    /// menus (R§10), with the ring's verbs, refusals and checks. @p rowsOnly
    /// leaves out its sectors and draws only the list under them.
    void BuildMenu(edit::EditSession& session, edit::PhysicsSubmenu submenu, bool rowsOnly = false);

private:
    /// Its shot scenarios (harness/shots/shots_physics.cpp).
    friend struct shots::PhysicsShots;

    edit::PhysicsWheelState State(const edit::EditSession& session, edit::PhysicsRing ring) const;
    void MenuRows(edit::EditSession& session, const edit::PhysicsWheelState& state, edit::PhysicsSubmenu submenu,
                  bool rowsOnly);
    void Run(edit::EditSession& session, u32 id);

    UiContext& ctx_;
    PhysicsOverlay& overlay_;
    PhysicsListWindow& list_;
    PhysicsPanel& panel_;
    PhysicsRibbon& ribbon_;
    WheelPopup popup_{"##physicswheel"};
    /// The buffer it opened on: a ring opened on one tab never fires on the next.
    const edit::EditSession* session_ = nullptr;
    /// Which ring, decided when it opened (§9.1).
    edit::PhysicsRing ring_ = edit::PhysicsRing::Empty;
    /// Held open by a shot (harness/shots/shots_physics.cpp) in the middle of
    /// the view, with `shotSubmenu_` over it, until it stands down.
    bool shotHold_ = false;
    edit::PhysicsSubmenu shotSubmenu_ = edit::PhysicsSubmenu::None;
};

} // namespace whiteout::flakes

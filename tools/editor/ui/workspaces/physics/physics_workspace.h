#pragma once

// The Physics workspace to the shell (WEM_PHYSICS_DESIGN.md §9,
// EDIT_MODE_PHYSICS_MODES_REDESIGN.md): its panel, Simulate's strip and the
// Test's row under the view, its ribbon groups around the shared Transform
// group, Select from List, its view, wheel and status line, and its keys.

#include "ui/workspaces/physics/physics_list_window.h"
#include "ui/workspaces/physics/physics_overlay.h"
#include "ui/workspaces/physics/physics_panel.h"
#include "ui/workspaces/physics/physics_ribbon.h"
#include "ui/workspaces/physics/physics_test_row.h"
#include "ui/workspaces/physics/physics_timeline.h"
#include "ui/workspaces/physics/physics_wheel.h"
#include "ui/workspaces/workspace_ui.h"

namespace whiteout::flakes {

class ElementOverlay;
namespace shots {
struct PhysicsShots;
}

class PhysicsWorkspace final : public WorkspaceUi {
public:
    /// Its view chooses a cloth's faces on the element views' picks (the cloth
    /// face tool, a service).
    PhysicsWorkspace(UiContext& ctx, ElementOverlay& elements);

    bool Keys(const ShortcutFrame& keys) override;
    bool SelectionBounds(ui::WorldBox& box) override;
    void Ribbon(UiFrame& frame) override;
    void Panels(UiFrame& frame) override;
    void Windows(UiFrame& frame) override;
    void View(ViewFrame& frame) override;
    void StandDown(UiFrame& frame) override;
    bool WantsMouse() const override;
    bool Delete(edit::EditSession& session) override;

private:
    /// Its shot scenarios (harness/shots/shots_physics.cpp).
    friend struct shots::PhysicsShots;

    /// The selection keys, after each mode's own; true when one ran.
    bool SelectKeys(edit::EditSession& session, bool asking);

    UiContext& ctx_;
    PhysicsOverlay overlay_;
    /// Its Select from List (EDIT_MODE_PHYSICS_REDESIGN.md §6).
    PhysicsListWindow list_;
    PhysicsRibbon ribbon_;
    PhysicsPanel panel_;
    PhysicsWheel wheel_;
    PhysicsTimeline timeline_;
    PhysicsTestRow testRow_;
};

} // namespace whiteout::flakes

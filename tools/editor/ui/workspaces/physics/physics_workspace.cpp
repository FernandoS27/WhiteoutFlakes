#include "ui/workspaces/physics/physics_workspace.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/physics_edits.h"
#include "edit/physics_mode.h"
#include "ui/services/transform_rows.h"

namespace whiteout::flakes {

PhysicsWorkspace::PhysicsWorkspace(UiContext& ctx, ElementOverlay& elements)
    : WorkspaceUi(Workspace::Physics), ctx_(ctx), overlay_(ctx, elements), list_(ctx, overlay_),
      ribbon_(ctx, overlay_, list_), panel_(ctx, list_, overlay_, ribbon_),
      wheel_(ctx, overlay_, list_, panel_, ribbon_), timeline_(ctx), testRow_(ctx, ribbon_) {
    // The ribbon's ▾ menus are the wheel's rings, which exists after it.
    ribbon_.SetMenus(wheel_);
    ribbon_.SetRig(panel_.Rig());
    ribbon_.SetCloth(panel_.Cloth());
}

void PhysicsWorkspace::Ribbon(UiFrame&) {
    // Selection and Create, the gizmo, then Tune, Test and Cloth
    // (EDIT_MODE_PHYSICS_REDESIGN.md §10).
    ribbon_.BuildLeading();
    // The gizmo is Rig's and Cloth's (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4).
    if (const edit::PhysicsMode mode = ctx_.app.Edit().PhysicsModeNow();
        mode == edit::PhysicsMode::Rig || mode == edit::PhysicsMode::Cloth)
        transform_rows::BuildCompactTransformGroup(ctx_.app.Edit().Session());
    ribbon_.BuildTrailing();
}

void PhysicsWorkspace::Panels(UiFrame&) {
    panel_.Build();
    // Under the view: Simulate's strip, and the Test's row in the other modes.
    timeline_.Build();
    testRow_.Build();
}

void PhysicsWorkspace::Windows(UiFrame&) {
    list_.Build();
}

void PhysicsWorkspace::View(ViewFrame&) {
    // Its wheel claims the mouse ahead of it and is built after it, for the
    // node wheel's reason.
    if (wheel_.IsOpen())
        overlay_.BlockForFrame();
    overlay_.Build();
    wheel_.Build();
    overlay_.BuildStatus();
}

void PhysicsWorkspace::StandDown(UiFrame&) {
    overlay_.StandDown();
    wheel_.StandDown();
}

bool PhysicsWorkspace::WantsMouse() const {
    return overlay_.WantsMouse();
}

bool PhysicsWorkspace::Delete(edit::EditSession& session) {
    const edit::PhysicsMode mode = session.PhysicsView().mode;
    // In Simulate, Delete takes spans, never a record (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §5.3).
    if (mode == edit::PhysicsMode::Simulate)
        timeline_.DeleteSelected();
    // The Test edits nothing by gesture (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4).
    else if (mode == edit::PhysicsMode::Test)
        return false;
    else
        ribbon_.Delete();
    return true;
}

} // namespace whiteout::flakes

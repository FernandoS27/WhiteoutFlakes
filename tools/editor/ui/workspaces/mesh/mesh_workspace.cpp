#include "ui/workspaces/mesh/mesh_workspace.h"

#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "ui/services/mesh_overlay.h"

namespace whiteout::flakes {

MeshWorkspace::MeshWorkspace(UiContext& ctx, ElementOverlay& elementOverlay, MeshOverlay& meshOverlay,
                             CurveEditor& curveEditor)
    : WorkspaceUi(Workspace::Mesh), ctx_(ctx), elementOverlay_(elementOverlay), meshOverlay_(meshOverlay),
      panel_(ctx, meshOverlay, elementOverlay, curveEditor), wheel_(ctx, elementOverlay, meshOverlay, panel_) {}

void MeshWorkspace::Panels(UiFrame&) {
    panel_.Build();
}

void MeshWorkspace::View(ViewFrame&) {
    // Last in the Mesh workspace's right-button queue, for the node wheel's
    // reason: it reads the element overlay's own claims on the button -- an open
    // preview, an armed click mode -- this frame rather than a frame late.
    wheel_.Build();
}

void MeshWorkspace::StandDown(UiFrame&) {
    wheel_.StandDown();
}

// At an element level Del is a tool key (`MeshWorkspace::ToolKeys`): the
// polygons the selection is in, leaving a hole (§3.7).
bool MeshWorkspace::Delete(edit::EditSession& session) {
    if (session.Level() != edit::MeshLevel::Mesh)
        return false;
    panel_.RequestDelete();
    return true;
}

bool MeshWorkspace::ShowAll() {
    meshOverlay_.ShowAll();
    return true;
}

} // namespace whiteout::flakes

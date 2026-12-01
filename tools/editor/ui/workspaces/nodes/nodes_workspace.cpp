#include "ui/workspaces/nodes/nodes_workspace.h"

#include "app/viewer_app.h"
#include "documents/repose_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "ui/hotkeys.h"
#include "ui/services/node_keys.h"
#include "ui/shortcut_frame.h"

#include <imgui.h>

namespace whiteout::flakes {

using hotkeys::Hotkey;

NodesWorkspace::NodesWorkspace(UiContext& ctx, NodeOverlay& nodeOverlay, NodeListWindow& nodeList,
                               NodeInspector& nodeInspector, NodeWheel& nodeWheel)
    : WorkspaceUi(Workspace::Nodes), ctx_(ctx), nodeOverlay_(nodeOverlay), nodeList_(nodeList),
      nodeInspector_(nodeInspector), nodeWheel_(nodeWheel) {}

bool NodesWorkspace::HeldKeys(const DocumentState& state, const ImGuiIO& io) {
    ReposeState& repose = ctx_.app.Edit().Repose();
    repose.comparing = repose.open && state.mode == ViewerMode::Edit &&
                      state.workspace == Workspace::Nodes && !io.WantTextInput && !repose.gesturing &&
                      hotkeys::Down(Hotkey::ReposeCompare);
    return false;
}

bool NodesWorkspace::Delete(edit::EditSession& session) {
    session.RemoveSelected();
    return true;
}

// The gizmo's keys, then the view's: Physics' and the Workshop's, which ran
// between the two, take nothing here.
bool NodesWorkspace::Keys(const ShortcutFrame& keys) {
    if (!keys.In(Workspace::Nodes))
        return false;
    node_keys::ToolKeys(keys, ctx_);
    return node_keys::ViewKeys(keys, ctx_, nodeOverlay_, nodeList_);
}

} // namespace whiteout::flakes

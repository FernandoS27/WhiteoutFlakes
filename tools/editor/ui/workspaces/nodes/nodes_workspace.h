#pragma once

// The Nodes workspace to the shell (EDIT_MODE_DESIGN.md §4): its keys, held
// and pressed. What it builds -- the node overlay, inspector, list and wheel --
// is the services', which Animations and Skin use too.

#include "ui/workspaces/workspace_ui.h"

namespace whiteout::flakes {

class NodeInspector;
class NodeListWindow;
class NodeOverlay;
class NodeWheel;
namespace shots {
struct NodesShots;
}

class NodesWorkspace final : public WorkspaceUi {
public:
    /// Its keys frame the overlay's selection and open Select from List; its
    /// scenarios open the inspector's tabs and the node wheel (services all).
    NodesWorkspace(UiContext& ctx, NodeOverlay& nodeOverlay, NodeListWindow& nodeList, NodeInspector& nodeInspector,
                   NodeWheel& nodeWheel);

    /// Reposing's hold-to-compare, asked every frame: released anywhere but here.
    bool HeldKeys(const DocumentState& state, const ImGuiIO& io) override;
    bool Keys(const ShortcutFrame& keys) override;
    bool SelectionBounds(ui::WorldBox& box) override;
    /// Selection and Transform (services), Hierarchy between them.
    void Ribbon(UiFrame& frame) override;
    /// The selected nodes.
    bool Delete(edit::EditSession& session) override;

private:
    /// Its shot scenarios (harness/shots/shots_nodes.cpp).
    friend struct shots::NodesShots;

    /// Link and Unlink: the selection's parent; and Rigging.
    void BuildHierarchyGroup();

    UiContext& ctx_;
    NodeOverlay& nodeOverlay_;
    NodeListWindow& nodeList_;
    NodeInspector& nodeInspector_;
    NodeWheel& nodeWheel_;
};

} // namespace whiteout::flakes

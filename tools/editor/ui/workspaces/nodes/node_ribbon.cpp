// The Nodes workspace's ribbon (EDIT_MODE_DESIGN.md §4): the node Selection
// and Transform groups it shares with Animations, and Hierarchy between them.

#include "ui/workspaces/nodes/nodes_workspace.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/ribbon_kit.h"
#include "ui/services/node_list_window.h"
#include "ui/services/node_groups.h"
#include "ui/services/node_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_frame.h"

#include <array>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using hotkeys::Hotkey;
using ribbon_kit::ColumnWidth;
using ribbon_kit::Tip;

} // namespace

void NodesWorkspace::Ribbon(UiFrame&) {
    node_groups::BuildSelectionGroup(ctx_, nodeList_, true);
    BuildHierarchyGroup();
    node_groups::BuildTransformGroup(ctx_, Workspace::Nodes);
}

// Link is a mode — the parent is the next node clicked in the view — so its
// button stays lit while the view waits for that click. Unlink needs no answer
// and acts at once. Rigging (EDIT_MODE_RIGGING_DESIGN.md §1) is a switch on
// what a move does to the children, armed or not, so it is here as a small
// row: a large button beside Reposing folded Transform at 1280.
void NodesWorkspace::BuildHierarchyGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    static constexpr std::array<const char*, 3> kKeys = {"edit.link", "edit.unlink", "edit.rigging"};
    ui::RibbonGroup(i18n::tr("ribbon.group.hierarchy"), ui::Icon::Link, [&] {
        const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
        const bool any = tree && !session->Selection().Empty();
        // Only a node with a parent has one to lose.
        bool attached = false;
        if (any)
            for (const u32 node : session->Selection().Nodes())
                attached |= tree->nodes[node].parent != wem::kInvalidNode;

        const f32 w = ColumnWidth(kKeys.data(), static_cast<i32>(kKeys.size()));
        ui::BeginRibbonRows(3, 0.0f);
        const bool picking = nodeOverlay_.LinkPicking();
        if (ui::RibbonSmallButton("##link", ui::Icon::Link, i18n::tr("edit.link"), any, picking, w)) {
            if (picking)
                nodeOverlay_.CancelLinkPick();
            else
                nodeOverlay_.BeginLinkPick();
        }
        Tip("edit.link.tip");
        if (ui::RibbonSmallButton("##unlink", ui::Icon::Unlink, i18n::tr("edit.unlink"), attached,
                                  false, w)) {
            nodeOverlay_.CancelLinkPick();
            session->UnlinkSelected();
        }
        Tip("edit.unlink.tip");
        const bool rigging = session && session->Gizmo().rigging;
        if (ui::RibbonSmallButton("##rigging", ui::Icon::Rigging, i18n::tr("edit.rigging"), session != nullptr,
                                  rigging, w))
            session->Gizmo().rigging = !rigging;
        Tip("edit.rigging.tip", Hotkey::Rigging);
        ui::EndRibbonRows();
    });
}

} // namespace whiteout::flakes

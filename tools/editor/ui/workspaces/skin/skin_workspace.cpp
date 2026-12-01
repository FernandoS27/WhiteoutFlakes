#include "ui/workspaces/skin/skin_workspace.h"

namespace whiteout::flakes {

SkinWorkspace::SkinWorkspace(UiContext& ctx, NodeOverlay& nodeOverlay)
    : WorkspaceUi(Workspace::Skin), ctx_(ctx), overlay_(ctx, nodeOverlay), panel_(ctx, overlay_), wheel_(ctx, overlay_),
      strip_(ctx, overlay_), bonePicker_(overlay_) {}

void SkinWorkspace::Panels(UiFrame&) {
    panel_.Build();
    strip_.Build();
}

bool SkinWorkspace::WantsMouse() const {
    return overlay_.WantsMouse();
}

void SkinWorkspace::SettleLive() {
    overlay_.SettleLive();
}

bool SkinWorkspace::ShowAll() {
    overlay_.ShowAll();
    return true;
}

void SkinWorkspace::View(ViewFrame&) {
    // After the element views: it writes element states and the weight view
    // (EDIT_MODE_SKIN_DESIGN.md §2.6).
    overlay_.Build();
    // Last in the Skin workspace's right-button queue, as the node wheel is in
    // Nodes: it reads the overlay's stroke, radial and New Part this frame.
    wheel_.Build();
}

} // namespace whiteout::flakes

#include "ui/workspaces/uv/uv_workspace.h"

namespace whiteout::flakes {

UvWorkspace::UvWorkspace(UiContext& ctx, ElementOverlay& elements, MeshOverlay& meshes, MaterialPanel& materials)
    : WorkspaceUi(Workspace::Uv), overlay_(ctx, elements, meshes), window_(ctx, overlay_),
      panel_(ctx, overlay_, materials), wheel_(ctx, overlay_, window_, panel_), ribbon_(ctx, overlay_, panel_, window_),
      meshes_(meshes) {}

void UvWorkspace::Ribbon(UiFrame&) {
    ribbon_.Build();
}

void UvWorkspace::Panels(UiFrame&) {
    panel_.Build();
}

void UvWorkspace::Windows(UiFrame&) {
    // The UV window floats over the view as the curve windows do (§10.1).
    window_.Build();
}

void UvWorkspace::View(ViewFrame&) {
    // On the element levels' views, after them.
    overlay_.Build();
    // Last in the button's queue, for the node wheel's reason.
    wheel_.Build();
}

void UvWorkspace::StandDown(UiFrame&) {
    overlay_.StandDown();
    wheel_.StandDown();
}

bool UvWorkspace::WantsMouse() const {
    return overlay_.WantsMouse();
}

bool UvWorkspace::RenderOffscreen(f32) {
    // The window's backdrop decodes after the frame that asked for it.
    window_.EndFrame();
    return false;
}

} // namespace whiteout::flakes

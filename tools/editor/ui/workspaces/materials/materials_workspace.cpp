#include "ui/workspaces/materials/materials_workspace.h"

namespace whiteout::flakes {

MaterialsWorkspace::MaterialsWorkspace(UiContext& ctx, CurveEditor& curveEditor, ElementOverlay& elements)
    : WorkspaceUi(Workspace::Materials), ctx_(ctx), panel_(ctx, curveEditor, elements) {}

void MaterialsWorkspace::Panels(UiFrame&) {
    panel_.Build();
}

void MaterialsWorkspace::Show(const UiContext::GoToRequest& go) {
    panel_.ShowTab(go.kind == UiContext::GoToRequest::Kind::Texture ? MaterialPanel::Tab::Textures
                                                                     : MaterialPanel::Tab::Materials);
}

bool MaterialsWorkspace::RenderOffscreen(f32 dt) {
    return panel_.RenderOffscreen(dt);
}

void MaterialsWorkspace::Shutdown() {
    panel_.Shutdown();
}

bool MaterialsWorkspace::Delete(edit::EditSession&) {
    panel_.RequestDelete();
    return true;
}

} // namespace whiteout::flakes

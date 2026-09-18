#include "ui/ui_layout.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "imgui_ribbon.h"
#include "ui/ui_metrics.h"

#include <algorithm>

namespace whiteout::flakes::ui {

f32 ChromeTop(const ViewerApp& app) {
    const f32 tabStripH = ImGui::GetFrameHeight() + kStripPadding;
    return RibbonMetrics().topH + (app.Documents().Count() > 0 ? tabStripH : 0.0f);
}

f32 InspectorWidth(const ViewerApp& app) {
    const DocumentState& state = app.Documents().ActiveState();
    // The Nodes inspector and the Materials panel take the same frame.
    const bool up = state.mode == ViewerMode::Edit &&
                    (state.workspace == Workspace::Nodes || state.workspace == Workspace::Materials);
    return up ? kNodePanelWidth : 0.0f;
}

Rect ViewportRect(const ViewerApp& app) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 top = ChromeTop(app);
    Rect rect;
    rect.min = ImVec2(vp->WorkPos.x + RibbonMetrics().railW, vp->WorkPos.y + top);
    rect.max = ImVec2(vp->WorkPos.x + vp->WorkSize.x - InspectorWidth(app),
                      vp->WorkPos.y + vp->WorkSize.y);
    // A window narrow enough that the chrome meets itself still has to hand back
    // a rectangle the corner arithmetic can use.
    rect.max.x = std::max(rect.max.x, rect.min.x);
    rect.max.y = std::max(rect.max.y, rect.min.y);
    return rect;
}

} // namespace whiteout::flakes::ui

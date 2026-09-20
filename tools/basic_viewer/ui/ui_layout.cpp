#include "ui/ui_layout.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "imgui_ribbon.h"
#include "ui/ui_metrics.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::ui {

f32 ChromeTop(const ViewerApp& app) {
    const f32 tabStripH = ImGui::GetFrameHeight() + kStripPadding;
    return RibbonMetrics().topH + (app.Documents().Count() > 0 ? tabStripH : 0.0f);
}

f32 InspectorWidth(const ViewerApp& app) {
    const DocumentState& state = app.Documents().ActiveState();
    // Every editing workspace's panel takes the same frame.
    const bool up = state.mode == ViewerMode::Edit && state.workspace != Workspace::Preview;
    return up ? kNodePanelWidth : 0.0f;
}

TimelineRows TimelineRowHeights() {
    const f32 frame = ImGui::GetFrameHeight();
    TimelineRows rows;
    rows.slider = std::floor(frame * kTimelineSliderRows);
    rows.ruler = std::floor(frame * kTimelineRulerRows);
    rows.keys = std::floor(frame * kTimelineKeysRows);
    rows.controls = std::floor(frame * kTimelineControlsRows);
    return rows;
}

f32 ChromeBottom(const ViewerApp& app) {
    const DocumentState& state = app.Documents().ActiveState();
    // The Animations timeline, or the Skin workspace's pose strip in its slot
    // (EDIT_MODE_SKIN_DESIGN.md §11.1).
    const DocumentState& s = state;
    if (s.mode != ViewerMode::Edit)
        return 0.0f;
    if (s.workspace == Workspace::Animations)
        return TimelineRowHeights().total();
    if (s.workspace == Workspace::Skin)
        return TimelineRowHeights().controls;
    return 0.0f;
}

Rect ViewportRect(const ViewerApp& app) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 top = ChromeTop(app);
    Rect rect;
    rect.min = ImVec2(vp->WorkPos.x + RibbonMetrics().railW, vp->WorkPos.y + top);
    rect.max = ImVec2(vp->WorkPos.x + vp->WorkSize.x - InspectorWidth(app),
                      vp->WorkPos.y + vp->WorkSize.y - ChromeBottom(app));
    // A window narrow enough that the chrome meets itself still has to hand back
    // a rectangle the corner arithmetic can use.
    rect.max.x = std::max(rect.max.x, rect.min.x);
    rect.max.y = std::max(rect.max.y, rect.min.y);
    return rect;
}

} // namespace whiteout::flakes::ui

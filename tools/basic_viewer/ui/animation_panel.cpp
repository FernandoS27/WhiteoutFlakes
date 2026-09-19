#include "ui/animation_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "localization.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <imgui.h>

#include <cstdio>

namespace whiteout::flakes {

AnimationPanel::AnimationPanel(UiContext& ctx) : ctx_(ctx) {}

void AnimationPanel::Build() {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Animations || !state.edit)
        return;

    // The inspector's frame, placed as it places itself (node_panel.cpp): a
    // saved layout does not get to move it (EDIT_MODE_DESIGN.md §11).
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 top = ui::ChromeTop(ctx_.app);
    ImGui::SetNextWindowPos(
        ImVec2(vp->WorkPos.x + vp->WorkSize.x - ui::kNodePanelWidth, vp->WorkPos.y + top));
    ImGui::SetNextWindowSize(ImVec2(ui::kNodePanelWidth, vp->WorkSize.y - top));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    char title[128];
    std::snprintf(title, sizeof(title), "%s###animationpanel", i18n::tr("animations.panel.title"));
    ImGui::Begin(title, nullptr, kFlags);
    ImGui::End();
}

} // namespace whiteout::flakes

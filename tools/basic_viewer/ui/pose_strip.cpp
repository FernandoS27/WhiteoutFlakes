#include "ui/pose_strip.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "localization.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include "imgui_ribbon.h"

#include <imgui.h>

#include <algorithm>

namespace whiteout::flakes {

namespace {

const char* T(const char* key) {
    return i18n::tr(key);
}

} // namespace

void PoseStrip::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Skin || !session)
        return;

    // The timeline's own rectangle, which this workspace has instead of it
    // (EDIT_MODE_SKIN_DESIGN.md §11.1).
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 height = ui::ChromeBottom(app);
    const f32 left = vp->WorkPos.x + ui::RibbonMetrics().railW;
    const f32 width =
        std::max(1.0f, vp->WorkSize.x - ui::RibbonMetrics().railW - ui::InspectorWidth(app));
    ImGui::SetNextWindowPos(ImVec2(left, vp->WorkPos.y + vp->WorkSize.y - height));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##skinposestrip", nullptr, kFlags)) {
        // Rest is where the workspace starts and what it falls back to; the
        // animation pose, Flex and the saved poses join it as they are built.
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(T("skin.pose.label"));
        ImGui::SameLine();
        bool rest = true;
        ImGui::BeginDisabled();
        ImGui::Checkbox(T("skin.pose.rest"), &rest);
        ImGui::SameLine();
        ImGui::Button(T("skin.pose.animation"));
        ImGui::SameLine();
        ImGui::Button(T("skin.pose.flex"));
        ImGui::SameLine();
        ImGui::Button(T("skin.pose.poses"));
        ImGui::EndDisabled();
    }
    ImGui::End();
}

} // namespace whiteout::flakes

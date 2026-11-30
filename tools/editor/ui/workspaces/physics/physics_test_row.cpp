#include "ui/workspaces/physics/physics_test_row.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/physics_edits.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "ui/workspaces/physics/physics_ribbon.h"
#include "ui/workspaces/physics/physics_test_panel.h"
#include "ui/workspaces/physics/physics_widgets.h"

#include <imgui.h>

#include <algorithm>

namespace whiteout::flakes {

PhysicsTestRow::PhysicsTestRow(UiContext& ctx, PhysicsRibbon& ribbon) : ctx_(ctx), ribbon_(ribbon) {}

void PhysicsTestRow::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Physics || !session ||
        session->ModelIndex() >= session->Document().models.size() ||
        session->PhysicsView().mode == edit::PhysicsMode::Simulate)
        return;
    using physics_ui::T;
    using physics_ui::Id;
    // The transform bar's slot, as the Nodes and Mesh workspaces have it.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 height = ui::ChromeBottom(app);
    const f32 left = vp->WorkPos.x + ui::RibbonMetrics().railW;
    const f32 width = std::max(1.0f, vp->WorkSize.x - ui::RibbonMetrics().railW - ui::InspectorWidth(app));
    ImGui::SetNextWindowPos(ImVec2(left, vp->WorkPos.y + vp->WorkSize.y - height));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                        ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##physicstestrow", nullptr, kFlags)) {
        edit::PhysicsTestOptions& test = session->PhysicsView().test;
        const bool playing = app.Edit().PhysicsPreviewPlaying();
        const f32 combo = ImGui::GetFontSize() * 11.0f;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(T("ribbon.group.physics_test"));
        ImGui::SameLine();
        physics_ui::PlaysCombo(ctx_, *session, "##testrow.plays", combo);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.test.plays.tip"));
        ImGui::SameLine();
        physics_ui::RagdollsCombo(ctx_, *session, "##testrow.ragdolls", combo);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.test.ragdolls.tip"));
        ImGui::SameLine();
        ImGui::Checkbox(Id("physics.test.loop").c_str(), &test.loop);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.test.loop.tip"));
        ImGui::SameLine();
        if (physics_ui::GlyphButton(Id(playing ? "physics.pause" : "physics.play").c_str(),
                                    playing ? ui::Icon::Pause : ui::Icon::Play, playing, ImVec2(0.0f, 0.0f)))
            ribbon_.TogglePreview();
        if (ImGui::IsItemHovered())
            ui::Tooltip(hotkeys::WithKeys(T("physics.play.tip"), hotkeys::Hotkey::PlayPause).c_str());
        ImGui::SameLine();
        if (physics_ui::GlyphButton(Id("physics.reset").c_str(), ui::Icon::GoStart, false, ImVec2(0.0f, 0.0f)))
            ribbon_.ResetPreview();
        if (ImGui::IsItemHovered())
            ui::Tooltip(hotkeys::WithKeys(T("physics.reset"), hotkeys::Hotkey::GoToStart).c_str());
    }
    ImGui::End();
}

} // namespace whiteout::flakes

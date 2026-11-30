#include "ui/workspaces/effects/effect_strip.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_stage_doc.h"
#include "imgui_palette.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/workspaces/effects/effect_stage.h"

#include "imgui_ribbon.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;

} // namespace

EffectStrip::EffectStrip(UiContext& ctx, EffectStage& stage) : ctx_(ctx), stage_(stage) {}

void EffectStrip::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    const edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Effects || !session)
        return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 height = ui::ChromeBottom(app);
    const f32 left = vp->WorkPos.x + ui::RibbonMetrics().railW;
    const f32 width = std::max(1.0f, vp->WorkSize.x - ui::RibbonMetrics().railW - ui::InspectorWidth(app));
    ImGui::SetNextWindowPos(ImVec2(left, vp->WorkPos.y + vp->WorkSize.y - height));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##effects.strip", nullptr, kFlags)) {
        const wem::Document& document = session->Document();
        const u32 clip = edit::ClipOfSequence(document, session->ModelIndex(), stage_.Sequence());
        const std::string name = clip < document.clips.size() ? document.clips[clip].name : std::string("-");
        const f32 duration = stage_.DurationSeconds();
        const f32 time = stage_.TimeSeconds();
        const f32 shown = duration > 0.0f ? std::fmod(time, duration) : time;
        char line[160];
        std::snprintf(line, sizeof(line), "%s   %.2f / %.2f s", name.c_str(), static_cast<double>(shown),
                      static_cast<double>(duration));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(line);
        // The playhead across the clip, and the clip's emission as one mark:
        // the strip's dots, read from the same answer the list's are.
        ImGui::SameLine();
        const f32 barWidth = std::max(ImGui::GetContentRegionAvail().x * 0.35f, 60.0f);
        ImGui::ProgressBar(duration > 0.0f ? shown / duration : 0.0f, ImVec2(barWidth, 0.0f), "");
        const std::vector<u8>& emits = stage_.Emits();
        if (clip < emits.size() && emits[clip]) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", T("effects.animation.emits"));
        }
        const auto notice = [](const char* text) {
            ImGui::SameLine();
            ImGui::TextColored(ui::ChromeInk(ImVec4(0.95f, 0.75f, 0.35f, 1.0f)), "%s", text);
        };
        if (stage_.Loading())
            notice(T("effects.loading"));
        else if (stage_.Warming())
            notice(T("effects.warm.active"));
        if (stage_.ForcedAlways())
            notice(T("effects.emit.forced"));
        // Under Hand a drag draws a stroke, so the hint would mislead.
        if (stage_.Travelling() && stage_.Playing() && stage_.Effect() != ~0u &&
            stage_.Motion() != edit::EffectMotion::Hand)
            notice(T("effects.hold.hint"));
        // A still ribbon lays every edge in one place (§3.4); a StarCraft II
        // trail only when it launches nothing either, a launched one standing
        // as its streamer (EDIT_MODE_SC2_EFFECTS_DESIGN.md §12.9).
        if (stage_.Motion() == edit::EffectMotion::Still && session->Nodes() && stage_.Effect() < session->Nodes()->size()) {
            const wem::Node& node = session->Nodes()->nodes[stage_.Effect()];
            if (const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&node.payload); ribbon && ribbon->gravity == 0.0f)
                notice(T("effects.refuse.still_ribbon"));
            if (const auto* trail = std::get_if<wem::Sc2RibbonEmitterPayload>(&node.payload);
                trail && trail->splinePoints.empty() && trail->initialSpeed.initValue == 0.0f && trail->gravity == 0.0f)
                notice(T("effects.refuse.still_ribbon"));
        }
        if (stage_.OverBudget()) {
            char budget[128];
            std::snprintf(budget, sizeof(budget), "%s (%.1f ms)", T("effects.budget.release"),
                          static_cast<double>(stage_.RebuildMs()));
            notice(budget);
        }
    }
    ImGui::End();
}

} // namespace whiteout::flakes

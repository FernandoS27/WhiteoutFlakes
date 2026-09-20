#include "ui/pose_strip.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_edits.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "localization.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include "imgui_ribbon.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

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
        edit::PoseStripState& pose = session->PoseStrip();
        const wem::Document& document = session->Document();
        const edit::TimelineClips clips =
            edit::ListTimelineClips(document, session->ModelIndex());

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(T("skin.pose.label"));
        ImGui::SameLine();

        // Rest is where the workspace opens. The tooltip says why the surface
        // does not move when a weight changes, because the question will come
        // (§11.1).
        if (ImGui::RadioButton(T("skin.pose.rest"), pose.rest) && !pose.rest) {
            pose.rest = true;
            pose.playing = false;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("skin.pose.rest.tip"));
        ImGui::SameLine();

        const bool hasClips = !clips.animations.empty() || !clips.globalLoops.empty();
        ImGui::BeginDisabled(!hasClips);
        if (ImGui::RadioButton(T("skin.pose.animation"), !pose.rest) && pose.rest) {
            pose.rest = false;
            if (!edit::IsModelClip(document, session->ModelIndex(), pose.clip)) {
                pose.clip = !clips.animations.empty() ? clips.animations.front()
                                                      : clips.globalLoops.front();
                pose.ms = 0;
            }
        }
        ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::BeginDisabled(pose.rest || !hasClips);
        const bool named = edit::IsModelClip(document, session->ModelIndex(), pose.clip);
        const char* preview = named ? document.clips[pose.clip].name.c_str() : "";
        ImGui::SetNextItemWidth(ui::RibbonMetrics().railW * 2.0f);
        if (ImGui::BeginCombo("##skin.pose.clip", preview)) {
            const auto row = [&](u32 clip) {
                if (clip >= document.clips.size())
                    return;
                if (ImGui::Selectable(document.clips[clip].name.c_str(), clip == pose.clip)) {
                    pose.clip = clip;
                    pose.ms = 0;
                }
            };
            for (const u32 clip : clips.animations)
                row(clip);
            for (const u32 clip : clips.globalLoops)
                row(clip);
            ImGui::EndCombo();
        }

        // The scrub, in seconds, as the Animations timeline reads them.
        const u32 duration = named ? edit::ClipMs(document.clips[pose.clip]) : 0;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        i32 ms = static_cast<i32>(pose.ms);
        char label[32];
        std::snprintf(label, sizeof(label), "%.3f s", static_cast<double>(ms) / 1000.0);
        if (ImGui::SliderInt("##skin.pose.ms", &ms, 0, static_cast<i32>(duration), label)) {
            pose.ms = static_cast<u32>(std::max(ms, 0));
            pose.playing = false;
        }
        ImGui::SameLine();
        // While it plays, nothing edits, as in Animations.
        if (ImGui::Button(pose.playing ? T("skin.pose.pause") : T("skin.pose.play")))
            pose.playing = !pose.playing;
        ImGui::EndDisabled();

        // Flex and the saved poses are SK3's.
        ImGui::SameLine();
        ImGui::BeginDisabled();
        ImGui::Button(T("skin.pose.flex"));
        ImGui::SameLine();
        ImGui::Button(T("skin.pose.poses"));
        ImGui::EndDisabled();
    }
    ImGui::End();
}

} // namespace whiteout::flakes

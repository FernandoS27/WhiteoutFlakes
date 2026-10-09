#include "ui/extents_editor.h"

#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/anim_edits.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/extent_edits.h"
#include "edit/extents_tool.h"
#include "io/load_task.h"
#include "io/progress.h"
#include "localization.h"
#include "ui/extents_overlay.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

const char* T(const char* key) {
    return i18n::tr(key);
}

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(key));
}

void Note(const char* key) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", T(key));
    ImGui::PopStyleColor();
}

/// A dash of the ink a box is drawn in, ahead of the box's check.
void Swatch(u32 rgba) {
    const f32 side = ImGui::GetFrameHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x, at.y + side * 0.42f),
                                              ImVec2(at.x + side * 0.6f, at.y + side * 0.58f), rgba);
    ImGui::Dummy(ImVec2(side * 0.6f, side));
    ImGui::SameLine();
}

/// @p extent as its three sides, or "None" for one that bounds nothing.
std::string SizeOf(const wem::Extent& extent) {
    if (!edit::HasVolume(extent))
        return T("extents.none");
    const Vector3f size = extent.maximum - extent.minimum;
    char line[96];
    std::snprintf(line, sizeof(line), T("extents.size"), static_cast<double>(size.x), static_cast<double>(size.y),
                  static_cast<double>(size.z));
    return line;
}

/// @p extent's corners and radius, as a tooltip's lines under @p title.
std::string CornersOf(const char* title, const wem::Extent& extent) {
    char line[256];
    std::snprintf(line, sizeof(line), "%s\n  %s: %.2f, %.2f, %.2f\n  %s: %.2f, %.2f, %.2f\n  %s: %.2f", title,
                  T("edit.panel.bounds_min"), static_cast<double>(extent.minimum.x),
                  static_cast<double>(extent.minimum.y), static_cast<double>(extent.minimum.z),
                  T("edit.panel.bounds_max"), static_cast<double>(extent.maximum.x),
                  static_cast<double>(extent.maximum.y), static_cast<double>(extent.maximum.z),
                  T("extents.radius"), static_cast<double>(extent.sphereRadius));
    return line;
}

/// The stated box's corners, and the measured one's when there is one.
void CornersTip(const wem::Extent& stated, const wem::Extent* measured) {
    if (!ImGui::IsItemHovered())
        return;
    std::string text = CornersOf(T("extents.stated"), stated);
    if (measured)
        text += "\n" + CornersOf(T("extents.measured"), *measured);
    ImGui::SetTooltip("%s", text.c_str());
}

ImVec4 MeasuredInk() {
    return ImGui::ColorConvertU32ToFloat4(kExtentsMeasuredRgba);
}

/// What one measure takes to its thread and brings back.
struct Job {
    wem::Document document;
    u32 model = 0;
    edit::ExtentsMeasure measure;
    edit::ModelExtents extents;
};

} // namespace

ExtentsEditor::ExtentsEditor(UiContext& ctx) : ctx_(ctx) {}

void ExtentsEditor::Build(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    edit::ExtentsToolState& tool = app.Edit().Workshop().extents;
    Note("extents.intro");
    const bool current = edit::CurrentMeasure(tool.measure, session.Serial(), session.Revision());
    if (!running_ && !current)
        StartMeasure(session);
    const edit::ModelExtents* measured = current ? tool.measure.extents.get() : nullptr;
    BuildShow();
    BuildModel(session, measured);
    BuildAnimations(session, measured);

    // Nothing to write once a measure has found the stated boxes exact.
    const bool exact = measured && !tool.measure.differs;
    ImGui::BeginDisabled(exact);
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    if (ImGui::Button(T("extents.recompute"), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f))) {
        app.Edit().RecomputeExtents();
        tool.status = app.Edit().Status();
    }
    ImGui::PopStyleColor();
    ImGui::EndDisabled();
    Tip(exact ? "edit.extents.current" : "extents.recompute.tip");
    if (!tool.status.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", tool.status.c_str());
        ImGui::PopStyleColor();
    }
}

void ExtentsEditor::BuildShow() {
    edit::ExtentsToolState& tool = ctx_.app.Edit().Workshop().extents;
    ImGui::SeparatorText(T("extents.show"));
    const f32 half = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x * 0.5f;
    const auto toggle = [](const char* key, const char* tip, u32 rgba, bool& on) {
        Swatch(rgba);
        ImGui::Checkbox(T(key), &on);
        Tip(tip);
    };
    toggle("extents.model", "extents.model.tip", kExtentsModelRgba, tool.showModel);
    ImGui::SameLine(half);
    toggle("extents.animation", "extents.animation.tip", kExtentsAnimationRgba, tool.showAnimation);
    toggle("extents.geosets", "extents.geosets.tip", kExtentsGeosetRgba, tool.showGeosets);
    ImGui::SameLine(half);
    toggle("extents.measured", "extents.measured.tip", kExtentsMeasuredRgba, tool.showMeasured);
}

void ExtentsEditor::BuildModel(const edit::EditSession& session, const edit::ModelExtents* measured) {
    const wem::Extent& stated = session.Document().models[session.ModelIndex()].bounds;
    ImGui::SeparatorText(T("extents.model"));
    const f32 label = ImGui::GetCursorPosX() +
                      std::max(ImGui::CalcTextSize(T("extents.stated")).x, ImGui::CalcTextSize(T("extents.measured")).x) +
                      ImGui::GetStyle().ItemSpacing.x * 2.0f;
    ImGui::TextDisabled("%s", T("extents.stated"));
    ImGui::SameLine(label);
    ImGui::TextUnformatted(SizeOf(stated).c_str());
    CornersTip(stated, measured ? &measured->model : nullptr);
    ImGui::TextDisabled("%s", T("extents.measured"));
    ImGui::SameLine(label);
    if (!measured) {
        ImGui::TextDisabled("%s", T("extents.measuring"));
        return;
    }
    const bool apart =
        edit::GapMatters(edit::ExtentGap(stated, measured->model), edit::LongestSide(measured->model));
    if (apart)
        ImGui::PushStyleColor(ImGuiCol_Text, MeasuredInk());
    ImGui::TextUnformatted(SizeOf(measured->model).c_str());
    if (apart)
        ImGui::PopStyleColor();
    CornersTip(stated, &measured->model);
}

void ExtentsEditor::BuildAnimations(const edit::EditSession& session, const edit::ModelExtents* measured) {
    ViewerApp& app = ctx_.app;
    const wem::Document& document = session.Document();
    ImGui::SeparatorText(T("extents.animations"));
    const std::vector<u32> animations = edit::ListTimelineClips(document, session.ModelIndex()).animations;
    if (animations.empty()) {
        Note("extents.animations.none");
        return;
    }
    const u32 playing = ExtentsOverlay::PlayingClip(app);
    const f32 size = measured ? edit::LongestSide(measured->model) : 0.0f;
    constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    const f32 rows = std::min<f32>(14.0f, static_cast<f32>(animations.size()) + 1.0f);
    if (!ImGui::BeginTable("##extents", 3, kFlags, ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * rows + 6.0f)))
        return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(T("extents.animation"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
    ImGui::TableSetupColumn(T("extents.col.size"), ImGuiTableColumnFlags_WidthStretch, 3.5f);
    ImGui::TableSetupColumn(T("extents.col.gap"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
    ImGui::TableHeadersRow();
    for (u32 i = 0; i < animations.size(); ++i) {
        const u32 c = animations[i];
        const wem::Clip& clip = document.clips[c];
        const wem::Extent* fresh = measured && c < measured->clips.size() ? &measured->clips[c] : nullptr;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::PushID(static_cast<int>(c));
        // A row plays its animation: the view then draws the model in it,
        // inside its box.
        if (ImGui::Selectable(clip.name.empty() ? "-" : clip.name.c_str(), c == playing,
                              ImGuiSelectableFlags_SpanAllColumns))
            app.Playback().SelectSequence(static_cast<i32>(i));
        CornersTip(clip.bounds, fresh);
        ImGui::PopID();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(SizeOf(clip.bounds).c_str());
        ImGui::TableNextColumn();
        if (!fresh) {
            ImGui::TextDisabled("-");
            continue;
        }
        const f32 gap = edit::ExtentGap(clip.bounds, *fresh);
        if (edit::GapMatters(gap, size))
            ImGui::TextColored(MeasuredInk(), "%.2f", static_cast<double>(gap));
        else
            ImGui::TextDisabled("%.2f", static_cast<double>(gap));
    }
    ImGui::EndTable();
}

void ExtentsEditor::StartMeasure(const edit::EditSession& session) {
    auto job = std::make_shared<Job>();
    job->document = session.Document();
    job->model = session.ModelIndex();
    job->measure.session = session.Serial();
    job->measure.revision = session.Revision();
    running_ = true;
    const std::string title = T("extents.measuring");
    ctx_.app.Tasks().Run(
        title,
        [job, title](io::ProgressMonitor& monitor) {
            monitor.Begin(title);
            const edit::ExtentEdit edit = edit::RecomputeExtents(job->document, job->model);
            job->measure.differs = !edit.empty();
            job->extents = edit.after;
            job->document = {};
            return io::TaskResult::Ok();
        },
        [this, job](const io::TaskOutcome& outcome) {
            running_ = false;
            const edit::EditSession* session = ctx_.app.Edit().Session();
            if (!outcome.ok || !session || session->Serial() != job->measure.session)
                return;
            job->measure.extents = std::make_shared<const edit::ModelExtents>(std::move(job->extents));
            ctx_.app.Edit().Workshop().extents.measure = std::move(job->measure);
        },
        /*cancellable=*/false, /*modal=*/false);
}

} // namespace whiteout::flakes

#include "ui/extents_editor.h"

#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/anim_edits.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/extent_edits.h"
#include "edit/extents_tool.h"
#include "imgui_palette.h"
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

/// @p extent's sphere, said after its sides.
void RadiusOf(const wem::Extent& extent) {
    if (!edit::HasVolume(extent))
        return;
    ImGui::SameLine();
    ImGui::TextDisabled("%s %.2f", T("extents.radius"), static_cast<double>(extent.sphereRadius));
}

/// @p index put into @p list or taken out of it.
void Toggle(std::vector<u32>& list, u32 index, bool in) {
    const auto at = std::find(list.begin(), list.end(), index);
    if (in && at == list.end())
        list.push_back(index);
    else if (!in && at != list.end())
        list.erase(at);
}

/// What one measure takes to its thread and brings back.
struct Job {
    wem::Document document;
    u32 model = 0;
    edit::ExtentOptions options;
    edit::ExtentsMeasure measure;
    edit::ModelExtents extents;
};

} // namespace

ExtentsEditor::ExtentsEditor(UiContext& ctx) : ctx_(ctx) {}

void ExtentsEditor::Build(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    edit::ExtentsToolState& tool = app.Edit().Workshop().extents;
    edit::ExtentOptions& options = edit::SessionExtentOptions(session);
    tool.hoveredMesh = ~0u;
    Note("extents.intro");
    BuildShow();
    // Ahead of the measure's check, so a changed option reads as measuring in
    // the frame it changed.
    if (BuildOptions(session, options))
        ++tool.serial;
    const bool current = edit::CurrentMeasure(tool.measure, session.Serial(), session.Revision(), tool.serial);
    if (!running_ && !current)
        StartMeasure(session, options);
    const edit::ModelExtents* measured = current ? tool.measure.extents.get() : nullptr;
    BuildModel(session, measured);
    // The list takes the room that is left above Recompute and what it said.
    const f32 footer = ImGui::GetFrameHeightWithSpacing() +
                       (tool.status.empty() ? 0.0f : ImGui::GetTextLineHeightWithSpacing() * 2.0f);
    if (BuildAnimations(session, options, measured, footer))
        ++tool.serial;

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
    ImGui::Checkbox(T("extents.spheres"), &tool.showSpheres);
    Tip("extents.spheres.tip");
}

bool ExtentsEditor::BuildOptions(const edit::EditSession& session, edit::ExtentOptions& options) {
    edit::ExtentsToolState& tool = ctx_.app.Edit().Workshop().extents;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    bool changed = false;
    ImGui::SeparatorText(T("extents.options"));
    const f32 half = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x * 0.5f;
    changed |= ImGui::Checkbox(T("extents.particles"), &options.particles);
    Tip("extents.particles.tip");
    ImGui::SameLine(half);
    changed |= ImGui::Checkbox(T("extents.ribbons"), &options.ribbons);
    Tip("extents.ribbons.tip");
    changed |= ImGui::Checkbox(T("extents.conservative"), &options.conservative);
    Tip("extents.conservative.tip");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
    changed |= ImGui::SliderFloat(T("extents.padding"), &options.padding, 0.0f, 50.0f, "%.0f%%",
                                  ImGuiSliderFlags_AlwaysClamp);
    Tip("extents.padding.tip");

    // The geosets left out, by the meshes they are written from.
    char header[160];
    std::snprintf(header, sizeof(header), T("extents.ignored"), static_cast<unsigned>(options.ignoredMeshes.size()));
    if (tool.openIgnored)
        ImGui::SetNextItemOpen(true);
    tool.openIgnored = false;
    const bool open = ImGui::CollapsingHeader((std::string(header) + "###extents.ignored").c_str());
    Tip("extents.ignored.tip");
    if (open) {
        const f32 rows = static_cast<f32>(std::clamp<usize>(model.meshes.size(), 1, 8));
        if (ImGui::BeginChild("##ignored", ImVec2(0.0f, rows * ImGui::GetFrameHeightWithSpacing() + 4.0f),
                              ImGuiChildFlags_Borders)) {
            for (u32 m = 0; m < model.meshes.size(); ++m) {
                const wem::Mesh& mesh = model.meshes[m];
                bool ignored = std::find(options.ignoredMeshes.begin(), options.ignoredMeshes.end(), m) !=
                               options.ignoredMeshes.end();
                char label[160];
                if (mesh.name.empty())
                    std::snprintf(label, sizeof(label), "#%u##%u", m, m);
                else
                    std::snprintf(label, sizeof(label), "%s##%u", mesh.name.c_str(), m);
                if (ImGui::Checkbox(label, &ignored)) {
                    Toggle(options.ignoredMeshes, m, ignored);
                    changed = true;
                }
                // The view marks the one pointed at: a name alone says little.
                if (ImGui::IsItemHovered())
                    tool.hoveredMesh = m;
                ImGui::SameLine();
                ImGui::TextDisabled("%u", mesh.vertexCount());
            }
        }
        ImGui::EndChild();
    }
    Note("extents.options.note");
    return changed;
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
    RadiusOf(stated);
    ImGui::TextDisabled("%s", T("extents.measured"));
    ImGui::SameLine(label);
    if (!measured) {
        ImGui::TextDisabled("%s", T("extents.measuring"));
        return;
    }
    const bool apart =
        edit::GapMatters(edit::ExtentGap(stated, measured->model), edit::LongestSide(measured->model));
    if (apart)
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(MeasuredInk()));
    ImGui::TextUnformatted(SizeOf(measured->model).c_str());
    if (apart)
        ImGui::PopStyleColor();
    CornersTip(stated, &measured->model);
    RadiusOf(measured->model);
}

bool ExtentsEditor::BuildAnimations(const edit::EditSession& session, edit::ExtentOptions& options,
                                    const edit::ModelExtents* measured, f32 footer) {
    ViewerApp& app = ctx_.app;
    const wem::Document& document = session.Document();
    bool changed = false;
    ImGui::SeparatorText(T("extents.animations"));
    const std::vector<u32> animations = edit::ListTimelineClips(document, session.ModelIndex()).animations;
    if (animations.empty()) {
        Note("extents.animations.none");
        return changed;
    }
    const u32 playing = ExtentsOverlay::PlayingClip(app);
    const f32 size = measured ? edit::LongestSide(measured->model) : 0.0f;
    constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    // Every row when the panel has the room, five at the least.
    const f32 row = ImGui::GetFrameHeightWithSpacing();
    const f32 whole = row * (static_cast<f32>(animations.size()) + 1.0f) + 6.0f;
    const f32 height = std::min(whole, std::max(ImGui::GetContentRegionAvail().y - footer, row * 5.0f));
    if (!ImGui::BeginTable("##extents", 4, kFlags, ImVec2(0, height)))
        return changed;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(T("extents.animation"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
    ImGui::TableSetupColumn(T("extents.col.size"), ImGuiTableColumnFlags_WidthStretch, 3.5f);
    ImGui::TableSetupColumn(T("extents.col.gap"), ImGuiTableColumnFlags_WidthStretch, 1.3f);
    ImGui::TableSetupColumn(T("extents.col.model"), ImGuiTableColumnFlags_WidthStretch, 1.4f);
    ImGui::TableHeadersRow();
    for (u32 i = 0; i < animations.size(); ++i) {
        const u32 c = animations[i];
        const wem::Clip& clip = document.clips[c];
        const wem::Extent* fresh = measured && c < measured->clips.size() ? &measured->clips[c] : nullptr;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::PushID(static_cast<int>(c));
        // A row plays its animation: the view then draws the model in it,
        // inside its box. The row's check is laid over it, so it lets one be.
        ImGui::AlignTextToFramePadding();
        if (ImGui::Selectable(clip.name.empty() ? "-" : clip.name.c_str(), c == playing,
                              ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap,
                              ImVec2(0.0f, ImGui::GetFrameHeight())))
            app.Playback().SelectSequence(static_cast<i32>(i));
        CornersTip(clip.bounds, fresh);
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(SizeOf(clip.bounds).c_str());
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        if (!fresh)
            ImGui::TextDisabled("-");
        else if (const f32 gap = edit::ExtentGap(clip.bounds, *fresh); edit::GapMatters(gap, size))
            ImGui::TextColored(ui::ChromeInk(MeasuredInk()), "%.2f", static_cast<double>(gap));
        else
            ImGui::TextDisabled("%.2f", static_cast<double>(gap));
        ImGui::TableNextColumn();
        bool counted = std::find(options.excludedClips.begin(), options.excludedClips.end(), c) ==
                       options.excludedClips.end();
        if (ImGui::Checkbox("##counted", &counted)) {
            Toggle(options.excludedClips, c, !counted);
            changed = true;
        }
        Tip("extents.col.model.tip");
        ImGui::PopID();
    }
    ImGui::EndTable();
    return changed;
}

void ExtentsEditor::StartMeasure(const edit::EditSession& session, const edit::ExtentOptions& options) {
    auto job = std::make_shared<Job>();
    job->document = session.Document();
    job->model = session.ModelIndex();
    job->options = options;
    job->measure.session = session.Serial();
    job->measure.revision = session.Revision();
    job->measure.serial = ctx_.app.Edit().Workshop().extents.serial;
    running_ = true;
    const std::string title = T("extents.measuring");
    ctx_.app.Tasks().Run(
        title,
        [job, title](io::ProgressMonitor& monitor) {
            monitor.Begin(title);
            const edit::ExtentEdit edit = edit::RecomputeExtents(job->document, job->model, job->options);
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

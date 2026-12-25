#include "icon.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/extents/extents_editor.h"
#include "ui/workspaces/workshop/playing_clip.h"
#include "ui/workspaces/workshop/tool_foot.h"

#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/anim_clip_read.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/extent_edits.h"
#include "edit/extents_tool.h"
#include "imgui_palette.h"
#include "io/load_task.h"
#include "io/progress.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"
#include "ui/workspaces/workshop/extents/extents_overlay.h"

#include <imgui.h>
#include <imgui_internal.h> // ScrollToItem

#include <algorithm>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;
using form_kit::Note;
using form_kit::Tip;

/// @p extent as its three sides, or "None" for one that bounds nothing.
std::string SizeOf(const wem::Extent& extent) {
    if (!edit::HasVolume(extent))
        return T("extents.none");
    const Vector3f size = extent.maximum - extent.minimum;
    char line[96];
    i18n::Format(line, sizeof(line), "extents.size", static_cast<double>(size.x),
                 static_cast<double>(size.y), static_cast<double>(size.z));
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

void ExtentsEditor::Build(edit::EditSession& session, ToolFoot& foot) {
    ViewerApp& app = ctx_.app;
    edit::ExtentsToolState& tool = app.Edit().Workshop().extents;
    edit::ExtentOptions& options = edit::SessionExtentOptions(session);
    tool.hoveredMesh = ~0u;
    const bool current = edit::CurrentMeasure(tool.measure, session.Serial(), session.Revision(), tool.serial);
    if (!running_ && !current)
        StartMeasure(session, options);
    const edit::ModelExtents* measured = current ? tool.measure.extents.get() : nullptr;
    BuildModel(session, measured);
    // Either list's ticks make the measure one of other options: the next is
    // started in the next frame.
    if (BuildOptions(session, options))
        ++tool.serial;
    if (BuildAnimations(session, options, measured))
        ++tool.serial;

    // Nothing to write once a measure has found the stated boxes exact.
    foot.message = &tool.status;
    foot.main = {"extents.recompute", ui::Icon::Extents, "extents.recompute.tip",
                 measured && !tool.measure.differs ? "edit.extents.current" : nullptr, false, [&app, &tool] {
                     app.Edit().RecomputeExtents();
                     tool.status.Done(app.Edit().Status());
                 }};
}

bool ExtentsEditor::BuildOptions(const edit::EditSession& session, edit::ExtentOptions& options) {
    edit::ExtentsToolState& tool = ctx_.app.Edit().Workshop().extents;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    bool changed = false;
    if (tool.openIgnored)
        ImGui::SetNextItemOpen(true);
    if (!ui::Section("extents.options", ui::Icon::Settings, false))
        return changed;
    const f32 half = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x * 0.5f;
    changed |= ImGui::Checkbox(T("extents.particles"), &options.particles);
    Tip("extents.particles.tip");
    ImGui::SameLine(half);
    changed |= ImGui::Checkbox(T("extents.ribbons"), &options.ribbons);
    Tip("extents.ribbons.tip");
    changed |= ImGui::Checkbox(T("extents.conservative"), &options.conservative);
    Tip("extents.conservative.tip");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
    changed |= ui::SliderFloat(T("extents.padding"), &options.padding, 0.0f, 50.0f, "%.0f%%",
                               ImGuiSliderFlags_AlwaysClamp);
    Tip("extents.padding.tip");

    // The geosets left out, by the meshes they are written from.
    char header[160];
    std::snprintf(header, sizeof(header), T("extents.ignored"), static_cast<unsigned>(options.ignoredMeshes.size()));
    if (tool.openIgnored)
        ImGui::SetNextItemOpen(true);
    tool.openIgnored = false;
    const bool open = ui::Section("extents.ignored", ui::Icon::Hidden, false, header);
    Tip("extents.ignored.tip");
    if (open) {
        const f32 rows = static_cast<f32>(std::clamp<usize>(model.meshes.size(), 1, 8));
        if (ImGui::BeginChild("##ignored", ImVec2(0.0f, rows * ImGui::GetFrameHeightWithSpacing() + 4.0f),
                              ImGuiChildFlags_Borders)) {
            ignoredTicks_.Begin();
            for (u32 m = 0; m < model.meshes.size(); ++m) {
                const wem::Mesh& mesh = model.meshes[m];
                char label[160];
                if (mesh.name.empty())
                    std::snprintf(label, sizeof(label), "#%u##%u", m, m);
                else
                    std::snprintf(label, sizeof(label), "%s##%u", mesh.name.c_str(), m);
                ignoredTicks_.Tick(label, m,
                                   std::find(options.ignoredMeshes.begin(), options.ignoredMeshes.end(), m) !=
                                       options.ignoredMeshes.end());
                // The view marks the one pointed at: a name alone says little.
                if (ImGui::IsItemHovered())
                    tool.hoveredMesh = m;
                ImGui::SameLine();
                ImGui::TextDisabled("%u", mesh.vertexCount());
            }
            if (const auto change = ignoredTicks_.End()) {
                ui::ApplyTicks(*change, options.ignoredMeshes);
                changed = true;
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
                      ImGui::GetStyle().ItemSpacing.x * 3.0f + ImGui::GetFontSize() * 0.8f;
    // In the inks the view draws the two in.
    ui::InkDash(kExtentsModelRgba);
    ImGui::TextDisabled("%s", T("extents.stated"));
    ImGui::SameLine(label);
    ImGui::TextUnformatted(SizeOf(stated).c_str());
    CornersTip(stated, measured ? &measured->model : nullptr);
    RadiusOf(stated);
    ui::InkDash(kExtentsMeasuredRgba);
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
                                    const edit::ModelExtents* measured) {
    ViewerApp& app = ctx_.app;
    const wem::Document& document = session.Document();
    bool changed = false;
    ImGui::SeparatorText(T("extents.animations"));
    std::vector<u32> animations = edit::ListTimelineClips(document, session.ModelIndex()).animations;
    if (animations.empty()) {
        Note("extents.animations.none");
        return changed;
    }
    const u32 playing = PlayingClip(app);
    const f32 size = measured ? edit::LongestSide(measured->model) : 0.0f;
    constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp |
                                       ImGuiTableFlags_Sortable | ImGuiTableFlags_SortTristate;
    // Every row when the panel has the room, five at the least.
    const f32 row = ImGui::GetFrameHeightWithSpacing();
    const f32 whole = row * (static_cast<f32>(animations.size()) + 1.0f) + 6.0f;
    const f32 height = std::min(whole, std::max(ImGui::GetContentRegionAvail().y, row * 5.0f));
    if (!ImGui::BeginTable("##extents", 4, kFlags, ImVec2(0, height)))
        return changed;
    ImGui::TableSetupScrollFreeze(0, 1);
    constexpr ImGuiTableColumnFlags kPlain = ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_NoSort;
    ImGui::TableSetupColumn(T("extents.animation"), kPlain, 3.0f);
    ImGui::TableSetupColumn(T("extents.col.size"), kPlain, 3.5f);
    ImGui::TableSetupColumn(T("extents.col.gap"),
                            ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_PreferSortDescending, 1.6f);
    ImGui::TableSetupColumn(T("extents.col.model"), kPlain, 1.4f);
    ImGui::TableHeadersRow();
    // The furthest off first, or last; else the model's own order, which a
    // measure under way keeps too.
    const auto gapOf = [&](u32 c) {
        return c < measured->clips.size() ? edit::ExtentGap(document.clips[c].bounds, measured->clips[c]) : 0.0f;
    };
    if (const ImGuiTableSortSpecs* sort = ImGui::TableGetSortSpecs(); sort && sort->SpecsCount > 0 && measured) {
        const bool down = sort->Specs[0].SortDirection == ImGuiSortDirection_Descending;
        std::stable_sort(animations.begin(), animations.end(),
                         [&](u32 a, u32 b) { return down ? gapOf(a) > gapOf(b) : gapOf(a) < gapOf(b); });
    }
    countedTicks_.Begin();
    for (const u32 c : animations) {
        const wem::Clip& clip = document.clips[c];
        const wem::Extent* fresh = measured && c < measured->clips.size() ? &measured->clips[c] : nullptr;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::PushID(static_cast<int>(c));
        // A row plays its animation: the view then draws the model in it,
        // inside its box. The row's check is laid over it, so it lets one be.
        ImGui::AlignTextToFramePadding();
        if (ui::PickRow(clip.name.empty() ? "-" : clip.name.c_str(), c == playing,
                        ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap,
                        ImVec2(0.0f, ImGui::GetFrameHeight())))
            PlayClip(app, c);
        // Played from elsewhere, the ribbon or a key: its row comes into view.
        if (c == playing && std::exchange(followed_, c) != c)
            ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);
        CornersTip(clip.bounds, fresh);
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(SizeOf(clip.bounds).c_str());
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        char apart[32];
        if (!fresh)
            ui::RowQuiet(c == playing, "-");
        else if (const f32 gap = edit::ExtentGap(clip.bounds, *fresh); edit::GapMatters(gap, size))
            ImGui::TextColored(ui::ChromeInk(MeasuredInk()), "%.2f", static_cast<double>(gap));
        else {
            std::snprintf(apart, sizeof(apart), "%.2f", static_cast<double>(gap));
            ui::RowQuiet(c == playing, apart);
        }
        ImGui::TableNextColumn();
        countedTicks_.Tick("##counted", c,
                           std::find(options.excludedClips.begin(), options.excludedClips.end(), c) ==
                               options.excludedClips.end());
        Tip("extents.col.model.tip");
        ImGui::PopID();
    }
    // What is ticked counts; the options hold the ones that do not.
    if (std::optional<ui::TickList::Change> change = countedTicks_.End()) {
        change->on = !change->on;
        ui::ApplyTicks(*change, options.excludedClips);
        changed = true;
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

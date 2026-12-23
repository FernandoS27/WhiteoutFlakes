#include "ui/face_lines_window.h"

#include "app/viewer_app.h"
#include "documents/document.h"
#include "documents/document_manager.h"
#include "face/face_library.h"
#include "features/face_preview.h"
#include "features/game_features.h"
#include "imgui_saved_sizes.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "string_util.h"
#include "ui/file_dialogs.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <span>
#include <string_view>

namespace whiteout::flakes {

namespace {

/// Whether @p text holds @p needle, which is lowercase. No copy: a search
/// reads tens of thousands of line names.
bool Holds(std::string_view text, std::string_view needle) {
    return std::search(text.begin(), text.end(), needle.begin(), needle.end(),
                       [](char a, char b) { return tools::ToLowerAscii(a) == b; }) != text.end();
}

/// The set itself matches, by what its row shows.
bool SetHolds(const face::FaceSet& set, std::string_view needle) {
    return Holds(set.name, needle) || Holds(set.place, needle) || Holds(set.rig, needle);
}

void TipOnHover(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", i18n::tr(key));
}

} // namespace

void FaceLinesWindow::Build() {
    FacePreview* face = ctx_.app.Features().Face();
    if (!open_ || !face)
        return;
    // In the view's corner under its buttons, so the face stays in sight.
    const ui::Rect view = ui::ViewportRect(ctx_.app);
    const f32 step = ImGui::GetFrameHeight();
    ImGui::SetNextWindowPos(ImVec2(view.min.x + step, view.min.y + 2.0f * step), ImGuiCond_Once);
    ui::SetNextWindowSavedSize("facelines", ImVec2(ui::kFaceLinesWidth, ui::kFaceLinesHeight), ImGuiCond_Appearing);
    // "###" keeps the window's identity when the language changes its title.
    const std::string title = std::string(i18n::tr("face.browse.title")) + "###facelines";
    if (!ui::BeginToolWindow(title.c_str(), &open_)) {
        ImGui::End();
        return;
    }
    ui::KeepWindowSize("facelines");
    if (face->Current().stage != FacePreview::Stage::Ready) {
        ui::WrappedTextDisabled(i18n::tr("face.browse.no_face"));
        ImGui::End();
        return;
    }
    face->ListStorageSets();

    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    const f32 every = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x +
                      ImGui::CalcTextSize(i18n::tr("face.browse.every")).x + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetNextItemWidth(-every);
    ImGui::InputTextWithHint("##search", i18n::tr("face.browse.search"), &filter_);
    ImGui::SameLine();
    ImGui::Checkbox(i18n::tr("face.browse.every"), &every_);
    TipOnHover("face.browse.every.tip");
    Narrow(*face);

    // A pane left to size itself fills the window, not the table's cell, and
    // pushes the footer out.
    const f32 height = std::max(ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() -
                                    2.0f * ImGui::GetStyle().CellPadding.y,
                                ImGui::GetFrameHeight());
    if (ImGui::BeginTable("##panes", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("##sets", ImGuiTableColumnFlags_WidthStretch, ui::kFaceSetsPaneWeight);
        ImGui::TableSetupColumn("##lines", ImGuiTableColumnFlags_WidthStretch, ui::kFaceLinesPaneWeight);
        ImGui::TableNextColumn();
        BuildSets(*face, height);
        ImGui::TableNextColumn();
        BuildLines(*face, height);
        ImGui::EndTable();
    }
    BuildFooter(*face);
    ImGui::End();
}

void FaceLinesWindow::Narrow(const FacePreview& face) {
    if (shownSerial_ == face.SetsSerial() && shownFilter_ == filter_ && shownEvery_ == every_)
        return;
    shownSerial_ = face.SetsSerial();
    shownFilter_ = filter_;
    shownEvery_ = every_;
    shown_.clear();
    const std::string needle = tools::ToLowerAscii(filter_);
    std::span<const face::FaceSet* const> sets = face.Sets();
    if (!every_)
        sets = sets.first(face.FaceSetCount());
    for (usize i = 0; i < sets.size(); ++i) {
        const face::FaceSet& set = *sets[i];
        if (needle.empty() || SetHolds(set, needle) ||
            std::any_of(set.lines.begin(), set.lines.end(),
                        [&](const face::FaceLine& line) { return Holds(line.label, needle); }))
            shown_.push_back(static_cast<i32>(i));
    }
}

void FaceLinesWindow::BuildSets(FacePreview& face, f32 height) {
    const std::span<const face::FaceSet* const> sets = face.Sets();
    // Whose face a set was made for tells nothing while all are this one's.
    if (!ImGui::BeginTable("##sets", every_ ? 4 : 3,
                           ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp,
                           ImVec2(0.0f, height)))
        return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(i18n::tr("face.browse.column.set"), 0, ui::kFaceSetNameWeight);
    ImGui::TableSetupColumn(i18n::tr("face.browse.column.place"), 0, ui::kFaceSetPlaceWeight);
    if (every_)
        ImGui::TableSetupColumn(i18n::tr("face.browse.column.face"), 0, ui::kFaceSetRigWeight);
    ImGui::TableSetupColumn(i18n::tr("face.browse.column.lines"), ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableHeadersRow();

    const i32 current = face.CurrentSet();
    const std::string at = current >= 0 ? sets[static_cast<usize>(current)]->path : std::string();
    const auto row = std::find(shown_.begin(), shown_.end(), current);
    const bool scroll = scrolledTo_ != at && row != shown_.end();
    i32 picked = -1;
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<i32>(shown_.size()));
    if (scroll)
        clipper.IncludeItemByIndex(static_cast<i32>(row - shown_.begin()));
    while (clipper.Step())
        for (i32 r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
            const i32 index = shown_[static_cast<usize>(r)];
            const face::FaceSet& set = *sets[static_cast<usize>(index)];
            ImGui::PushID(index);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ui::PickRow("##set", index == current, ImGuiSelectableFlags_SpanAllColumns))
                picked = index;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s", set.path.c_str());
            if (scroll && index == current) {
                ImGui::SetScrollHereY();
                scrolledTo_ = at;
            }
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::TextUnformatted(set.name.c_str());
            ImGui::TableNextColumn();
            ui::RowQuiet(index == current, set.place.c_str());
            if (every_) {
                ImGui::TableNextColumn();
                ui::RowQuiet(index == current, set.rig.c_str());
            }
            ImGui::TableNextColumn();
            ImGui::Text("%d", static_cast<i32>(set.lines.size()));
            ImGui::PopID();
        }
    if (shown_.empty()) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", i18n::tr(filter_.empty() ? "face.no_lines" : "face.browse.no_match"));
    }
    ImGui::EndTable();
    if (picked >= 0) {
        face.UseSet(picked);
        // Where it was clicked is where it stays.
        scrolledTo_ = sets[static_cast<usize>(picked)]->path;
    }
}

void FaceLinesWindow::BuildLines(FacePreview& face, f32 height) {
    if (!ImGui::BeginChild("##lines", ImVec2(0.0f, height))) {
        ImGui::EndChild();
        return;
    }
    const i32 current = face.CurrentSet();
    const std::vector<std::string>& labels = face.LineLabels();
    std::vector<i32> rows;
    const face::FaceSet* set = nullptr;
    if (current >= 0) {
        set = face.Sets()[static_cast<usize>(current)];
        // Found by its lines, a set shows those; found by itself, them all.
        const std::string needle = tools::ToLowerAscii(filter_);
        const bool any = !needle.empty() && !SetHolds(*set, needle) &&
                         std::any_of(labels.begin(), labels.end(), [&](const std::string& l) { return Holds(l, needle); });
        for (usize i = 0; i < labels.size(); ++i)
            if (!any || Holds(labels[i], needle))
                rows.push_back(static_cast<i32>(i));
    }
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<i32>(rows.size()));
    while (clipper.Step())
        for (i32 r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
            const i32 index = rows[static_cast<usize>(r)];
            const bool silent = set->lines[static_cast<usize>(index)].voice.empty();
            ImGui::PushID(index);
            if (silent)
                ImGui::PushStyleColor(ImGuiCol_Text, ui::RowQuietInk(index == face.Selected()));
            const bool clicked = ui::PickRow(labels[static_cast<usize>(index)].c_str(), index == face.Selected(),
                                             ImGuiSelectableFlags_AllowDoubleClick);
            if (silent) {
                ImGui::PopStyleColor();
                TipOnHover("face.browse.no_voice");
            }
            if (clicked) {
                face.Select(index);
                // One playing gives way to the one picked.
                if (face.Playing() || ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    face.Play();
            }
            ImGui::PopID();
        }
    ImGui::EndChild();
}

void FaceLinesWindow::BuildFooter(FacePreview& face) {
    const bool playing = face.Playing();
    ImGui::BeginDisabled(!playing && face.LineLabels().empty());
    if (ImGui::Button(i18n::tr(playing ? "face.stop" : "face.play"))) {
        if (playing)
            face.Stop();
        else
            face.Play();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("face.browse.open")))
        if (const auto path = PickFaceSetFile(ctx_.app.Documents().ActiveState().modelPath.parent_path()))
            face.OpenSet(*path);
    TipOnHover("face.browse.open.tip");

    ImGui::SameLine();
    const FacePreview::Status status = face.Current();
    if (!face.LastError().empty()) {
        ImGui::TextDisabled("%s", i18n::tr("face.error"));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", face.LastError().c_str());
    } else if (status.indexing) {
        const std::string note =
            status.fractionKnown ? i18n::Formatted("face.indexing.percent", static_cast<i32>(status.fraction * 100.0f))
                                 : std::string(i18n::tr("face.indexing"));
        ImGui::TextDisabled("%s", note.c_str());
    } else {
        ImGui::TextDisabled("%s", i18n::tr("face.browse.hint"));
    }
}

} // namespace whiteout::flakes

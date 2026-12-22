// The Merge Options window's Visibility tab (EDIT_MODE_SCENE_MERGER_DESIGN.md
// §9.5): two policies, and every object of the result against every one of its
// animations, each cell what the merge writes there — own keys, shown, hidden,
// or following another object — any of them set by hand.

#include "ui/workspaces/workshop/scene_merge/scene_merge_window.h"

#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_shapes.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "imgui_theme.h"
#include "ui/node_filter_bar.h"
#include "ui/ui_context.h"
#include "ui/workspaces/workshop/merge_window_common.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace whiteout::flakes {

using namespace merge_ui;

namespace {

const char* StateKey(edit::VisState state) {
    switch (state) {
    case edit::VisState::Own:
        return "merge.vis.own";
    case edit::VisState::Shown:
        return "merge.vis.shown";
    case edit::VisState::Hidden:
        return "merge.vis.hidden";
    case edit::VisState::Follow:
        return "merge.vis.follow";
    default:
        return "merge.vis.policy";
    }
}

/// A cell's glyph, drawn: a dot its own keys, a filled square shown, an empty
/// one hidden, a ring following another. An override is drawn bright.
void Glyph(ImDrawList* dl, ImVec2 centre, f32 size, const edit::VisCell& cell, bool selected) {
    const ImU32 ink =
        cell.overridden ? ui::ChromeInk(IM_COL32(255, 210, 120, 255)) : ImGui::GetColorU32(ImGuiCol_Text);
    const f32 r = size * 0.3f;
    switch (cell.state) {
    case edit::VisState::Own:
        dl->AddCircleFilled(centre, r * 0.8f, ink);
        break;
    case edit::VisState::Shown:
        dl->AddRectFilled(ImVec2(centre.x - r, centre.y - r), ImVec2(centre.x + r, centre.y + r), ink);
        break;
    case edit::VisState::Hidden:
        dl->AddRect(ImVec2(centre.x - r, centre.y - r), ImVec2(centre.x + r, centre.y + r), ink, 0.0f, 0,
                    cell.overridden ? 2.0f : 1.0f);
        break;
    case edit::VisState::Follow:
        dl->AddCircle(centre, r, ink, 0, cell.overridden ? 2.0f : 1.0f);
        dl->AddLine(ImVec2(centre.x - r * 0.5f, centre.y), ImVec2(centre.x + r * 0.5f, centre.y), ink);
        break;
    default:
        break;
    }
    if (selected)
        dl->AddRect(ImVec2(centre.x - size * 0.5f, centre.y - size * 0.5f),
                    ImVec2(centre.x + size * 0.5f, centre.y + size * 0.5f),
                    ImGui::GetColorU32(ImGuiCol_HeaderActive), 2.0f, 0, 1.5f);
}

} // namespace

void SceneMergeWindow::BuildVisibility(edit::EditSession& session, WorkshopState& ws) {
    edit::MergePlan& plan = ws.mergeOptions.plan;
    const f32 dpi = ImGuiDpiScale();
    (void)session;

    // The two policies.
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("merge.vis.donor_policy"));
    ImGui::SameLine();
    {
        int policy = static_cast<int>(plan.donorInOurs);
        const char* items[] = {T("merge.vis.donor_policy.own_clips"), T("merge.vis.policy.shown"),
                               T("merge.vis.policy.hidden")};
        ImGui::SetNextItemWidth(260.0f * dpi);
        if (ImGui::Combo("##donorpolicy", &policy, items, 3)) {
            plan.donorInOurs = static_cast<edit::DonorVisPolicy>(policy);
            Touched(ws);
        }
        Tip("merge.vis.donor_policy.tip");
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("merge.vis.ours_policy"));
    ImGui::SameLine();
    {
        int policy = static_cast<int>(plan.oursInDonor);
        const char* items[] = {T("merge.vis.ours_policy.stand"), T("merge.vis.policy.shown"),
                               T("merge.vis.policy.hidden")};
        ImGui::SetNextItemWidth(260.0f * dpi);
        if (ImGui::Combo("##ourspolicy", &policy, items, 3)) {
            plan.oursInDonor = static_cast<edit::OursVisPolicy>(policy);
            Touched(ws);
        }
        Tip("merge.vis.ours_policy.tip");
    }
    ImGui::SetNextItemWidth(160.0f * dpi);
    ImGui::InputTextWithHint("##visfind", T("workshop.equivalence.filter"), find_, sizeof(find_));
    ImGui::SameLine();
    ImGui::Checkbox(T("merge.vis.show_donor"), &showDonor_);
    ImGui::SameLine();
    ImGui::Checkbox(T("merge.vis.show_ours"), &showOurs_);
    Tip("merge.vis.show_ours.tip");
    ImGui::SameLine();
    ImGui::Checkbox(T("merge.vis.overrides_only"), &overridesOnly_);
    Tip("merge.vis.overrides_only.tip");

    const edit::VisibilityGrid& grid = grid_;
    if (grid.columns.empty() || grid.rows.empty()) {
        Note("merge.vis.empty");
        return;
    }
    // The rows this filter keeps.
    std::vector<u32> rows;
    for (u32 r = 0; r < grid.rows.size(); ++r) {
        const edit::VisRow& row = grid.rows[r];
        if ((row.key.donor && !showDonor_) || (!row.key.donor && !showOurs_))
            continue;
        if (find_[0] != '\0' && edit::FindName(row.name, find_) == std::string_view::npos)
            continue;
        if (overridesOnly_) {
            bool any = false;
            for (u32 c = 0; c < grid.columns.size(); ++c)
                any = any || grid.at(r, c).overridden;
            if (!any)
                continue;
        }
        rows.push_back(r);
    }
    if (rows.empty() && !showOurs_) {
        Note("merge.vis.ours_hidden");
        return;
    }

    const ImGuiTableFlags flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
                                  ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
    const i32 columns = static_cast<i32>(std::min<usize>(grid.columns.size() + 1, 500));
    const f32 cell = ImGui::GetFrameHeight();
    bool menu = false;
    if (ImGui::BeginTable("##grid", columns, flags, ImVec2(0.0f, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(1, 1);
        ImGui::TableSetupColumn(T("merge.vis.col.object"), ImGuiTableColumnFlags_WidthFixed, 200.0f * dpi);
        for (i32 c = 1; c < columns; ++c) {
            const u32 at = static_cast<u32>(c - 1);
            std::string name = grid.columnNames[at];
            if (grid.fed[at] && !grid.columns[at].isNew)
                name += "+"; // receives donor keys
            if (grid.columns[at].isNew)
                name += "*";
            ImGui::TableSetupColumn((name + "##c" + std::to_string(at)).c_str(), ImGuiTableColumnFlags_WidthFixed,
                                    std::max(cell, ImGui::CalcTextSize(name.c_str()).x) + 4.0f * dpi);
        }
        // The header: a click on a column takes the whole column.
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
        for (i32 c = 0; c < columns; ++c) {
            ImGui::TableSetColumnIndex(c);
            ImGui::PushID(c);
            ImGui::TableHeader(ImGui::TableGetColumnName(c));
            if (c > 0 && ImGui::IsItemClicked()) {
                if (!ImGui::GetIO().KeyCtrl)
                    cells_.clear();
                for (const u32 r : rows)
                    if (!grid.rows[r].disabled)
                        cells_.insert(Cell{r, static_cast<u32>(c - 1)});
            }
            if (c > 0 && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T(grid.columns[static_cast<u32>(c - 1)].isNew ? "merge.vis.col.new.tip"
                                          : grid.fed[static_cast<u32>(c - 1)] ? "merge.vis.col.fed.tip"
                                                                                 : "merge.vis.col.ours.tip"));
            ImGui::PopID();
        }
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const u32 r = rows[static_cast<u32>(i)];
                const edit::VisRow& row = grid.rows[r];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::PushID(static_cast<int>(r));
                // The object: whose it is (a dot, the donor's warm), its kind's
                // icon, its name; a click takes the whole row.
                const f32 x = ImGui::GetCursorPosX();
                if (ImGui::Selectable("##rowsel", false, ImGuiSelectableFlags_AllowOverlap, ImVec2(0.0f, cell)) &&
                    !row.disabled) {
                    if (!ImGui::GetIO().KeyCtrl)
                        cells_.clear();
                    for (u32 c = 0; c < grid.columns.size(); ++c)
                        cells_.insert(Cell{r, c});
                }
                const bool hovered = ImGui::IsItemHovered();
                ImGui::SameLine();
                ImGui::SetCursorPosX(x);
                {
                    const f32 side = ImGui::GetTextLineHeight();
                    const ImVec2 at = ImGui::GetCursorScreenPos();
                    ImGui::GetWindowDrawList()->AddCircleFilled(
                        ImVec2(at.x + side * 0.3f, at.y + cell * 0.5f), side * 0.18f,
                        ui::ChromeInk(row.key.donor ? IM_COL32(220, 150, 70, 255)
                                                    : IM_COL32(110, 190, 110, 255)));
                    ImGui::Dummy(ImVec2(side * 0.6f, side));
                    ImGui::SameLine();
                    if (row.key.mesh) {
                        const ImVec2 icon = ImGui::GetCursorScreenPos();
                        ui::DrawIcon(ImGui::GetWindowDrawList(), ui::Icon::Mesh,
                                     ImVec2(icon.x + side * 0.5f, icon.y + side * 0.5f), ui::IconSmall(),
                                     ImGui::GetColorU32(ImGuiCol_Text));
                        ImGui::Dummy(ImVec2(side, side));
                        ImGui::SameLine();
                        if (row.disabled)
                            ImGui::TextDisabled("%s", row.name.c_str());
                        else
                            ImGui::TextUnformatted(row.name.c_str());
                    } else {
                        wem::Node shape;
                        shape.kind = row.kind;
                        ui::NodeRowLabel(row.kind, edit::NodeKindColorRgba(shape), row.name, find_,
                                         row.disabled != nullptr);
                    }
                }
                if (row.disabled && hovered) {
                    char line[256];
                    std::snprintf(line, sizeof(line), T(row.disabled), row.loop.c_str());
                    ImGui::SetTooltip("%s", line);
                }
                for (u32 c = 0; c + 1 < static_cast<u32>(columns); ++c) {
                    ImGui::TableSetColumnIndex(static_cast<int>(c + 1));
                    ImGui::PushID(static_cast<int>(c));
                    const ImVec2 at = ImGui::GetCursorScreenPos();
                    const f32 width = ImGui::GetColumnWidth();
                    ImGui::InvisibleButton("##cell", ImVec2(width, cell),
                                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
                    const Cell here{r, c};
                    const bool selected = cells_.count(here) != 0;
                    if (row.disabled) {
                        ImGui::GetWindowDrawList()->AddLine(ImVec2(at.x + width * 0.3f, at.y + cell * 0.5f),
                                                            ImVec2(at.x + width * 0.7f, at.y + cell * 0.5f),
                                                            ImGui::GetColorU32(ImGuiCol_TextDisabled));
                    } else {
                        Glyph(ImGui::GetWindowDrawList(), ImVec2(at.x + width * 0.5f, at.y + cell * 0.5f), cell,
                              grid.at(r, c), selected);
                        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                            const ImGuiIO& io = ImGui::GetIO();
                            if (io.KeyShift && !cells_.empty()) {
                                // The rectangle from the anchor to here.
                                const u32 r0 = std::min(cellAnchor_.row, r);
                                const u32 r1 = std::max(cellAnchor_.row, r);
                                const u32 c0 = std::min(cellAnchor_.column, c);
                                const u32 c1 = std::max(cellAnchor_.column, c);
                                if (!io.KeyCtrl)
                                    cells_.clear();
                                for (const u32 rr : rows)
                                    if (rr >= r0 && rr <= r1 && !grid.rows[rr].disabled)
                                        for (u32 cc = c0; cc <= c1; ++cc)
                                            cells_.insert(Cell{rr, cc});
                            } else {
                                if (!io.KeyCtrl)
                                    cells_.clear();
                                if (!cells_.erase(here))
                                    cells_.insert(here);
                                cellAnchor_ = here;
                            }
                        }
                        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                            if (!selected) {
                                cells_.clear();
                                cells_.insert(here);
                                cellAnchor_ = here;
                            }
                            menu = true;
                        }
                        if (ImGui::IsItemHovered()) {
                            const edit::VisCell& v = grid.at(r, c);
                            ImGui::SetTooltip("%s \xc2\xb7 %s\n%s%s", row.name.c_str(), grid.columnNames[c].c_str(),
                                              T(StateKey(v.state)), v.overridden ? T("merge.vis.by_hand") : "");
                        }
                    }
                    ImGui::PopID();
                }
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }
    if (menu)
        ImGui::OpenPopup("##cellmenu");
    BuildCellMenu(session, ws);
}

void SceneMergeWindow::BuildCellMenu(edit::EditSession& session, WorkshopState& ws) {
    (void)session;
    if (!ImGui::BeginPopup("##cellmenu"))
        return;
    edit::MergePlan& plan = ws.mergeOptions.plan;
    const edit::VisibilityGrid& grid = grid_;
    const auto set = [&](edit::VisState state, edit::VisKey follow) {
        for (const Cell& cell : cells_) {
            if (cell.row >= grid.rows.size() || cell.column >= grid.columns.size())
                continue;
            const auto key = std::make_pair(grid.rows[cell.row].key, grid.columns[cell.column]);
            if (state == edit::VisState::Policy)
                plan.overrides.erase(key);
            else
                plan.overrides[key] = edit::VisOverride{state, follow};
        }
        Touched(ws);
        ImGui::CloseCurrentPopup();
    };
    if (ImGui::MenuItem(T("merge.vis.own")))
        set(edit::VisState::Own, {});
    if (ImGui::MenuItem(T("merge.vis.shown")))
        set(edit::VisState::Shown, {});
    if (ImGui::MenuItem(T("merge.vis.hidden")))
        set(edit::VisState::Hidden, {});
    if (ImGui::BeginMenu(T("merge.vis.follow"))) {
        for (u32 r = 0; r < grid.rows.size(); ++r) {
            const edit::VisRow& row = grid.rows[r];
            ImGui::PushID(static_cast<int>(r));
            char label[160];
            std::snprintf(label, sizeof(label), "%s (%s)", row.name.c_str(),
                          T(row.key.donor ? "merge.vis.whose.donor" : "merge.vis.whose.ours"));
            if (ImGui::MenuItem(label))
                set(edit::VisState::Follow, row.key);
            ImGui::PopID();
        }
        ImGui::EndMenu();
    }
    ImGui::Separator();
    if (ImGui::MenuItem(T("merge.vis.reset")))
        set(edit::VisState::Policy, {});
    ImGui::EndPopup();
}

} // namespace whiteout::flakes

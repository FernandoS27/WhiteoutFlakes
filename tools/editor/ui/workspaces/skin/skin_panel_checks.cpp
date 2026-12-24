// The Skin panel's checks (EDIT_MODE_SKIN_DESIGN.md §5.4): the problems found, the
// stress poses, and what the classic model's bone groups make of the weights.

#include "ui/workspaces/skin/skin_panel.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/live_symmetry.h"
#include "edit/skin_pose.h"
#include "edit/skin_view.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/ui_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/skin/skin_overlay.h"

#include <imgui.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/skinning/generate.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

using form_kit::T;

} // namespace

// ---- Problems (§5.4, UX §7) ------------------------------------------------------

void SkinPanel::BuildProblems() {
    const edit::SkinProblems& problems = overlay_.Frame().problems;
    u32 total = 0;
    for (u32 k = 0; k < edit::kSkinProblemKinds; ++k)
        total += problems.points[k];
    // The header carries the count, so a closed section still says whether
    // anything is wrong.
    char title[96];
    if (total != 0)
        std::snprintf(title, sizeof(title), T("skin.panel.problems.count"), total);
    if (!ui::Section("skin.panel.problems", ui::Icon::ViewProblems, true, total != 0 ? title : nullptr))
        return;
    if (!problems.Any()) {
        ImGui::TextDisabled("%s", T("skin.panel.noproblems"));
        return;
    }
    // One line per kind: the count selects its points, by the one selection
    // rule (UX §5.1), and a kind a command cures has that command beside it.
    // The order is the enum's, which is §4.2's.
    static constexpr const char* kKinds[edit::kSkinProblemKinds] = {
        "skin.problem.unskinned",      "skin.problem.unnormalised",
        "skin.problem.overlimit",      "skin.problem.nonbone",
        "skin.problem.writtendiffers", "skin.problem.disagrees",
        "skin.problem.classicmerged",
    };
    for (u32 k = 0; k < edit::kSkinProblemKinds; ++k) {
        if (problems.points[k] == 0)
            continue;
        ImGui::PushID(static_cast<i32>(k));
        char label[96];
        std::snprintf(label, sizeof(label), T(kKinds[k]), problems.points[k]);
        if (ImGui::Button(label))
            overlay_.SelectProblem(edit::SkinProblemBit(k));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("skin.problem.select.tip"));
        if (SkinOverlay::ProblemFixable(edit::SkinProblemBit(k))) {
            ImGui::SameLine();
            if (ImGui::Button(T("skin.problem.fix")))
                overlay_.FixProblem(edit::SkinProblemBit(k));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("skin.problem.fix.tip"));
        }
        ImGui::PopID();
    }
}

// ---- The stress test's findings (§11.3) -----------------------------------------

void SkinPanel::BuildStress() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::StressState& stress = session->PoseStrip().stress;
    if (!stress.running && stress.rows.empty())
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    if (!ui::Section("skin.panel.stress", ui::Icon::Stress))
        return;
    if (stress.running) {
        ImGui::TextUnformatted(i18n::Formatted("skin.panel.stress.running",
                                               static_cast<int>(stress.at + 1),
                                               static_cast<int>(stress.bones.size()))
                                   .c_str());
    }
    if (stress.rows.empty()) {
        if (!stress.running)
            ImGui::TextDisabled("%s", T("skin.panel.stress.clean"));
        return;
    }
    // Worst first, and a click is the point of the row: it puts the bone back
    // where it tore and selects what tore.
    for (usize row = 0; row < stress.rows.size(); ++row) {
        const edit::StressRow& found = stress.rows[row];
        const char* name = found.bone < mdl.nodes.size() ? mdl.nodes.nodes[found.bone].name.c_str()
                                                         : "?";
        char label[160];
        i18n::Format(label, sizeof(label), "skin.panel.stress.row", name,
                     static_cast<double>(found.stretch * 100.0f));
        ImGui::PushID(static_cast<i32>(row));
        if (ImGui::Selectable(label))
            overlay_.RecallStressRow(row);
        // The classic column, while that file is shown (§11.3, §12.6).
        if (found.classic > 0.0f) {
            ImGui::SameLine();
            ImGui::TextDisabled(T("skin.panel.stress.classic"),
                                static_cast<double>(found.classic));
        }
        ImGui::PopID();
    }
}

// ---- The classic file (§12.6) ----------------------------------------------------

void SkinPanel::BuildClassic() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !overlay_.ClassicOffered())
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const edit::ClassicSummary summary = edit::SummariseClassic(mdl, overlay_.Frame().Classic());
    // Closed by default: it is about the other file, and most of a session is
    // not spent on it.
    if (!ui::Section("skin.panel.classic", ui::Icon::File, false))
        return;
    if (!summary.Any()) {
        ImGui::TextDisabled("%s", T("skin.panel.classic.none"));
        return;
    }

    // Groups: the fullest geosets, against the 256 a `GNDX` byte holds.
    std::string groups;
    for (usize g = 0; g < summary.groups.size() && g < 4; ++g) {
        if (!groups.empty())
            groups += ", ";
        groups += std::to_string(summary.groups[g]);
    }
    ImGui::Text(T("skin.panel.classic.groups"), groups.c_str());
    if (summary.overflowing != 0)
        ImGui::TextColored(ui::ChromeInk(ImVec4(1.0f, 0.45f, 0.35f, 1.0f)), T("skin.panel.classic.overflow"),
                           summary.overflowing);
    ImGui::Text(T("skin.panel.classic.snapped"), summary.snapped);

    const auto row = [&](const char* key, u32 count, SkinOverlay::ClassicSet which) {
        char label[96];
        std::snprintf(label, sizeof(label), T(key), count);
        ImGui::BeginDisabled(count == 0);
        if (ImGui::Button(label))
            overlay_.SelectClassic(which, tolerance_);
        ImGui::EndDisabled();
    };
    row("skin.panel.classic.merged", summary.merged, SkinOverlay::ClassicSet::Merged);
    row("skin.panel.classic.pinned", summary.pinned, SkinOverlay::ClassicSet::Pinned);

    // The tolerance measures POSITION, not weights: a 0.8/0.2 point snapped to
    // rigid is invisible where its two bones never move apart (§12.6).
    if (tolerance_ <= 0.0f)
        tolerance_ = edit::DefaultClassicTolerance(mdl);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    ui::DragFloat(T("skin.panel.classic.tolerance"), &tolerance_, 0.001f, 0.0f, 0.0f, "%.4f");
    const bool posed = !session->PoseStrip().AtRest();
    ImGui::BeginDisabled(!posed);
    if (ImGui::Button(T("skin.panel.classic.measure")))
        overlay_.SelectClassic(SkinOverlay::ClassicSet::Tolerance, tolerance_);
    ImGui::EndDisabled();
    if (!posed)
        ImGui::TextDisabled("%s", T("skin.panel.classic.atrest"));

    // The pin, and Quantize (§12.6).
    ImGui::Separator();
    const bool any = !session->SkinPicks().Empty();
    ImGui::BeginDisabled(!any);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
    if (ImGui::BeginCombo(T("skin.panel.classic.pin"), T("skin.panel.classic.pin.automatic"))) {
        // Automatic, then 1..4: four is the tools' limit (§6.3). Each entry
        // previews the group it would give the primary point.
        if (ImGui::Selectable(T("skin.panel.classic.pin.automatic")))
            overlay_.SetClassicPin(0);
        for (u16 k = 1; k <= 4; ++k) {
            const std::string preview = overlay_.ClassicPinPreview(k);
            char label[160];
            std::snprintf(label, sizeof(label), "%u: %s", static_cast<unsigned>(k),
                          preview.c_str());
            if (ImGui::Selectable(label))
                overlay_.SetClassicPin(k);
        }
        ImGui::EndCombo();
    }
    if (!any)
        form_kit::Tip("skin.refuse.selection");
    if (ImGui::Button(T("skin.panel.classic.quantize")))
        overlay_.Quantize();
    ImGui::EndDisabled();
    if (!any) {
        form_kit::Tip("skin.refuse.selection");
    } else if (ImGui::IsItemHovered()) {
        // In a document that also carries an HD profile, Quantize flattens
        // THOSE weights too: it writes the document, not a second file (§12.6).
        const std::vector<wem::ProfileId>& carried = session->Document().profiles;
        ImGui::SetTooltip("%s", T(std::any_of(carried.begin(), carried.end(), wem::IsWc3Hd)
                                      ? "skin.panel.classic.quantize.both"
                                      : "skin.panel.classic.quantize.tip"));
    }
}

} // namespace whiteout::flakes

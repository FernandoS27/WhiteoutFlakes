#include "ui/workspaces/normals/normals_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/live_symmetry.h"
#include "edit/mesh_stats.h"
#include "edit/normal_edits.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/button_grid.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/shown.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/normals/normals_overlay.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

namespace whiteout::flakes {

namespace {

namespace shading = ::whiteout::models::wem::geom::shading;
using edit::NormalsRow;
using edit::NormalsTool;
using hotkeys::Hotkey;

using form_kit::T;
using form_kit::Id;

/// A catalogue sentence with its numbers in: a translation is data, and only
/// ever reaches ImGui as text.
std::string Say(const char* key, u32 a, u32 b = 0) {
    return i18n::Formatted(key, a, b);
}

constexpr ImVec4 kWarn{0.95f, 0.6f, 0.35f, 1.0f};

/// What a row's fix is called: Fix, but Soften for a faint edge and Build for
/// tangents that are missing.
const char* FixKey(NormalsRow row) {
    return row == NormalsRow::FaintHard         ? "edit.normals.check.soften"
           : row == NormalsRow::TangentsMissing ? "edit.normals.tangents.build"
                                                : "edit.normals.check.fix";
}

/// A section's name, and what it says beside it.
std::string Titled(const char* key, const std::string& says) {
    return i18n::Formatted("app.label_value", T(key), says.c_str());
}

/// A section whose title says a number of the status: dim while it is outdated.
bool StatusSection(const char* key, ui::Icon icon, const std::string& title, bool late) {
    const ui::StaleDim dim(late);
    return ui::Section(key, icon, true, title.c_str());
}

f32 FieldWidth() {
    return ImGui::GetFontSize() * 7.0f;
}

} // namespace

NormalsPanel::NormalsPanel(UiContext& ctx, NormalsOverlay& overlay) : ctx_(ctx), overlay_(overlay) {}

void NormalsPanel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Normals)
        return;
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return;
    if (ui::BeginSidePanel(app, Workspace::Normals, T("ribbon.mode.normals")) && overlay_.Active()) {
        edit::NormalsViewOptions& options = overlay_.Options(*session);
        const Status status = edit::LatestStatus(overlay_.Scope(*session));
        BuildHeader(*session, status);
        BuildCheck(*session, options);
        BuildSmooth(options, status);
        BuildNormals(options, status);
        BuildTangents(*session, status);
    }
    ImGui::End();
}

void NormalsPanel::BuildHeader(edit::EditSession& session, const Status& status) {
    // What it is, and what just happened.
    {
        const auto numbers = edit::LatestMeshNumbers(session, edit::NormalsMeshes(overlay_.Scope(session)));
        const ui::StaleDim dim(numbers.late);
        ImGui::TextUnformatted(
            numbers ? Say("edit.normals.status.header", static_cast<u32>(numbers.key->meshes.size()), numbers->written)
                          .c_str()
                    : ui::Awaited(numbers.late));
    }
    if (!overlay_.Notice().empty())
        ui::WrappedTextColored(ui::ChromeInk(overlay_.NoticeRefused() ? kWarn : ImVec4(0.55f, 0.85f, 0.6f, 1.0f)),
                               overlay_.Notice().c_str());
    // A normal map is baked against the normals its mesh had; Clay hides
    // it, so the mismatch only shows outside this workspace.
    if (status && status->normalMaps && status->adopted != 0)
        ui::WrappedTextDisabled(T("edit.normals.notice.normal_map"));
    if (edit::AnySymmetry(session))
        form_kit::Note("edit.mesh.symmetry.note");
}

void NormalsPanel::BuildCheck(edit::EditSession& session, edit::NormalsViewOptions& options) {
    const auto shown = edit::LatestNormalsProblems(overlay_.Scope(session));
    if (!shown) {
        const std::string title = shown.late ? Titled("edit.normals.card.check", ui::Awaited(true))
                                             : std::string(T("edit.normals.card.check"));
        ui::Section("edit.normals.card.check", ui::Icon::ViewProblems, true, title.c_str());
        return;
    }
    const std::vector<edit::NormalsProblem>& rows = *shown.value;
    u32 problems = 0;
    for (const edit::NormalsProblem& problem : rows)
        problems += problem.note ? 0u : problem.count;
    const std::string title = Titled("edit.normals.card.check", problems == 0 ? std::string(T("edit.normals.check.none"))
                                                                              : std::to_string(problems));
    {
        const ui::StaleDim dim(shown.late);
        if (!ui::Section("edit.normals.card.check", ui::Icon::ViewProblems, true, title.c_str()))
            return;
    }
    // Run past the rows: a fix moves the session, and these with it.
    std::optional<NormalsRow> select, fix;
    // The rows above zero: what is wrong first, then what is only worth
    // knowing, which shipped models show too, in grey.
    for (const bool notes : {false, true})
        for (const edit::NormalsProblem& problem : rows) {
            if (problem.note != notes || problem.count == 0)
                continue;
            ImGui::PushID(static_cast<int>(problem.row));
            ImGui::AlignTextToFramePadding();
            const std::string text = Titled(edit::NormalsRowKey(problem.row), std::to_string(problem.count));
            {
                const ui::StaleDim dim(shown.late);
                if (problem.note)
                    ImGui::TextDisabled("%s", text.c_str());
                else
                    ImGui::TextColored(ui::ChromeInk(kWarn), "%s", text.c_str());
            }
            if (problem.row == NormalsRow::Custom)
                ui::VerbTip("edit.normals.check.custom.mdx");
            if (problem.level != edit::MeshLevel::Mesh) {
                ImGui::SameLine();
                if (ImGui::SmallButton(Id("edit.normals.check.select").c_str()))
                    select = problem.row;
                ui::VerbTip("edit.normals.check.select.tip");
            }
            if (problem.row != NormalsRow::Custom) {
                ImGui::SameLine();
                if (ImGui::SmallButton(Id(FixKey(problem.row)).c_str()))
                    fix = problem.row;
                ui::VerbTip("edit.normals.check.fix.tip");
            }
            ImGui::PopID();
        }
    // The clean ones by name, so what was looked for is in sight.
    bool first = true;
    for (const edit::NormalsProblem& problem : rows) {
        if (problem.count != 0)
            continue;
        const char* name = T(edit::NormalsRowKey(problem.row));
        if (first)
            ImGui::TextDisabled("%s", T("edit.normals.check.clean"));
        ui::SameLineIfRoom(ImGui::CalcTextSize(name).x);
        ImGui::TextDisabled("%s", name);
        first = false;
    }
    ImGui::SetNextItemWidth(FieldWidth());
    ui::SliderFloat(Id("edit.normals.check.faint_angle").c_str(), &options.faintAngle, 0.0f, 45.0f,
                    "%.0f\xC2\xB0", ImGuiSliderFlags_AlwaysClamp);
    ui::VerbTip("edit.normals.check.faint_angle.tip");
    if (select)
        overlay_.SelectProblem(*select);
    if (fix)
        overlay_.FixProblem(*fix);
}

void NormalsPanel::BuildSmooth(edit::NormalsViewOptions& options, const Status& status) {
    const std::string title =
        Titled("edit.normals.card.smooth", status ? Say("edit.normals.status.groups", status->groups, status->hardEdges)
                                                  : std::string(ui::Awaited(status.late)));
    if (!StatusSection("edit.normals.card.smooth", ui::Icon::Smooth, title, status.late))
        return;
    // Auto smooth, the angle it goes by and its two switches.
    const f32 field = FieldWidth();
    const f32 gap = ImGui::GetStyle().ItemSpacing.x;
    bool cut = false;
    if (ui::IconButton("##nauto", ui::Icon::Smooth, T("edit.normals.auto_smooth"),
                       std::max(ImGui::GetContentRegionAvail().x - field - gap, field), false, &cut))
        overlay_.AutoSmooth();
    ui::VerbTip("edit.normals.auto_smooth.tip", Hotkey::NormalsAutoSmooth);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    ui::SliderFloat("##normals.angle", &options.angle, 0.0f, 180.0f, "%.0f\xC2\xB0", ImGuiSliderFlags_AlwaysClamp);
    // Held, the view draws the edges it would leave hard; let go, they are.
    if (ImGui::IsItemActive())
        overlay_.PreviewAngle();
    if (ImGui::IsItemDeactivatedAfterEdit())
        overlay_.AutoSmooth();
    ui::VerbTip("edit.normals.auto_smooth.angle.tip");
    ImGui::Checkbox(Id("edit.normals.auto_smooth.keep_hard").c_str(), &options.keepHard);
    ui::VerbTip("edit.normals.auto_smooth.keep_hard.tip");
    ui::SameLineForCheckbox(T("edit.normals.auto_smooth.uv_seams"));
    ImGui::Checkbox(Id("edit.normals.auto_smooth.uv_seams").c_str(), &options.hardAtUvSeams);
    ui::VerbTip("edit.normals.auto_smooth.uv_seams.tip");
    ImGui::Spacing();

    ui::ButtonGrid button;
    if (button("edit.mesh.tool.hard", ui::Icon::Hard, "edit.normals.hard.tip", Hotkey::Hard))
        overlay_.Hard(true);
    if (button("edit.mesh.tool.soft", ui::Icon::Soft, "edit.normals.soft.tip", Hotkey::Soft))
        overlay_.Hard(false);
    if (button("edit.normals.group", ui::Icon::Islands, "edit.normals.group.tip", Hotkey::NormalsGroup))
        overlay_.Group();
    // The whole model, started over.
    if (button("edit.normals.reshade_all", ui::Icon::Restart, "edit.normals.reshade_all.tip"))
        overlay_.ReshadeAll();
    if (button("edit.normals.select.group", ui::Icon::SelectSmooth, "edit.normals.select.group.tip"))
        overlay_.SelectGroups();
    if (button("edit.normals.select.hard", ui::Icon::SelectSharp, "edit.normals.select.hard.tip"))
        overlay_.SelectHardEdges();

    static constexpr const char* kWeightings[] = {"edit.normals.weighting.even", "edit.normals.weighting.angle",
                                                  "edit.normals.weighting.area", "edit.normals.weighting.area_angle"};
    i32 weighting = -1;
    u32 kinds = 0;
    for (u32 w = 0; status && w < shading::kWeightingCount; ++w)
        if (status->weightings[w] != 0) {
            weighting = static_cast<i32>(w);
            ++kinds;
        }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
    if (ImGui::BeginCombo(Id("edit.normals.weighting").c_str(),
                          kinds == 1   ? T(kWeightings[weighting])
                          : kinds == 0 ? " "
                                       : T("edit.normals.weighting.mixed"))) {
        for (u32 w = 0; w < shading::kWeightingCount; ++w)
            if (ImGui::Selectable(T(kWeightings[w]), kinds == 1 && weighting == static_cast<i32>(w)))
                overlay_.Weighting(static_cast<shading::Weighting>(w));
        ImGui::EndCombo();
    }
    ui::VerbTip("edit.normals.weighting.tip");
}

void NormalsPanel::BuildNormals(edit::NormalsViewOptions& options, const Status& status) {
    const std::string title =
        Titled("edit.normals.card.normals", status ? Say("edit.normals.status.custom", status->custom)
                                                   : std::string(ui::Awaited(status.late)));
    if (!StatusSection("edit.normals.card.normals", ui::Icon::Aim, title, status.late))
        return;
    ui::ButtonGrid button;
    const auto tool = [&](const char* key, ui::Icon icon, const char* tip, NormalsTool which, Hotkey hotkey) {
        const bool on = options.tool == which;
        if (button(key, icon, tip, hotkey, on))
            overlay_.SetTool(on ? NormalsTool::Select : which);
    };
    tool("edit.normals.aim", ui::Icon::Aim, "edit.normals.aim.tip", NormalsTool::Aim, Hotkey::NormalsAim);
    tool("edit.normals.rotate", ui::Icon::Rotate, "edit.normals.rotate.tip", NormalsTool::Rotate,
         Hotkey::NormalsRotate);
    // Aim's own, dim while it is not up.
    ImGui::BeginDisabled(options.tool != NormalsTool::Aim);
    ImGui::Checkbox(Id("edit.normals.aim.toward").c_str(), &options.aimToward);
    ui::VerbTip("edit.normals.aim.toward.tip");
    ui::SameLineForCheckbox(T("edit.normals.aim.parallel"));
    ImGui::Checkbox(Id("edit.normals.aim.parallel").c_str(), &options.aimParallel);
    ui::VerbTip("edit.normals.aim.parallel.tip");
    ImGui::SetNextItemWidth(FieldWidth());
    f32 blend = options.aimBlend * 100.0f;
    if (ui::SliderFloat(Id("edit.normals.aim.blend").c_str(), &blend, 0.0f, 100.0f, "%.0f%%",
                        ImGuiSliderFlags_AlwaysClamp))
        options.aimBlend = blend / 100.0f;
    ui::VerbTip("edit.normals.aim.blend.tip");
    ImGui::EndDisabled();
    ImGui::Spacing();

    ui::ButtonGrid verb;
    if (verb("edit.normals.favor", ui::Icon::PickFace, "edit.normals.favor.tip", Hotkey::NormalsFavor))
        overlay_.Favor();
    if (verb("edit.normals.keep", ui::Icon::LockPoints, "edit.normals.keep.tip"))
        overlay_.Keep();
    if (verb("edit.normals.copy", ui::Icon::Copy, "edit.normals.copy.tip", Hotkey::NormalsCopy))
        overlay_.Copy();
    ImGui::BeginDisabled(!options.copied);
    if (verb("edit.normals.paste", ui::Icon::Paste,
             options.copied ? "edit.normals.paste.tip" : "edit.normals.refused.nothing_copied", Hotkey::NormalsPaste))
        overlay_.Paste();
    ImGui::EndDisabled();
    if (verb("edit.normals.reset", ui::Icon::Undo, "edit.normals.reset.tip", Hotkey::NormalsReset))
        overlay_.Reset();
    if (verb("edit.mesh.tool.flip", ui::Icon::Flip, "edit.mesh.tool.flip.tip", Hotkey::Flip))
        overlay_.Flip();
}

void NormalsPanel::BuildTangents(edit::EditSession& session, const Status& status) {
    static constexpr const char* kTangents[] = {"edit.normals.tangents.up_to_date", "edit.normals.tangents.missing",
                                                "edit.normals.tangents.no_uvs", "edit.normals.tangents.classic"};
    // Present is not sound: what Check found wrong with them says so here too.
    u32 bad = 0;
    const auto shown = edit::LatestNormalsProblems(overlay_.Scope(session));
    if (shown)
        for (const edit::NormalsProblem& problem : *shown.value)
            if (problem.row == NormalsRow::TangentsBroken || problem.row == NormalsRow::TangentsMirrored)
                bad += problem.count;
    const std::string title =
        Titled("edit.normals.card.tangents", !status ? std::string(ui::Awaited(status.late))
                                             : status->tangents == edit::TangentState::UpToDate && bad != 0
                                                 ? Say("edit.normals.tangents.broken", bad)
                                                 : std::string(T(kTangents[static_cast<u32>(status->tangents)])));
    if (!StatusSection("edit.normals.card.tangents", ui::Icon::Curve, title, status.late))
        return;
    // One button: Build while a mesh has none, Rebuild once every one has.
    const bool build = status && status->tangentsUnbuilt != 0;
    if (ui::IconButton("##ntangents", ui::Icon::Restart,
                       T(build ? "edit.normals.tangents.build" : "edit.normals.tangents.rebuild")))
        overlay_.Tangents();
    ui::VerbTip(build ? "edit.normals.tangents.build.tip" : "edit.normals.tangents.rebuild.tip");
}

} // namespace whiteout::flakes

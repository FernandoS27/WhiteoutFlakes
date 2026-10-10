#include "ui/normals_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/normal_edits.h"
#include "imgui_palette.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/normals_overlay.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"

#include <imgui.h>

#include <cstdio>
#include <string>

namespace whiteout::flakes {

namespace {

namespace shading = ::whiteout::models::wem::geom::shading;
using edit::NormalsRow;
using edit::NormalsTool;
using hotkeys::Hotkey;

const char* T(const char* key) {
    return i18n::tr(key);
}

/// @p key's text with the key as its ImGui id: two translations that read the
/// same stay two items.
std::string Id(const char* key) {
    return std::string(T(key)) + "###" + key;
}

/// A catalogue sentence with its numbers in: a translation is data, and only
/// ever reaches ImGui as text.
std::string Say(const char* key, u32 a, u32 b = 0) {
    const std::string text = T(key);
    const u32 numbers[] = {a, b};
    std::string out;
    u32 next = 0;
    for (usize i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 1 < text.size() && (text[i + 1] == 'd' || text[i + 1] == 'u')) {
            out += std::to_string(next < 2 ? numbers[next] : 0u);
            ++next;
            ++i;
        } else {
            out += text[i];
        }
    }
    return out;
}

void TipOf(const char* key, Hotkey hotkey = Hotkey::Count) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    const std::string words = hotkeys::Expand(T(key));
    ui::Tooltip(hotkey == Hotkey::Count ? words.c_str() : hotkeys::WithKeys(words.c_str(), hotkey).c_str());
}

constexpr ImVec4 kWarn{0.95f, 0.6f, 0.35f, 1.0f};

/// What a row's fix is called: Fix, but Soften for a faint edge and Build for
/// tangents that are missing.
const char* FixKey(NormalsRow row) {
    return row == NormalsRow::FaintHard         ? "edit.normals.check.soften"
           : row == NormalsRow::TangentsMissing ? "edit.normals.tangents.build"
                                                : "edit.normals.check.fix";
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
        const edit::NormalsStatus& status = overlay_.Status(*session);
        const std::vector<edit::NormalsProblem> rows = edit::NormalsProblems(overlay_.Scope(*session));

        // What it is, and what just happened.
        ImGui::TextUnformatted(Say("edit.normals.status.header", status.meshes, status.fileVertices).c_str());
        if (!overlay_.Notice().empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(ui::ChromeInk(overlay_.NoticeRefused() ? kWarn : ImVec4(0.55f, 0.85f, 0.6f, 1.0f)), "%s",
                               overlay_.Notice().c_str());
            ImGui::PopTextWrapPos();
        }
        // A normal map is baked against the normals its mesh had; Clay hides
        // it, so the mismatch only shows outside this workspace.
        if (status.normalMaps && status.adopted != 0) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", T("edit.normals.notice.normal_map"));
            ImGui::PopTextWrapPos();
        }
        ImGui::Separator();

        // What is wrong: the rows above zero, warnings first and notes grey.
        const auto row = [&](const edit::NormalsProblem& problem) {
            ImGui::PushID(static_cast<int>(problem.row));
            const std::string text = std::string(T(edit::NormalsRowKey(problem.row))) + "  " + std::to_string(problem.count);
            if (problem.note)
                ImGui::TextDisabled("%s", text.c_str());
            else
                ImGui::TextColored(ui::ChromeInk(kWarn), "%s", text.c_str());
            if (problem.level != edit::MeshLevel::Mesh) {
                ImGui::SameLine();
                if (ImGui::SmallButton(Id("edit.normals.check.select").c_str()))
                    overlay_.SelectProblem(problem.row);
            }
            if (problem.row != NormalsRow::Custom) {
                ImGui::SameLine();
                if (ImGui::SmallButton(Id(FixKey(problem.row)).c_str()))
                    overlay_.FixProblem(problem.row);
            } else if (ImGui::IsItemHovered()) {
                ui::Tooltip(T("edit.normals.check.custom.mdx"));
            }
            ImGui::PopID();
        };
        u32 shown = 0;
        for (const bool notes : {false, true})
            for (const edit::NormalsProblem& problem : rows)
                if (problem.note == notes && problem.count != 0 && problem.row != NormalsRow::Custom) {
                    row(problem);
                    ++shown;
                }
        if (shown == 0)
            ImGui::TextDisabled("%s", T("edit.normals.check.none"));
        ImGui::Separator();

        // The verbs.
        if (ImGui::Button(Id("edit.normals.auto_smooth").c_str()))
            overlay_.AutoSmooth();
        TipOf("edit.normals.auto_smooth.tip", Hotkey::NormalsAutoSmooth);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        ImGui::SliderFloat("##normals.angle", &options.angle, 0.0f, 180.0f, "%.0f\xC2\xB0");
        // The slider sets the angle; the model follows when it is let go.
        if (ImGui::IsItemDeactivatedAfterEdit())
            overlay_.AutoSmooth();
        if (ImGui::Button(Id("edit.mesh.tool.hard").c_str()))
            overlay_.Hard(true);
        TipOf("edit.normals.hard.tip", Hotkey::Hard);
        ImGui::SameLine();
        if (ImGui::Button(Id("edit.mesh.tool.soft").c_str()))
            overlay_.Hard(false);
        TipOf("edit.normals.soft.tip", Hotkey::Soft);
        ImGui::SameLine();
        if (ImGui::Button(Id("edit.normals.group").c_str()))
            overlay_.Group();
        TipOf("edit.normals.group.tip", Hotkey::NormalsGroup);
        ImGui::Separator();

        // The whole model, started over.
        ImGui::TextDisabled("%s", T("edit.normals.start_over"));
        ImGui::SameLine();
        if (ImGui::Button(Id("edit.normals.reshade_all").c_str()))
            overlay_.ReshadeAll();
        TipOf("edit.normals.reshade_all.tip");
        ImGui::Separator();

        // The four jobs: a row each, its status on it, its options under it.
        const auto card = [&](u32 index, const char* key, const std::string& statusText) {
            ImGui::SetNextItemOpen(open_[index], ImGuiCond_Always);
            const std::string label = std::string(T(key)) + "   " + statusText + "###" + key;
            open_[index] = ImGui::CollapsingHeader(label.c_str());
            return open_[index];
        };

        static constexpr const char* kWeightings[] = {"edit.normals.weighting.even", "edit.normals.weighting.angle",
                                                      "edit.normals.weighting.area",
                                                      "edit.normals.weighting.area_angle"};
        i32 weighting = -1;
        u32 kinds = 0;
        for (u32 w = 0; w < shading::kWeightingCount; ++w)
            if (status.weightings[w] != 0) {
                weighting = static_cast<i32>(w);
                ++kinds;
            }
        const char* weightingName = kinds == 1 ? T(kWeightings[weighting]) : T("edit.normals.weighting.mixed");
        if (card(0, "edit.normals.card.smooth",
                 Say("edit.normals.status.groups", status.groups, status.hardEdges) + ", " + weightingName)) {
            ImGui::Checkbox(Id("edit.normals.auto_smooth.keep_hard").c_str(), &options.keepHard);
            TipOf("edit.normals.auto_smooth.keep_hard.tip");
            ImGui::Checkbox(Id("edit.normals.auto_smooth.uv_seams").c_str(), &options.hardAtUvSeams);
            TipOf("edit.normals.auto_smooth.uv_seams.tip");
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
            if (ImGui::BeginCombo(Id("edit.normals.weighting").c_str(), weightingName)) {
                for (u32 w = 0; w < shading::kWeightingCount; ++w)
                    if (ImGui::Selectable(T(kWeightings[w]), kinds == 1 && weighting == static_cast<i32>(w)))
                        overlay_.Weighting(static_cast<shading::Weighting>(w));
                ImGui::EndCombo();
            }
            TipOf("edit.normals.weighting.tip");
            if (ImGui::SmallButton(Id("edit.normals.select.hard").c_str()))
                overlay_.SelectHardEdges();
            TipOf("edit.normals.select.hard.tip");
            ImGui::SameLine();
            if (ImGui::SmallButton(Id("edit.normals.select.group").c_str()))
                overlay_.SelectGroups();
            TipOf("edit.normals.select.group.tip");
        }

        if (card(1, "edit.normals.card.normals", Say("edit.normals.status.custom", status.custom))) {
            const auto tool = [&](const char* key, const char* tip, NormalsTool which, Hotkey hotkey) {
                const bool on = options.tool == which;
                if (on)
                    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                if (ImGui::Button(Id(key).c_str()))
                    overlay_.SetTool(on ? NormalsTool::Select : which);
                if (on)
                    ImGui::PopStyleColor();
                TipOf(tip, hotkey);
            };
            tool("edit.normals.aim", "edit.normals.aim.tip", NormalsTool::Aim, Hotkey::NormalsAim);
            ImGui::SameLine();
            tool("edit.normals.rotate", "edit.normals.rotate.tip", NormalsTool::Rotate, Hotkey::NormalsRotate);
            ImGui::Checkbox(Id("edit.normals.aim.toward").c_str(), &options.aimToward);
            TipOf("edit.normals.aim.toward.tip");
            ImGui::SameLine();
            ImGui::Checkbox(Id("edit.normals.aim.parallel").c_str(), &options.aimParallel);
            TipOf("edit.normals.aim.parallel.tip");
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
            f32 blend = options.aimBlend * 100.0f;
            if (ImGui::SliderFloat(Id("edit.normals.aim.blend").c_str(), &blend, 0.0f, 100.0f, "%.0f%%"))
                options.aimBlend = blend / 100.0f;
            if (ImGui::Button(Id("edit.normals.favor").c_str()))
                overlay_.Favor();
            TipOf("edit.normals.favor.tip", Hotkey::NormalsFavor);
            ImGui::SameLine();
            if (ImGui::Button(Id("edit.normals.keep").c_str()))
                overlay_.Keep();
            TipOf("edit.normals.keep.tip");
            ImGui::SameLine();
            if (ImGui::Button(Id("edit.normals.reset").c_str()))
                overlay_.Reset();
            TipOf("edit.normals.reset.tip", Hotkey::NormalsReset);
            if (ImGui::Button(Id("edit.normals.copy").c_str()))
                overlay_.Copy();
            TipOf("edit.normals.copy.tip");
            ImGui::SameLine();
            if (ImGui::Button(Id("edit.normals.paste").c_str()))
                overlay_.Paste();
            TipOf("edit.normals.paste.tip");
            if (status.custom != 0)
                ImGui::TextDisabled("%s", T("edit.normals.check.custom.mdx"));
        }

        static constexpr const char* kTangents[] = {"edit.normals.tangents.up_to_date", "edit.normals.tangents.missing",
                                                    "edit.normals.tangents.no_uvs", "edit.normals.tangents.classic"};
        // Present is not sound: what Check found wrong with them says so here too.
        u32 badTangents = 0;
        for (const edit::NormalsProblem& problem : rows)
            if (problem.row == NormalsRow::TangentsBroken || problem.row == NormalsRow::TangentsMirrored)
                badTangents += problem.count;
        const std::string tangentsSay =
            status.tangents == edit::TangentState::UpToDate && badTangents != 0
                ? Say("edit.normals.tangents.broken", badTangents)
                : std::string(T(kTangents[static_cast<u32>(status.tangents)]));
        if (card(2, "edit.normals.card.tangents", tangentsSay)) {
            if (ImGui::Button(Id("edit.normals.tangents.rebuild").c_str()))
                overlay_.RebuildTangents();
            TipOf("edit.normals.tangents.rebuild.tip");
            if (status.tangentsMissing != 0) {
                ImGui::SameLine();
                if (ImGui::Button(Id("edit.normals.tangents.build").c_str()))
                    overlay_.BuildTangents();
            }
            static constexpr const char* kShow[] = {"edit.normals.tangents.show.off", "edit.normals.tangents.show.lines",
                                                    "edit.normals.tangents.show.mirrored"};
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
            if (ImGui::BeginCombo(Id("edit.normals.tangents.show").c_str(), T(kShow[static_cast<u32>(options.tangents)]))) {
                for (u32 s = 0; s < 3; ++s)
                    if (ImGui::Selectable(T(kShow[s]), static_cast<u32>(options.tangents) == s))
                        options.tangents = static_cast<edit::TangentShow>(s);
                ImGui::EndCombo();
            }
        }

        u32 problems = 0;
        for (const edit::NormalsProblem& problem : rows)
            problems += problem.note ? 0u : problem.count;
        if (card(3, "edit.normals.card.check",
                 problems == 0 ? std::string(T("edit.normals.check.none")) : std::to_string(problems))) {
            // Every row, the clean ones too, so what was looked for is in sight.
            for (const edit::NormalsProblem& problem : rows) {
                if (problem.count != 0) {
                    row(problem);
                } else {
                    ImGui::TextDisabled("%s  0", T(edit::NormalsRowKey(problem.row)));
                }
            }
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
            ImGui::SliderFloat(Id("edit.normals.check.faint_angle").c_str(), &options.faintAngle, 0.0f, 45.0f,
                               "%.0f\xC2\xB0");
            ImGui::Checkbox(Id("edit.normals.view.clay").c_str(), &options.clay);
            TipOf("edit.normals.view.clay.tip");
            ImGui::SameLine();
            ImGui::Checkbox(Id("edit.normals.view.hard").c_str(), &options.hardEdges);
            TipOf("edit.normals.view.hard.tip");
            ImGui::Checkbox(Id("edit.normals.view.groups").c_str(), &options.groups);
            TipOf("edit.normals.view.groups.tip");
            ImGui::SameLine();
            ImGui::Checkbox(Id("edit.normals.view.lines").c_str(), &options.lines);
            TipOf("edit.normals.view.lines.tip");
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
            f32 length = options.lineLength * 100.0f;
            if (ImGui::SliderFloat(Id("edit.normals.view.line_length").c_str(), &length, 0.5f, 20.0f, "%.1f%%"))
                options.lineLength = length / 100.0f;
            if (overlay_.LinesCapped() && options.lines) {
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextDisabled("%s", T("edit.normals.view.lines_capped"));
                ImGui::PopTextWrapPos();
            }
        }
    }
    ImGui::End();
}

} // namespace whiteout::flakes

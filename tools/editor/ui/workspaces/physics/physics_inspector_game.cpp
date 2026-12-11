// The Physics inspector's line for what the game does, and the Problems list
// (physics_inspector.h).

#include "ui/workspaces/physics/physics_inspector.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/physics_death.h"
#include "edit/physics_game_line.h"
#include "edit/physics_problems.h"
#include "edit/pose_stage_edits.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/physics/physics_create_tool.h"
#include "ui/workspaces/physics/physics_list_window.h"
#include "ui/workspaces/physics/physics_overlay.h"
#include "ui/workspaces/physics/physics_panel.h"
#include "ui/workspaces/physics/physics_ribbon.h"
#include "ui/workspaces/physics/physics_widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using physics_ui::T;
using physics_ui::Id;
using physics_ui::Note;
using physics_ui::NodeName;

/// What a Problem's Fix runs, said in its tooltip.
const char* FixKey(edit::ProblemFix fix) {
    switch (fix) {
    case edit::ProblemFix::Snap:
        return "physics.inspector.snap_holder";
    case edit::ProblemFix::PivotOnChild:
        return "physics.pivot.child.tip";
    case edit::ProblemFix::Balance:
        return "physics.wheel.balance.tip";
    case edit::ProblemFix::ClearOverlaps:
        return "physics.wheel.clear_overlaps.tip";
    case edit::ProblemFix::Join:
        return "physics.create.join.tip";
    case edit::ProblemFix::LimitsFromAnimation:
        return "physics.inspector.from_animation.tip";
    case edit::ProblemFix::Fit:
        return "physics.fit.tip";
    case edit::ProblemFix::RangeNormal:
        return "physics.range.normal";
    case edit::ProblemFix::Bake:
        return "physics.bake.bake.tip";
    case edit::ProblemFix::Rebake:
        return "physics.bake.rebake.tip";
    case edit::ProblemFix::ClearClipKeys:
        return "physics.sim.menu.clear";
    case edit::ProblemFix::PreheatUp:
        return "physics.problems.fix_preheat";
    case edit::ProblemFix::PinTopRow:
        return "physics.problems.fix_pin_top";
    case edit::ProblemFix::RaiseReach:
        return "physics.problems.fix_reach";
    case edit::ProblemFix::RemakeAt256:
        return "physics.problems.fix_256";
    case edit::ProblemFix::RemakeFewer:
        return "physics.problems.fix_fewer";
    case edit::ProblemFix::FullDetail:
        return "physics.problems.fix_full_detail";
    case edit::ProblemFix::SoftRemake:
        return "soft.remake.tip";
    case edit::ProblemFix::SoftDetail:
        return "physics.problems.fix_soft_detail";
    case edit::ProblemFix::SoftRadius:
        return "physics.problems.fix_soft_radius";
    case edit::ProblemFix::SoftCopyAll:
        return "physics.problems.fix_soft_copy_all";
    case edit::ProblemFix::SoftLink:
        return "soft.fix.link.tip";
    case edit::ProblemFix::SoftSplit:
        return "soft.fix.split.tip";
    case edit::ProblemFix::RemoveClothBone:
        return "physics.problems.fix_remove_bone";
    default:
        return "physics.problems.fix_material";
    }
}

} // namespace

void PhysicsInspector::BuildGameLine(edit::EditSession& session) {
    EditService& editor = ctx_.app.Edit();
    const EditService::PhysicsGameLineNow now = editor.PhysicsGameLine();
    if (now.line == nullptr)
        return;
    const edit::GameLine& line = *now.line;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const bool starcraft = wem::GameOf(line.profile) == wem::Game::StarCraft;
    char text[512];
    if (starcraft) {
        const char* game = T(line.profile == wem::ProfileId::Heroes ? "physics.game.name.heroes" : "physics.game.name.sc2");
        if (line.letGoInOther != 0)
            std::snprintf(text, sizeof text, T("physics.game.live.other"), game, static_cast<int>(line.onFromStart),
                          static_cast<int>(line.letGoInDeath), static_cast<int>(line.letGoInOther),
                          static_cast<int>(line.neverOn));
        else
            std::snprintf(text, sizeof text, T("physics.game.live"), game, static_cast<int>(line.onFromStart),
                          static_cast<int>(line.letGoInDeath), static_cast<int>(line.neverOn));
    } else if (line.simulated == 0) {
        std::snprintf(text, sizeof text, "%s", T("physics.game.keys.none"));
    } else {
        std::snprintf(text, sizeof text, T("physics.game.keys"), static_cast<int>(line.simulated),
                      static_cast<int>(line.baked), static_cast<int>(line.baked - line.inDate));
    }
    ImGui::Separator();
    // The last answer, greyed while an edit has made it old (P12).
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (now.current ? 1.0f : 0.5f));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    // Under Warcraft III the count opens Simulate, where a clip is baked.
    if (!starcraft && line.simulated != 0) {
        if (ImGui::IsItemClicked())
            editor.SetPhysicsMode(edit::PhysicsMode::Simulate);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.game.keys.tip"));
    }
    if (starcraft && !line.exportChanges.empty()) {
        std::snprintf(text, sizeof text, T("physics.game.changes"), static_cast<int>(line.exportChanges.size()));
        if (ImGui::SmallButton((std::string(text) + "##gamechanges").c_str()))
            ImGui::OpenPopup("##gamechanges.list");
        if (ImGui::BeginPopup("##gamechanges.list")) {
            // Each change by its record's name, the kind of change in words.
            const auto nameOf = [&](u32 id) -> std::string {
                if (const wem::PhysicsBody* body = model.physics.body(id))
                    return NodeName(model.nodes, body->node);
                if (const wem::PhysicsRig* rig = model.physics.rig(id))
                    return rig->name;
                if (const wem::Cloth* cloth = model.physics.cloth(id); cloth && cloth->recipe)
                    return cloth->recipe->name;
                return id != 0 ? "#" + std::to_string(id) : std::string();
            };
            for (const edit::GameLine::Change& change : line.exportChanges) {
                using C = wem::DiagCode;
                const char* key = change.code == C::PhysicsRigDropped          ? "physics.game.change.rig_dropped"
                                  : change.code == C::PhysicsGravityScaleDropped ? "physics.game.change.gravity"
                                  : change.code == C::PhysicsJointFieldDropped   ? "physics.game.change.joint_fields"
                                  : change.code == C::ClothParticleLimit         ? "physics.game.change.particles"
                                                                                 : "physics.game.change.other";
                std::snprintf(text, sizeof text, T(key), nameOf(change.record).c_str());
                ImGui::TextUnformatted(text);
            }
            ImGui::EndPopup();
        }
    }
    ImGui::PopStyleVar();
}

void PhysicsInspector::BuildProblems(edit::EditSession& session, std::optional<edit::ProblemArea> area) {
    std::vector<edit::PhysicsProblem> problems = PhysicsProblemsOf(session, ctx_.app.Edit().SimulateRecording());
    if (area)
        std::erase_if(problems, [&](const edit::PhysicsProblem& row) { return edit::AreaOf(row.kind) != *area; });
    char title[96];
    std::snprintf(title, sizeof title, T("physics.problems.title"), static_cast<int>(problems.size()));
    if (!ImGui::CollapsingHeader((std::string(title) + "##problems").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    if (problems.empty()) {
        Note("physics.problems.none");
        return;
    }
    // Copied: a Fix commits, and the rows are found again for the next frame.
    const std::vector<edit::PhysicsProblem> rows = problems;
    const auto colourOf = [](wem::Severity severity) {
        return severity == wem::Severity::Error     ? IM_COL32(235, 90, 80, 255)
               : severity == wem::Severity::Warning ? IM_COL32(230, 180, 80, 255)
                                                    : ImGui::GetColorU32(ImGuiCol_TextDisabled);
    };
    const auto fixButton = [&](const char* label, const edit::PhysicsProblem& fixing) {
        ImGui::SameLine();
        // A clip's Bake runs on the worker, as the Clip tab's does.
        const bool bakes = fixing.fix == edit::ProblemFix::Bake || fixing.fix == edit::ProblemFix::Rebake;
        ImGui::BeginDisabled(bakes && ctx_.app.Edit().Baking());
        if (ImGui::SmallButton(label)) {
            if (bakes)
                ctx_.app.Edit().StartBake({fixing.clip});
            else if (edit::ClipFix(fixing.fix))
                session.Commit(edit::FixClipProblem(session.Document(), session.ModelIndex(), fixing));
            else if (edit::StageFix(fixing.fix))
                session.Commit(edit::FixStageProblem(session.Document(), session.ModelIndex(), fixing,
                                                     T("edit.constraints.kind.link")));
            else
                session.Commit(edit::FixProblem(session.Document(), session.ModelIndex(), fixing));
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered())
            ui::Tooltip(T(FixKey(fixing.fix)));
    };
    const auto rowOf = [&](const edit::PhysicsProblem& row) {
        std::string sentence = row.subject;
        if (!row.key.empty()) {
            char text[320];
            std::snprintf(text, sizeof text, T(row.key.c_str()), row.subject.c_str());
            sentence = text;
        }
        if (row.profile != wem::ProfileId::Count)
            sentence = std::string(wem::ToString(row.profile)) + ": " + sentence;
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(colourOf(row.severity)));
        ImGui::TextWrapped("%s", sentence.c_str());
        ImGui::PopStyleColor();
        ImGui::BeginDisabled(row.picks.empty());
        if (ImGui::SmallButton(Id("physics.problems.select").c_str()))
            session.PhysicsPicks().SetAll(row.picks);
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("physics.problems.show").c_str())) {
            session.PhysicsPicks().SetAll(row.picks);
            list_.Open();
        }
        ImGui::EndDisabled();
        if (row.fix != edit::ProblemFix::None)
            fixButton(Id("physics.problems.fix").c_str(), row);
    };
    // A kind with several rows is one header, its rows folded under it: a
    // ragdoll made from the rig is unbalanced at every joint at once.
    std::vector<edit::ProblemKind> kinds;
    for (const edit::PhysicsProblem& row : rows)
        if (std::find(kinds.begin(), kinds.end(), row.kind) == kinds.end())
            kinds.push_back(row.kind);
    i32 id = 0;
    for (const edit::ProblemKind kind : kinds) {
        std::vector<edit::PhysicsProblem> group;
        for (const edit::PhysicsProblem& row : rows)
            if (row.kind == kind)
                group.push_back(row);
        const char* title = edit::ProblemKindKey(kind);
        if (group.size() == 1 || title == nullptr) {
            for (const edit::PhysicsProblem& row : group) {
                ImGui::PushID(id++);
                rowOf(row);
                ImGui::PopID();
            }
            continue;
        }
        ImGui::PushID(id++);
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(colourOf(group.front().severity)));
        const bool open = ImGui::TreeNodeEx("##kind", ImGuiTreeNodeFlags_SpanAvailWidth, "%s (%d)", T(title),
                                            static_cast<int>(group.size()));
        ImGui::PopStyleColor();
        const edit::PhysicsProblem merged = edit::MergedProblem(group);
        ImGui::Indent();
        if (ImGui::SmallButton(Id("physics.problems.select").c_str()))
            session.PhysicsPicks().SetAll(merged.picks);
        if (edit::FixesTogether(merged.fix))
            fixButton(Id("physics.problems.fix_all").c_str(), merged);
        ImGui::Unindent();
        if (open) {
            for (usize i = 0; i < group.size(); ++i) {
                ImGui::PushID(static_cast<i32>(i));
                rowOf(group[i]);
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
}

} // namespace whiteout::flakes

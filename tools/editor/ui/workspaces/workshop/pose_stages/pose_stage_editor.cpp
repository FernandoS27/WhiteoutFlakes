#include "ui/workspaces/workshop/pose_stages/pose_stage_editor.h"

#include "app/viewer_app.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_entries.h"
#include "edit/curve_fit_tool.h"
#include "edit/edit_session.h"
#include "edit/pose_stage_edits.h"
#include "edit/game_stage_preview.h"
#include "edit/ik_goals.h"
#include "edit/ik_rebuild.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/button_grid.h"
#include "ui/form_kit.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/tool_foot.h"

#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/profile.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdio>
#include <span>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;
using form_kit::Note;
using form_kit::Tip;

const char* KindKey(wem::StageKind kind) {
    switch (kind) {
    case wem::StageKind::Position:
        return "edit.constraints.kind.position";
    case wem::StageKind::Orientation:
        return "edit.constraints.kind.orientation";
    case wem::StageKind::LookAt:
        return "edit.constraints.kind.look_at";
    case wem::StageKind::Link:
        return "edit.constraints.kind.link";
    case wem::StageKind::LimbIk:
        return "stages.kind.limb_ik";
    case wem::StageKind::ChainIk:
    case wem::StageKind::NChainIk:
        return "stages.kind.chain_ik";
    case wem::StageKind::SplineIk:
        return "stages.kind.spline_ik";
    case wem::StageKind::RopeIk:
        return "stages.kind.rope_ik";
    case wem::StageKind::AimIk:
        return "stages.kind.aim_ik";
    case wem::StageKind::Spring:
        return "stages.kind.spring";
    case wem::StageKind::Ragdoll:
        return "stages.kind.ragdoll";
    case wem::StageKind::Sc2LegIk:
        return "stages.kind.sc2_leg_ik";
    case wem::StageKind::Sc2Turret:
        return "stages.kind.sc2_turret";
    default:
        return "stages.kind.cloth";
    }
}

/// The stage a document's list last had picked, by id: 0 for none yet.
struct PickedStage {
    u32 id = 0;
};

/// @p nodes' names, joined.
std::string NamesOf(const wem::NodeTree& tree, const std::vector<u32>& nodes) {
    std::string out;
    for (const u32 node : nodes) {
        if (!out.empty())
            out += ", ";
        out += node < tree.size() ? tree.nodes[node].name : "?";
    }
    return out;
}

/// The index in @p after of the stage @p before did not have.
u32 AddedStage(const std::vector<wem::PoseStage>& before, const std::vector<wem::PoseStage>& after) {
    for (u32 i = 0; i < after.size(); ++i)
        if (std::none_of(before.begin(), before.end(),
                         [&](const wem::PoseStage& stage) { return stage.id == after[i].id; }))
            return i;
    return 0;
}

} // namespace

PoseStageEditor::PoseStageEditor(UiContext& ctx) : ctx_(ctx) {}

u32 PoseStageEditor::HomeOf(const wem::PoseStage& stage) {
    if (stage.driven.empty() || !(wem::IsConstraint(stage.kind) || wem::IsIkStage(stage.kind)))
        return wem::kInvalidNode;
    return wem::IsConstraint(stage.kind) ? stage.driven.front() : stage.driven.back();
}

void PoseStageEditor::Build(edit::EditSession& session, ToolFoot& foot) {
    foot.message = &said_;
    PickedStage& picked = session.State<PickedStage>();
    if (session.ModelIndex() < session.Document().models.size()) {
        const std::vector<wem::PoseStage>& stages = session.Document().models[session.ModelIndex()].poseStages;
        const auto at = std::find_if(stages.begin(), stages.end(),
                                     [&](const wem::PoseStage& stage) { return stage.id == picked.id; });
        if (at != stages.end())
            selected_ = static_cast<u32>(at - stages.begin());
        else if (picked.id == 0 || selected_ >= stages.size())
            selected_ = 0;
    }
    if (const wem::Document& document = session.Document();
        session.ModelIndex() < document.models.size() && document.models[session.ModelIndex()].poseStages.empty())
        Note("stages.intro");
    BuildList(session);
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model < document.models.size() && selected_ < document.models[model].poseStages.size())
        BuildStage(session, selected_);
    if (wem::IsStarCraft(session.DrawnProfile()))
        BuildPreview(session);
    if (model < document.models.size() && selected_ < document.models[model].poseStages.size())
        picked.id = document.models[model].poseStages[selected_].id;
}

void PoseStageEditor::BuildPreview(edit::EditSession& session) {
    // What the game gives its leg IK and turrets, which the model alone does
    // not say (EDIT_MODE_SC2_PROFILE_PLAN.md S7.4-S7.5).
    edit::StagePreview& preview = session.State<edit::StagePreview>();
    preview.toolShown = true;
    ImGui::SeparatorText(T("stages.preview"));
    ImGui::Checkbox(T("stages.test_ground"), &preview.ground);
    Tip("stages.test_ground.tip");
    ImGui::BeginDisabled(!preview.ground);
    ui::DragFloat(T("stages.ground_height"), &preview.groundHeight, 0.01f, -10.0f, 10.0f, "%.2f");
    Tip("stages.ground_height.tip");
    ui::SliderFloat(T("stages.ground_tilt"), &preview.groundTilt, -45.0f, 45.0f, "%.0f°");
    Tip("stages.ground_tilt.tip");
    ImGui::EndDisabled();
    ImGui::Checkbox(T("stages.aim_at"), &preview.aim);
    Tip("stages.aim_at.tip");
    ImGui::BeginDisabled(!preview.aim);
    // Back in front of the model, where the overlay places it.
    if (ui::FlowButton("stages.aim_reset", ui::Icon::Undo))
        preview.aimPlaced = false;
    ImGui::EndDisabled();
    Tip("stages.aim_reset.tip");
}

void PoseStageEditor::BuildList(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size())
        return;
    const std::vector<wem::PoseStage>& stages = document.models[model].poseStages;
    ImGui::SeparatorText(T("stages.list"));
    if (stages.empty())
        Note("stages.none");
    // As they run, which puts a stage after the ones that move what it reads.
    names_.Begin();
    std::optional<u32> removed;
    std::optional<u32> toggled;
    for (const std::size_t at : wem::StageRunOrder(document.models[model])) {
        const u32 i = static_cast<u32>(at);
        if (names_.Renaming(i)) {
            ImGui::PushID(static_cast<int>(i));
            if (const std::optional<std::string> name = names_.Field()) {
                wem::PoseStage stage = stages[i];
                stage.name = *name;
                session.Commit(edit::SetStage(document, model, i, stage));
            }
            ImGui::PopID();
            continue;
        }
        char label[256];
        std::snprintf(label, sizeof(label), "%s  (%s)##stage%u", stages[i].name.c_str(), T(KindKey(stages[i].kind)),
                      stages[i].id);
        ImGui::PushID(static_cast<int>(i));
        // A stage the game runs itself has no switch here.
        bool on = stages[i].enabled || wem::IsGameStage(stages[i].kind);
        ImGui::BeginDisabled(wem::IsGameStage(stages[i].kind));
        if (ImGui::Checkbox("##on", &on))
            toggled = i;
        ImGui::EndDisabled();
        Tip(wem::IsGameStage(stages[i].kind) ? "stages.sc2.runs_in_game" : "stages.enabled.tip");
        ImGui::SameLine();
        if (ui::PickRow(label, selected_ == i)) {
            selected_ = i;
            names_.Pick();
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            names_.Rename(i, stages[i].name);
        if (const ui::RowNames::Asked asked = names_.Menu("stages.remove"); asked.open) {
            selected_ = i;
            if (asked.rename)
                names_.Rename(i, stages[i].name);
            if (asked.remove)
                removed = i;
            if (const u32 home = HomeOf(stages[i]); home < document.models[model].nodes.size()) {
                ImGui::Separator();
                if (ImGui::MenuItem(T("ik.setup_in_nodes")))
                    ctx_.GoTo(UiContext::GoToRequest::Kind::Node, home);
            }
            ui::RowNames::EndMenu();
        }
        ImGui::PopID();
    }
    if (toggled) {
        wem::PoseStage stage = stages[*toggled];
        stage.enabled = !stage.enabled;
        session.Commit(edit::SetStage(document, model, *toggled, stage));
    }
    if (removed)
        Remove(session, *removed);

    // A new stage drives the selected nodes, in the order they were picked. A
    // constraint is added on its node, in the Nodes workspace's Edit tab, and
    // so is IK (EDIT_MODE_IK_SOLVERS_DESIGN.md §18).
    const std::vector<u32>& picked = session.Selection().Items();
    ImGui::BeginDisabled(picked.empty());
    if (ImGui::BeginCombo("##stageadd", T("stages.add"))) {
        for (u32 k = 0; k < static_cast<u32>(wem::StageKind::Count); ++k) {
            const wem::StageKind kind = static_cast<wem::StageKind>(k);
            if (wem::IsConstraint(kind) || wem::IsIkStage(kind) || !edit::StageKindOffered(session.Profile(), kind))
                continue;
            if (ImGui::Selectable(T(KindKey(kind)))) {
                // A constraint goes in ahead of the physics stages, so the new
                // one is found as the one that was not there.
                const std::vector<wem::PoseStage> before = stages;
                if (session.Commit(edit::AddStage(document, model, kind, picked, {}, T(KindKey(kind)))))
                    selected_ = AddedStage(before, document.models[model].poseStages);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    Tip(picked.empty() ? "stages.add.none" : "stages.add.tip");
    if (ui::FlowButton("stages.ik_from_rig", ui::Icon::BodyChain)) {
        // Fitted at once, a new goal plays what each animation shows instead of
        // pulling the limb to rest (EDIT_MODE_ANIMATION_NEXT_PLAN.md K3).
        std::vector<u32> had;
        for (const wem::PoseStage& stage : document.models[model].poseStages)
            had.push_back(stage.id);
        session.BeginGroup(T("stages.ik_from_rig"));
        const bool added =
            session.Commit(edit::AddIkFromRig(document, model, T("stages.goal"), T("ik.pole_name")));
        std::vector<u32> made;
        const std::vector<wem::PoseStage>& now = document.models[model].poseStages;
        for (u32 s = 0; s < now.size(); ++s)
            if (std::find(had.begin(), had.end(), now[s].id) == had.end())
                made.push_back(s);
        if (added && fitOnAdd_) {
            std::vector<u32> clips;
            for (u32 c = 0; c < document.clips.size(); ++c)
                if (edit::IsModelClip(document, model, c) && !edit::IsGlobalLoop(document.clips[c]))
                    clips.push_back(c);
            if (!made.empty() && !clips.empty())
                session.Commit(edit::FitIkGoals(document, model, made, clips, {}));
        }
        session.EndGroup();
        if (made.empty()) {
            said_.Note(T("stages.ik_from_rig.none"));
        } else {
            char said[160];
            std::snprintf(said, sizeof(said), T("stages.ik_from_rig.done"), static_cast<unsigned>(made.size()));
            said_.Done(said);
        }
    }
    Tip("stages.ik_from_rig.tip");
    ui::SameLineForCheckbox(T("stages.ik_from_rig.fit"));
    ImGui::Checkbox(T("stages.ik_from_rig.fit"), &fitOnAdd_);
    Tip("stages.ik_from_rig.fit.tip");
    if (wem::IsStarCraft(session.Profile()))
        BuildMaxLimbs(session);
}

void PoseStageEditor::Remove(edit::EditSession& session, u32 index) {
    session.Commit(edit::RemoveStage(session.Document(), session.ModelIndex(), index));
    selected_ = index > 0 ? index - 1 : 0;
    const std::vector<wem::PoseStage>& left = session.Document().models[session.ModelIndex()].poseStages;
    session.State<PickedStage>().id = selected_ < left.size() ? left[selected_].id : 0;
    names_.Stop();
}

bool PoseStageEditor::Erase(edit::EditSession& session) {
    if (!names_.Held() || selected_ >= session.Document().models[session.ModelIndex()].poseStages.size())
        return false;
    Remove(session, selected_);
    return true;
}

void PoseStageEditor::BeginRename(edit::EditSession& session) {
    if (const auto& stages = session.Document().models[session.ModelIndex()].poseStages; selected_ < stages.size())
        names_.Rename(selected_, stages[selected_].name);
}

void PoseStageEditor::BuildMaxLimbs(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::NodeTree& tree = document.models[model].nodes;
    ImGui::SeparatorText(T("stages.max_limbs"));
    Note("stages.max_limbs.note");
    if (maxFound_ && maxFoundAt_ != session.Serial()) {
        maxLimbs_.clear();
        maxTicked_.clear();
        maxFound_ = false;
    }
    // A list found before an edit names its nodes and animations by the numbers
    // they had then: followed, and a limb that lost either end goes.
    std::vector<edit::IndexRef> held;
    for (wem::IkJoint& joint : maxLimbs_) {
        for (u32* node : {&joint.node, &joint.host, &joint.part})
            held.push_back({edit::HandleKind::Node, node});
        for (u32& clip : joint.clips)
            held.push_back({edit::HandleKind::Clip, &clip});
    }
    maxFollow_.Follow(session, held);
    for (usize i = maxLimbs_.size(); i-- > 0;) {
        std::erase(maxLimbs_[i].clips, wem::kInvalidIndex);
        if (maxLimbs_[i].node < tree.size() && maxLimbs_[i].host < tree.size())
            continue;
        maxLimbs_.erase(maxLimbs_.begin() + static_cast<std::ptrdiff_t>(i));
        maxTicked_.erase(maxTicked_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    if (ui::KeyButton("stages.max_find", ui::Icon::Zoom)) {
        maxLimbs_ = edit::OfferedIkJoints(document, model);
        maxTicked_.clear();
        for (const wem::IkJoint& joint : maxLimbs_)
            maxTicked_.push_back(joint.chain ? 1 : 0);
        maxFoundAt_ = session.Serial();
        maxFound_ = true;
        maxReport_.clear();
    }
    Tip("stages.max_find.tip");
    if (maxFound_ && maxLimbs_.empty())
        Note("stages.max_none");
    for (usize i = 0; i < maxLimbs_.size(); ++i) {
        const wem::IkJoint& joint = maxLimbs_[i];
        if (joint.node >= tree.size() || joint.host >= tree.size())
            continue;
        char label[384];
        i18n::Format(label, sizeof(label), "stages.max_row", tree.nodes[joint.node].name.c_str(),
                     tree.nodes[joint.host].name.c_str(), static_cast<int>(joint.held * 100.0f + 0.5f));
        bool ticked = maxTicked_[i] != 0;
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Checkbox(label, &ticked))
            maxTicked_[i] = ticked ? 1 : 0;
        ImGui::PopID();
        Tip(joint.chain ? "stages.max_row.limb" : "stages.max_row.other");
    }
    std::vector<wem::IkJoint> chosen;
    for (usize i = 0; i < maxLimbs_.size(); ++i)
        if (maxTicked_[i])
            chosen.push_back(maxLimbs_[i]);
    ImGui::BeginDisabled(chosen.empty());
    if (ui::KeyButton("stages.max_rebuild", ui::Icon::Restart)) {
        edit::IkRebuildOptions options;
        options.fitGoals = fitOnAdd_;
        session.BeginGroup(T("stages.max_rebuild"));
        const edit::IkRebuildReport report =
            edit::RebuildIkLimbs(document, model, chosen, options, edit::CommitTo(session));
        if (fitCurvesOnRebuild_)
            session.Commit(
                edit::FitRebuiltLimbs(document, model, report, session.State<edit::CurveFitSettings>()));
        session.EndGroup();
        maxReport_.clear();
        for (const edit::IkRebuiltLimb& limb : report.limbs) {
            char line[384];
            if (limb.skipped.empty())
                i18n::Format(line, sizeof(line), "stages.max_done", limb.name.c_str(), limb.heldClips,
                             limb.letGoClips);
            else
                i18n::Format(line, sizeof(line), "stages.max_left", limb.name.c_str(), limb.skipped.c_str());
            maxReport_.push_back(line);
        }
        maxLimbs_.clear();
        maxTicked_.clear();
        maxFound_ = false;
    }
    ImGui::EndDisabled();
    Tip("stages.max_rebuild.tip");
    ui::SameLineForCheckbox(T("stages.max_fit_curves"));
    ImGui::Checkbox(T("stages.max_fit_curves"), &fitCurvesOnRebuild_);
    Tip("stages.max_fit_curves.tip");
    for (const std::string& line : maxReport_)
        ImGui::BulletText("%s", line.c_str());
}

void PoseStageEditor::BuildStage(edit::EditSession& session, u32 index) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::NodeTree& tree = document.models[model].nodes;
    // A field being edited writes into the draft until it lets go, which is
    // the frame it commits on; re-read from the document every frame, it would
    // commit what the document already held.
    if (draftStage_ != index || !draftEditing_)
        draft_ = document.models[model].poseStages[index];
    draftStage_ = index;
    wem::PoseStage& stage = draft_;
    bool editing = false;
    const auto commit = [&] { session.Commit(edit::SetStage(document, model, index, stage)); };
    ImGui::SeparatorText(T(KindKey(stage.kind)));
    if (wem::IsConstraint(stage.kind) || wem::IsIkStage(stage.kind)) {
        const bool constraint = wem::IsConstraint(stage.kind);
        Note(constraint ? "stages.constraint_on_node" : "stages.ik_on_node");
        const u32 home = HomeOf(stage);
        ImGui::BeginDisabled(home >= tree.size());
        if (ui::KeyButton("ik.setup_in_nodes", ui::Icon::Nodes))
            ctx_.GoTo(UiContext::GoToRequest::Kind::Node, home);
        ImGui::EndDisabled();
        Tip(constraint ? "stages.constraint_in_nodes.tip" : "stages.ik_in_nodes.tip");
        draftEditing_ = false;
        return;
    }
    if (wem::IsGameStage(stage.kind)) {
        BuildGameStage(session, index);
        return;
    }
    ImGui::PushID("stagefields");

    ImGui::InputText(T("stages.name"), &stage.name);
    editing |= ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && !stage.name.empty())
        commit();
    if (ImGui::Checkbox(T("stages.enabled"), &stage.enabled))
        commit();
    Tip("stages.enabled.tip");

    // What it writes and what it reads, both from the selection.
    const std::vector<u32>& picked = session.Selection().Items();
    ImGui::TextDisabled(
        "%s", i18n::Formatted("app.label_value", T("stages.driven"), NamesOf(tree, stage.driven))
                  .c_str());
    ImGui::BeginDisabled(picked.empty());
    if (ui::KeyButton("stages.set_driven", ui::Icon::PickBones)) {
        stage.driven = picked;
        commit();
    }
    ImGui::EndDisabled();
    Tip("stages.set_driven.tip");
    ImGui::TextDisabled(
        "%s", i18n::Formatted("app.label_value", T("stages.targets"), NamesOf(tree, stage.targets))
                  .c_str());
    ImGui::BeginDisabled(picked.empty());
    if (ui::KeyButton("stages.set_targets", ui::Icon::Aim)) {
        stage.targets = picked;
        commit();
    }
    ImGui::EndDisabled();
    Tip("stages.set_targets.tip");

    switch (stage.kind) {
    case wem::StageKind::Spring:
        ui::SliderFloat(T("stages.stiffness"), &stage.stiffness, 0.0f, 1.0f, "%.2f");
        Tip("stages.stiffness.tip");
        editing |= ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit();
        ui::SliderFloat(T("stages.damping"), &stage.damping, 0.0f, 1.0f, "%.2f");
        Tip("stages.damping.tip");
        editing |= ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit();
        ui::InputFloat(T("stages.gravity"), &stage.gravity, 0.0f, 0.0f, "%.1f");
        Tip("stages.gravity.tip");
        editing |= ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit();
        break;
    case wem::StageKind::Ragdoll:
    case wem::StageKind::Cloth:
        ui::InputFloat(T("stages.gravity"), &stage.gravity, 0.0f, 0.0f, "%.1f");
        Tip("stages.gravity.tip");
        editing |= ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit();
        Note("stages.host_physics");
        break;
    default:
        break;
    }
    Note("stages.weight_note");
    if (ui::KeyButton("stages.remove", ui::Icon::Delete)) {
        Remove(session, index);
    }
    ImGui::PopID();
    draftEditing_ = editing;
}

void PoseStageEditor::BuildGameStage(edit::EditSession& session, u32 index) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::NodeTree& tree = document.models[model].nodes;
    wem::PoseStage& stage = draft_;
    bool editing = false;
    const auto commit = [&] { session.Commit(edit::SetStage(document, model, index, stage)); };
    const auto settle = [&] {
        editing |= ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit();
    };
    const auto number = [&](const char* key, f32& value, const char* format) {
        ui::InputFloat(T(key), &value, 0.0f, 0.0f, format);
        settle();
    };
    // Shown in degrees, held in radians as the file does.
    const auto angle = [&](const char* key, f32& radians) {
        f32 degrees = radians * 57.29578f;
        ui::InputFloat(T(key), &degrees, 0.0f, 0.0f, "%.1f\xC2\xB0");
        if (ImGui::IsItemEdited())
            radians = degrees / 57.29578f;
        settle();
    };
    const auto weight = [&](const char* key, f32& value) {
        ui::SliderFloat(T(key), &value, 0.0f, 1.0f, "%.2f");
        settle();
        Tip("stages.sc2.weight.tip");
    };
    // `yawLimited` and `pitchLimited` limit on their bit 1, the value 2 every
    // shipped limited record holds.
    const auto limited = [&](const char* key, u32& flags) {
        bool on = (flags & 2u) != 0;
        if (ImGui::Checkbox(T(key), &on)) {
            flags = on ? (flags | 2u) : (flags & ~2u);
            commit();
        }
    };

    ImGui::PushID("gamestage");
    ImGui::InputText(T("stages.name"), &stage.name);
    editing |= ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && !stage.name.empty())
        commit();
    ImGui::TextDisabled(
        "%s", i18n::Formatted("app.label_value", T("stages.driven"), NamesOf(tree, stage.driven))
                  .c_str());
    Note("stages.sc2.runs_in_game");

    if (stage.kind == wem::StageKind::Sc2LegIk) {
        wem::Sc2LegIkParams& leg = stage.legIk ? *stage.legIk : stage.legIk.emplace();
        number("stages.sc2.probe_up", leg.probeUp, "%.2f");
        Tip("stages.sc2.probe.tip");
        number("stages.sc2.probe_down", leg.probeDown, "%.2f");
        Tip("stages.sc2.probe.tip");
        number("stages.sc2.max_speed", leg.maxSpeed, "%.3f");
        Tip("stages.sc2.max_speed.tip");
        number("stages.sc2.goal_threshold", leg.goalThreshold, "%.3f");
        Tip("stages.sc2.goal_threshold.tip");
    } else {
        wem::Sc2TurretParams& turret = stage.turret ? *stage.turret : stage.turret.emplace();
        if (ImGui::Checkbox(T("stages.sc2.main_turret"), &turret.mainTurret))
            commit();
        ImGui::InputText(T("stages.sc2.group"), &turret.group);
        settle();
        Tip("stages.sc2.group.tip");
        ImGui::SeparatorText(T("stages.sc2.yaw"));
        limited("stages.sc2.limited", turret.yawLimited);
        ImGui::BeginDisabled((turret.yawLimited & 2u) == 0);
        angle("stages.sc2.min", turret.yawMin);
        angle("stages.sc2.max", turret.yawMax);
        ImGui::EndDisabled();
        weight("stages.sc2.weight", turret.yawWeight);
        ImGui::PushID("pitch");
        ImGui::SeparatorText(T("stages.sc2.pitch"));
        limited("stages.sc2.limited", turret.pitchLimited);
        ImGui::BeginDisabled((turret.pitchLimited & 2u) == 0);
        angle("stages.sc2.min", turret.pitchMin);
        angle("stages.sc2.max", turret.pitchMax);
        ImGui::EndDisabled();
        weight("stages.sc2.weight", turret.pitchWeight);
        ImGui::PopID();
        ui::InputFloat3(T("stages.sc2.main_bone_offset"), &turret.mainBoneOffset.x, "%.3f");
        settle();
        // The frame the game aims in, and the two rotations its solver
        // composes, as the file holds them.
        ImGui::SeparatorText(T("stages.sc2.as_read"));
        const Matrix44f& m = turret.frame;
        ImGui::TextDisabled("%s  %.3f %.3f %.3f", T("stages.sc2.forward"), m.data[0][0], m.data[0][1], m.data[0][2]);
        ImGui::TextDisabled("%s  %.3f %.3f %.3f", T("stages.sc2.side"), m.data[1][0], m.data[1][1], m.data[1][2]);
        ImGui::TextDisabled("%s  %.3f %.3f %.3f", T("stages.sc2.up"), m.data[2][0], m.data[2][1], m.data[2][2]);
        ImGui::TextDisabled("%s  %.3f %.3f %.3f %.3f", T("stages.sc2.rest"), turret.rotationA.x, turret.rotationA.y,
                            turret.rotationA.z, turret.rotationA.w);
        ImGui::TextDisabled("%s  %.3f %.3f %.3f %.3f", T("stages.sc2.correction"), turret.rotationB.x,
                            turret.rotationB.y, turret.rotationB.z, turret.rotationB.w);
    }
    if (ui::KeyButton("stages.remove", ui::Icon::Delete)) {
        Remove(session, index);
    }
    ImGui::PopID();
    draftEditing_ = editing;
}

} // namespace whiteout::flakes

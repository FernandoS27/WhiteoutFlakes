#include "ui/workspaces/workshop/pose_stages/pose_stage_editor.h"

#include "app/viewer_app.h"
#include "edit/anim_clip_read.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/pose_stage_edits.h"
#include "edit/game_stage_preview.h"
#include "edit/ik_goals.h"
#include "edit/ik_rebuild.h"
#include "edit/rig_edits.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"

#include <whiteout/models/wem/anim/ik_kinds.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/nodes/presence.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdio>
#include <span>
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

void PoseStageEditor::Build(edit::EditSession& session) {
    Note("stages.intro");
    BuildList(session);
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model < document.models.size() && selected_ < document.models[model].poseStages.size())
        BuildStage(session, selected_);
    if (wem::IsStarCraft(session.DrawnProfile()))
        BuildPreview(session);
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
    ImGui::DragFloat(T("stages.ground_height"), &preview.groundHeight, 0.01f, -10.0f, 10.0f, "%.2f");
    ImGui::SliderFloat(T("stages.ground_tilt"), &preview.groundTilt, -45.0f, 45.0f, "%.0f°");
    ImGui::EndDisabled();
    ImGui::Checkbox(T("stages.aim_at"), &preview.aim);
    Tip("stages.aim_at.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(!preview.aim);
    // Back in front of the model, where the overlay places it.
    if (ImGui::Button(T("stages.aim_reset")))
        preview.aimPlaced = false;
    ImGui::EndDisabled();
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
    for (const std::size_t at : wem::StageRunOrder(document.models[model])) {
        const u32 i = static_cast<u32>(at);
        char label[256];
        std::snprintf(label, sizeof(label), "%s  (%s)##stage%u", stages[i].name.c_str(), T(KindKey(stages[i].kind)),
                      stages[i].id);
        if (ImGui::Selectable(label, selected_ == i))
            selected_ = i;
    }

    // A new stage drives the selected nodes, in the order they were picked. A
    // constraint is added on its node, in the Nodes workspace's Edit tab.
    const std::vector<u32>& picked = session.Selection().Items();
    ImGui::BeginDisabled(picked.empty());
    if (ImGui::BeginCombo("##stageadd", T("stages.add"))) {
        for (u32 k = 0; k < static_cast<u32>(wem::StageKind::Count); ++k) {
            const wem::StageKind kind = static_cast<wem::StageKind>(k);
            if (wem::IsConstraint(kind) || !edit::StageKindOffered(session.Profile(), kind))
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
    ImGui::SameLine();
    if (ImGui::Button(T("stages.ik_from_rig"))) {
        // Fitted at once, a new goal plays what each animation shows instead of
        // pulling the limb to rest (EDIT_MODE_ANIMATION_NEXT_PLAN.md K3).
        std::vector<u32> had;
        for (const wem::PoseStage& stage : document.models[model].poseStages)
            had.push_back(stage.id);
        session.BeginGroup(T("stages.ik_from_rig"));
        if (session.Commit(edit::AddIkFromRig(document, model, T("stages.goal"), T("ik.pole_name"))) && fitOnAdd_) {
            std::vector<u32> made;
            const std::vector<wem::PoseStage>& stages = document.models[model].poseStages;
            for (u32 s = 0; s < stages.size(); ++s)
                if (std::find(had.begin(), had.end(), stages[s].id) == had.end())
                    made.push_back(s);
            std::vector<u32> clips;
            for (u32 c = 0; c < document.clips.size(); ++c)
                if (edit::IsModelClip(document, model, c) && !edit::IsGlobalLoop(document.clips[c]))
                    clips.push_back(c);
            if (!made.empty() && !clips.empty())
                session.Commit(edit::FitIkGoals(document, model, made, clips, {}));
        }
        session.EndGroup();
    }
    Tip("stages.ik_from_rig.tip");
    ImGui::SameLine();
    ImGui::Checkbox(T("stages.ik_from_rig.fit"), &fitOnAdd_);
    Tip("stages.ik_from_rig.fit.tip");
    if (wem::IsStarCraft(session.Profile()))
        BuildMaxLimbs(session);
}

void PoseStageEditor::BuildMaxLimbs(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::NodeTree& tree = document.models[model].nodes;
    ImGui::SeparatorText(T("stages.max_limbs"));
    Note("stages.max_limbs.note");
    // A list found before an edit names nodes by the numbers they had then.
    if (maxFound_ && maxFoundAt_ != session.Serial()) {
        maxLimbs_.clear();
        maxTicked_.clear();
        maxFound_ = false;
    }
    if (ImGui::Button(T("stages.max_find"))) {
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
        std::snprintf(label, sizeof(label), T("stages.max_row"), tree.nodes[joint.node].name.c_str(),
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
    if (ImGui::Button(T("stages.max_rebuild"))) {
        edit::IkRebuildOptions options;
        options.fitGoals = fitOnAdd_;
        session.BeginGroup(T("stages.max_rebuild"));
        const edit::IkRebuildReport report =
            edit::RebuildIkLimbs(document, model, chosen, options, edit::CommitTo(session));
        session.EndGroup();
        maxReport_.clear();
        for (const edit::IkRebuiltLimb& limb : report.limbs) {
            char line[384];
            if (limb.skipped.empty())
                std::snprintf(line, sizeof(line), T("stages.max_done"), limb.name.c_str(), limb.heldClips,
                              limb.letGoClips);
            else
                std::snprintf(line, sizeof(line), T("stages.max_left"), limb.name.c_str(), limb.skipped.c_str());
            maxReport_.push_back(line);
        }
        maxLimbs_.clear();
        maxTicked_.clear();
        maxFound_ = false;
    }
    ImGui::EndDisabled();
    Tip("stages.max_rebuild.tip");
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
    if (wem::IsConstraint(stage.kind)) {
        Note("stages.constraint_on_node");
        draftEditing_ = false;
        return;
    }
    if (wem::IsGameStage(stage.kind)) {
        BuildGameStage(session, index);
        return;
    }
    ImGui::PushID("stagefields");
    // A chain change bakes and refits: run once the form is drawn.
    u32 chainTo = wem::kInvalidNode;

    ImGui::InputText(T("stages.name"), &stage.name);
    editing |= ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && !stage.name.empty())
        commit();
    if (ImGui::Checkbox(T("stages.enabled"), &stage.enabled))
        commit();

    // What it writes and what it reads, both from the selection.
    const std::vector<u32>& picked = session.Selection().Items();
    ImGui::TextDisabled("%s: %s", T("stages.driven"), NamesOf(tree, stage.driven).c_str());
    ImGui::BeginDisabled(picked.empty());
    if (ImGui::Button(T("stages.set_driven"))) {
        stage.driven = picked;
        commit();
    }
    ImGui::EndDisabled();
    Tip("stages.set_driven.tip");
    ImGui::TextDisabled("%s: %s", T("stages.targets"), NamesOf(tree, stage.targets).c_str());
    ImGui::BeginDisabled(picked.empty());
    if (ImGui::Button(T("stages.set_targets"))) {
        stage.targets = picked;
        commit();
    }
    ImGui::EndDisabled();
    Tip("stages.set_targets.tip");

    switch (stage.kind) {
    case wem::StageKind::Spring:
        ImGui::SliderFloat(T("stages.stiffness"), &stage.stiffness, 0.0f, 1.0f, "%.2f");
        editing |= ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit();
        ImGui::SliderFloat(T("stages.damping"), &stage.damping, 0.0f, 1.0f, "%.2f");
        editing |= ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit();
        ImGui::InputFloat(T("stages.gravity"), &stage.gravity, 0.0f, 0.0f, "%.1f");
        editing |= ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit();
        break;
    case wem::StageKind::Ragdoll:
    case wem::StageKind::Cloth:
        ImGui::InputFloat(T("stages.gravity"), &stage.gravity, 0.0f, 0.0f, "%.1f");
        editing |= ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit();
        Note("stages.host_physics");
        break;
    case wem::StageKind::LimbIk:
    case wem::StageKind::ChainIk:
    case wem::StageKind::NChainIk:
    case wem::StageKind::SplineIk:
    case wem::StageKind::RopeIk:
    case wem::StageKind::AimIk: {
        const wem::IkTraits* traits = wem::IkTraitsOf(stage.kind);
        if (traits && traits->endTurn) {
            // Through the verb, which keys the goal as it comes to turn the
            // End; a stage not ready to solve has nothing to key.
            const auto turn = [&](bool withGoal, bool alongCurve, const char* key) {
                if (edit::SetIkEndTurn(session, index, withGoal, alongCurve, T(key)))
                    return;
                stage.orient = withGoal;
                stage.alongCurve = alongCurve;
                commit();
            };
            bool orient = stage.orient;
            if (ImGui::Checkbox(T("stages.orient"), &orient))
                turn(orient, stage.alongCurve, "stages.orient");
            Tip("stages.orient.tip");
            if (stage.kind == wem::StageKind::SplineIk) {
                bool along = stage.alongCurve;
                ImGui::BeginDisabled(!stage.orient);
                if (ImGui::Checkbox(T("ik.along_curve"), &along))
                    turn(stage.orient, along, "ik.along_curve");
                ImGui::EndDisabled();
                Tip("ik.along_curve.tip");
            }
        }
        // Where nothing keys the weight (EDIT_MODE_LIMB_IK_DESIGN.md §3.1).
        bool off = stage.restWeight <= 0.0f;
        if (ImGui::Checkbox(T("stages.rest_off"), &off)) {
            stage.restWeight = off ? 0.0f : 1.0f;
            commit();
        }
        Tip("stages.rest_off.tip");
        // The chain's run, nearest the End first, and past two bones each
        // bending joint's stiffness (§6.1, §6.2).
        const std::vector<u32> tops = edit::IkChainTops(document, model, index);
        const u32 top = stage.driven.empty() ? wem::kInvalidNode : stage.driven.front();
        ImGui::BeginDisabled(tops.size() < 2);
        if (ImGui::BeginCombo(T("ik.chain_from"), top < tree.size() ? tree.nodes[top].name.c_str() : "")) {
            for (const u32 each : tops) {
                ImGui::PushID(static_cast<int>(each));
                if (ImGui::Selectable(tree.nodes[each].name.c_str(), each == top) && each != top)
                    chainTo = each;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        Tip("ik.chain_from.tip");
        const bool limb = stage.kind == wem::StageKind::LimbIk;
        // A chain laid along a curve or hung as a rope bends as it does: no
        // joint's to set.
        if ((limb && stage.driven.size() > 3) || (traits && traits->holdsJoints && traits->keepsPose)) {
            ImGui::TextDisabled("%s", T("stages.joint_stiffness"));
            for (usize j = 1; j + 1 < stage.driven.size(); ++j) {
                const u32 joint = stage.driven[j];
                if (joint >= tree.size())
                    continue;
                // None set: a limb's Hock keeps its angle, every other joint bends.
                if (stage.jointStiffness.size() != stage.driven.size()) {
                    stage.jointStiffness.resize(stage.driven.size());
                    for (usize k = 0; k < stage.driven.size(); ++k)
                        stage.jointStiffness[k] = limb && stage.driven[k] < tree.size() &&
                                                          tree.nodes[stage.driven[k]].rig.role == wem::RigRole::Hock
                                                      ? 1.0f
                                                      : 0.0f;
                }
                ImGui::PushID(static_cast<int>(j));
                ImGui::SliderFloat(tree.nodes[joint].name.c_str(), &stage.jointStiffness[j], 0.0f, 1.0f, "%.2f",
                                   ImGuiSliderFlags_AlwaysClamp);
                editing |= ImGui::IsItemActive();
                if (ImGui::IsItemDeactivatedAfterEdit())
                    commit();
                Tip("stages.joint_stiffness.tip");
                ImGui::PopID();
            }
        }
        // An Aim's limit, and each joint's share of the turn, top first.
        if (traits && !traits->reaches) {
            ImGui::SliderFloat(T("ik.aim.limit"), &stage.aimLimit, 0.0f, 180.0f, "%.0f\xC2\xB0",
                               ImGuiSliderFlags_AlwaysClamp);
            editing |= ImGui::IsItemActive();
            if (ImGui::IsItemDeactivatedAfterEdit())
                commit();
            Tip("ik.aim.limit.tip");
            if (stage.driven.size() > 1) {
                ImGui::TextDisabled("%s", T("ik.aim.share"));
                stage.jointStiffness.resize(stage.driven.size() - 1, 0.0f);
            }
            for (usize j = 0; j + 1 < stage.driven.size(); ++j) {
                if (stage.driven[j] >= tree.size())
                    continue;
                ImGui::PushID(static_cast<int>(j));
                f32 percent = (1.0f - stage.jointStiffness[j]) * 100.0f;
                if (ImGui::SliderFloat(tree.nodes[stage.driven[j]].name.c_str(), &percent, 0.0f, 100.0f, "%.0f %%",
                                       ImGuiSliderFlags_AlwaysClamp))
                    stage.jointStiffness[j] = 1.0f - percent / 100.0f;
                editing |= ImGui::IsItemActive();
                if (ImGui::IsItemDeactivatedAfterEdit())
                    commit();
                Tip("ik.aim.share.tip");
                ImGui::PopID();
            }
        }
        // Its goal fitted to every animation, or the stage baked into keys in
        // each of them (K3). The Animations panel's IK section picks clips.
        {
            std::vector<u32> clips;
            for (u32 c = 0; c < document.clips.size(); ++c)
                if (edit::IsModelClip(document, model, c) && !edit::IsGlobalLoop(document.clips[c]))
                    clips.push_back(c);
            const u32 one[] = {index};
            ImGui::BeginDisabled(clips.empty());
            if (ImGui::Button(T("ik.fit")))
                session.Commit(edit::FitIkGoals(document, model, one, clips, {}));
            Tip("ik.fit.tip");
            ImGui::SameLine();
            if (ImGui::Button(T("ik.bake")))
                session.Commit(edit::BakeIkToBones(document, model, one, clips, {}));
            Tip("ik.bake.tip");
            ImGui::EndDisabled();
        }
        // A goal or pole made before the rig had a role for it is a plain
        // helper, and goes into every exported file (EDIT_MODE_ANIMATION_NEXT_PLAN.md K2).
        const auto plain = [&](usize t) {
            return t < stage.targets.size() && stage.targets[t] < tree.size() &&
                   !wem::IsAuthoringNode(tree.nodes[stage.targets[t]]);
        };
        bool anyPlain = false;
        for (usize t = 0; t < stage.targets.size(); ++t)
            anyPlain |= plain(t);
        if (anyPlain) {
            Note("stages.goal_written");
            if (ImGui::Button(T("stages.goal_written.fix"))) {
                wem::Model& owner = document.models[model];
                session.BeginGroup(T("stages.goal_written.fix"));
                // A control that holds a joint is a goal, as the End's is.
                for (usize t = 0; t < stage.targets.size(); ++t)
                    if (plain(t))
                        session.Commit(edit::SetRig(owner, std::span<const u32>(&stage.targets[t], 1),
                                                    edit::RigField::Role,
                                                    static_cast<u32>(t == 1 && traits && traits->pole
                                                                         ? wem::RigRole::Pole
                                                                         : wem::RigRole::Goal)));
                session.EndGroup();
            }
            Tip("stages.goal_written.fix.tip");
        }
        break;
    }
    default:
        break;
    }
    Note("stages.weight_note");
    if (ImGui::Button(T("stages.remove"))) {
        session.Commit(edit::RemoveStage(document, model, index));
        selected_ = index > 0 ? index - 1 : 0;
    }
    ImGui::PopID();
    draftEditing_ = editing;
    if (chainTo != wem::kInvalidNode) {
        edit::SetIkChain(session, index, chainTo, T("stages.goal"), T("ik.chain_from"));
        draftEditing_ = false;
    }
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
        ImGui::InputFloat(T(key), &value, 0.0f, 0.0f, format);
        settle();
    };
    // Shown in degrees, held in radians as the file does.
    const auto angle = [&](const char* key, f32& radians) {
        f32 degrees = radians * 57.29578f;
        ImGui::InputFloat(T(key), &degrees, 0.0f, 0.0f, "%.1f\xC2\xB0");
        if (ImGui::IsItemEdited())
            radians = degrees / 57.29578f;
        settle();
    };
    const auto weight = [&](const char* key, f32& value) {
        ImGui::SliderFloat(T(key), &value, 0.0f, 1.0f, "%.2f");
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
    ImGui::TextDisabled("%s: %s", T("stages.driven"), NamesOf(tree, stage.driven).c_str());
    Note("stages.sc2.runs_in_game");

    if (stage.kind == wem::StageKind::Sc2LegIk) {
        wem::Sc2LegIkParams& leg = stage.legIk ? *stage.legIk : stage.legIk.emplace();
        number("stages.sc2.probe_up", leg.probeUp, "%.2f");
        Tip("stages.sc2.probe.tip");
        number("stages.sc2.probe_down", leg.probeDown, "%.2f");
        Tip("stages.sc2.probe.tip");
        number("stages.sc2.max_speed", leg.maxSpeed, "%.3f");
        number("stages.sc2.goal_threshold", leg.goalThreshold, "%.3f");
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
        ImGui::InputFloat3(T("stages.sc2.main_bone_offset"), &turret.mainBoneOffset.x, "%.3f");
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
    if (ImGui::Button(T("stages.remove"))) {
        session.Commit(edit::RemoveStage(document, model, index));
        selected_ = index > 0 ? index - 1 : 0;
    }
    ImGui::PopID();
    draftEditing_ = editing;
}

} // namespace whiteout::flakes

#include "ui/pose_stage_editor.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/pose_stage_edits.h"
#include "localization.h"
#include "ui/ui_context.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

const char* T(const char* key) {
    return i18n::tr(key);
}

void Note(const char* key) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", T(key));
    ImGui::PopStyleColor();
}

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(key));
}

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
        return "stages.kind.chain_ik";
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
    for (u32 i = 0; i < stages.size(); ++i) {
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
    if (ImGui::Button(T("stages.ik_from_rig")))
        session.Commit(edit::AddIkFromRig(document, model, T("stages.goal")));
    Tip("stages.ik_from_rig.tip");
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
    ImGui::PushID("stagefields");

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
}

} // namespace whiteout::flakes

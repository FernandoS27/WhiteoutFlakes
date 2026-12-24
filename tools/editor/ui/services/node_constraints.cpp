// The Edit tab's Constraints section (node_panel.h): the constraints that
// drive the selected node — Position, Orientation, Look At and Link, 3ds Max's
// four — each with its sources and what they hold where nothing keys them.
// Each animation keys a weight or a Link source's Enabled on its own, in the
// Curve Editor under this node (anim_channels.h). They are pose stages
// (pose_stage_edits.h), so they pose the node wherever it animates and every
// export bakes them.

#include "imgui_ribbon.h"
#include "number_fields.h"
#include "ui/pick_lists.h"
#include "ui/services/node_overlay.h"
#include "ui/services/node_panel.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"

#include "edit/edit_session.h"
#include "edit/pose_stage_edits.h"
#include "localization.h"
#include "ui/form_kit.h"

#include <whiteout/models/wem/anim/stages.h>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

using form_kit::T;
using form_kit::Tip;

constexpr wem::StageKind kKinds[] = {wem::StageKind::Position, wem::StageKind::Orientation,
                                     wem::StageKind::LookAt, wem::StageKind::Link};

const char* KindKey(wem::StageKind kind) {
    switch (kind) {
    case wem::StageKind::Orientation:
        return "edit.constraints.kind.orientation";
    case wem::StageKind::LookAt:
        return "edit.constraints.kind.look_at";
    case wem::StageKind::Link:
        return "edit.constraints.kind.link";
    default:
        return "edit.constraints.kind.position";
    }
}

/// The node's own axes a Look At turns and keeps up, as the axis letters
/// every language writes them.
struct Axis {
    const char* label;
    Vector3f direction;
};
constexpr Axis kAxes[] = {{"+X", {1, 0, 0}}, {"-X", {-1, 0, 0}}, {"+Y", {0, 1, 0}},
                          {"-Y", {0, -1, 0}}, {"+Z", {0, 0, 1}}, {"-Z", {0, 0, -1}}};

usize AxisOf(const Vector3f& direction) {
    usize best = 0;
    for (usize a = 1; a < std::size(kAxes); ++a)
        if (kAxes[a].direction.dot(direction) > kAxes[best].direction.dot(direction))
            best = a;
    return best;
}

/// Whether @p node is @p root or sits under it: a source there would move
/// with the node it drives.
bool Under(const wem::NodeTree& tree, u32 node, u32 root) {
    for (u32 at = node, steps = 0; at < tree.size() && steps <= tree.size(); at = tree.nodes[at].parent, ++steps)
        if (at == root)
            return true;
    return false;
}

std::string SourceLabel(const wem::NodeTree& tree, const wem::StageSource& source) {
    return source.node == wem::kInvalidNode ? T("edit.constraints.world") : NodeInspector::NodeLabel(tree, source.node);
}

/// Whether a constraint on @p driven may read @p node, @p taken its sources now.
bool CanDrive(const wem::NodeTree& tree, u32 node, u32 driven, const std::vector<u32>& taken) {
    return !tree.nodes[node].removed && !Under(tree, node, driven) &&
           std::find(taken.begin(), taken.end(), node) == taken.end();
}

/// A combo of the nodes a constraint on @p driven may read, @p taken left
/// out, and the world first when @p world. True with @p picked on a choice.
bool NodeCombo(const char* id, const char* preview, const wem::NodeTree& tree, u32 driven,
               const std::vector<u32>& taken, bool world, u32& picked) {
    ui::SearchCombo combo(id, preview, tree.size(), ImGuiComboFlags_HeightLarge);
    if (!combo)
        return false;
    bool chose = false;
    if (world && std::find(taken.begin(), taken.end(), wem::kInvalidNode) == taken.end() &&
        combo.Row(T("edit.constraints.world"), false)) {
        picked = wem::kInvalidNode;
        chose = true;
    }
    for (u32 n = 0; n < tree.size(); ++n) {
        if (!CanDrive(tree, n, driven, taken))
            continue;
        ImGui::PushID(static_cast<int>(n));
        if (combo.Row(NodeInspector::NodeLabel(tree, n).c_str(), false)) {
            picked = n;
            chose = true;
        }
        ImGui::PopID();
    }
    return chose;
}

} // namespace

void NodeInspector::BuildConstraints(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size())
        return;
    std::vector<u32> constraints;
    for (u32 i = 0; i < document.models[model].poseStages.size(); ++i) {
        const wem::PoseStage& stage = document.models[model].poseStages[i];
        if (wem::IsConstraint(stage.kind) && !stage.driven.empty() && stage.driven.front() == node)
            constraints.push_back(i);
    }
    // How many drive it in the title. With none it starts closed, and is
    // remembered apart from one that has some, which starts open.
    const std::string title = constraints.empty()
                                  ? std::string(T("edit.constraints.section"))
                                  : i18n::Formatted("edit.panel.counted", T("edit.constraints.section"),
                                                    static_cast<int>(constraints.size()));
    if (!ui::Section(constraints.empty() ? "edit.constraints.none" : "edit.constraints.section", ui::Icon::Link,
                     !constraints.empty(), title.c_str())) {
        constraintEditing_ = false;
        return;
    }
    ImGui::PushID("constraints");

    if (ImGui::BeginCombo("##constraintadd", T("edit.constraints.add"))) {
        for (const wem::StageKind kind : kKinds)
            if (ImGui::Selectable(T(KindKey(kind))))
                session.Commit(edit::AddStage(document, model, kind, {node}, {}, T(KindKey(kind))));
        ImGui::EndCombo();
    }
    Tip("edit.constraints.add.tip");

    if (constraints.empty()) {
        ImGui::TextDisabled("%s", T("edit.constraints.none"));
        ImGui::PopID();
        return;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ui::WrappedText(T("edit.constraints.note"));
    ImGui::PopStyleColor();

    bool editing = false;
    for (const u32 index : constraints)
        if (BuildConstraint(session, tree, node, index, editing))
            break;
    constraintEditing_ = editing;
    ImGui::PopID();
}

bool NodeInspector::BuildConstraint(edit::EditSession& session, wem::NodeTree& tree, u32 node, u32 index,
                                    bool& editing) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::PoseStage& stored = document.models[model].poseStages[index];
    // A field being dragged writes into the draft until it lets go.
    wem::PoseStage stage = constraintEditing_ && constraintDraft_.id == stored.id ? constraintDraft_ : stored;
    const auto commit = [&] { session.Commit(edit::SetStage(document, model, index, stage)); };

    char header[256];
    std::snprintf(header, sizeof(header), "%s##constraint%u", stage.name.c_str(), stage.id);
    ImGui::PushID(static_cast<int>(stage.id));
    if (!ImGui::CollapsingHeader(header, ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PopID();
        return false;
    }
    if (ImGui::Checkbox(T("edit.constraints.enabled"), &stage.enabled))
        commit();
    ImGui::SameLine();
    if (ImGui::SmallButton(T("edit.constraints.remove"))) {
        session.Commit(edit::RemoveStage(document, model, index));
        ImGui::PopID();
        return true;
    }

    // The sources: a Position, Orientation or Look At pulls toward them all by
    // weight; a Link rides them by share, the node's own parent the rest.
    const bool link = stage.kind == wem::StageKind::Link;
    ImGui::TextUnformatted(T("edit.constraints.sources"));
    std::vector<u32> taken;
    for (wem::StageSource& source : stage.sources) {
        taken.push_back(source.node);
        ImGui::PushID(static_cast<int>(source.id));
        if (ImGui::SmallButton("x")) {
            session.Commit(edit::RemoveSource(document, model, index, source.id));
            ImGui::PopID();
            ImGui::PopID();
            return true;
        }
        Tip("edit.constraints.remove_source.tip");
        ImGui::SameLine();
        ui::GoToButton(ctx_, "##goto", UiContext::GoToRequest::Kind::Node, source.node, source.node < tree.size());
        ImGui::SameLine();
        if (link) {
            bool on = source.weight > 0.0f;
            if (ImGui::Checkbox(SourceLabel(tree, source).c_str(), &on)) {
                source.weight = on ? 1.0f : 0.0f;
                commit();
            }
            Tip("edit.constraints.source_enabled.tip");
        } else {
            ImGui::TextUnformatted(SourceLabel(tree, source).c_str());
            f32 percent = source.weight * 100.0f;
            if (ui::DragFloat(T("edit.constraints.weight"), &percent, 0.5f, 0.0f, 100.0f, "%.1f%%"))
                source.weight = std::clamp(percent, 0.0f, 100.0f) / 100.0f;
            if (ImGui::IsItemActive()) {
                editing = true;
                constraintDraft_ = stage;
            }
            if (ImGui::IsItemDeactivatedAfterEdit())
                commit();
            Tip("edit.constraints.weight.tip");
        }
        ImGui::PopID();
    }
    u32 picked = wem::kInvalidNode;
    ImGui::SetNextItemWidth(ui::GoToFieldWidth());
    if (NodeCombo("##addsource", T("edit.constraints.add_source"), tree, node, taken, link, picked)) {
        session.Commit(edit::AddSource(document, model, index, picked));
        ImGui::PopID();
        return true;
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    const std::string ask = "constraint." + std::to_string(stage.id);
    if (const bool asking = overlay_.Asking(ask); ui::PickInViewButton("source", asking)) {
        if (asking)
            overlay_.CancelLinkPick();
        else
            overlay_.BeginNodeAsk(
                {.id = ask,
                 .label = "edit.constraints.source",
                 .refused = "edit.constraints.source.refused",
                 .fits = [node, taken](const wem::NodeTree& nodes,
                                       u32 under) { return node < nodes.size() && CanDrive(nodes, under, node, taken); },
                 .take = [id = stage.id](edit::EditSession& into, u32 source) {
                     const std::vector<wem::PoseStage>& stages =
                         into.Document().models[into.ModelIndex()].poseStages;
                     const auto at = std::find_if(stages.begin(), stages.end(),
                                                  [id](const wem::PoseStage& each) { return each.id == id; });
                     if (at != stages.end())
                         into.Commit(edit::AddSource(into.Document(), into.ModelIndex(),
                                                     static_cast<u32>(at - stages.begin()), source));
                 }});
    }

    switch (stage.kind) {
    case wem::StageKind::Position:
    case wem::StageKind::Orientation:
        if (ImGui::Checkbox(T("edit.constraints.keep_offset"), &stage.keepOffset)) {
            // Taken where the node stands now, at rest.
            wem::CaptureStageOffset(document, model, stage);
            commit();
        }
        Tip("edit.constraints.keep_offset.tip");
        break;
    case wem::StageKind::LookAt: {
        const auto axisCombo = [&](const char* key, Vector3f& axis) {
            const usize at = AxisOf(axis);
            if (!ImGui::BeginCombo(T(key), kAxes[at].label))
                return;
            for (usize a = 0; a < std::size(kAxes); ++a) {
                if (ImGui::Selectable(kAxes[a].label, a == at)) {
                    axis = kAxes[a].direction;
                    commit();
                }
            }
            ImGui::EndCombo();
        };
        axisCombo("edit.constraints.axis", stage.axis);
        Tip("edit.constraints.axis.tip");
        axisCombo("edit.constraints.up_axis", stage.up);
        Tip("edit.constraints.up_axis.tip");
        const std::string up = stage.upNode < tree.size() ? NodeLabel(tree, stage.upNode) : T("edit.constraints.world");
        u32 upNode = stage.upNode;
        if (NodeCombo(T("edit.constraints.up_node"), up.c_str(), tree, node, {}, true, upNode)) {
            stage.upNode = upNode;
            commit();
        }
        Tip("edit.constraints.up_node.tip");
        break;
    }
    default:
        break;
    }
    ImGui::PopID();
    return false;
}

} // namespace whiteout::flakes

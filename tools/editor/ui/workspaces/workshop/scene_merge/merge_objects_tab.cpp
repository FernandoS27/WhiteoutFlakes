// The Merge Options window's Objects tab (EDIT_MODE_SCENE_MERGER_DESIGN.md §9.3):
// the donor's nodes in their tree, each mesh under the node it rides, and what
// the merge does with each.

#include "ui/workspaces/workshop/scene_merge/scene_merge_window.h"

#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/list_click.h"
#include "edit/node_shapes.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "imgui_theme.h"
#include "ui/node_filter_bar.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/workspaces/workshop/merge_window_common.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace whiteout::flakes {

using namespace merge_ui;

namespace {

bool Rigged(wem::NodeKind kind) {
    return kind == wem::NodeKind::Bone || kind == wem::NodeKind::Helper;
}

/// The colour of an equivalence tier's dot: Anim Transfer's vocabulary.
ImVec4 TierColour(edit::NodeMatch how) {
    switch (how) {
    case edit::NodeMatch::Name:
        return ImVec4(0.45f, 0.85f, 0.45f, 1.0f);
    case edit::NodeMatch::Semantic:
        return ImVec4(0.45f, 0.70f, 1.00f, 1.0f);
    case edit::NodeMatch::Chain:
        return ImVec4(0.85f, 0.75f, 0.35f, 1.0f);
    case edit::NodeMatch::Manual:
        return ImVec4(0.90f, 0.55f, 0.90f, 1.0f);
    default:
        return ImVec4(0.55f, 0.55f, 0.55f, 1.0f);
    }
}

const char* TierKey(edit::NodeMatch how) {
    switch (how) {
    case edit::NodeMatch::Name:
        return "workshop.match.name";
    case edit::NodeMatch::Semantic:
        return "workshop.match.semantic";
    case edit::NodeMatch::Chain:
        return "workshop.match.chain";
    case edit::NodeMatch::Manual:
        return "workshop.match.manual";
    default:
        return "workshop.match.none";
    }
}

const char* ActionKey(const edit::MergeNodeChoice& choice, wem::NodeKind kind) {
    if (kind == wem::NodeKind::Camera && choice.action == wem::MergeNodeAction::Add && choice.asHelper)
        return "merge.objects.action.as_helper";
    switch (choice.action) {
    case wem::MergeNodeAction::Into:
        return "merge.objects.action.into";
    case wem::MergeNodeAction::Skip:
        return "merge.objects.action.skip";
    default:
        return "merge.objects.action.add";
    }
}

const char* MotionKey(edit::MergeMotion motion) {
    switch (motion) {
    case edit::MergeMotion::Pair:
        return "merge.objects.motion.pair";
    case edit::MergeMotion::None:
        return "merge.objects.motion.none";
    default:
        return "merge.objects.motion.transfer";
    }
}

bool Changed(const edit::MergeNodeChoice& choice) {
    return !choice.byDefault;
}

/// Whether @p text holds @p needle, any case.
bool Holds(std::string_view text, std::string_view needle) {
    return edit::FindName(text, needle) != std::string_view::npos;
}

} // namespace

bool SceneMergeWindow::OurNodeCombo(const char* id, const edit::EditSession& session, std::string& name, bool rigged,
                                    const char* none) {
    const wem::Model& ours = session.Document().models[session.ModelIndex()];
    bool changed = false;
    const char* shown = name.empty() ? T(none) : name.c_str();
    if (ImGui::BeginCombo(id, shown, ImGuiComboFlags_HeightLarge)) {
        if (ImGui::IsWindowAppearing()) {
            find_[0] = '\0';
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##find", T("workshop.equivalence.filter"), find_, sizeof(find_));
        if (ImGui::Selectable(T(none), name.empty())) {
            changed = !name.empty();
            name.clear();
        }
        for (u32 n = 0; n < ours.nodes.size(); ++n) {
            const wem::Node& node = ours.nodes.nodes[n];
            if (node.removed || (rigged && !Rigged(node.kind)) || !Holds(node.name, find_))
                continue;
            ImGui::PushID(static_cast<int>(n));
            if (ImGui::Selectable(node.name.c_str(), node.name == name)) {
                changed = node.name != name;
                name = node.name;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return changed;
}

void SceneMergeWindow::BuildObjects(edit::EditSession& session, WorkshopState& ws) {
    edit::MergePlan& plan = ws.mergeOptions.plan;
    const wem::Model& their = ws.mergeOptions.donor.document->models[ws.mergeOptions.donor.model];
    const wem::NodeTree& tree = their.nodes;

    if (edit::NodeFilterInput input{}; ui::NodeFilterBar("##objfilter", filter_, edit::FamilyCounts(tree, input)))
        picks_.rows.clear();
    filtered_ = edit::FilterNodeTree(tree, filter_);
    ImGui::Checkbox(T("merge.objects.meshes"), &showMeshes_);
    Tip("merge.objects.meshes.tip");
    ImGui::SameLine();
    ImGui::Checkbox(T("merge.objects.changed_only"), &changedOnly_);
    Tip("merge.objects.changed_only.tip");
    // Every node and mesh of the donor at once, whatever the filter lists.
    const auto all = [&](wem::MergeNodeAction action) {
        for (edit::MergeNodeChoice& choice : plan.nodes) {
            choice.action = action;
            choice.byDefault = false;
        }
        for (edit::MergeMeshChoice& mesh : plan.meshes)
            mesh = {action == wem::MergeNodeAction::Add, false};
        Touched(ws);
    };
    ImGui::SameLine();
    if (ImGui::Button(T("merge.objects.add_all")))
        all(wem::MergeNodeAction::Add);
    Tip("merge.objects.add_all.tip");
    ImGui::SameLine();
    if (ImGui::Button(T("merge.objects.skip_all")))
        all(wem::MergeNodeAction::Skip);
    Tip("merge.objects.skip_all.tip");

    shownRows_.clear();
    const f32 bulk = ImGui::GetFrameHeightWithSpacing() * 2.2f;
    constexpr ImGuiTableFlags kTable = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
    if (ImGui::BeginTable("##objects", 5, kTable, ImVec2(0.0f, std::max(ImGui::GetContentRegionAvail().y - bulk, 80.0f)))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(T("merge.objects.col.name"), ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn(T("merge.objects.col.action"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn(T("merge.objects.col.into"), ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn(T("merge.objects.col.motion"), ImGuiTableColumnFlags_WidthStretch, 0.7f);
        ImGui::TableSetupColumn(T("merge.objects.col.material"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableHeadersRow();
        for (u32 n = 0; n < tree.size(); ++n) {
            const u32 parent = tree.nodes[n].parent;
            if (parent >= tree.size() || parent == n)
                BuildObjectRow(session, ws, ObjectRow{false, n}, 0);
        }
        if (showMeshes_)
            for (const u32 m : looseMeshes_)
                BuildObjectRow(session, ws, ObjectRow{true, m}, 0);
        ImGui::EndTable();
    }
    BuildObjectBulk(session, ws);
}

void SceneMergeWindow::BuildObjectRow(edit::EditSession& session, WorkshopState& ws, const ObjectRow& row, u32 depth) {
    edit::MergePlan& plan = ws.mergeOptions.plan;
    const wem::Model& their = ws.mergeOptions.donor.document->models[ws.mergeOptions.donor.model];
    const wem::NodeTree& tree = their.nodes;
    ViewerApp& app = ctx_.app;
    (void)app;

    if (row.mesh) {
        if (row.index >= their.meshes.size() || row.index >= plan.meshes.size())
            return;
        const wem::Mesh& mesh = their.meshes[row.index];
        edit::MergeMeshChoice& choice = plan.meshes[row.index];
        if (!filter_.text.empty() && !Holds(mesh.name, filter_.text))
            return;
        if (changedOnly_ && choice.byDefault)
            return;
        shownRows_.push_back(row);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::PushID(static_cast<int>(row.index) + 1000000);
        const f32 side = ImGui::GetTextLineHeight();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ui::DrawIcon(ImGui::GetWindowDrawList(), ui::Icon::Mesh, ImVec2(at.x + side * 0.5f, at.y + side * 0.5f),
                     ui::IconSmall(), ImGui::GetColorU32(ImGuiCol_Text));
        ImGui::Dummy(ImVec2(side, side));
        ImGui::SameLine();
        const bool picked = picks_.rows.count(row) != 0;
        if (ImGui::Selectable(mesh.name.empty() ? "##mesh" : mesh.name.c_str(), picked)) {
            const ImGuiIO& io = ImGui::GetIO();
            anchor_ = edit::ListClick(picks_, anchor_, row, io.KeyCtrl, io.KeyShift, shownRows_);
        }
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-1.0f);
        int bring = choice.bring ? 0 : 1;
        const char* items[] = {T("merge.objects.action.add"), T("merge.objects.action.skip")};
        if (ImGui::Combo("##bring", &bring, items, 2)) {
            choice.bring = bring == 0;
            choice.byDefault = false;
            Touched(ws);
        }
        ImGui::TableNextColumn();
        ImGui::TableNextColumn();
        ImGui::TableNextColumn();
        // The material its first section draws with: its own, or one of ours.
        const u32 slot = mesh.sections.empty() ? wem::kInvalidIndex : mesh.sections.front().materialSlot;
        if (slot < plan.slots.size() && choice.bring) {
            const wem::Model& ours = session.Document().models[session.ModelIndex()];
            std::string& into = plan.slots[slot].into;
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##slot", into.empty() ? T("merge.objects.material.own") : into.c_str())) {
                if (ImGui::Selectable(T("merge.objects.material.own"), into.empty())) {
                    into.clear();
                    plan.slots[slot].byDefault = false;
                    Touched(ws);
                }
                for (const std::string& name : ours.materialSlots) {
                    if (ImGui::Selectable(name.c_str(), name == into)) {
                        into = name;
                        plan.slots[slot].byDefault = false;
                        Touched(ws);
                    }
                }
                ImGui::EndCombo();
            }
            Tip("merge.objects.material.tip");
        }
        ImGui::PopID();
        return;
    }

    if (row.index >= tree.size() || row.index >= plan.nodes.size())
        return;
    const wem::Node& node = tree.nodes[row.index];
    const auto shown = [&](u32 n) { return n < filtered_.size() && filtered_[n] != edit::FilterRow::Hidden; };
    const bool hasMeshes = showMeshes_ && row.index < meshesOf_.size() && !meshesOf_[row.index].empty();
    bool branch = hasMeshes;
    for (const u32 under : tree.subtree(row.index))
        branch = branch || (under != row.index && shown(under));
    if (!shown(row.index) && !branch)
        return;
    edit::MergeNodeChoice& choice = plan.nodes[row.index];
    const bool listed = shown(row.index) && (!changedOnly_ || Changed(choice));

    bool open = true;
    if (listed) {
        shownRows_.push_back(row);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::PushID(static_cast<int>(row.index));
        ImGuiTreeNodeFlags flags =
            ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen;
        if (!branch)
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        if (picks_.rows.count(row))
            flags |= ImGuiTreeNodeFlags_Selected;
        open = ImGui::TreeNodeEx("##node", flags);
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
            const ImGuiIO& io = ImGui::GetIO();
            anchor_ = edit::ListClick(picks_, anchor_, row, io.KeyCtrl, io.KeyShift, shownRows_);
        }
        ImGui::SameLine();
        const bool context = filtered_[row.index] == edit::FilterRow::Context;
        ui::NodeRowLabel(node.kind, edit::NodeKindColorRgba(node), edit::RowName(node),
                         context ? std::string_view() : std::string_view(filter_.text), context);
        if (Changed(choice)) {
            // A dot: the hand changed it.
            ImGui::SameLine();
            const f32 side = ImGui::GetTextLineHeight();
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + side * 0.3f, at.y + side * 0.55f), side * 0.18f,
                                                        ImGui::GetColorU32(ImGuiCol_TextDisabled));
            ImGui::Dummy(ImVec2(side * 0.6f, side));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("merge.objects.changed.tip"));
        }

        // Action.
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##action", T(ActionKey(choice, node.kind)))) {
            const auto offer = [&](const char* key, wem::MergeNodeAction action, bool asHelper) {
                const bool current = choice.action == action && choice.asHelper == asHelper;
                if (ImGui::Selectable(T(key), current) && !current) {
                    choice.action = action;
                    choice.asHelper = asHelper;
                    choice.byDefault = false;
                    if (action == wem::MergeNodeAction::Into && choice.into.empty()) {
                        const wem::Model& ours = session.Document().models[session.ModelIndex()];
                        if (edit::OurNodeNamed(ours, node.name) != wem::kInvalidNode)
                            choice.into = node.name;
                    }
                    Touched(ws);
                }
            };
            if (node.kind == wem::NodeKind::Camera) {
                offer("merge.objects.action.skip", wem::MergeNodeAction::Skip, false);
                offer("merge.objects.action.add", wem::MergeNodeAction::Add, false);
                offer("merge.objects.action.as_helper", wem::MergeNodeAction::Add, true);
            } else {
                offer("merge.objects.action.add", wem::MergeNodeAction::Add, false);
                if (Rigged(node.kind) || node.kind == wem::NodeKind::Attachment || node.kind == wem::NodeKind::Event)
                    offer("merge.objects.action.into", wem::MergeNodeAction::Into, false);
                offer("merge.objects.action.skip", wem::MergeNodeAction::Skip, false);
            }
            ImGui::EndCombo();
        }

        // Into, or the parent.
        ImGui::TableNextColumn();
        if (choice.action == wem::MergeNodeAction::Into) {
            const f32 side = ImGui::GetTextLineHeight();
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddCircleFilled(
                ImVec2(at.x + side * 0.35f, at.y + side * 0.6f), side * 0.22f,
                ImGui::ColorConvertFloat4ToU32(ui::ChromeInk(TierColour(choice.tier))));
            ImGui::Dummy(ImVec2(side * 0.7f, side));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T(TierKey(choice.tier)));
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1.0f);
            if (OurNodeCombo("##into", session, choice.into, Rigged(node.kind), "merge.objects.into.none")) {
                choice.tier = edit::NodeMatch::Manual;
                choice.byDefault = false;
                Touched(ws);
            }
        } else if (choice.action == wem::MergeNodeAction::Add) {
            ImGui::SetNextItemWidth(-1.0f);
            if (OurNodeCombo("##parent", session, choice.parent, false, "merge.objects.parent.own")) {
                choice.byDefault = false;
                Touched(ws);
            }
            Tip("merge.objects.parent.tip");
        }

        // Motion, for a bone or helper that becomes ours.
        ImGui::TableNextColumn();
        if (choice.action == wem::MergeNodeAction::Into && Rigged(node.kind)) {
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##motion", T(MotionKey(choice.motion)))) {
                for (const edit::MergeMotion motion :
                     {edit::MergeMotion::Transfer, edit::MergeMotion::Pair, edit::MergeMotion::None}) {
                    if (ImGui::Selectable(T(MotionKey(motion)), choice.motion == motion) && choice.motion != motion) {
                        choice.motion = motion;
                        choice.byDefault = false;
                        Touched(ws);
                    }
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s", T(motion == edit::MergeMotion::Transfer ? "merge.objects.motion.transfer.tip"
                                                  : motion == edit::MergeMotion::Pair   ? "merge.objects.motion.pair.tip"
                                                                                        : "merge.objects.motion.none.tip"));
                }
                ImGui::EndCombo();
            }
        }
        ImGui::TableNextColumn();
        ImGui::PopID();
    }

    if (open) {
        if (hasMeshes)
            for (const u32 m : meshesOf_[row.index])
                BuildObjectRow(session, ws, ObjectRow{true, m}, depth + 1);
        for (const u32 child : tree.children(row.index))
            BuildObjectRow(session, ws, ObjectRow{false, child}, listed ? depth + 1 : depth);
        if (listed && branch)
            ImGui::TreePop();
    }
}

void SceneMergeWindow::BuildObjectBulk(edit::EditSession& session, WorkshopState& ws) {
    edit::MergePlan& plan = ws.mergeOptions.plan;
    const wem::Model& their = ws.mergeOptions.donor.document->models[ws.mergeOptions.donor.model];
    const f32 dpi = ImGuiDpiScale();
    char line[96];
    std::snprintf(line, sizeof(line), T("merge.objects.selected"), static_cast<u32>(picks_.rows.size()));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(line);
    ImGui::SameLine();
    ImGui::BeginDisabled(picks_.rows.empty());
    const auto each = [&](auto&& apply) {
        for (const ObjectRow& row : picks_.rows)
            apply(row);
        Touched(ws);
    };
    ImGui::SetNextItemWidth(110.0f * dpi);
    if (ImGui::BeginCombo("##bulkaction", T("merge.objects.col.action"))) {
        if (ImGui::Selectable(T("merge.objects.action.add")))
            each([&](const ObjectRow& row) {
                if (row.mesh && row.index < plan.meshes.size())
                    plan.meshes[row.index] = {true, false};
                else if (!row.mesh && row.index < plan.nodes.size()) {
                    plan.nodes[row.index].action = wem::MergeNodeAction::Add;
                    plan.nodes[row.index].byDefault = false;
                }
            });
        if (ImGui::Selectable(T("merge.objects.action.skip")))
            each([&](const ObjectRow& row) {
                if (row.mesh && row.index < plan.meshes.size())
                    plan.meshes[row.index] = {false, false};
                else if (!row.mesh && row.index < plan.nodes.size()) {
                    plan.nodes[row.index].action = wem::MergeNodeAction::Skip;
                    plan.nodes[row.index].byDefault = false;
                }
            });
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    std::string parent;
    ImGui::SetNextItemWidth(160.0f * dpi);
    if (OurNodeCombo("##bulkparent", session, parent, false, "merge.objects.col.parent"))
        each([&](const ObjectRow& row) {
            if (!row.mesh && row.index < plan.nodes.size() && plan.nodes[row.index].action == wem::MergeNodeAction::Add) {
                plan.nodes[row.index].parent = parent;
                plan.nodes[row.index].byDefault = false;
            }
        });
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f * dpi);
    if (ImGui::BeginCombo("##bulkmotion", T("merge.objects.col.motion"))) {
        for (const edit::MergeMotion motion : {edit::MergeMotion::Transfer, edit::MergeMotion::Pair, edit::MergeMotion::None})
            if (ImGui::Selectable(T(MotionKey(motion))))
                each([&](const ObjectRow& row) {
                    if (!row.mesh && row.index < plan.nodes.size()) {
                        plan.nodes[row.index].motion = motion;
                        plan.nodes[row.index].byDefault = false;
                    }
                });
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    // Every bone or helper nothing brought rides or hangs from, out.
    if (ImGui::Button(T("merge.objects.skip_unused"))) {
        plan.skipUnused = true;
        const edit::MergePlan kept = plan;
        plan = edit::DefaultMergePlan(session.Document(), session.ModelIndex(), ws.mergeOptions.donor, plan.intent,
                                      &kept);
        Touched(ws);
    }
    Tip("merge.objects.skip_unused.tip");
    ImGui::SameLine();
    if (ImGui::Button(T("merge.objects.transfer_settings")))
        ImGui::OpenPopup("##transfer");
    Tip("merge.objects.transfer_settings.tip");
    if (ImGui::BeginPopup("##transfer")) {
        edit::AnimTransferOptions& transfer = plan.transfer;
        bool changed = false;
        changed |= ImGui::Checkbox(T("workshop.root_motion"), &transfer.rootMotion);
        changed |= ImGui::Checkbox(T("workshop.match_bind"), &transfer.matchBind);
        changed |= ImGui::Checkbox(T("workshop.from_stand"), &transfer.fromStand);
        changed |= ImGui::Checkbox(T("workshop.scale_keys"), &transfer.scale);
        int fps = static_cast<int>(transfer.fps);
        ImGui::SetNextItemWidth(120.0f * dpi);
        if (ImGui::InputInt(T("workshop.option.fps"), &fps)) {
            transfer.fps = static_cast<u32>(std::clamp(fps, 5, 120));
            changed = true;
        }
        ImGui::SetNextItemWidth(120.0f * dpi);
        changed |= ImGui::DragFloat(T("workshop.option.reduce"), &transfer.reduceDegrees, 0.01f, 0.0f, 5.0f, "%.2f");
        if (changed)
            Touched(ws);
        ImGui::EndPopup();
    }
    (void)their;
}

} // namespace whiteout::flakes

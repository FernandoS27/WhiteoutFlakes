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
#include "ui/pick_lists.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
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

/// Whether a node of @p kind can become one of ours.
bool CanGoInto(wem::NodeKind kind) {
    return Rigged(kind) || kind == wem::NodeKind::Attachment || kind == wem::NodeKind::Event;
}

bool Changed(const edit::MergeNodeChoice& choice) {
    return !choice.byDefault;
}

using ObjectRow = SceneMergeWindow::ObjectRow;

/// The node of ours @p row hangs from, for a node the merge adds.
void SetParent(edit::MergePlan& plan, const ObjectRow& row, const std::string& parent) {
    if (row.mesh || row.index >= plan.nodes.size() || plan.nodes[row.index].action != wem::MergeNodeAction::Add)
        return;
    plan.nodes[row.index].parent = parent;
    plan.nodes[row.index].byDefault = false;
}

/// What @p row's keys become, for a bone or helper that goes into one of ours.
void SetMotion(edit::MergePlan& plan, const wem::NodeTree& tree, const ObjectRow& row, edit::MergeMotion motion) {
    if (row.mesh || row.index >= plan.nodes.size() || !Rigged(tree.nodes[row.index].kind) ||
        plan.nodes[row.index].action != wem::MergeNodeAction::Into)
        return;
    plan.nodes[row.index].motion = motion;
    plan.nodes[row.index].byDefault = false;
}

/// Whether @p node is one of @p under's parents.
bool Above(const wem::NodeTree& tree, u32 node, u32 under) {
    for (u32 at = under, steps = 0; at < tree.size() && steps < tree.size(); at = tree.nodes[at].parent, ++steps)
        if (tree.nodes[at].parent == node)
            return true;
    return false;
}

/// How far a row at @p depth sets its children in: less the deeper they are, so
/// a finger's name is still read in the column.
f32 RowIndent(u32 depth) {
    const f32 step = ImGui::GetFontSize() * 0.8f;
    return depth < 6 ? step : depth < 14 ? step * 0.35f : 0.0f;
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
    if (ui::SearchCombo combo(id, shown, ours.nodes.size(), ImGuiComboFlags_HeightLarge); combo) {
        const std::string was = name;
        if (combo.Row(T(none), was.empty()))
            name.clear();
        for (u32 n = 0; n < ours.nodes.size(); ++n) {
            const wem::Node& node = ours.nodes.nodes[n];
            if (node.removed || (rigged && !Rigged(node.kind)))
                continue;
            ImGui::PushID(static_cast<int>(n));
            if (combo.Row(node.name.c_str(), node.name == was))
                name = node.name;
            ImGui::PopID();
        }
        changed = name != was;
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

    runRows_.swap(shownRows_);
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

template <class Apply>
void SceneMergeWindow::ChangeRows(WorkshopState& ws, const ObjectRow& row, Apply&& apply) {
    if (!picks_.rows.count(row))
        apply(row);
    else
        for (const ObjectRow& at : runRows_)
            if (picks_.rows.count(at))
                apply(at);
    Touched(ws);
}

bool SceneMergeWindow::SetAction(const edit::EditSession& session, WorkshopState& ws, const ObjectRow& row,
                                 wem::MergeNodeAction action, bool asHelper) {
    edit::MergePlan& plan = ws.mergeOptions.plan;
    if (row.mesh) {
        if (row.index >= plan.meshes.size() || action == wem::MergeNodeAction::Into)
            return false;
        plan.meshes[row.index] = {action == wem::MergeNodeAction::Add, false};
        return true;
    }
    const wem::NodeTree& tree = ws.mergeOptions.donor.document->models[ws.mergeOptions.donor.model].nodes;
    if (row.index >= plan.nodes.size() || row.index >= tree.size())
        return false;
    const wem::Node& node = tree.nodes[row.index];
    if (action == wem::MergeNodeAction::Into && !CanGoInto(node.kind))
        return false;
    edit::MergeNodeChoice& choice = plan.nodes[row.index];
    choice.action = action;
    choice.asHelper = asHelper && node.kind == wem::NodeKind::Camera;
    choice.byDefault = false;
    // Into the one of ours by its name, when there is one.
    if (action == wem::MergeNodeAction::Into && choice.into.empty() &&
        edit::OurNodeNamed(session.Document().models[session.ModelIndex()], node.name) != wem::kInvalidNode)
        choice.into = node.name;
    return true;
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
        const std::string name = ui::MeshLabel(their, row.index);
        if (!filter_.text.empty() && !Holds(name, filter_.text))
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
        if (ui::PickRow(name.c_str(), picked)) {
            const ImGuiIO& io = ImGui::GetIO();
            anchor_ = edit::ListClick(picks_, anchor_, row, io.KeyCtrl, io.KeyShift, runRows_);
        }
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-1.0f);
        int bring = choice.bring ? 0 : 1;
        const char* items[] = {T("merge.objects.action.add"), T("merge.objects.action.skip")};
        if (ImGui::Combo("##bring", &bring, items, 2))
            ChangeRows(ws, row, [&](const ObjectRow& at) {
                SetAction(session, ws, at, bring == 0 ? wem::MergeNodeAction::Add : wem::MergeNodeAction::Skip, false);
            });
        ImGui::TableNextColumn();
        ImGui::TableNextColumn();
        ImGui::TableNextColumn();
        // The material its first section draws with: its own, or one of ours.
        const u32 slot = mesh.sections.empty() ? wem::kInvalidIndex : mesh.sections.front().materialSlot;
        if (slot < plan.slots.size() && choice.bring) {
            const wem::Model& ours = session.Document().models[session.ModelIndex()];
            const std::string into = plan.slots[slot].into;
            const auto draw = [&](const std::string& name) {
                ChangeRows(ws, row, [&](const ObjectRow& at) {
                    if (!at.mesh || at.index >= their.meshes.size() || their.meshes[at.index].sections.empty())
                        return;
                    const u32 its = their.meshes[at.index].sections.front().materialSlot;
                    if (its < plan.slots.size()) {
                        plan.slots[its].into = name;
                        plan.slots[its].byDefault = false;
                    }
                });
            };
            ImGui::SetNextItemWidth(-1.0f);
            if (ui::SearchCombo combo("##slot", into.empty() ? T("merge.objects.material.own") : into.c_str(),
                                      ours.materialSlots.size());
                combo) {
                if (combo.Row(T("merge.objects.material.own"), into.empty()))
                    draw({});
                for (const std::string& name : ours.materialSlots)
                    if (combo.Row(name.c_str(), name == into))
                        draw(name);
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
        const f32 right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        ImGuiTreeNodeFlags flags =
            ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen;
        if (!branch)
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        if (picks_.rows.count(row))
            flags |= ImGuiTreeNodeFlags_Selected;
        // The way down to a row a warning led to is open.
        if (reveal_ && !picks_.primary.mesh && Above(tree, row.index, picks_.primary.index))
            ImGui::SetNextItemOpen(true);
        ui::PushPickedRows();
        ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, RowIndent(depth));
        open = ImGui::TreeNodeEx("##node", flags);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        if (reveal_ && row == picks_.primary) {
            ImGui::SetScrollHereY(0.5f);
            reveal_ = false;
        }
        const bool hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
            const ImGuiIO& io = ImGui::GetIO();
            anchor_ = edit::ListClick(picks_, anchor_, row, io.KeyCtrl, io.KeyShift, runRows_);
        }
        ImGui::SameLine();
        const bool context = filtered_[row.index] == edit::FilterRow::Context;
        ui::NodeRowLabel(node.kind, edit::NodeKindColorRgba(node), edit::RowName(node),
                         context ? std::string_view() : std::string_view(filter_.text), context);
        // A name the column cuts, whole.
        if (hovered && ImGui::GetItemRectMax().x > right)
            ui::Tooltip(std::string(edit::RowName(node)).c_str());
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
                if (ImGui::Selectable(T(key), current) && !current)
                    ChangeRows(ws, row, [&](const ObjectRow& at) { SetAction(session, ws, at, action, asHelper); });
            };
            if (node.kind == wem::NodeKind::Camera) {
                offer("merge.objects.action.skip", wem::MergeNodeAction::Skip, false);
                offer("merge.objects.action.add", wem::MergeNodeAction::Add, false);
                offer("merge.objects.action.as_helper", wem::MergeNodeAction::Add, true);
            } else {
                offer("merge.objects.action.add", wem::MergeNodeAction::Add, false);
                if (CanGoInto(node.kind))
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
            if (std::string into = choice.into;
                OurNodeCombo("##into", session, into, Rigged(node.kind), "merge.objects.into.none"))
                ChangeRows(ws, row, [&](const ObjectRow& at) {
                    // A bone goes into a bone, an attachment into an attachment.
                    if (at.mesh || at.index >= plan.nodes.size() ||
                        plan.nodes[at.index].action != wem::MergeNodeAction::Into ||
                        Rigged(tree.nodes[at.index].kind) != Rigged(node.kind))
                        return;
                    plan.nodes[at.index].into = into;
                    plan.nodes[at.index].tier = edit::NodeMatch::Manual;
                    plan.nodes[at.index].byDefault = false;
                });
        } else if (choice.action == wem::MergeNodeAction::Add) {
            ImGui::SetNextItemWidth(-1.0f);
            if (std::string parent = choice.parent;
                OurNodeCombo("##parent", session, parent, false, "merge.objects.parent.own"))
                ChangeRows(ws, row, [&](const ObjectRow& at) { SetParent(plan, at, parent); });
            Tip("merge.objects.parent.tip");
        }

        // Motion, for a bone or helper that becomes ours.
        ImGui::TableNextColumn();
        if (choice.action == wem::MergeNodeAction::Into && Rigged(node.kind)) {
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##motion", T(MotionKey(choice.motion)))) {
                for (const edit::MergeMotion motion :
                     {edit::MergeMotion::Transfer, edit::MergeMotion::Pair, edit::MergeMotion::None}) {
                    if (ImGui::Selectable(T(MotionKey(motion)), choice.motion == motion) && choice.motion != motion)
                        ChangeRows(ws, row, [&](const ObjectRow& at) { SetMotion(plan, tree, at, motion); });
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
        if (listed && branch) {
            ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, RowIndent(depth));
            ImGui::TreePop();
            ImGui::PopStyleVar();
        }
    }
}

void SceneMergeWindow::BuildObjectBulk(edit::EditSession& session, WorkshopState& ws) {
    edit::MergePlan& plan = ws.mergeOptions.plan;
    const wem::Model& their = ws.mergeOptions.donor.document->models[ws.mergeOptions.donor.model];
    const f32 dpi = ImGuiDpiScale();
    // What is picked and on screen: a row the filter or *Changed only* hides is
    // not changed unseen.
    std::vector<ObjectRow> reach;
    for (const ObjectRow& row : shownRows_)
        if (picks_.rows.count(row) != 0)
            reach.push_back(row);
    char line[96];
    std::snprintf(line, sizeof(line), T("merge.objects.selected"), static_cast<u32>(reach.size()));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(line);
    if (reach.size() < picks_.rows.size() && ImGui::IsItemHovered()) {
        std::snprintf(line, sizeof(line), T("merge.objects.hidden"),
                      static_cast<u32>(picks_.rows.size() - reach.size()));
        ui::Tooltip(line);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(reach.empty());
    const auto each = [&](auto&& apply) {
        for (const ObjectRow& row : reach)
            apply(row);
        Touched(ws);
    };
    ImGui::SetNextItemWidth(110.0f * dpi);
    if (ImGui::BeginCombo("##bulkaction", T("merge.objects.col.action"))) {
        const auto offer = [&](const char* key, wem::MergeNodeAction action, const char* tip) {
            if (ImGui::Selectable(T(key)))
                each([&](const ObjectRow& row) { SetAction(session, ws, row, action, false); });
            if (tip)
                Tip(tip);
        };
        offer("merge.objects.action.add", wem::MergeNodeAction::Add, nullptr);
        offer("merge.objects.action.into", wem::MergeNodeAction::Into, "merge.objects.bulk.into.tip");
        offer("merge.objects.action.skip", wem::MergeNodeAction::Skip, nullptr);
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    std::string parent;
    ImGui::SetNextItemWidth(160.0f * dpi);
    if (OurNodeCombo("##bulkparent", session, parent, false, "merge.objects.col.parent"))
        each([&](const ObjectRow& row) { SetParent(plan, row, parent); });
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f * dpi);
    if (ImGui::BeginCombo("##bulkmotion", T("merge.objects.col.motion"))) {
        for (const edit::MergeMotion motion : {edit::MergeMotion::Transfer, edit::MergeMotion::Pair, edit::MergeMotion::None})
            if (ImGui::Selectable(T(MotionKey(motion))))
                each([&](const ObjectRow& row) { SetMotion(plan, their.nodes, row, motion); });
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
}

} // namespace whiteout::flakes

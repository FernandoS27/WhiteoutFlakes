// The Nodes panel's Groups tab (node_panel.h): the model's node groups, as 3ds
// Max groups objects (EDIT_MODE_NODE_GROUPS_DESIGN.md). A group is made from
// the selection and named; each is then hidden, frozen and seen through as one,
// by its members' view state. Making, renaming and ungrouping one are edits.

#include "ui/services/node_panel.h"

#include "edit/edit_session.h"
#include "edit/node_commands.h"
#include "edit/node_group_edits.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/widgets.h"

#include <imgui.h>
// The mixed state of a checkbox: ImGuiItemFlags_MixedValue lives here.
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <cfloat>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

using form_kit::Id;
using form_kit::T;
using form_kit::Tip;

/// A box over a group's members: ticked when the set holds every one, mixed
/// when it holds some. True when clicked, with @p on what the click asks for.
bool ShareBox(const char* id, edit::GroupShare share, bool& on) {
    on = share == edit::GroupShare::All;
    ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, share == edit::GroupShare::Some);
    const bool clicked = ImGui::Checkbox(id, &on);
    ImGui::PopItemFlag();
    return clicked;
}

} // namespace

void NodeInspector::BuildGroupsTab(edit::EditSession& session, wem::NodeTree& tree) {
    const std::vector<u32> picked = session.Selection().Nodes();
    bool grouped = false;
    for (const u32 node : picked)
        grouped |= edit::NodeGroupOf(tree, node) != wem::kInvalidIndex;

    // A new group: the selection, named as typed or the next "GroupNNN".
    const std::string next = edit::UniqueGroupName(tree);
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##name", next.c_str(), &groupName_);
    ImGui::BeginDisabled(picked.empty());
    if (ImGui::Button(Id("edit.node_group.make").c_str())) {
        session.Commit(edit::MakeGroup(tree, picked, groupName_));
        groupName_.clear();
    }
    Tip("edit.node_group.make.tip");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::CalcTextSize(T("edit.node_group.attach")).x + ImGui::GetFrameHeight() * 2.0f);
    ImGui::BeginDisabled(tree.groups.empty());
    if (ImGui::BeginCombo("##attach", T("edit.node_group.attach"))) {
        for (u32 group = 0; group < tree.groups.size(); ++group) {
            ImGui::PushID(static_cast<i32>(group));
            if (ImGui::Selectable(tree.groups[group].name.c_str()))
                session.Commit(edit::AttachToGroup(tree, picked, group));
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    Tip("edit.node_group.attach.tip");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!grouped);
    if (ImGui::Button(Id("edit.node_group.detach").c_str()))
        session.Commit(edit::DetachFromGroup(tree, picked));
    ImGui::EndDisabled();
    Tip("edit.node_group.detach.tip");

    ImGui::SeparatorText(T("edit.node_group.list"));
    if (tree.groups.empty()) {
        form_kit::Note("edit.node_group.none");
        return;
    }
    std::vector<std::vector<u32>> members(tree.groups.size());
    for (u32 node = 0; node < tree.size(); ++node)
        if (const u32 group = tree.nodes[node].group; group < members.size())
            members[group].push_back(node);

    edit::NodeViewOptions& view = session.View();
    edit::NodeSelection& selection = session.Selection();
    // Taken after the table: either changes the list it walks.
    u32 ungroup = wem::kInvalidIndex;
    u32 rename = wem::kInvalidIndex;
    std::string renamed;
    if (ImGui::BeginTable("##groups", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn(T("edit.node_group.name"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(T("edit.node.hidden"));
        ImGui::TableSetupColumn(T("edit.node.frozen"));
        ImGui::TableSetupColumn(T("edit.node.see_through"));
        ImGui::TableHeadersRow();
        for (u32 group = 0; group < tree.groups.size(); ++group) {
            const std::vector<u32>& in = members[group];
            ImGui::PushID(static_cast<i32>(group));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (renameGroup_ == group) {
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (std::exchange(renameFocus_, false))
                    ImGui::SetKeyboardFocusHere();
                // Enter or a click away keeps the name, as a list's rename does;
                // Escape puts the old one back, which renames nothing.
                const bool entered = ImGui::InputText("##rename", &renameBuffer_,
                                                      ImGuiInputTextFlags_EnterReturnsTrue |
                                                          ImGuiInputTextFlags_AutoSelectAll);
                if (entered || ImGui::IsItemDeactivatedAfterEdit()) {
                    rename = group;
                    renamed = renameBuffer_;
                }
                if (ImGui::IsItemDeactivated())
                    renameGroup_ = wem::kInvalidIndex;
            } else {
                char label[256];
                std::snprintf(label, sizeof(label), "%s (%zu)###row", tree.groups[group].name.c_str(), in.size());
                const bool all = !in.empty() && edit::ShareOf(selection, in) == edit::GroupShare::All;
                if (ui::PickRow(label, all))
                    edit::SelectGroup(tree, view, group, selection);
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    renameGroup_ = group;
                    renameBuffer_ = tree.groups[group].name;
                    renameFocus_ = true;
                }
                Tip("edit.node_group.row.tip");
                if (ImGui::BeginPopupContextItem("##menu")) {
                    if (ImGui::MenuItem(T("edit.node_group.select")))
                        edit::SelectGroup(tree, view, group, selection);
                    if (ImGui::MenuItem(T("edit.node_group.rename"))) {
                        renameGroup_ = group;
                        renameBuffer_ = tree.groups[group].name;
                        renameFocus_ = true;
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem(T("edit.node_group.ungroup")))
                        ungroup = group;
                    ImGui::EndPopup();
                }
            }
            // The group's three switches: what each node's own boxes set, over
            // every member at once.
            bool on = false;
            ImGui::TableNextColumn();
            if (ShareBox("##hidden", edit::ShareOf(view.hidden, in), on))
                edit::SetGroupHidden(tree, group, on, view, selection);
            Tip("edit.node_group.hide.tip");
            ImGui::TableNextColumn();
            if (ShareBox("##frozen", edit::ShareOf(view.frozen, in), on))
                edit::SetGroupFrozen(tree, group, on, view, selection);
            Tip("edit.node_group.freeze.tip");
            ImGui::TableNextColumn();
            if (ShareBox("##seethrough", edit::ShareOf(view.seeThrough, in), on))
                edit::SetGroupSeeThrough(tree, group, on, view);
            Tip("edit.node_group.see_through.tip");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (rename != wem::kInvalidIndex) {
        session.Commit(edit::RenameGroup(tree, rename, renamed));
        renameGroup_ = wem::kInvalidIndex;
    }
    if (ungroup != wem::kInvalidIndex) {
        session.Commit(edit::Ungroup(tree, ungroup));
        renameGroup_ = wem::kInvalidIndex;
    }
}

} // namespace whiteout::flakes

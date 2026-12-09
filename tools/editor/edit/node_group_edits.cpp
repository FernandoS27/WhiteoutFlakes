#include "edit/node_group_edits.h"

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes::edit {

namespace {

void Write(wem::NodeTree& tree, const NodeGroupState& state) {
    tree.groups = state.groups;
    for (usize n = 0; n < tree.nodes.size() && n < state.members.size(); ++n)
        tree.nodes[n].group = state.members[n];
}

bool Same(const NodeGroupState& a, const NodeGroupState& b) {
    return a.members == b.members && a.groups.size() == b.groups.size() &&
           std::equal(a.groups.begin(), a.groups.end(), b.groups.begin(),
                      [](const wem::NodeGroup& x, const wem::NodeGroup& y) { return x.name == y.name; });
}

bool Taken(const wem::NodeTree& tree, std::string_view name, u32 except = wem::kInvalidIndex) {
    for (u32 g = 0; g < tree.groups.size(); ++g)
        if (g != except && tree.groups[g].name == name)
            return true;
    return false;
}

std::string Unique(const wem::NodeTree& tree, std::string_view name, u32 except) {
    if (!name.empty() && !Taken(tree, name, except))
        return std::string(name);
    // A taken name's own number is the one counted on, as 3ds Max counts:
    // "Group001" taken is "Group002", not "Group001001".
    std::string base = name.empty() ? std::string("Group") : std::string(name);
    const usize digits = base.find_last_not_of("0123456789");
    if (digits != std::string::npos)
        base.erase(digits + 1);
    for (u32 n = 1;; ++n) {
        char number[16];
        std::snprintf(number, sizeof(number), "%03u", n);
        std::string candidate = base + number;
        if (!Taken(tree, candidate, except))
            return candidate;
    }
}

} // namespace

void Undo(wem::NodeTree& tree, const NodeGroupEdit& edit) {
    Write(tree, edit.before);
}

void Redo(wem::NodeTree& tree, const NodeGroupEdit& edit) {
    Write(tree, edit.after);
}

void Undo(wem::Document& document, const NodeGroupEdit& edit, u32 model) {
    if (model < document.models.size())
        Undo(document.models[model].nodes, edit);
}

void Redo(wem::Document& document, const NodeGroupEdit& edit, u32 model) {
    if (model < document.models.size())
        Redo(document.models[model].nodes, edit);
}

NodeGroupState CaptureGroups(const wem::NodeTree& tree) {
    NodeGroupState state;
    state.groups = tree.groups;
    state.members.reserve(tree.size());
    for (const wem::Node& node : tree.nodes)
        state.members.push_back(node.group);
    return state;
}

NodeGroupEdit FinishGroups(const wem::NodeTree& tree, NodeGroupState before) {
    NodeGroupEdit edit;
    edit.before = std::move(before);
    edit.after = CaptureGroups(tree);
    edit.changed = !Same(edit.before, edit.after);
    return edit;
}

u32 NodeGroupOf(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return wem::kInvalidIndex;
    const u32 group = tree.nodes[node].group;
    return group < tree.groups.size() ? group : wem::kInvalidIndex;
}

std::vector<u32> GroupMembers(const wem::NodeTree& tree, u32 group) {
    std::vector<u32> members;
    if (group >= tree.groups.size())
        return members;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].group == group)
            members.push_back(n);
    return members;
}

u32 FindGroup(const wem::NodeTree& tree, std::string_view name) {
    for (u32 g = 0; g < tree.groups.size(); ++g)
        if (tree.groups[g].name == name)
            return g;
    return wem::kInvalidIndex;
}

std::string UniqueGroupName(const wem::NodeTree& tree, std::string_view name) {
    return Unique(tree, name, wem::kInvalidIndex);
}

NodeGroupEdit MakeGroup(wem::NodeTree& tree, std::span<const u32> nodes, std::string_view name, u32* made) {
    NodeGroupState before = CaptureGroups(tree);
    const bool any = std::any_of(nodes.begin(), nodes.end(), [&](u32 n) { return n < tree.size(); });
    if (!any)
        return FinishGroups(tree, std::move(before));
    const u32 group = static_cast<u32>(tree.groups.size());
    tree.groups.push_back({Unique(tree, name, wem::kInvalidIndex)});
    for (const u32 n : nodes)
        if (n < tree.size())
            tree.nodes[n].group = group;
    if (made)
        *made = group;
    return FinishGroups(tree, std::move(before));
}

NodeGroupEdit Ungroup(wem::NodeTree& tree, u32 group) {
    NodeGroupState before = CaptureGroups(tree);
    if (group >= tree.groups.size())
        return FinishGroups(tree, std::move(before));
    tree.groups.erase(tree.groups.begin() + group);
    for (wem::Node& node : tree.nodes) {
        if (node.group == group)
            node.group = wem::kInvalidIndex;
        else if (node.group > group && node.group != wem::kInvalidIndex)
            --node.group;
    }
    return FinishGroups(tree, std::move(before));
}

NodeGroupEdit RenameGroup(wem::NodeTree& tree, u32 group, std::string_view name) {
    NodeGroupState before = CaptureGroups(tree);
    if (group < tree.groups.size() && !name.empty() && tree.groups[group].name != name)
        tree.groups[group].name = Unique(tree, name, group);
    return FinishGroups(tree, std::move(before));
}

NodeGroupEdit AttachToGroup(wem::NodeTree& tree, std::span<const u32> nodes, u32 group) {
    NodeGroupState before = CaptureGroups(tree);
    if (group < tree.groups.size())
        for (const u32 n : nodes)
            if (n < tree.size())
                tree.nodes[n].group = group;
    return FinishGroups(tree, std::move(before));
}

NodeGroupEdit DetachFromGroup(wem::NodeTree& tree, std::span<const u32> nodes) {
    NodeGroupState before = CaptureGroups(tree);
    for (const u32 n : nodes)
        if (n < tree.size())
            tree.nodes[n].group = wem::kInvalidIndex;
    return FinishGroups(tree, std::move(before));
}

} // namespace whiteout::flakes::edit

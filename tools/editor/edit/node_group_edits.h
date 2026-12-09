#pragma once

// ============================================================================
// Node groups (EDIT_MODE_NODE_GROUPS_DESIGN.md): named sets of nodes, as 3ds
// Max groups objects, which the view hides, freezes and shows see-through
// together.
//
// Which group a node is in is document data (`Node::group`, `NodeTree::groups`),
// saved in the .wem and written to no game's file. What a group SHOWS is its
// members' view state (node_commands.h), as Max's Hide on a group hides its
// members. The undo step keeps the whole state either side: a name per group
// and a number per node. Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// A tree's groups and every node's membership, at one moment.
struct NodeGroupState {
    std::vector<wem::NodeGroup> groups;
    std::vector<u32> members; ///< Per node, its `Node::group`.
};

/// The journal's entry. Nothing drawn reads it (`ReadsNothing`).
struct NodeGroupEdit {
    NodeGroupState before;
    NodeGroupState after;
    /// Set by `FinishGroups`, which compares; nothing else can.
    bool changed = false;

    bool empty() const {
        return !changed;
    }
};

void Undo(wem::NodeTree& tree, const NodeGroupEdit& edit);
void Redo(wem::NodeTree& tree, const NodeGroupEdit& edit);
void Undo(wem::Document& document, const NodeGroupEdit& edit, u32 model);
void Redo(wem::Document& document, const NodeGroupEdit& edit, u32 model);

NodeGroupState CaptureGroups(const wem::NodeTree& tree);
/// The edit from @p before to what @p tree holds now.
NodeGroupEdit FinishGroups(const wem::NodeTree& tree, NodeGroupState before);

// ---- Reading -----------------------------------------------------------------

/// @p node's group, or `kInvalidIndex`: also for an index a tree copied
/// without its groups left behind.
u32 NodeGroupOf(const wem::NodeTree& tree, u32 node);
/// @p group's members, ascending.
std::vector<u32> GroupMembers(const wem::NodeTree& tree, u32 group);
/// The group named @p name, or `kInvalidIndex`.
u32 FindGroup(const wem::NodeTree& tree, std::string_view name);
/// @p name where no group holds it; else its stem ("Group" when empty, its own
/// number off) numbered from 001: "Group001", "Group002", as 3ds Max numbers.
std::string UniqueGroupName(const wem::NodeTree& tree, std::string_view name = {});

// ---- The changes -------------------------------------------------------------
//
// Each returns its entry, empty when nothing changed. A node is in one group
// at most: grouping or attaching one takes it out of the group it was in.
// A group stays until it is ungrouped, members or none.

/// Group @p nodes as @p name (made unique; the next "GroupNNN" when empty).
/// @p made receives the new group's index. Nothing for no nodes.
NodeGroupEdit MakeGroup(wem::NodeTree& tree, std::span<const u32> nodes, std::string_view name = {},
                        u32* made = nullptr);
/// Takes @p group away; its members join none, and the groups after it move
/// down one.
NodeGroupEdit Ungroup(wem::NodeTree& tree, u32 group);
/// @p name made unique among the others; an empty one is refused.
NodeGroupEdit RenameGroup(wem::NodeTree& tree, u32 group, std::string_view name);
NodeGroupEdit AttachToGroup(wem::NodeTree& tree, std::span<const u32> nodes, u32 group);
/// @p nodes out of whatever group they are in.
NodeGroupEdit DetachFromGroup(wem::NodeTree& tree, std::span<const u32> nodes);

} // namespace whiteout::flakes::edit

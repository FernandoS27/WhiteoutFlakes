#pragma once

// ============================================================================
// What a node command does, with no ImGui, no session and no renderer
// (EDIT_MODE_WHEEL_PLAN.md §5): the kind filter, what "selectable" means, the
// five ways of making a selection, and the view's hidden and frozen sets.
//
// One layer, four callers — the wheel, the ribbon's Selection group, the
// viewport menu's Nodes group and the keys — so they cannot disagree about what
// "All" means once a node can be hidden or frozen (C5). Each function takes a
// `NodeTree`, a `NodeViewOptions` and a `NodeSelection` and nothing else, which
// is what lets node_commands_test drive every one of them without a device.
//
// Hidden and frozen are VIEW state, not edits (§3): they are not journalled,
// not saved and not exported. Nothing here touches the document.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/node_view.h"
#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::edit {

/// The Display group's eight filters, which are also the rows Select by Kind
/// and Show ▸ offer. One per `NodeViewOptions` toggle rather than one per
/// `NodeKind`: an emitter is seven kinds and one row.
enum class NodeKindGroup : u8 {
    Bones,
    Helpers,
    Attachments,
    Lights,
    Cameras,
    Emitters,
    Events,
    Collision,
    Count,
};

NodeKindGroup GroupOf(wem::NodeKind kind);

/// The view's toggle for @p group — the one place a filter is read or written,
/// so the menu, the wheel and the predicate below cannot drift apart.
bool GroupShown(const NodeViewOptions& view, NodeKindGroup group);
void SetGroupShown(NodeViewOptions& view, NodeKindGroup group, bool shown);

/// Whether the kind filter shows @p kind. What `point.visible` is built from.
bool KindVisible(const NodeViewOptions& view, wem::NodeKind kind);

/// §3.3: what a command may select — passes the kind filter, is not hidden and
/// is not frozen. Select All and Select Inverse run over this, which is what
/// makes freezing worth doing.
bool Selectable(const wem::NodeTree& tree, const NodeViewOptions& view, u32 node);

/// Every selectable node, ascending.
std::vector<u32> SelectableNodes(const wem::NodeTree& tree, const NodeViewOptions& view);

// ---- Making a selection -----------------------------------------------------

void SelectAll(const wem::NodeTree& tree, const NodeViewOptions& view, NodeSelection& selection);
void SelectNone(NodeSelection& selection);
/// Every selectable node that is not selected, and nothing that is.
void SelectInverse(const wem::NodeTree& tree, const NodeViewOptions& view,
                   NodeSelection& selection);
/// Add everything under each selected node. The primary stays where it was: the
/// gizmo should not jump to whichever leaf came last.
void SelectSubtree(const wem::NodeTree& tree, const NodeViewOptions& view,
                   NodeSelection& selection);
/// Replace the selection with every selectable node of @p group.
void SelectByKind(const wem::NodeTree& tree, const NodeViewOptions& view, NodeKindGroup group,
                  NodeSelection& selection);
/// What a Shift-click on @p clicked takes (EDIT_MODE_REFINEMENT_PLAN.md §7.2):
/// the nodes from the nearest selected one to it, through the parent they
/// share, @p clicked last. A tie goes to the primary. Those that are not
/// selectable are passed over. @p clicked alone with nothing selected, or
/// nothing it shares a root with.
std::vector<u32> NodeChain(const wem::NodeTree& tree, const NodeViewOptions& view, const NodeSelection& selection,
                           u32 clicked);
/// What a double-click on @p clicked takes: it, and all selectable under it.
std::vector<u32> NodeBranch(const wem::NodeTree& tree, const NodeViewOptions& view, u32 clicked);
/// §3.4: from each selected node walk UP while the step is unambiguous — the
/// node is its parent's only child. Stops at a parent that branches, at the
/// root, at one already selected and at one that is not selectable, so running
/// it twice changes nothing.
void ExpandChain(const wem::NodeTree& tree, const NodeViewOptions& view, NodeSelection& selection);

// ---- Walking the rig (EDIT_MODE_READABILITY_DESIGN.md §10.1) ---------------

/// One hop from the selection's primary, on the four arrow keys.
enum class WalkDirection : u8 {
    Parent,
    Child, ///< The first child, in tree order.
    PreviousSibling,
    NextSibling,
};

/// Move the selection one hop, or add that hop to it when @p extend.
///
/// A hop that lands on something `Selectable` refuses carries ON in the same
/// direction rather than stopping: a rig with its helpers turned off still
/// walks bone to bone, which is the whole reason the filter and this share a
/// predicate. Down walks the subtree in pre-order for the same reason — a
/// hidden first child is gone THROUGH, so its own children are still down.
///
/// Nothing happens with no primary, and nothing happens when the direction runs
/// out — up from a root, right from a last sibling. A key that emptied the
/// selection at the end of a chain is a key the user has to watch.
void PickWalk(const wem::NodeTree& tree, const NodeViewOptions& view, WalkDirection direction,
              bool extend, NodeSelection& selection);

// ---- The view's own sets ----------------------------------------------------
//
// Hide and Freeze CLEAR the selection (§3.5). Both Max and Maya do, it is what
// makes the wheel's flow work — hide, right-click, the empty ring offers Unhide
// All — and it removes the question of a gizmo standing on a node nobody can
// see or touch.

void HideSelected(NodeViewOptions& view, NodeSelection& selection);
/// Hide everything the selection does not name. The selection stays: it is what
/// the user is now alone with.
void IsolateSelected(const wem::NodeTree& tree, NodeViewOptions& view,
                     const NodeSelection& selection);
void UnhideAll(NodeViewOptions& view);
void FreezeSelected(NodeViewOptions& view, NodeSelection& selection);
void UnfreezeAll(NodeViewOptions& view);
/// See-through on for every selected node when any is not, else off for all.
/// The selection stays: a see-through node is still picked and moved.
void ToggleSeeThrough(NodeViewOptions& view, const NodeSelection& selection);
/// Whether every selected node is see-through; false for none.
bool SelectionSeeThrough(const NodeViewOptions& view, const NodeSelection& selection);
void ClearSeeThrough(NodeViewOptions& view);

// ---- A node group's display (EDIT_MODE_NODE_GROUPS_DESIGN.md) ----------------
//
// A group is shown, hidden, frozen and seen through as its members are: these
// write the members into the view's own sets, so it is all one view state
// with the rest, undone as the rest is and never saved.

/// How many of a group's members a view set holds.
enum class GroupShare : u8 { None, Some, All };
GroupShare ShareOf(const IndexSelection& set, const std::vector<u32>& members);
/// Hides or shows every member of @p group. Hiding them also takes them out of
/// the selection, as Hide does.
void SetGroupHidden(const wem::NodeTree& tree, u32 group, bool hidden, NodeViewOptions& view,
                    NodeSelection& selection);
void SetGroupFrozen(const wem::NodeTree& tree, u32 group, bool frozen, NodeViewOptions& view,
                    NodeSelection& selection);
void SetGroupSeeThrough(const wem::NodeTree& tree, u32 group, bool on, NodeViewOptions& view);
/// Replace the selection with @p group's selectable members.
void SelectGroup(const wem::NodeTree& tree, const NodeViewOptions& view, u32 group,
                 NodeSelection& selection);

// ---- How loudly the rig is drawn (EDIT_MODE_READABILITY_DESIGN.md §6) -------
//
// Three surfaces write these — the wheel's `Show ▸`, the viewport menu's
// `Nodes ▸` and two keys — and they are one-line writes, which is exactly why
// they are here: three copies of `view.depth = ...` is three places for the
// next rule to be added to twice and forgotten once.

void SetSkeletonDepth(NodeViewOptions& view, SkeletonDepth depth);
/// Occlude → Ghost → X-Ray → Occlude. What `X` does, and the order is the
/// amount of rig you see, so the key reads as a dial rather than a shuffle.
void CycleDepth(NodeViewOptions& view);
void SetNodeDetail(NodeViewOptions& view, NodeDetail detail);
/// Clamped to `kMaxHierarchyRadius`. `ComputeEmphasis` clamps again — this one
/// is so the MENU cannot show a number the picture does not honour.
void SetHierarchyRadius(NodeViewOptions& view, u32 hops);
void SetDimUnrelated(NodeViewOptions& view, bool dim);
void SetIsolateFocus(NodeViewOptions& view, bool isolate);

// ---- The posing aids (§10.2, §10.4, §10.5), which `Animate ▸` writes ----

void SetMotionTrail(NodeViewOptions& view, bool on);
/// Clamped to `kMaxGhostPoses`.
void SetGhostPoses(NodeViewOptions& view, u32 count);
/// Clamped to `kMaxGhostEvery`; 0 is at the keys.
void SetGhostEvery(NodeViewOptions& view, u32 steps);
void SetGhostStyle(NodeViewOptions& view, GhostStyle style);
void SetChannelPips(NodeViewOptions& view, bool on);
void SetKeyedRing(NodeViewOptions& view, bool on);

} // namespace whiteout::flakes::edit

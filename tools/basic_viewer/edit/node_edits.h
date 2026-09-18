#pragma once

// ============================================================================
// The one edit this phase makes: "set a node's rest transform", and its inverse.
//
// Device-free and UI-free — it takes a `wem::NodeTree` and returns the before
// and after values of every node it touched. That is what the journal stores
// (EDIT_MODE_DESIGN.md §3) and what the gates aim at (§15, G1).
//
// Two rules live here and nowhere else:
//
//  * §9.2 — a stored bind pose moves BY DELTA, per what its `PoseSchema` row
//    says it is. Never `conformPoses()`, which recomputes from the rest chain
//    and would replace a shipped `.m3` `IREF`'s shear with a shear-free
//    approximation of it. In the Warcraft III scope this writes nothing (a
//    `PivotRelative` tree stores no poses at all); it is implemented and gated
//    anyway, because the alternative is that whoever opens StarCraft II next
//    reaches for the wrong call and gets a model that renders.
//
//  * §9.3 — on a `PivotRelative` tree the exporter reads `Node::pivot`, not
//    `Node::local`, so a move re-derives the pivots of the whole moved subtree
//    from the composed chain. Writing only `local` would move the markers and
//    not the model.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/tree.h>

#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// Everything about one node that a rest edit can change. Enough to restore it
/// exactly, and small enough that a drag over a hundred bones is a few KB.
struct NodeRestState {
    u32 node = wem::kInvalidNode;
    Vector3f pivot{0, 0, 0};
    wem::Transform local;
    std::vector<wem::Transform> poses;
    std::vector<Matrix44f> poseMatrices;
};

/// The nodes one edit touched, before and after. `before` and `after` name the
/// same nodes in the same order, so undo and redo are one function each.
struct NodeRestEdit {
    std::vector<NodeRestState> before;
    std::vector<NodeRestState> after;

    bool empty() const {
        return before.empty();
    }
};

/// @p node's state as it stands.
NodeRestState CaptureNodeRest(const wem::NodeTree& tree, u32 node);

/// Every node in the subtrees of @p roots, once each, ascending.
///
/// What an edit to @p roots touches, and therefore what a drag snapshots before
/// its first write so the whole drag undoes as one step.
std::vector<u32> NodesTouchedBy(const wem::NodeTree& tree, const std::vector<u32>& roots);

/// @ref CaptureNodeRest over a set.
std::vector<NodeRestState> CaptureNodeRests(const wem::NodeTree& tree,
                                            const std::vector<u32>& nodes);

/// Write @p states back. The inverse of any edit, in either direction.
void RestoreNodeRest(wem::NodeTree& tree, const std::vector<NodeRestState>& states);

/// The effective parent transform `worldBind` composes @p node's local onto —
/// the parent's world with this node's `DontInherit*` bits already applied, and
/// the identity for a root or a `ModelSpace` node.
///
/// Public because the gizmo needs it to turn a world-space drag back into a
/// local, and because getting it wrong is invisible until a model uses an
/// inherit flag.
wem::Transform EffectiveParentBind(const wem::NodeTree& tree, u32 node);

/// Set @p node's rest `local` and move its subtree with it.
///
/// Returns an empty edit when nothing changed, so a drag that ended where it
/// started journals nothing.
NodeRestEdit SetNodeLocal(wem::NodeTree& tree, u32 node, const wem::Transform& local);

/// The same for several nodes at once — one journal entry for one drag.
///
/// @p nodes and @p locals are parallel. Nodes are applied in tree order and a
/// node whose ancestor is also in the list is skipped by the caller, not here:
/// this one applies exactly what it is given.
NodeRestEdit SetNodeLocals(wem::NodeTree& tree, const std::vector<u32>& nodes,
                           const std::vector<wem::Transform>& locals);

/// Re-derive `Node::pivot` from the composed rest chain. What makes `toMdx`
/// write what the overlay drew (§9.3).
///
/// A no-op on an `ExplicitBind` tree, whose `pivot` is zero by construction.
void ConformPivots(wem::NodeTree& tree);

/// The same over @p nodes only. An edit conforms exactly the nodes it moved:
/// a pivot is the node's composed rest translation and therefore depends only
/// on its ancestors, so nodes outside the moved subtree cannot have changed —
/// and restricting the write is what keeps the journal's undo complete.
void ConformPivots(wem::NodeTree& tree, const std::vector<u32>& nodes);

} // namespace whiteout::flakes::edit

#pragma once

// ============================================================================
// Which of a node's children CONTINUE it. A forearm's children are its hand and
// the attachment point riding it, and only one of those is more arm.
//
// Three places ask "does this joint branch?" and all of them mean the limb, not
// the tree: the Chain tool (EDIT_MODE_READABILITY_DESIGN.md §10.6), which turns
// a joint only when turning it swings nothing else; a bone's body, which runs
// from the bone to its one child; and Expand Chain, which walks up an
// unbranched run (EDIT_MODE_WHEEL_PLAN.md §3.4). An attachment, an emitter, a
// light, an event or a collider hangs OFF a bone — it goes where the bone goes,
// and it is not a second way the bone could point. Counting them made a
// forearm that carries "Hand Right Ref" a branch.
//
// The rig record says the same of some bones (EDIT_MODE_AUTO_IK_DESIGN.md
// §3.4): a Pad (a kneecap, an armpad, a pauldron) hangs off its joint, and a
// Twist bone only shares a turn. Neither is a second limb, so a hip carrying a
// kneecap does not branch and owns its body toward the knee.
// ============================================================================

#include "whiteout/flakes/types.h"
#include "whiteout/models/wem/nodes/tree.h"

namespace whiteout::flakes::edit {

/// A bone or a helper: the kinds a Warcraft III rig's limbs are made of.
inline bool IsLimbKind(::whiteout::models::wem::NodeKind kind) {
    return kind == ::whiteout::models::wem::NodeKind::Bone ||
           kind == ::whiteout::models::wem::NodeKind::Helper;
}

/// A pad that hangs off its joint: never a limb of its own.
inline bool IsPad(const ::whiteout::models::wem::Node& node) {
    return node.rig.role == ::whiteout::models::wem::RigRole::Pad;
}

/// A twist bone: it carries a limb on when it is the only way on, and is no
/// second way beside a bone that bends.
inline bool IsTwist(const ::whiteout::models::wem::Node& node) {
    return node.rig.role == ::whiteout::models::wem::RigRole::Twist;
}

/// Whether @p joint carries a limb that is not @p toward: turning it would
/// swing another arm, and walking up through it is a choice, not a chain. A
/// chest turned to reach with one hand swings the other and the head.
inline bool BranchesAway(const ::whiteout::models::wem::NodeTree& tree, u32 joint, u32 toward) {
    if (joint >= tree.size())
        return false;
    for (const u32 child : tree.children(joint)) {
        const ::whiteout::models::wem::Node& node = tree.nodes[child];
        if (IsLimbKind(node.kind) && child != toward && !IsPad(node) && !IsTwist(node))
            return true;
    }
    return false;
}

/// @p node's one limb child, or `kInvalidNode` when it has none or several.
/// Pads never count; a twist bone counts only when nothing that bends is
/// beside it, which is when it is the way the limb goes on. @p linkedOnly
/// counts only the children a link joins to it (`NodeDisplay::linked`): the
/// drawn rig's question, never a chain's.
inline u32 SoleLimbChild(const ::whiteout::models::wem::NodeTree& tree, u32 node, bool linkedOnly = false) {
    constexpr u32 kNone = ::whiteout::models::wem::kInvalidNode;
    if (node >= tree.size())
        return kNone;
    u32 bending = kNone;
    u32 twist = kNone;
    u32 twists = 0;
    for (const u32 child : tree.children(node)) {
        const ::whiteout::models::wem::Node& one = tree.nodes[child];
        if (!IsLimbKind(one.kind) || IsPad(one) || (linkedOnly && !one.display.linked))
            continue;
        if (IsTwist(one)) {
            twist = child;
            ++twists;
            continue;
        }
        if (bending != kNone)
            return kNone;
        bending = child;
    }
    if (bending != kNone)
        return bending;
    return twists == 1 ? twist : kNone;
}

/// The child whose segment @p node's BODY is: a bone's body runs from the bone
/// to its one linked limb child, the way 3ds Max draws one, so selecting a
/// forearm lights the forearm and not the upper arm's end of it. `kInvalidNode`
/// for a node that is not a bone, and for a bone that ends or branches — the
/// segment into each of ITS children then belongs to that child, as a link
/// always did. A child no link joins to it (EDIT_MODE_RIGGING_DESIGN.md §3)
/// is never its body.
inline u32 BodyChildOf(const ::whiteout::models::wem::NodeTree& tree, u32 node) {
    if (node >= tree.size() || tree.nodes[node].kind != ::whiteout::models::wem::NodeKind::Bone)
        return ::whiteout::models::wem::kInvalidNode;
    return SoleLimbChild(tree, node, /*linkedOnly=*/true);
}

/// A bone with a body of its own beyond its joint where no linked child gives
/// it one (`NodeDisplay::tip`).
inline bool HasOwnTip(const ::whiteout::models::wem::Node& node) {
    return node.kind == ::whiteout::models::wem::NodeKind::Bone && node.display.tip.length_squared() > 0.0f;
}

/// The segment from a node's parent to the node: whose it is — its colour, and
/// what a click on it selects — and whether it is drawn as a bone's body or as
/// a plain link.
struct NodeSegment {
    u32 owner = ::whiteout::models::wem::kInvalidNode;
    bool body = false;
};

/// @p node's segment up to its parent. The PARENT's body when the parent is a
/// bone and @p node its one limb child. Otherwise @p node's own: a body when
/// it is a bone that has no body of its own to draw — one that ends or
/// branches with no tip, so the segment in is the only length it has — and a
/// link when it already has one, so no bone is ever two bodies. No owner for a
/// root, nor for a node no link joins to its parent: there is no segment.
inline NodeSegment SegmentOf(const ::whiteout::models::wem::NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return {};
    const u32 parent = tree.nodes[node].parent;
    if (parent >= tree.size() || !tree.nodes[node].display.linked)
        return {};
    if (BodyChildOf(tree, parent) == node)
        return {parent, true};
    const bool bone = tree.nodes[node].kind == ::whiteout::models::wem::NodeKind::Bone;
    return {node, bone && BodyChildOf(tree, node) == ::whiteout::models::wem::kInvalidNode &&
                      !HasOwnTip(tree.nodes[node])};
}

/// Who owns @p node's segment when an end of it stands in as a helper for the
/// drawn profile (@p helperEnd, `wem::NodePresence::Placement`): a helper is no
/// bone, so the segment is a plain link, and a link is its child's.
inline u32 SegmentOwner(const NodeSegment& segment, u32 node, bool helperEnd) {
    return helperEnd && segment.owner != ::whiteout::models::wem::kInvalidNode ? node : segment.owner;
}

} // namespace whiteout::flakes::edit

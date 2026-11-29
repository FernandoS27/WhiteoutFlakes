#pragma once

// ============================================================================
// Reposing's drags (EDIT_MODE_REPOSING_DESIGN.md §4), defined beside Auto IK in
// `auto_ik.cpp`. Apart from `auto_ik.h` so that a file keying with Auto IK
// does not reach the skin setup's edits, which a gesture's capture holds.
//
// §4's table over the pending repose instead of a clip — the plan and the
// solve are Animations' own, so a press on a chain does here what it does
// there — with two changes: the Body may move, and a node in no chain moves
// itself. Nothing is refused. The press is the pose the preview draws; an IK
// move is Auto IK's solve writing turns into it — an IK chain never stretches
// a bone — and the Body's step is the one translation it writes. A free move
// is the translation half of the node's own delta.
// ============================================================================

#include "edit/auto_ik.h"
#include "edit/skin_setup_edit.h"

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

/// What a press does in Reposing: what the plate names before it.
enum class ReposeAction : u8 { Reach, Swivel, Body, Chain, Free, Turn };

/// Whether @p node is part of a chain, so a press on it solves as it does in
/// Animations: it carries one of the ten roles that solve (Q4) — Body, Spine,
/// Neck, Head, Clavicle, Upper, Lower, Hock, End, Toe — or it is a link of a
/// run of joints the record names no part of (a finger, a plume, a twist bone
/// a limb runs through): one with a joint under it, or the one joint its
/// parent goes on with. A Pad, a Prop, a joint alone beside its siblings and
/// every node that is not a joint move freely.
bool InChain(const wem::NodeTree& tree, u32 node);

struct ReposeDrag {
    /// Auto IK's plan, when a role solves the press; `Fk` otherwise.
    AutoIkDrag plan;
    /// Move with nothing to solve: each topmost selected node steps itself.
    bool free = false;
    /// Rotate with nothing to solve: each turns about its own pivot.
    bool turn = false;
    /// Free and turn: the topmost selected nodes, and per one the mirror
    /// partner that takes its step or its turn reflected — `kInvalidNode` for
    /// none, and for one the drag already moves or that carries a mover.
    std::vector<u32> movers;
    std::vector<u32> partners;
    /// The normal of the plane a free move or turn is reflected across (§0 row 11).
    Vector3f across{0, 1, 0};
    /// The pose the press stood in: every frame replays from it.
    NodePose press;
    /// Every node the drag writes, with its delta and source at the press.
    std::vector<u32> nodes;
    std::vector<wem::PoseDelta> deltas;
    std::vector<wem::TPoseSource> sources;

    ReposeAction action() const;
    bool active() const { return free || turn || plan.action != AutoIkAction::Fk; }
};

/**
 * @brief What a press on @p nodes (the selection, @p primary its primary)
 *        does to @p model's pending repose under @p tool. Never refuses.
 *
 * With @p autoIk off, Move is free and Rotate turns, for every topmost selected
 * node. With it on and every one of them in a chain (`InChain`), Animations'
 * plan answers (`PlanAutoIk`) — the Body's move included, and every End or
 * Body picked under them held — and an FK answer, or a chain with nothing
 * above it to turn, is free as well.
 * @p mirrored takes a reaching or swivelling limb's partner along, and a free
 * mover's or turner's; a chain and the Body have none. @p atPress takes the
 * pose, the plants, the riders a moved host carries and the press's deltas;
 * without it the plan is cheap enough to ask every frame, for the plate.
 */
ReposeDrag PlanReposeIk(const wem::Document& document, u32 model, std::span<const u32> nodes, u32 primary,
                        TransformTool tool, u32 chainLength, bool autoIk, bool mirrored, bool atPress);

/// One frame of @p drag from its press: @p delta is the drag's total world
/// delta in document space, as `ApplyAutoIk` takes it. False, with the press
/// restored, when the drag's own solve refuses.
bool ApplyReposeIk(wem::Document& document, u32 model, const ReposeDrag& drag, const Matrix44f& delta);

/// A gesture over the pending repose: the plan, and the capture its one entry
/// is made from.
struct ReposeGesture {
    ReposeDrag drag;
    SkinSetupCapture capture;
};

/**
 * @brief The press. With no slot yet the capture takes the pose list and every
 *        node and the slot is made (§0 row 7), so the gesture's entry takes it
 *        away again on undo; otherwise it takes the nodes the drag writes.
 *
 * Inactive, and nothing written, when @p tool is neither Move nor Rotate.
 */
ReposeGesture BeginReposeGesture(wem::Document& document, u32 model, std::span<const u32> nodes, u32 primary,
                                 TransformTool tool, u32 chainLength, bool autoIk, bool mirrored);

/// The release: the one entry. Empty, with the press put back, when every
/// delta the gesture writes is where the press found it.
SkinSetupEdit EndReposeGesture(wem::Document& document, u32 model, ReposeGesture& gesture);

} // namespace whiteout::flakes::edit

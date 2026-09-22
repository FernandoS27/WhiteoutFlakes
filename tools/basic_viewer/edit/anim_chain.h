#pragma once

// ============================================================================
// The Chain tool's drag (EDIT_MODE_READABILITY_DESIGN.md §10.6): a bone's
// marker dragged, and the two bones above it turned so it reaches the pointer.
//
// Ordinary rotation keys, written through `SolveKey` and `WriteKey` over a
// `KeyDrag`'s base like every other key drag, so the journal, the refusals and
// the export see nothing new. What is new is `SolveTwoBone` (ik_solve.h), and
// it is kept to the targets that drag a chain rather than handed to everything
// that links anim_edits.
// ============================================================================

#include "edit/anim_edits.h"
#include "edit/anim_sample.h"

#include <optional>

namespace whiteout::flakes::edit {

/// The nodes a chain drag on a tip turns: its parent and grandparent, or — a
/// chain of one — its parent alone, with `root` left `kInvalidNode`.
struct ChainNodes {
    u32 root = wem::kInvalidNode;
    u32 mid = wem::kInvalidNode;

    bool TwoBone() const {
        return root != wem::kInvalidNode;
    }
};

/// @p tip's chain: its parent and grandparent when turning neither swings
/// another limb, its parent alone when only the parent is clear, and nothing
/// when @p tip is a root or its parent branches. Two where it can be — an arm
/// is two bones and a leg is two — and a branching joint has no one answer for
/// which child it reaches with. A limb is a bone or a helper
/// (`edit/node_limbs.h`): the attachment point riding a forearm goes where the
/// forearm goes, and is not a second arm.
std::optional<ChainNodes> ChainOf(const wem::NodeTree& tree, u32 tip);

/// One frame of a chain drag: @p chain turned so @p tip reaches @p target
/// (document space) as far as it can, keyed as rotations at @p when over
/// @p drag's base. Rotations and nothing else, so no bone ends a drag further
/// from its parent than it started: a target out of reach straightens the
/// chain toward it. Two bones: the mid is solved against where the root's key
/// LEFT it, so the two writes compose rather than guess at each other. One:
/// the parent turns to point the tip at the target. False, with the base
/// restored, when the solve refuses.
bool DragChain(wem::Document& document, u32 model, const KeyDrag& drag, const ChainNodes& chain,
               u32 tip, const PoseTime& when, const Vector3f& target);

} // namespace whiteout::flakes::edit

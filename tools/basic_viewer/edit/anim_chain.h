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

/// The two nodes a chain drag on a tip turns — its parent and grandparent.
struct ChainNodes {
    u32 root = wem::kInvalidNode;
    u32 mid = wem::kInvalidNode;
};

/// @p tip's chain, or nothing when there are not two nodes above it or either
/// of them branches. Two is not a compromise: an arm is two bones and a leg is
/// two, and a branching joint has no one answer for which child it reaches
/// with. Any kind counts; a helper in a Warcraft III chain turns like a bone.
std::optional<ChainNodes> ChainOf(const wem::NodeTree& tree, u32 tip);

/// One frame of a chain drag: @p chain's root and mid turned so @p tip reaches
/// @p target (document space) as far as it can, keyed as rotations at @p when
/// over @p drag's base. The mid is solved against where the root's key LEFT
/// it, so the two writes compose rather than guess at each other. False, with
/// the base restored, when the solve refuses.
bool DragChain(wem::Document& document, u32 model, const KeyDrag& drag, const ChainNodes& chain,
               u32 tip, const PoseTime& when, const Vector3f& target);

} // namespace whiteout::flakes::edit

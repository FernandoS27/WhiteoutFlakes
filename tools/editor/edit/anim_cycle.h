#pragma once

// ============================================================================
// Cycle helpers (MCP_SERVER_PLAN.md M4.1): what makes a clip loop. Each is one
// entry, through `CaptureClips` and `DiffClips`, over the channels the clip
// already keys -- a helper never starts animating a bone the clip leaves
// alone. Device-free.
// ============================================================================

#include "edit/anim_entries.h"
#include "edit/anim_sample.h"

#include <span>

namespace whiteout::flakes::edit {

/// The node transform channels @p clip keys, as (node, kind) pairs: what the
/// helpers write and the seam is measured over.
std::vector<std::pair<u32, u8>> KeyedTransforms(const wem::Document& document, u32 model, u32 clip);

/// Make Seamless: every keyed channel's value at the end made its value at 0,
/// and its keys within @p blendMs before the end eased toward it (smoothstep),
/// so the last frame flows into the first.
AnimEdit MakeSeamless(wem::Document& document, u32 model, u32 clip, u32 blendMs);

/// Mirror Pose: the pose at @p ms written onto each node's mirror across Y, as
/// Create Key's mirrored paste does. @p nodes empty is every bone.
AnimEdit MirrorPoseAt(wem::Document& document, u32 model, u32 clip, u32 ms, std::span<const u32> nodes);

/// Offset Half Cycle: the keyed channels of the nodes on @p side run half the
/// clip later, wrapping round its end -- one leg's step becomes the other's.
/// Re-keyed at their key times and at 30 per second, so the shifted curve is
/// held, not just its keys.
AnimEdit OffsetHalfCycle(wem::Document& document, u32 model, u32 clip, wem::RigSide side);

/// The seam: the largest difference between the pose at 0 and at the clip's
/// end, over the keyed channels -- degrees for a turn, model units for a move.
struct LoopSeam {
    f32 degrees = 0.0f;
    f32 distance = 0.0f;
    u32 node = wem::kInvalidNode; ///< Where the larger of the two is.
};
LoopSeam MeasureSeam(const wem::Document& document, u32 model, u32 clip);

/// The world rotation of @p node in @p pose: its frame's, stages included;
/// for a pose without frames, composed from its channels up the chain (a pivot
/// rig: rests are identity).
Quaternion WorldRotation(const wem::NodeTree& tree, const NodePose& pose, u32 node);

} // namespace whiteout::flakes::edit

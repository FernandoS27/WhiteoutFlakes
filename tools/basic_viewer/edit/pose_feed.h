#pragma once

// ============================================================================
// The pose feed (WEM_ANIMATION_RUNTIME_DESIGN.md §7.2): once a frame in edit
// mode, the pose WEM evaluates is written onto the native actor as host
// overrides, so the viewport shows each clip by its own rule, the Skin
// workspace's hand moves and Reposing's pose the moment the document
// changes, and the 0.25 s rebuild only refreshes the geometry.
//
// The one writer of `Actor::hostOverrides` in edit mode. One sink per actor
// format; `.mdx` is today's.
// ============================================================================

#include "edit/anim_sample.h"
#include "whiteout/flakes/pose_request.h"
#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

/// `MdxPoseSink`: the overrides that pose an `.mdx` actor as @p pose — one
/// `replace` per node of @p model, in the renderer's space, onto the actor's
/// hierarchy index @p targets gives it (-1: none, `DrawnFile::Targets`). A node
/// that turns toward the camera, or rides one that does, is left to the actor:
/// a replaced node skips its billboard, and the pose has none.
std::vector<NodeOverride> MdxPoseOverrides(const wem::Document& document, u32 model,
                                           const NodePose& pose, std::span<const i32> targets);

/// The same for an `.m3` actor (EDIT_MODE_SC2_PROFILE_PLAN.md S3.2): a
/// `replace` per node whose bone is its own, holding the bone's model-space
/// frame in the `.m3`'s axes (`wem::M3FrameOf`), which the adapter skins
/// through its `IREF` and runs its own solvers after. Left to the actor: a node
/// that turns toward the camera or rides one that does, as the `.mdx` sink
/// leaves it, and a bone a physics body owns, which the actor's own physics
/// stage claims, unless @p bodies says that stage waits (the Physics
/// workspace simulating them instead).
std::vector<NodeOverride> M3PoseOverrides(const wem::Document& document, u32 model,
                                          const NodePose& pose, std::span<const i32> targets,
                                          bool bodies = false);

} // namespace whiteout::flakes::edit

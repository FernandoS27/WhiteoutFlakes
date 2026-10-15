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

} // namespace whiteout::flakes::edit

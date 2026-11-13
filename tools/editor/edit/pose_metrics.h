#pragma once

// ============================================================================
// Numbers about a pose, for pose_query's metrics and scene_query's bone
// conventions (MCP_NEXT_PLAN.md 8.2, 8.4): a joint's bend and twist from rest,
// a limb's reach, the signed distance of a point to the posed body, and a
// bone's length and axes. What an agent reads instead of judging a render.
// ============================================================================

#include "edit/anim_sample.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <array>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

/// The node a bone points to: its chain child where the rig says one, else
/// its first child; none for a leaf.
u32 BoneChild(const wem::Model& model, u32 node);

/// @p node's turn from rest against its parent, in degrees: how far its bone
/// (toward @p child, its `BoneChild`) swung, and how far it turned about itself after.
struct JointTurn {
    f32 bendDeg = 0.0f;
    f32 twistDeg = 0.0f;
};
std::optional<JointTurn> JointBendTwist(const wem::Model& model, const NodePose& rest, const NodePose& pose, u32 node,
                                        u32 child);

/// For a limb's End: the Upper-to-End distance now over the limb's length,
/// 1 when straight.
std::optional<f32> LimbReach(const wem::NodeTree& tree, const NodePose& pose, u32 end);

using Triangle = std::array<Vector3f, 3>;

/// The posed surface of the sections mostly skinned to the body: its Body,
/// Spine and Clavicle bones.
std::vector<Triangle> BodySurface(const wem::Model& model, const NodePose& pose);

/// @p point's distance to @p surface, negative inside it (by ray parity).
f32 SignedDistance(std::span<const Triangle> surface, const Vector3f& point);

/// A bone's conventions at rest, in its own frame (8.4): its length and the
/// direction to `BoneChild`; for a prop or an unlabelled bone, the long axis of
/// what is skinned to it.
struct BoneConventions {
    f32 length = 0.0f;
    std::optional<Vector3f> axis;
    std::optional<Vector3f> longAxis;
};
BoneConventions ConventionsOf(const wem::Model& model, u32 node);

} // namespace whiteout::flakes::edit

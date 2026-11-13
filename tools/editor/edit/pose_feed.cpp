#include "edit/pose_feed.h"

#include "edit/edit_space.h"

#include <whiteout/models/wem/anim/m3_math.h>
#include <whiteout/models/wem/physics/physics.h>

namespace whiteout::flakes::edit {

std::vector<NodeOverride> MdxPoseOverrides(const wem::Document& document, u32 model,
                                           const NodePose& pose, std::span<const i32> targets) {
    std::vector<NodeOverride> out;
    if (model >= document.models.size())
        return out;
    const wem::NodeTree& tree = document.models[model].nodes;
    // The space half of `DocumentToRender`, without the actor's world, which
    // the override request adds.
    const Matrix44f space = DocumentToRender(Matrix44f::identity(), 1.0f, document.space);
    const Matrix44f back = Matrix44f::inverse(space);
    out.reserve(tree.size());
    for (u32 n = 0; n < tree.size() && n < targets.size() && n < pose.skin.size(); ++n) {
        if (targets[n] < 0 || Billboarded(tree, n))
            continue;
        out.push_back({targets[n], back * pose.skin[n] * space, /*replace=*/true});
    }
    return out;
}

std::vector<NodeOverride> M3PoseOverrides(const wem::Document& document, u32 model,
                                          const NodePose& pose, std::span<const i32> targets, bool bodies) {
    std::vector<NodeOverride> out;
    if (model >= document.models.size())
        return out;
    const wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    std::vector<u8> claimed(tree.size(), 0);
    for (const wem::PhysicsBody& body : owner.physics.bodies)
        if (body.node < claimed.size() && !bodies)
            claimed[body.node] = 1;
    out.reserve(tree.size());
    for (u32 n = 0; n < tree.size() && n < targets.size() && n < pose.frame.size(); ++n) {
        if (targets[n] < 0 || claimed[n] || Billboarded(tree, n))
            continue;
        out.push_back({targets[n], wem::M3FrameOf(pose.frame[n]), /*replace=*/true});
    }
    return out;
}

} // namespace whiteout::flakes::edit

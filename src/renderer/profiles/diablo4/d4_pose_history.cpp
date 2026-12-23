#include "renderer/profiles/diablo4/d4_pose_history.h"

namespace whiteout::flakes::renderer::profiles::diablo4 {

void D4PoseHistory::Begin(const void* scene, const Camera& camera, f32 time) {
    const bool follows = scene == scene_ && time >= time_ && time - time_ <= kLongestStep;
    lastCamera_ = follows ? camera_ : camera;
    std::swap(lastPoses_, poses_);
    poses_.clear();
    if (!follows)
        lastPoses_.clear();
    scene_ = scene;
    time_ = time;
    camera_ = camera;
}

void D4PoseHistory::Keep(u32 actor, const Matrix44f& world, std::span<const Matrix44f> offsets) {
    poses_[actor] = {world, {offsets.begin(), offsets.end()}};
}

const D4PoseHistory::Pose* D4PoseHistory::Last(u32 actor) const {
    const auto it = lastPoses_.find(actor);
    return it != lastPoses_.end() ? &it->second : nullptr;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

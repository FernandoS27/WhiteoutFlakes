#pragma once

// D4PoseHistory — what a render target drew last frame: its camera and each
// actor's pose. The game's programs take their velocity from the two: CBStatic
// 38 and 80, CBCommon 48, the instance's rows 9..11 and the previous bones.
//
// Kept on the target, as GTAO's history is, so no viewport moves against
// another's camera. Free of the device.

#include "whiteout/flakes/types.h"

#include <span>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::renderer::profiles::diablo4 {

class D4PoseHistory {
public:
    struct Camera {
        Matrix44f view = Matrix44f::identity();
        Matrix44f projection = Matrix44f::identity();
        /// The projection's own shift (Camera::ProjectionJitter).
        Vector2f jitter{0.0f, 0.0f};
    };
    struct Pose {
        Matrix44f world = Matrix44f::identity();
        /// Each node's skinning matrix.
        std::vector<Matrix44f> offsets;
    };
    /// [my call] A clock that ran on by more seconds than this was moved, not played.
    static constexpr f32 kLongestStep = 0.25f;

    /// @brief Open the frame @p camera draws of @p scene at @p time seconds:
    ///        what the frame before kept is the last one's. Over a seek, or
    ///        from another scene, there is no last frame.
    void Begin(const void* scene, const Camera& camera, f32 time);
    /// @brief Keep @p actor's pose for the next frame.
    void Keep(u32 actor, const Matrix44f& world, std::span<const Matrix44f> offsets);

    /// @brief The last frame's camera; this one's where there is none.
    const Camera& LastCamera() const {
        return lastCamera_;
    }
    /// @brief @p actor's pose in the last frame; null when it was not in it.
    const Pose* Last(u32 actor) const;

private:
    const void* scene_ = nullptr;
    f32 time_ = 0.0f;
    Camera camera_, lastCamera_;
    std::unordered_map<u32, Pose> poses_, lastPoses_;
};

} // namespace whiteout::flakes::renderer::profiles::diablo4

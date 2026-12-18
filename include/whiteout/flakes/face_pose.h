#pragma once

/// @file face_pose.h
/// @brief A face's bones for one frame, as a host hands them to
///        `ActorView::SetFacePose` (FACE_PLAYER_DESIGN.md §3).
///
/// The host plays the face (its rig, lines, clock and voice) and gives the
/// renderer each bound bone's local transform and how far it blends over the
/// body's. The renderer writes them into the sampled pose before the pose
/// stages run, so IK, turrets and physics see the face.

#include "types.h"

#include <vector>

namespace whiteout::flakes {

/// @brief One bone of the face.
struct FaceBone {
    /// The model node, from `ActorView::FindNode`.
    i32 node = -1;
    /// The face's local transform: relative to the node's parent, in the
    /// model's axes and units.
    Vector3f position{0.0f, 0.0f, 0.0f};
    Quaternion rotation{0.0f, 0.0f, 0.0f, 1.0f};
    Vector3f scale{1.0f, 1.0f, 1.0f};
    /// How far the body's local blends toward the face's, in [0, 1]. 0 leaves
    /// the body's.
    f32 blend = 0.0f;
};

/// @brief The face's bones for one frame.
struct FacePose {
    /// How the face's local meets the body's.
    enum class Space : u8 {
        /// Warcraft III: each element of the two local matrices, the body's
        /// taken against the bind frames (`BPOS`).
        Matrix,
        /// StarCraft II: position and scale lerped, the rotation by a
        /// normalised lerp.
        Trs,
    };
    /// What a node the face does not bind does under one it moves.
    enum class Descendants : u8 {
        Follow, ///< It moves with its parent.
        Stay,   ///< It keeps where the body put it.
    };
    Space space = Space::Trs;
    Descendants descendants = Descendants::Follow;
    /// Bound bones, in any order.
    std::vector<FaceBone> bones;
};

} // namespace whiteout::flakes

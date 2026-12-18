#pragma once

// ============================================================================
// The face step (FACE_PLAYER_DESIGN.md §3): a host's face written into the
// sampled pose, between Evaluate and the pose stages.
//
// Row vectors throughout: `A * B` applies A, then B, and a local transform's
// matrix is scale, then rotation, then position.
//
//   Matrix (Warcraft III): bones are skin deltas W, and a node's frame is
//   G = B . W with B its bind frame (`BPOS`). For a bound node X under p,
//   parents first: G = lerp(B[X] . W_body[X] . G[p]^-1, M(L), g) . G[p], then
//   W[X] = B[X]^-1 . G. A node the face does not bind keeps the body's.
//
//   Trs (StarCraft II): bones are model-space frames. A bound node's body
//   local, W_body[n] . W_body[p]^-1, is blended with the face's as TRS; every
//   node under one the face moved follows it.
//
// A bone whose parent does not invert (an animation hides a part by scaling it
// to 0) keeps the body's, so no NaN reaches the palette, the children or
// physics.
// ============================================================================

#include "whiteout/flakes/face_pose.h"
#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::renderer::animation {

/// What the step keeps between frames so a frame allocates nothing.
struct FacePoseScratch {
    std::vector<Matrix44f> body;
    std::vector<i32> depth;
    std::vector<i32> order;
    std::vector<i32> boneAt;
    std::vector<u8> moved;
};

/// A local transform as a row-vector matrix: scale, then rotation, then
/// position.
Matrix44f FaceLocalMatrix(const Vector3f& position, const Quaternion& rotation, const Vector3f& scale);

/// The `trs` blend: position and scale lerped, the rotation by a normalised
/// lerp along the shorter arc. g <= 0 gives @p body, g >= 1 the face.
void FaceBlendTrs(Vector3f& position, Quaternion& rotation, Vector3f& scale, const Vector3f& facePosition,
                  const Quaternion& faceRotation, const Vector3f& faceScale, f32 g);

/// The `matrix` blend: each element of the 3x4 lerped.
Matrix44f FaceBlendMatrix(const Matrix44f& body, const Matrix44f& face, f32 g);

/// Write @p pose into @p bones.
///
/// @param parents One per node, -1 at a root.
/// @param binds   Matrix space only: each node's bind frame. Empty, or short,
///                takes a frame at the node's pivot.
/// @param pivots  The nodes' pivots, for that fallback.
void ApplyFacePose(const FacePose& pose, std::span<const i32> parents, std::span<const Matrix44f> binds,
                   std::span<const Vector3f> pivots, std::vector<Matrix44f>& bones, FacePoseScratch& scratch);

} // namespace whiteout::flakes::renderer::animation

#pragma once

// ============================================================================
// The editor's side of a Spline IK stage (EDIT_MODE_IK_SOLVERS_DESIGN.md §14):
// a chain laid along the curve through its controls, which hold no joint and
// cannot show every pose. Where the controls go for a pose, what they are
// called, and how near the curve (or a Rope, §16) comes to an animation.
//
// Device-free and UI-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// Whether @p stage's chain lies along a curve its controls shape (a Spline),
/// and not through joints they hold (a Chain).
bool LiesOnCurve(const wem::PoseStage& stage);

/// Whether a fit holds @p stage's chain to the nearest its kind comes to each
/// pose (`NearestChain`), not to the pose: a Spline's or a Rope's, which
/// cannot show every pose of their chain.
bool HeldToNearest(const wem::PoseStage& stage);

/// Where @p inner controls of a curve rest for it to lay the chain @p driven
/// as @p frames have it (`wem::FitSplineControls`), top of the chain first.
std::vector<Vector3f> CurvePlaces(std::span<const Matrix44f> frames, std::span<const u32> driven, u32 inner);

/// A curve's control @p k, the first nearest the chain's top: named after the
/// End, with its number, since it holds no joint.
std::string CurveControlName(const std::string& endName, const char* goalName, usize k);

/// Where @p stage's chain stands when it solves over @p shown with its
/// controls where that pose stands them: the nearest its kind comes to the
/// pose (§14.3). Empty where it does not solve.
std::vector<Vector3f> NearestChain(const wem::NodeTree& tree, std::span<const Matrix44f> shown,
                                   const wem::PoseStage& stage);

/// How far a curve's chain as @p played has it is from @p nearest, less half
/// of what @p nearest itself misses @p shown by: between two keys a curve is
/// held no nearer the animation than it comes at them, which no key betters.
f32 CurveMiss(std::span<const Matrix44f> played, std::span<const Matrix44f> shown, const wem::PoseStage& stage,
              std::span<const Vector3f> nearest);

} // namespace whiteout::flakes::edit

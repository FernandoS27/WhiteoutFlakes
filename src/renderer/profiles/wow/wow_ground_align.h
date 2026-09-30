#pragma once

// ============================================================================
// World of Warcraft 12.1's ground alignment (global 0x1/0x2, sequence flags
// 0x2/0x4/0x8), as its unit path runs it. M2_FLAGS_RE.md §3.1.
//
// `CM2Model_CalcGroundMatrix` (0x1418BB9C0) builds the model's frame from its
// facing and the ground normal; the caller composes `G · Rz(-facing)` in front
// of the unit's transform, which is the tilt the viewer applies in model space
// (Actor::groundTilt). The normal is the unit's, smoothed toward the ground
// under it each frame (`sub_141FFC7E0`).
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief The full-alignment weight a sequence's `flags & 0xE` asks for, or a
///        negative value for none. 0x8 is full; 0x2 ramps in and 0x4 out over
///        the first half of the play.
f32 WowGroundRampWeight(u32 sequenceFlags, f32 timeMs, f32 speed, u32 durationMs);

/// @brief `CalcGroundMatrix`: the frame for @p facing (radians about Z) on
///        ground with unit normal @p n. @p v is `globalFlags & 3` or the unit
///        path's override 3; @p rampWeight is WowGroundRampWeight's.
Matrix44f WowGroundMatrix(f32 facing, const Vector3f& n, u32 v, f32 rampWeight);

/// @brief `G · Rz(-facing)`: the same frame, as a tilt in the model's own
///        space. Identity on flat ground.
Matrix44f WowGroundTilt(f32 facing, const Vector3f& n, u32 v, f32 rampWeight);

/// @brief `CObjectDisplay::BlendGroundNormal`: @p cur eased toward @p target
///        by `0.0018^dt` (dt in seconds), unless the two already agree or the
///        target is steeper than ~69° (`z < 0.35721236`), which is rejected.
Vector3f WowBlendGroundNormal(const Vector3f& cur, const Vector3f& target, f32 dtSeconds);

} // namespace whiteout::flakes::renderer::profiles::wow

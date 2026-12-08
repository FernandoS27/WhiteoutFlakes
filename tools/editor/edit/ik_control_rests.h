#pragma once

// ============================================================================
// Where an IK stage's controls rest: the placing that the stage builders of
// pose_stage_edits.cpp share with the edits that keep a control by its chain
// (`FollowIkControlRests` and its neighbours, declared in pose_stage_edits.h).
//
// Device-free and UI-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>

#include <span>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// @p control resting at @p place, turned as @p turn, both in the model's
/// space, against whatever parent it has.
void PlaceControl(wem::NodeTree& tree, u32 control, const Vector3f& place, const Quaternion& turn);

/// Where @p stage's pole rests with its chain at @p frames: off the knee
/// (`wem::IkControlsFor`), or, for a chain too straight to say, out the way
/// its limb bends by half its length (a leg forward, an arm back).
Vector3f PolePlace(const wem::NodeTree& tree, std::span<const Matrix44f> frames, const wem::PoseStage& stage);

} // namespace whiteout::flakes::edit

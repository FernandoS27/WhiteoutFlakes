#pragma once

// ============================================================================
// One frame's sampled ribbon as the emitter takes it: what the ticker sets on
// the live emitter, and what the ribbon forecast sets on its replay
// (EDIT_MODE_SC2_EFFECTS_PLAN.md X8). One copy, so the two cannot part.
// ============================================================================

#include "renderer/ribbon/ribbon_types.h"
#include "whiteout/flakes/model_types.h"

namespace whiteout::flakes::renderer::ribbon {

/// @p frame as the emitter's state, colliding against @p ground.
RibbonState ToRibbonState(const model::FrameState::RibbonFrameState& frame, const GroundQuery& ground);

} // namespace whiteout::flakes::renderer::ribbon

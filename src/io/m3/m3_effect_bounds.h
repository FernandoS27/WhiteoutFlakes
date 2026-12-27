#pragma once

// ============================================================================
// How far a `.m3`'s emitters reach, for framing a model that has no mesh: its
// `MODL` box is a point, or the reach of something else (a light's radius).
// ============================================================================

#include "whiteout/flakes/model_source.h"

namespace whiteout::flakes::io {

class M3ModelAdapter;

/// @brief The box the particles and ribbons of @p source cover while
///        @p sequence plays, in model space: a few launches of each emitter at
///        moments across the sequence, by the runtime's own spawn and motion
///        rules at a fixed seed. Another sequence's when nothing emits in this
///        one; invalid when nothing ever does.
::whiteout::flakes::ModelBounds M3EffectBounds(M3ModelAdapter& source, i32 sequence);

} // namespace whiteout::flakes::io

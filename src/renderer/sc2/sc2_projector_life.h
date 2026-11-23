#pragma once

// ============================================================================
// An `.m3` projector's splats over time (SC2_PROJECTOR_FIX_PLAN.md phase 4).
//
// A model's own projector spawns a splat each time its `active` turns on
// (sub_1025DDA90): the splat fades alphaInit to alphaMid over its attack and
// holds while `active` stays on (hold FLT_MAX). When `active` turns off it
// fades alphaMid to alphaEnd over its decay, or goes at once under a decay of
// 0.01 (sub_10255C0D0). A splat still fading out when `active` comes back on
// finishes beside the new one. The viewer's own choices: a projector already
// on at its first frame starts held, and the clock is real time.
// ============================================================================

#include "whiteout/flakes/model_types.h"

#include <vector>

namespace whiteout::flakes::renderer::sc2 {

/// One spawned splat.
struct Sc2Splat {
    enum class Phase : u8 { Attack, Held, Decay };
    Phase phase = Phase::Held;
    f32 t = 0.0f;      ///< Seconds into the phase
    f32 attack = 0.0f; ///< Drawn at the spawn: the record's base plus a random share of its "To"
    f32 decay = 0.0f;
    /// A Static projector's box in the actor's space, as it was at the spawn.
    Matrix44f frozen = Matrix44f::identity();
};

/// One projector's splats, which its actor keeps across frames.
struct Sc2ProjectorLife {
    std::vector<Sc2Splat> splats;
    bool seen = false; ///< Past its first frame
    bool on = false;   ///< `active` last frame
    u32 spawns = 0;
};

/// @brief Advance @p life by @p dt seconds under this frame's @p state, and
///        append each live splat to @p out at its drawn alpha.
///
/// A null @p state (the projector not evaluated this frame) drops every
/// splat; a hidden bone is a state that is off. @p world is the actor's, so a
/// Static splat stays where it was laid in the actor's space; @p seed varies
/// the random attack and decay per actor and projector, stable across a
/// replay.
void StepSc2ProjectorLife(Sc2ProjectorLife& life, const model::FrameState::ProjectorState* state, f32 dt,
                          const Matrix44f& world, u32 seed, std::vector<model::FrameState::ProjectorState>& out);

} // namespace whiteout::flakes::renderer::sc2

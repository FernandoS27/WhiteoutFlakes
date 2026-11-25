#pragma once

// ============================================================================
// Playing inside the timeline's play range (EDIT_MODE_ANIMATION_NEXT_PLAN.md
// T1): where a playing playhead goes when it leaves the range. Pure, so the
// rule is tested without an actor.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

/// Where the playhead goes, and what the player must do to follow.
struct RangedStep {
    u32 ms = 0;
    /// The actor must be posed at @ref ms: the playhead jumped.
    bool seek = false;
    /// Play ends: past the range with Loop off.
    bool stop = false;
};

/// A playing playhead at @p ms against the range `[fromMs, toMs]`: inside, it
/// stays. Past the end, back to the start with @p loop, or held at the end and
/// stopped without. Before the start (the clip wrapped under it), to the
/// start. A range of no length is no range.
RangedStep RangedPlayhead(u32 ms, u32 fromMs, u32 toMs, bool loop);

/// The playhead a play starts from: @p ms inside the range, its start outside.
u32 RangedStart(u32 ms, u32 fromMs, u32 toMs);

/// A global loop's playhead inside the range, from the scene's clock: the
/// clock's time wrapped onto the range's length, from its start.
u32 RangedLoopMs(i64 clockMs, u32 fromMs, u32 toMs);

} // namespace whiteout::flakes::edit

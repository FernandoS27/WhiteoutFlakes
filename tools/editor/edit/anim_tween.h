#pragma once

// ============================================================================
// Tween (EDIT_MODE_ANIMATION_NEXT_PLAN.md P1): a breakdown keyed part of the
// way between the keys either side of a time. Its own header so the timeline
// and the overlay reach it without Create Key's mirror and node edits.
// ============================================================================

#include "edit/anim_entries.h"

#include <span>

namespace whiteout::flakes::edit {

/// What a Tween keyed, per channel.
struct TweenCount {
    u32 written = 0;
    /// No key on one side of the time: nothing to be between.
    u32 skipped = 0;
    /// `CanKey` refuses the channel here: a global loop's, a camera's turn.
    u32 refused = 0;
};

/// @p a on its way to @p b by @p amount, past either for an amount outside
/// [0, 1]: the turn from one to the other raised to it, the shorter way round.
/// The pose library blends with it too (P3).
Quaternion TurnToward(Quaternion a, Quaternion b, f32 amount);

/// Tween's writes with no entry: what a held Tween writes each frame over the
/// press (`ResetKeyDrag` first), and `TweenKeys` once.
void WriteTween(wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes, u8 filter, u32 ms,
                f32 amount, TweenCount* count = nullptr);

/// Tween: a breakdown at @p ms of @p clip. Per node and per T, R and S the
/// @p filter shows, between the nearest key before @p ms and the nearest after:
/// the straight line from the first to the second, or for a rotation the turn
/// raised to @p amount, so −0.5 to 1.5 overshoots either way. Keyed smooth, as
/// Copy Key keys; a key already at @p ms is replaced and keeps its tangents. A
/// channel with no key on one side is skipped, one `CanKey` refuses is refused,
/// and @p count says how many of each. One entry.
AnimEdit TweenKeys(wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes, u8 filter, u32 ms,
                   f32 amount, TweenCount* count = nullptr);

} // namespace whiteout::flakes::edit

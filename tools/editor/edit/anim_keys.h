#pragma once

// ============================================================================
// What a key selection names (EDIT_MODE_ANIMATIONS_DESIGN.md §6.3, §6.4): a
// key by its channel and time, and the T, R and S bits that filter them.
// Small, so that the timeline's state can hold keys without the key edits.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <compare>

namespace whiteout::flakes::edit {

/// The Animations workspace's T, R and S toggles (§6.3): which of a node's
/// transform channels count. A mask of these bits.
inline constexpr u8 kTrsTranslation = 1u << 0;
inline constexpr u8 kTrsRotation = 1u << 1;
inline constexpr u8 kTrsScale = 1u << 2;
inline constexpr u8 kTrsAll = kTrsTranslation | kTrsRotation | kTrsScale;

/// A key as the key selection names it (§6.4): its channel, and its time in
/// whole milliseconds. By time rather than index, because an insert renumbers
/// a sub-track's indices without moving any key's time.
struct KeyRef {
    u32 channel = 0;
    u32 ms = 0;
    bool operator==(const KeyRef&) const = default;
    auto operator<=>(const KeyRef&) const = default;
};

/// An event as a selection names it (CURVE §4.11): its node, and its time in
/// whole milliseconds. `node` defaults to `wem::kInvalidNode`.
struct EventRef {
    u32 node = 0xFFFFFFFFu;
    u32 ms = 0;
    bool operator==(const EventRef&) const = default;
    auto operator<=>(const EventRef&) const = default;
};

} // namespace whiteout::flakes::edit

#pragma once

// Force channels as toggles (EDIT_MODE_PHYSICS_REDESIGN.md §25.2), as the Art
// Tools draw them: Local 1-16 in rows, then the World ones by name, two to a
// row. The Physics panel's bodies and fields and a StarCraft II system's
// Forcefield rollout draw the same grid.

#include "whiteout/flakes/types.h"

#include <functional>
#include <string>

namespace whiteout::flakes::ui {

struct ChannelGridLook {
    /// Local channels to a row: the Physics panel's four, the Art Tools' eight.
    u32 localColumns = 4;
    /// The two headings' catalog keys.
    const char* localKey = "physics.channels.local";
    const char* worldKey = "physics.channels.world";
    /// Channels the picks disagree on: marked and unlit.
    u32 mixed = 0;
    /// Channels nothing answers on: their labels dimmed.
    u32 quiet = 0;
    /// A channel's tooltip by its bit; empty for the default, `Local n` on a
    /// Local channel and none on a World one.
    std::function<std::string(u32 bit)> tip;
};

/// @p mask's channels as toggles: Local 1-16 bits 0-15, World 1-8 above. The
/// bit clicked, or -1.
i32 ChannelGrid(u32 mask, const ChannelGridLook& look = {});

/// A field's World profile, as the Art Tools' combo: picking one sets
/// @p channels' World channels to its preset and keeps the Local ones. Shows
/// Custom where they match none. True when it changed @p channels.
bool WorldProfileCombo(u32& channels);

} // namespace whiteout::flakes::ui

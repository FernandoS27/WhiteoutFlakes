#pragma once

// ============================================================================
// A StarCraft II model's particle systems played headless and recorded (plan
// P0.6): the `.m3` read back, its clip played on a host that may fly and turn,
// each `PAR_` driven as the actor layer drives it (frame state, squirt
// crossings, active sequence) and every live particle taken as the build
// resolves it. The same `Recording` as the cornflakes recorder writes, one
// layer per `PAR_`, in SC2 units (one sim unit), rotation in degrees. A
// particle the crossing baked into a quad on bones (a `Bake_` material, D§12.4)
// follows, a layer each: one particle that never dies, as its quad is drawn.
// Each `RIB_` comes last, a layer each: its strip's nodes as the build lays
// them, the half width as their size and their age as their life ratio.
// ============================================================================

#include "renderer/effect_record/corn_record.h"
#include "renderer/effect_record/recording.h"

#include <limits>
#include <optional>
#include <span>
#include <string>

namespace whiteout::flakes::effect_record {

struct Sc2RecordOptions {
    u32 seed = 1;
    f32 dt = 1.0f / 30.0f;
    u32 frames = 90;
    /// The host's pose over the run, as the cornflakes recorder's emitter.
    EmitterPath path;
    /// The sequence played, from its start; it loops unless it is non-looping.
    i32 sequence = 0;
    /// From @p thenAt seconds on, the sequence @p then plays from its start
    /// instead: a clip change, what was born living out (−1: none).
    i32 then = -1;
    f32 thenAt = std::numeric_limits<f32>::infinity();
    /// The player's colour a team op shows: player one's, as the cornflakes
    /// recorder's `Game.TeamColor` shows. That one is linear and StarCraft II
    /// shades in gamma, so its 0.0118 is sRGB-encoded here.
    std::array<f32, 3> team{1.0f, 0.1105f, 0.1105f};
    /// The terrain a `CollideTerrain` particle bounces off: a plane at this
    /// height, as the cornflakes recorder's ground (none: nothing to hit).
    std::optional<f32> ground = 0.0f;
};

/// Plays @p m3 and records it; nothing, with @p error set, when it does not
/// load or holds no particle system.
std::optional<Recording> RecordSc2(std::span<const u8> m3, const Sc2RecordOptions& options, std::string& error);

} // namespace whiteout::flakes::effect_record

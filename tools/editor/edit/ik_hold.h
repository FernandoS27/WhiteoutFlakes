#pragma once

// ============================================================================
// Hold in Place (EDIT_MODE_ANIMATION_NEXT_PLAN.md K4): a hand or a foot kept
// where it stands at one moment over a stretch of an animation, the limb above
// it solved to stay there. One entry. Device-free.
// ============================================================================

#include "edit/anim_entries.h"

#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

struct HoldOptions {
    /// Where the place is taken: the playhead when inside the range, else the
    /// range's start.
    std::optional<u32> anchorMs;
    /// Eased from the animation's place at each edge to the held one over this
    /// many milliseconds, by `BlendWeight`. 0: held from edge to edge.
    u32 easeMs = 0;
    /// The largest drift left between keys, as a share of the rig's height.
    f32 tolerance = 0.005f;
    /// A place and a turn to hold instead of the anchor's (MCP's `ik_reach`).
    std::optional<Vector3f> place;
    std::optional<Quaternion> turn;
    /// Where a limb's knee or elbow swings, and a chain's length for an End of
    /// no limb, as Auto IK's own.
    std::optional<Vector3f> pole;
    u32 chainLength = 0;
};

/// What a hold did.
struct HoldReport {
    /// The farthest any End stands from its held place, and the largest turn
    /// off its held rotation, over a sample every 33 ms of the range.
    f32 worstMove = 0.0f;
    f32 worstTurnDeg = 0.0f;
    /// Stretches the limb could not reach, from and to, in milliseconds: it
    /// straightened toward the place and stopped short.
    std::vector<std::pair<u32, u32>> outOfReach;
    /// Times keyed.
    u32 keys = 0;
    /// Ends neither a limb nor a chain could turn, left as they were.
    std::vector<u32> refused;
};

/// @p ends held in @p clip from @p fromMs to @p toMs (K4). Solved at the key
/// times of the limbs' joints and every joint above them inside the range and
/// at both edges, then wherever an End still drifts past the tolerance. A limb
/// a stage drives at a weight above 0 has its goal keyed to the place instead
/// of its bones. Keys outside the range are left as they are. One entry.
AnimEdit HoldEnds(wem::Document& document, u32 model, u32 clip, std::span<const u32> ends, u32 fromMs, u32 toMs,
                  const HoldOptions& options, HoldReport* report = nullptr);

} // namespace whiteout::flakes::edit

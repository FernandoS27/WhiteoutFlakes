#pragma once

// ============================================================================
// The motion trail (EDIT_MODE_READABILITY_DESIGN.md §10.2): where a node GOES
// over a clip, as one path, rather than where it is at one frame.
//
// Sampled by the rule the extents measure an animation's bounds by — a fill
// every 33 ms, the clip's end, and the keys — so a trail and an extent cannot
// disagree about what the motion is. The keys here are the node's OWN
// transform keys, which are what the trail draws as dots and what §10.3 lets
// the user drag.
//
// Device-free: a document, a clip and some nodes in, a path per node out, in
// DOCUMENT space. The overlay moves it to render space and draws it.
// ============================================================================

#include "edit/anim_clip_read.h"
#include "edit/anim_sample.h"
#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

class EditSession;

struct TrailSample {
    u32 ms = 0;
    Vector3f position{0, 0, 0};
    /// One of the node's own T, R or S keys is here: a dot, and a handle
    /// (§10.3). Otherwise a fill sample, drawn as a tick, so how far apart the
    /// ticks are says how fast the node is moving.
    bool isKey = false;
};

/// The fill between keys, and the extents' own step (extent_edits.cpp).
inline constexpr u32 kTrailStepMs = 33;
/// The most fill a path has: ten minutes of it. A pose is posed for each.
inline constexpr u32 kMaxTrailFill = 20000;

/// One path per entry of @p nodes, in the order given: every key of that
/// node's own transform channels inside @p clip, a fill every @p stepMs from
/// 0, and the clip's end, ascending; a clip so long that this passes
/// @ref kMaxTrailFill is filled further apart. Positions are the origin of
/// `PoseNodes(...).frame[node]`, the frame the marker stands on.
///
/// One `PoseNodes` per distinct time over ALL the nodes together, which is
/// why this takes the list rather than one node: four trails are one walk of
/// the clip, not four. Every path is empty for a clip that is not the model's.
std::vector<std::vector<TrailSample>> SampleTrails(const wem::Document& document, u32 model,
                                                   u32 clip, std::span<const u32> nodes,
                                                   u32 stepMs = kTrailStepMs);

/// What a cached trail was built from — and, by leaving it out, what it was
/// NOT built from: the playhead. A scrub moves `Timeline().ms` every frame and
/// must not rebuild a single path; an edit, another clip or another selection
/// must (§10.2).
struct TrailKey {
    const EditSession* session = nullptr;
    u32 generation = 0;
    u32 clip = wem::kInvalidIndex;
    std::vector<u32> nodes;
    bool operator==(const TrailKey&) const = default;
};
TrailKey TrailKeyOf(const EditSession& session, std::span<const u32> nodes);

/// §10.4's ghost poses: the key columns either side of @p ms among
/// @p columns — the SELECTION's, as the track bar draws them — nearest first
/// and at most @p count each way. A column AT @p ms is neither: the pose there
/// is the one already on screen.
struct GhostTimes {
    std::vector<u32> before;
    std::vector<u32> after;
    bool operator==(const GhostTimes&) const = default;
};
GhostTimes GhostTimesAround(std::span<const TrackColumn> columns, u32 ms, u32 count);
/// The same at a fixed spacing (EDIT_MODE_ANIMATION_NEXT_PLAN.md P5): every
/// @p stepMs from @p ms, rounded to the millisecond, nearest first, at most
/// @p count each way, none before 0 or past @p durationMs.
GhostTimes GhostTimesStepped(u32 ms, f32 stepMs, u32 count, u32 durationMs);

} // namespace whiteout::flakes::edit

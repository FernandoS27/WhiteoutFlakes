#pragma once

// ============================================================================
// §7's picking rules, over points somebody else projected.
//
// Split out of the overlay so the rules are device-free and testable: no
// renderer, no ImGui context, no document — a span of projected markers and a
// pointer position. `ImVec2` is only the pair of floats the overlay already has
// them in.
//
// The node count is in the tens to low hundreds for a Warcraft III model and a
// few hundred at the ceiling of any format this could later open, so these are
// linear scans and the result is exact against what the user sees.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

inline constexpr u32 kNoPick = 0xFFFFFFFFu;

/// One projected marker, as the picker sees it.
struct PickPoint {
    u32 node = 0;
    ImVec2 screen{0, 0};
    /// View depth, for the nearer-wins tie-break.
    f32 depth = 0.0f;
    /// Higher wins a tie: a light or an emitter sitting on a bone wins, because
    /// the bone is reachable everywhere along its link and they are only
    /// reachable here.
    i32 priority = 0;
    /// False for a node behind the eye or in a family the Display group hid —
    /// which is the point of hiding it.
    bool pickable = false;
    /// The slot in this same span the node's parent link runs to, or @ref
    /// kNoPick for a root (and for a parent that is itself not pickable).
    u32 parentSlot = kNoPick;
    /// Half the width, in pixels, of the body actually drawn for that link — a
    /// bone's fin is as wide as the bone is long. Zero takes the caller's
    /// default radius, which is what a link with no body is.
    f32 linkRadius = 0.0f;
    /// Who a click on that link selects: @ref kNoPick for this node itself,
    /// which is what a link always was, or the PARENT when the link is the
    /// parent's body — a bone's body runs to its one child (node_limbs.h).
    u32 linkOwner = kNoPick;
};

/// One drawn edge of a node's body, projected — a collider's wireframe, an
/// emitter's plane. A collider is mostly lines far from its own pivot, so the
/// point alone is not something a user can aim at: the lines are.
struct PickSegment {
    u32 node = 0;
    ImVec2 a{0, 0};
    ImVec2 b{0, 0};
    /// Half the width the segment was drawn at, in pixels. Where it is wider
    /// than the caller's radius it wins, as a link's `linkRadius` does: the hit
    /// area is what the user can see (EDIT_MODE_READABILITY_DESIGN.md §7).
    f32 radius = 0.0f;
};

/// Nearest marker within @p radius px, or @ref kNoPick.
u32 PickNearestMarker(std::span<const PickPoint> points, ImVec2 at, f32 radius);

/// The owner of the nearest parent→child link within @p radius px — the child,
/// unless the link says otherwise (`linkOwner`) — or within the link's own
/// `linkRadius` where that is wider, so a bone is clickable everywhere it is
/// visible. @ref kNoPick when none is close enough.
u32 PickNearestLink(std::span<const PickPoint> points, ImVec2 at, f32 radius);

/// The node whose drawn body passes nearest @p at, within @p radius px, or
/// @ref kNoPick.
u32 PickNearestBody(std::span<const PickSegment> bodies, ImVec2 at, f32 radius);

/// A marker first, then a link. The order §7's table states: a marker sits on
/// the link that reaches it, and picking the link instead would make the node
/// itself unreachable.
u32 PickAt(std::span<const PickPoint> points, ImVec2 at, f32 markerRadius, f32 linkRadius);

/// A marker first; then whichever LINE is nearer, a link or a body edge. Both
/// are strokes on the screen and neither is reachable only here, so distance is
/// the fair judge — a collider's ring crossing a bone goes to whichever of the
/// two the pointer is actually on.
u32 PickAt(std::span<const PickPoint> points, std::span<const PickSegment> bodies, ImVec2 at,
           f32 markerRadius, f32 linkRadius, f32 bodyRadius);

/// Every pickable node whose projected point is inside the rectangle, ascending.
std::vector<u32> PickInRect(std::span<const PickPoint> points, ImVec2 lo, ImVec2 hi);

/// Every node a marquee's or a lasso's @p outline (pixels) catches, crossing as
/// the element levels' drag is (drag_region.h): its marker inside, or any part
/// of the link that @ref PickNearestLink would give it, or of its drawn body.
/// Ascending.
std::vector<u32> PickInRegion(std::span<const PickPoint> points, std::span<const PickSegment> bodies,
                              std::span<const ImVec2> outline);

} // namespace whiteout::flakes::edit

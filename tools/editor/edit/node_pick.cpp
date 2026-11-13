#include "edit/node_pick.h"

#include "edit/drag_region.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

/// Whether @p at is a place at all. ImGui parks an absent pointer at
/// -FLT_MAX, and the arithmetic below does not merely MISS from there: the
/// projection onto a segment is inf - inf = NaN, every `d > radius` test on a
/// NaN is FALSE, and the first candidate asked answers "hit". So a headless
/// frame, or any caller that forgot to look, would pick an arbitrary node
/// rather than none. The rule belongs here, once, and not in each caller.
bool Aimed(ImVec2 at) {
    return at.x > -FLT_MAX && at.y > -FLT_MAX;
}

f32 Distance(ImVec2 a, ImVec2 b) {
    const f32 dx = a.x - b.x;
    const f32 dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}

/// Distance from @p p to the segment @p a -> @p b.
f32 DistanceToSegment(ImVec2 p, ImVec2 a, ImVec2 b) {
    const f32 vx = b.x - a.x;
    const f32 vy = b.y - a.y;
    const f32 len2 = vx * vx + vy * vy;
    f32 t = 0.0f;
    if (len2 > 1e-8f)
        t = ((p.x - a.x) * vx + (p.y - a.y) * vy) / len2;
    t = std::clamp(t, 0.0f, 1.0f);
    return Distance(p, ImVec2(a.x + vx * t, a.y + vy * t));
}

/// Two hits this close together in pixels are a tie, and the tie-breaks decide.
constexpr f32 kTiePixels = 1.0f;

struct LineHit {
    u32 node = kNoPick;
    f32 distance = 0.0f;
};

LineHit NearestLink(std::span<const PickPoint> points, ImVec2 at, f32 radius) {
    LineHit best;
    if (!Aimed(at))
        return best;
    for (const PickPoint& point : points) {
        if (!point.pickable || point.parentSlot >= points.size())
            continue;
        const PickPoint& parent = points[point.parentSlot];
        if (!parent.pickable)
            continue;
        // The drawn body wins over the caller's default when it is wider: the
        // hit area is what the user can see, not a constant somebody chose.
        const f32 limit = std::max(radius, point.linkRadius);
        const f32 d = DistanceToSegment(at, parent.screen, point.screen);
        if (d > limit)
            continue;
        if (best.node == kNoPick || d < best.distance)
            best = {point.linkOwner != kNoPick ? point.linkOwner : point.node, d};
    }
    return best;
}

LineHit NearestBody(std::span<const PickSegment> bodies, ImVec2 at, f32 radius) {
    LineHit best;
    if (!Aimed(at))
        return best;
    for (const PickSegment& edge : bodies) {
        const f32 d = DistanceToSegment(at, edge.a, edge.b);
        if (d > std::max(radius, edge.radius))
            continue;
        // Two at one distance go to the lower node, not the one listed first:
        // which order the bodies come in is the hover's doing (node_shapes.h).
        if (best.node == kNoPick || d < best.distance || (d == best.distance && edge.node < best.node))
            best = {edge.node, d};
    }
    return best;
}

} // namespace

u32 PickNearestMarker(std::span<const PickPoint> points, ImVec2 at, f32 radius) {
    u32 best = kNoPick;
    if (!Aimed(at))
        return best;
    f32 bestDistance = 0.0f;
    i32 bestPriority = 0;
    f32 bestDepth = 0.0f;
    for (const PickPoint& point : points) {
        if (!point.pickable)
            continue;
        const f32 d = Distance(at, point.screen);
        if (d > radius)
            continue;
        bool better = best == kNoPick;
        if (!better) {
            if (d + kTiePixels < bestDistance) {
                better = true;
            } else if (d - kTiePixels <= bestDistance) {
                // A tie: the kind that is only reachable here wins over the one
                // that is reachable along its link, then the nearer of the two.
                better = point.priority > bestPriority ||
                         (point.priority == bestPriority && point.depth < bestDepth);
            }
        }
        if (better) {
            best = point.node;
            bestDistance = d;
            bestPriority = point.priority;
            bestDepth = point.depth;
        }
    }
    return best;
}

u32 PickNearestLink(std::span<const PickPoint> points, ImVec2 at, f32 radius) {
    return NearestLink(points, at, radius).node;
}

u32 PickNearestBody(std::span<const PickSegment> bodies, ImVec2 at, f32 radius) {
    return NearestBody(bodies, at, radius).node;
}

u32 PickAt(std::span<const PickPoint> points, ImVec2 at, f32 markerRadius, f32 linkRadius) {
    return PickAt(points, {}, at, markerRadius, linkRadius, 0.0f);
}

u32 PickAt(std::span<const PickPoint> points, std::span<const PickSegment> bodies, ImVec2 at,
           f32 markerRadius, f32 linkRadius, f32 bodyRadius) {
    const u32 marker = PickNearestMarker(points, at, markerRadius);
    if (marker != kNoPick)
        return marker;
    const LineHit link = NearestLink(points, at, linkRadius);
    const LineHit body = NearestBody(bodies, at, bodyRadius);
    if (body.node == kNoPick)
        return link.node;
    if (link.node == kNoPick)
        return body.node;
    return body.distance < link.distance ? body.node : link.node;
}

std::vector<u32> PickInRect(std::span<const PickPoint> points, ImVec2 lo, ImVec2 hi) {
    if (lo.x > hi.x)
        std::swap(lo.x, hi.x);
    if (lo.y > hi.y)
        std::swap(lo.y, hi.y);
    std::vector<u32> inside;
    for (const PickPoint& point : points) {
        if (!point.pickable)
            continue;
        if (point.screen.x >= lo.x && point.screen.x <= hi.x && point.screen.y >= lo.y &&
            point.screen.y <= hi.y)
            inside.push_back(point.node);
    }
    std::sort(inside.begin(), inside.end());
    return inside;
}

std::vector<u32> PickInRegion(std::span<const PickPoint> points, std::span<const PickSegment> bodies,
                              std::span<const ImVec2> outline) {
    std::vector<Vector2f> corners;
    corners.reserve(outline.size());
    for (const ImVec2& p : outline)
        corners.push_back(Vector2f{p.x, p.y});
    const DragRegion region(corners);
    std::vector<u32> caught;
    if (region.Empty())
        return caught;
    const auto at = [](ImVec2 p) { return Vector2f{p.x, p.y}; };
    for (const PickPoint& point : points) {
        if (!point.pickable)
            continue;
        if (region.Contains(at(point.screen)))
            caught.push_back(point.node);
        if (point.parentSlot >= points.size() || !points[point.parentSlot].pickable)
            continue;
        if (region.MeetsSegment(at(points[point.parentSlot].screen), at(point.screen)))
            caught.push_back(point.linkOwner != kNoPick ? point.linkOwner : point.node);
    }
    for (const PickSegment& edge : bodies)
        if (region.MeetsSegment(at(edge.a), at(edge.b)))
            caught.push_back(edge.node);
    std::sort(caught.begin(), caught.end());
    caught.erase(std::unique(caught.begin(), caught.end()), caught.end());
    return caught;
}

} // namespace whiteout::flakes::edit

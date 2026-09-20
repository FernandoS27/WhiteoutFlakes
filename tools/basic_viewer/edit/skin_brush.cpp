#include "edit/skin_brush.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

namespace skinning = ::whiteout::models::wem::skinning;

f32 LengthOf(const Vector3f& v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

/// A point's position: its first member's, which every other member is
/// co-located with (§3.2).
Vector3f PositionOf(const skinning::PointTable& points, std::span<const Vector3f> posed,
                    u32 point) {
    const std::span<const u32> members = points.membersOf(point);
    if (members.empty() || members[0] >= posed.size()) {
        return Vector3f{0, 0, 0};
    }
    return posed[members[0]];
}

/// Whether @p point faces @p eye, over its members' normals.
bool FacesEye(const skinning::PointTable& points, std::span<const Vector3f> posed,
              std::span<const Vector3f> normals, u32 point, const Vector3f& eye) {
    if (normals.empty()) {
        return true;
    }
    for (const u32 vertex : points.membersOf(point)) {
        if (vertex >= normals.size() || vertex >= posed.size()) {
            continue;
        }
        const Vector3f& at = posed[vertex];
        const Vector3f toward{eye.x - at.x, eye.y - at.y, eye.z - at.z};
        const Vector3f& normal = normals[vertex];
        if (normal.x * toward.x + normal.y * toward.y + normal.z * toward.z > 0.0f) {
            // A seam's two sides can disagree, and one member facing the eye is
            // enough: the point IS on the surface the user is pointing at.
            return true;
        }
    }
    return false;
}

} // namespace

f32 FalloffAt(BrushFalloff falloff, f32 t) {
    t = std::clamp(t, 0.0f, 1.0f);
    switch (falloff) {
    case BrushFalloff::Constant:
        return 1.0f;
    case BrushFalloff::Linear:
        return 1.0f - t;
    case BrushFalloff::Smooth:
    default:
        break;
    }
    const f32 s = 1.0f - t;
    return s * s * (3.0f - 2.0f * s);
}

BrushDab DabAt(const skinning::PointTable& points, std::span<const Vector3f> posed,
               std::span<const Vector3f> normals, u32 seed, const Vector3f& centre, f32 radius,
               const BrushState& brush, const Vector3f& eye) {
    BrushDab dab;
    if (points.pointCount == 0 || posed.empty() || !(radius > 0.0f)) {
        return dab;
    }

    const auto take = [&](u32 point, f32 distance) {
        if (brush.frontFacesOnly && !FacesEye(points, posed, normals, point, eye)) {
            return;
        }
        dab.points.push_back(point);
        dab.strength.push_back(brush.strength * FalloffAt(brush.falloff, distance / radius));
    };

    if (brush.footprint == BrushFootprint::Through) {
        for (u32 point = 0; point < points.pointCount; ++point) {
            const Vector3f at = PositionOf(points, posed, point);
            const f32 distance =
                LengthOf(Vector3f{at.x - centre.x, at.y - centre.y, at.z - centre.z});
            if (distance <= radius) {
                take(point, distance);
            }
        }
        return dab;
    }

    // Connected: a walk over the welded ring from the point under the pointer,
    // stopped at the sphere's edge. A thin shell's two sides are joined across
    // its rim, so painting a cape paints both sides, as it should (§7.1).
    if (seed >= points.pointCount) {
        return dab;
    }
    std::vector<u8> seen(points.pointCount, 0);
    std::vector<u32> queue;
    queue.push_back(seed);
    seen[seed] = 1;
    for (std::size_t head = 0; head < queue.size(); ++head) {
        const u32 point = queue[head];
        const Vector3f at = PositionOf(points, posed, point);
        const f32 distance =
            LengthOf(Vector3f{at.x - centre.x, at.y - centre.y, at.z - centre.z});
        if (distance > radius) {
            // Past the edge: it is not written, and the walk does not go on
            // through it. That is what keeps the dab on this side of a fold.
            continue;
        }
        take(point, distance);
        for (const u32 next : points.ringOf(point)) {
            if (next < points.pointCount && seen[next] == 0) {
                seen[next] = 1;
                queue.push_back(next);
            }
        }
    }
    // The scope is walked in ring order, which is neither sorted nor what a
    // caller comparing two dabs would expect. Sorting it keeps both spans in
    // step, so it is one permutation of the pair rather than a sort of each.
    std::vector<u32> order(dab.points.size());
    for (u32 i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(),
              [&](u32 a, u32 b) { return dab.points[a] < dab.points[b]; });
    BrushDab sorted;
    sorted.points.reserve(order.size());
    sorted.strength.reserve(order.size());
    for (const u32 i : order) {
        sorted.points.push_back(dab.points[i]);
        sorted.strength.push_back(dab.strength[i]);
    }
    return sorted;
}

std::vector<Vector3f> PosedNormals(std::span<const Vector3f> posed,
                                   std::span<const u32> triangleVertex) {
    std::vector<Vector3f> normals(posed.size(), Vector3f{0, 0, 0});
    for (std::size_t corner = 0; corner + 2 < triangleVertex.size(); corner += 3) {
        const u32 a = triangleVertex[corner];
        const u32 b = triangleVertex[corner + 1];
        const u32 c = triangleVertex[corner + 2];
        if (a >= posed.size() || b >= posed.size() || c >= posed.size()) {
            continue;
        }
        const Vector3f u{posed[b].x - posed[a].x, posed[b].y - posed[a].y,
                         posed[b].z - posed[a].z};
        const Vector3f v{posed[c].x - posed[a].x, posed[c].y - posed[a].y,
                         posed[c].z - posed[a].z};
        // Not normalised: the cross product's length is twice the triangle's
        // area, which is the weight a vertex normal wants anyway.
        const Vector3f face{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z,
                            u.x * v.y - u.y * v.x};
        for (const u32 vertex : {a, b, c}) {
            normals[vertex].x += face.x;
            normals[vertex].y += face.y;
            normals[vertex].z += face.z;
        }
    }
    for (Vector3f& normal : normals) {
        const f32 length = LengthOf(normal);
        if (length > 0.0f) {
            normal.x /= length;
            normal.y /= length;
            normal.z /= length;
        }
    }
    return normals;
}

} // namespace whiteout::flakes::edit

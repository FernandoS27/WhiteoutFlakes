#include "edit/element_pick.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/geometry/triangulation.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace skinning = ::whiteout::models::wem::skinning;

bool Finite(const Vector3f& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

/// @p p (document space) in clip space, through document -> render -> clip.
struct Clip {
    f32 x = 0, y = 0, z = 0, w = 0;
};
Clip ToClip(const Matrix44f& toClip, const Vector3f& p) {
    const auto& c = toClip.data;
    return {p.x * c[0][0] + p.y * c[1][0] + p.z * c[2][0] + c[3][0],
            p.x * c[0][1] + p.y * c[1][1] + p.z * c[2][1] + c[3][1],
            p.x * c[0][2] + p.y * c[1][2] + p.z * c[2][2] + c[3][2],
            p.x * c[0][3] + p.y * c[1][3] + p.z * c[2][3] + c[3][3]};
}

/// Pixels from the viewport's corner, y down; false behind the eye.
bool ToPixels(const Matrix44f& toClip, const Vector2f& viewport, const Vector3f& p, Vector2f& out) {
    const Clip c = ToClip(toClip, p);
    if (!(c.w > 1e-6f))
        return false;
    out = {(c.x / c.w * 0.5f + 0.5f) * viewport.x, (0.5f - c.y / c.w * 0.5f) * viewport.y};
    return true;
}

bool InPolygon(std::span<const Vector2f> polygon, f32 x, f32 y) {
    if (polygon.size() < 3)
        return false;
    bool inside = false;
    for (usize i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
        const Vector2f& a = polygon[i];
        const Vector2f& b = polygon[j];
        if ((a.y > y) == (b.y > y))
            continue;
        const f32 at = (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x;
        if (x < at)
            inside = !inside;
    }
    return inside;
}

/// @p p (document space) in NDC, y up; false behind the eye.
bool ToNdc(const Matrix44f& toClip, const Vector3f& p, Vector2f& out) {
    const Clip c = ToClip(toClip, p);
    if (!(c.w > 1e-6f))
        return false;
    out = {c.x / c.w, c.y / c.w};
    return true;
}

/// The view's shared pieces: where the eye is in document space, and the
/// projection from document space.
struct Frame {
    Matrix44f toClip;
    Matrix44f toDocument;
    Vector3f eye;
    /// The view's direction where it is orthographic, unit; zero otherwise.
    Vector3f sight{0, 0, 0};
    Vector3f origin;
    Vector3f direction;
    bool ok = false;
};
Frame FrameOf(const PickView& view) {
    Frame f;
    f.toClip = view.documentToRender * view.viewProjection;
    f.toDocument = Matrix44f::inverse(view.documentToRender);
    f.eye = ::whiteout::transform_point(view.eye, f.toDocument);
    const Vector3f sight = ::whiteout::transform_normal(view.sight, f.toDocument);
    f.sight = sight.length_squared() > 0.0f ? sight.normalized() : Vector3f{0, 0, 0};
    f.origin = ::whiteout::transform_point(view.origin, f.toDocument);
    f.direction = ::whiteout::transform_normal(view.direction, f.toDocument);
    f.ok = Finite(f.eye) && Finite(f.origin) && Finite(f.direction);
    return f;
}

/// Whether @p at is reached by the eye before any other surface: a face that
/// touches one of @p own's vertices is the element's own and hides nothing.
/// Stops a hair short of the point, as Skin's `PointVisible` does.
bool Visible(std::span<const PickTarget> targets, const Frame& f, u32 mesh, const Vector3f& at,
             std::span<const u32> own) {
    // Orthographic, the sight line starts straight behind the point.
    const Vector3f eye = f.sight.length_squared() > 0.0f ? at - f.sight * (at - f.eye).dot(f.sight) : f.eye;
    const Vector3f ray = at - eye;
    if (!(ray.length() > 1e-6f))
        return true;
    const f32 tMax = 1.0f - 1e-3f;
    const f32 tMin = 1e-4f;
    for (const PickTarget& t : targets) {
        if (!t.cast || t.cast->bvh.empty())
            continue;
        const geom::RayHit hit = t.cast->bvh.raycast(eye, ray, tMin, tMax);
        if (!hit.hit())
            continue;
        if (t.mesh != mesh)
            return false;
        bool touches = false;
        for (u32 k = 0; k < 3 && !touches; ++k) {
            const u32 corner = t.cast->triangleVertex[hit.triangle * 3 + k];
            touches = std::find(own.begin(), own.end(), corner) != own.end();
        }
        if (!touches)
            return false;
    }
    return true;
}

/// The nearest triangle under the pointer, over every target.
struct SurfaceHit {
    const PickTarget* target = nullptr;
    geom::RayHit hit;
};
SurfaceHit CastSurface(std::span<const PickTarget> targets, const Frame& f) {
    SurfaceHit best;
    f32 nearest = std::numeric_limits<f32>::max();
    for (const PickTarget& t : targets) {
        if (!t.cast || t.cast->bvh.empty())
            continue;
        const geom::RayHit hit = t.cast->bvh.raycast(f.origin, f.direction, 0.0f, nearest);
        if (!hit.hit() || hit.distance >= nearest)
            continue;
        nearest = hit.distance;
        best.target = &t;
        best.hit = hit;
    }
    return best;
}

f32 SegmentPixels(Vector2f p, Vector2f a, Vector2f b, f32& along) {
    const f32 dx = b.x - a.x, dy = b.y - a.y;
    const f32 len2 = dx * dx + dy * dy;
    along = len2 > 0.0f ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.0f, 1.0f) : 0.0f;
    const f32 x = a.x + dx * along - p.x, y = a.y + dy * along - p.y;
    return std::sqrt(x * x + y * y);
}

} // namespace

ElementCast BuildElementCast(const wem::Mesh& view) {
    ElementCast cast;
    const auto positions = view.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    cast.positions.assign(positions.begin(), positions.end());
    geom::TriangulateMesh(view, cast.triangleVertex, &cast.triangleFace);
    cast.bvh.build(cast.triangleVertex, cast.positions);
    if (view.hasConnectivity()) {
        const geom::Topology& topology = view.topology();
        cast.edgeVertex.reserve(static_cast<usize>(topology.edgeCount()) * 2);
        cast.edgeBorder.reserve(topology.edgeCount());
        for (u32 e = 0; e < topology.edgeCount(); ++e) {
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            const bool gone = topology.isDeleted(geom::EdgeId(e));
            cast.edgeVertex.push_back(gone ? wem::kInvalidIndex : topology.from(h).value());
            cast.edgeVertex.push_back(gone ? wem::kInvalidIndex : topology.to(h).value());
            cast.edgeBorder.push_back(!gone && topology.isBoundary(geom::EdgeId(e)) ? 1 : 0);
        }
        // A triangle side that is no edge is a diagonal of its polygon, once
        // per pair: each sits between two triangles of the face.
        for (usize t = 0; t < cast.triangleFace.size(); ++t) {
            for (u32 k = 0; k < 3; ++k) {
                const u32 a = cast.triangleVertex[t * 3 + k], b = cast.triangleVertex[t * 3 + (k + 1) % 3];
                if (a > b || topology.findHalfedge(geom::VertexId(a), geom::VertexId(b)).valid())
                    continue;
                cast.diagonalVertex.push_back(a);
                cast.diagonalVertex.push_back(b);
                cast.diagonalFace.push_back(cast.triangleFace[t]);
            }
        }
    }
    return cast;
}

void RefitElementCast(ElementCast& cast, const wem::Mesh& view) {
    const auto positions = view.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    if (positions.size() != cast.positions.size())
        return;
    cast.positions.assign(positions.begin(), positions.end());
    cast.bvh.refit(cast.positions);
}

ElementPick PickVertex(std::span<const PickTarget> targets, const PickView& view) {
    ElementPick best;
    const Frame f = FrameOf(view);
    if (!f.ok)
        return best;
    // A visible point near the pointer first, so a silhouette vertex can be
    // picked without a surface behind it.
    f32 nearest = kPickVertexPixels;
    for (const PickTarget& t : targets) {
        if (!t.cast || !t.points)
            continue;
        for (u32 p = 0; p < t.points->pointCount; ++p) {
            const std::span<const u32> members = t.points->membersOf(p);
            if (members.empty() || members.front() >= t.cast->positions.size())
                continue;
            const Vector3f& at = t.cast->positions[members.front()];
            Vector2f px;
            if (!ToPixels(f.toClip, view.viewport, at, px))
                continue;
            const f32 d = std::hypot(px.x - view.pointer.x, px.y - view.pointer.y);
            if (d >= nearest)
                continue;
            if (!view.through && !Visible(targets, f, t.mesh, at, members))
                continue;
            nearest = d;
            best = {t.mesh, p, d};
        }
    }
    if (best.Hit())
        return best;
    // Else the corner of the hit triangle nearest by barycentric weight: the
    // nearest point of the face, measured on the surface.
    const SurfaceHit s = CastSurface(targets, f);
    if (!s.target || !s.target->points)
        return best;
    const f32 w[3] = {1.0f - s.hit.u - s.hit.v, s.hit.u, s.hit.v};
    const u32 k = w[0] >= w[1] && w[0] >= w[2] ? 0u : (w[1] >= w[2] ? 1u : 2u);
    const u32 vertex = s.target->cast->triangleVertex[s.hit.triangle * 3 + k];
    return {s.target->mesh, s.target->points->pointOfVertex(vertex), 0.0f};
}

ElementPick PickSnapPoint(std::span<const PickTarget> targets, const PickView& view,
                          std::span<const std::vector<u32>> moving, Vector3f& at) {
    ElementPick best;
    const Frame f = FrameOf(view);
    if (!f.ok)
        return best;
    f32 nearest = kSnapPixels;
    for (const PickTarget& t : targets) {
        if (!t.cast || !t.points)
            continue;
        const std::vector<u32>* skip = t.mesh < moving.size() ? &moving[t.mesh] : nullptr;
        for (u32 p = 0; p < t.points->pointCount; ++p) {
            const std::span<const u32> members = t.points->membersOf(p);
            if (members.empty() || members.front() >= t.cast->positions.size())
                continue;
            bool moved = false;
            for (const u32 v : members)
                moved = moved || (skip && std::binary_search(skip->begin(), skip->end(), v));
            if (moved)
                continue;
            const Vector3f& point = t.cast->positions[members.front()];
            Vector2f px;
            if (!ToPixels(f.toClip, view.viewport, point, px))
                continue;
            const f32 d = std::hypot(px.x - view.pointer.x, px.y - view.pointer.y);
            if (d >= nearest || (!view.through && !Visible(targets, f, t.mesh, point, members)))
                continue;
            nearest = d;
            best = {t.mesh, p, d};
            at = point;
        }
    }
    return best;
}

ElementPick PickEdge(std::span<const PickTarget> targets, const PickView& view, bool bordersOnly) {
    ElementPick best;
    const Frame f = FrameOf(view);
    if (!f.ok)
        return best;
    f32 nearest = kPickEdgePixels;
    for (const PickTarget& t : targets) {
        if (!t.cast)
            continue;
        const ElementCast& c = *t.cast;
        const u32 edges = static_cast<u32>(c.edgeBorder.size());
        for (u32 e = 0; e < edges; ++e) {
            if (bordersOnly && c.edgeBorder[e] == 0)
                continue;
            const u32 a = c.edgeVertex[e * 2], b = c.edgeVertex[e * 2 + 1];
            if (a >= c.positions.size() || b >= c.positions.size())
                continue;
            Vector2f pa, pb;
            if (!ToPixels(f.toClip, view.viewport, c.positions[a], pa) ||
                !ToPixels(f.toClip, view.viewport, c.positions[b], pb))
                continue;
            f32 along = 0.0f;
            const f32 d = SegmentPixels(view.pointer, pa, pb, along);
            if (d >= nearest)
                continue;
            // Visible at its closest point (`node_pick.h`'s pattern).
            const Vector3f at = c.positions[a] + (c.positions[b] - c.positions[a]) * along;
            const u32 own[2] = {a, b};
            if (!view.through && !Visible(targets, f, t.mesh, at, own))
                continue;
            nearest = d;
            best = {t.mesh, e, d};
        }
    }
    return best;
}

ElementPick PickDiagonal(std::span<const PickTarget> targets, const PickView& view) {
    ElementPick best;
    const Frame f = FrameOf(view);
    if (!f.ok)
        return best;
    f32 nearest = kPickEdgePixels;
    for (const PickTarget& t : targets) {
        if (!t.cast)
            continue;
        const ElementCast& c = *t.cast;
        for (u32 d = 0; d < c.diagonalFace.size(); ++d) {
            const u32 a = c.diagonalVertex[d * 2], b = c.diagonalVertex[d * 2 + 1];
            Vector2f pa, pb;
            if (a >= c.positions.size() || b >= c.positions.size() ||
                !ToPixels(f.toClip, view.viewport, c.positions[a], pa) ||
                !ToPixels(f.toClip, view.viewport, c.positions[b], pb))
                continue;
            f32 along = 0.0f;
            const f32 px = SegmentPixels(view.pointer, pa, pb, along);
            if (px >= nearest)
                continue;
            const Vector3f at = c.positions[a] + (c.positions[b] - c.positions[a]) * along;
            const u32 own[2] = {a, b};
            if (!view.through && !Visible(targets, f, t.mesh, at, own))
                continue;
            nearest = px;
            best = {t.mesh, d, px};
        }
    }
    return best;
}

ElementPick PickPolygon(std::span<const PickTarget> targets, const PickView& view) {
    const Frame f = FrameOf(view);
    if (!f.ok)
        return {};
    const SurfaceHit s = CastSurface(targets, f);
    if (!s.target)
        return {};
    return {s.target->mesh, s.target->cast->triangleFace[s.hit.triangle], 0.0f};
}

std::vector<ElementRegion> PickElementsInPolygon(std::span<const PickTarget> targets, const PickView& view,
                                                 MeshLevel level, std::span<const Vector2f> polygon) {
    std::vector<ElementRegion> caught;
    const Frame f = FrameOf(view);
    if (!f.ok || polygon.size() < 3)
        return caught;
    for (const PickTarget& t : targets) {
        if (!t.cast || !t.points)
            continue;
        const ElementCast& c = *t.cast;
        const skinning::PointTable& points = *t.points;
        // Per point: inside the region, and seen.
        std::vector<u8> inside(points.pointCount, 0);
        for (u32 p = 0; p < points.pointCount; ++p) {
            for (const u32 v : points.membersOf(p)) {
                if (v >= c.positions.size())
                    continue;
                Vector2f ndc;
                if (ToNdc(f.toClip, c.positions[v], ndc) && InPolygon(polygon, ndc.x, ndc.y)) {
                    inside[p] = 1;
                    break;
                }
            }
        }
        const auto pointOf = [&](u32 vertex) { return points.pointOfVertex(vertex); };
        const auto in = [&](u32 vertex) {
            const u32 p = pointOf(vertex);
            return p < inside.size() && inside[p] != 0;
        };
        ElementRegion region;
        region.mesh = t.mesh;
        if (level == MeshLevel::Vertex) {
            for (u32 p = 0; p < points.pointCount; ++p) {
                if (inside[p] == 0)
                    continue;
                const std::span<const u32> members = points.membersOf(p);
                if (!view.through && (members.empty() || members.front() >= c.positions.size() ||
                                      !Visible(targets, f, t.mesh, c.positions[members.front()], members)))
                    continue;
                region.elements.push_back(p);
            }
        } else if (level == MeshLevel::Edge || level == MeshLevel::Border) {
            const u32 edges = static_cast<u32>(c.edgeBorder.size());
            for (u32 e = 0; e < edges; ++e) {
                if (level == MeshLevel::Border && c.edgeBorder[e] == 0)
                    continue;
                const u32 a = c.edgeVertex[e * 2], b = c.edgeVertex[e * 2 + 1];
                if (a >= c.positions.size() || b >= c.positions.size() || !in(a) || !in(b))
                    continue;
                const u32 own[2] = {a, b};
                if (!view.through && !Visible(targets, f, t.mesh, (c.positions[a] + c.positions[b]) * 0.5f, own))
                    continue;
                region.elements.push_back(e);
            }
        } else if (level == MeshLevel::Polygon) {
            // A face is caught only with every point inside: its triangles'
            // corners, face by face.
            std::vector<u8> all;
            std::vector<Vector3f> centre;
            std::vector<u32> count;
            // `TriangulateMesh` emits a face's triangles together: its range.
            std::vector<u32> firstTri, endTri;
            for (usize tri = 0; tri < c.triangleFace.size(); ++tri) {
                const u32 face = c.triangleFace[tri];
                if (face >= all.size()) {
                    all.resize(face + 1, 2);
                    centre.resize(face + 1, Vector3f{0, 0, 0});
                    count.resize(face + 1, 0);
                    firstTri.resize(face + 1, static_cast<u32>(tri));
                    endTri.resize(face + 1, static_cast<u32>(tri));
                }
                if (count[face] == 0)
                    firstTri[face] = static_cast<u32>(tri);
                endTri[face] = static_cast<u32>(tri + 1);
                for (u32 k = 0; k < 3; ++k) {
                    const u32 v = c.triangleVertex[tri * 3 + k];
                    const bool vin = in(v);
                    all[face] = all[face] == 2 ? (vin ? 1 : 0) : (all[face] != 0 && vin ? 1 : 0);
                    if (v < c.positions.size()) {
                        centre[face] = centre[face] + c.positions[v];
                        ++count[face];
                    }
                }
            }
            for (u32 face = 0; face < all.size(); ++face) {
                if (all[face] != 1 || count[face] == 0)
                    continue;
                if (!view.through) {
                    // The face's own triangles hide nothing of it.
                    const std::span<const u32> own(c.triangleVertex.data() + firstTri[face] * 3,
                                                   (endTri[face] - firstTri[face]) * 3);
                    if (!Visible(targets, f, t.mesh, centre[face] * (1.0f / static_cast<f32>(count[face])), own))
                        continue;
                }
                region.elements.push_back(face);
            }
        }
        if (!region.elements.empty())
            caught.push_back(std::move(region));
    }
    return caught;
}

} // namespace whiteout::flakes::edit

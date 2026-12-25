#include "edit/element_pick.h"

#include "edit/drag_region.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/geometry/triangulation.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace skinning = ::whiteout::models::wem::skinning;

bool Finite(const Vector3f& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

/// Pixels from the viewport's corner, y down; false behind the eye.
bool ToPixels(const Matrix44f& toClip, const Vector2f& viewport, const Vector3f& p, Vector2f& out) {
    Vector2f ndc;
    if (!FrontPoint(ToClipPoint(toClip, p), ndc))
        return false;
    out = {(ndc.x * 0.5f + 0.5f) * viewport.x, (0.5f - ndc.y * 0.5f) * viewport.y};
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

bool Locked(const ElementCast& cast, u32 face) {
    return face < cast.lockedFaces.size() && cast.lockedFaces[face] != 0;
}

/// The nearest triangle under the pointer, over every target.
struct SurfaceHit {
    const PickTarget* target = nullptr;
    geom::RayHit hit;

    bool Locked() const {
        return target && edit::Locked(*target->cast, target->cast->triangleFace[hit.triangle]);
    }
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

/// The faces a region shows with Select Through off, per target, per face
/// slot: each the first surface a ray through some sample of the region meets,
/// every few pixels, so a face counts by the part of it the eye sees inside.
std::vector<std::vector<u8>> FacesSeen(std::span<const PickTarget> targets, const PickView& view, const Frame& f,
                                       const DragRegion& area) {
    std::vector<std::vector<u8>> seen(targets.size());
    const Vector2f lo = area.Low(), hi = area.High();
    const f32 wide = (hi.x - lo.x) * 0.5f * view.viewport.x;
    const f32 tall = (hi.y - lo.y) * 0.5f * view.viewport.y;
    if (!(wide > 0.0f) || !(tall > 0.0f))
        return seen;
    // No closer than two pixels, and no more than ~16k rays however big the drag.
    const f32 step = std::max(2.0f, std::sqrt(wide * tall / 16384.0f));
    const u32 columns = static_cast<u32>(std::ceil(wide / step));
    const u32 rows = static_cast<u32>(std::ceil(tall / step));
    const Matrix44f back = Matrix44f::inverse(f.toClip);
    const auto& m = back.data;
    const bool flat = f.sight.length_squared() > 0.0f;
    for (u32 r = 0; r < rows; ++r) {
        for (u32 k = 0; k < columns; ++k) {
            const f32 x = lo.x + (hi.x - lo.x) * (static_cast<f32>(k) + 0.5f) / static_cast<f32>(columns);
            const f32 y = lo.y + (hi.y - lo.y) * (static_cast<f32>(r) + 0.5f) / static_cast<f32>(rows);
            if (!area.Contains({x, y}))
                continue;
            // A point the sample covers, at a depth every convention puts in
            // front of the eye; the ray is the eye's through it, as `Visible`'s is.
            constexpr f32 z = 0.5f;
            const f32 w = x * m[0][3] + y * m[1][3] + z * m[2][3] + m[3][3];
            if (!(std::abs(w) > 1e-20f))
                continue;
            const Vector3f at{(x * m[0][0] + y * m[1][0] + z * m[2][0] + m[3][0]) / w,
                              (x * m[0][1] + y * m[1][1] + z * m[2][1] + m[3][1]) / w,
                              (x * m[0][2] + y * m[1][2] + z * m[2][2] + m[3][2]) / w};
            const Vector3f origin = flat ? at - f.sight * (at - f.eye).dot(f.sight) : f.eye;
            const Vector3f direction = flat ? f.sight : at - f.eye;
            if (!Finite(origin) || !Finite(direction))
                continue;
            f32 nearest = std::numeric_limits<f32>::max();
            usize hitTarget = targets.size();
            u32 hitTriangle = 0;
            for (usize i = 0; i < targets.size(); ++i) {
                const PickTarget& t = targets[i];
                if (!t.cast || t.cast->bvh.empty())
                    continue;
                const geom::RayHit hit = t.cast->bvh.raycast(origin, direction, 0.0f, nearest);
                if (!hit.hit() || hit.distance >= nearest)
                    continue;
                nearest = hit.distance;
                hitTarget = i;
                hitTriangle = hit.triangle;
            }
            if (hitTarget == targets.size())
                continue;
            const u32 face = targets[hitTarget].cast->triangleFace[hitTriangle];
            std::vector<u8>& faces = seen[hitTarget];
            if (face >= faces.size())
                faces.resize(face + 1, 0);
            faces[face] = 1;
        }
    }
    return seen;
}

/// How far the pointer is from @p a – @p b on screen, in pixels, and where its
/// nearest point is along the 3D segment, the divide by w undone. Cut where the
/// overlay cuts what it draws (`kMeshOverlayNearW`), so an edge reaching behind
/// the eye still picks by the part on screen; in doubles, since that cut end
/// lands far off it. False when all of it is behind the eye.
bool SegmentNear(const Matrix44f& toClip, const PickView& view, const Vector3f& a, const Vector3f& b,
                 f32& pixels, f32& along) {
    constexpr f64 kNearW = 1e-4;
    const ClipPoint ca = ToClipPoint(toClip, a), cb = ToClipPoint(toClip, b);
    const bool aIn = ca.w > kNearW, bIn = cb.w > kNearW;
    if (!aIn && !bIn)
        return false;
    const f64 dw = static_cast<f64>(cb.w) - ca.w;
    const f64 cut = aIn == bIn ? 0.0 : (kNearW - ca.w) / dw;
    const f64 t0 = aIn ? 0.0 : cut, t1 = bIn ? 1.0 : cut;
    f64 px[2], py[2], w[2];
    const f64 ends[2] = {t0, t1};
    for (u32 k = 0; k < 2; ++k) {
        const f64 t = ends[k];
        w[k] = ca.w + dw * t;
        px[k] = (0.5 + 0.5 * (ca.x + (static_cast<f64>(cb.x) - ca.x) * t) / w[k]) * view.viewport.x;
        py[k] = (0.5 - 0.5 * (ca.y + (static_cast<f64>(cb.y) - ca.y) * t) / w[k]) * view.viewport.y;
    }
    const f64 dx = px[1] - px[0], dy = py[1] - py[0];
    const f64 len2 = dx * dx + dy * dy;
    const f64 s =
        len2 > 0.0 ? std::clamp(((view.pointer.x - px[0]) * dx + (view.pointer.y - py[0]) * dy) / len2, 0.0, 1.0)
                   : 0.0;
    const f64 x = px[0] + dx * s - view.pointer.x, y = py[0] + dy * s - view.pointer.y;
    pixels = static_cast<f32>(std::sqrt(x * x + y * y));
    const f64 u = s * w[0] / ((1.0 - s) * w[1] + s * w[0]);
    along = static_cast<f32>(t0 + (t1 - t0) * u);
    return std::isfinite(pixels) && std::isfinite(along);
}

/// The best within reach of each kind (§4.4's ranking): in sight, and hidden,
/// which only Select Through reaches.
struct Ranked {
    ElementPick seen;
    ElementPick hidden;
    f32 reach;
    bool through;
    bool xray;

    Ranked(f32 r, const PickView& view) : reach(r), through(view.through), xray(view.xray) {}
    /// Whether one @p pixels away could still win either.
    bool Wants(f32 pixels) const {
        return pixels < (seen.Hit() ? seen.pixels : reach) ||
               (through && pixels < (hidden.Hit() ? hidden.pixels : reach));
    }
    void Offer(const ElementPick& pick, bool inSight) {
        if (!inSight && !through)
            return;
        ElementPick& slot = inSight ? seen : hidden;
        if (pick.pixels < (slot.Hit() ? slot.pixels : reach))
            slot = pick;
    }
    /// @p onFace: the face under the pointer's nearest, or none.
    ElementPick Choose(const ElementPick& onFace) const {
        if (xray && seen.Hit() && hidden.Hit())
            return hidden.pixels + 1.5f < seen.pixels ? hidden : seen;
        if (seen.Hit())
            return seen;
        if (xray && hidden.Hit())
            return hidden;
        return onFace.Hit() ? onFace : hidden;
    }
};

/// The triangles of the face @p triangle belongs to: `TriangulateMesh` emits a
/// face's together.
std::pair<usize, usize> FaceRun(const ElementCast& c, u32 triangle) {
    const u32 face = c.triangleFace[triangle];
    usize first = triangle, end = triangle + 1;
    while (first > 0 && c.triangleFace[first - 1] == face)
        --first;
    while (end < c.triangleFace.size() && c.triangleFace[end] == face)
        ++end;
    return {first, end};
}

/// Views are made on tasks too.
u64 NextStamp() {
    static std::atomic<u64> last{0};
    return ++last;
}

} // namespace

ElementCast BuildElementCast(const wem::Mesh& view) {
    ElementCast cast;
    cast.stamp = NextStamp();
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
        cast.faceEdgeFirst.reserve(static_cast<usize>(topology.faceCount()) + 1);
        for (u32 f = 0; f < topology.faceCount(); ++f) {
            cast.faceEdgeFirst.push_back(static_cast<u32>(cast.faceEdges.size()));
            if (topology.isDeleted(geom::FaceId(f)))
                continue;
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                cast.faceEdges.push_back(geom::Topology::edge(h).value());
        }
        cast.faceEdgeFirst.push_back(static_cast<u32>(cast.faceEdges.size()));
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

ElementCast VisibleCast(const ElementCast& source, const wem::skinning::PointTable& points,
                        std::span<const u8> hiddenFaces) {
    auto result = source;
    result.visiblePoints.assign(points.pointCount, 0);
    result.triangleFace.clear();
    result.triangleVertex.clear();
    std::vector<u8> edges(source.edgeBorder.size());
    for (usize t = 0; t < source.triangleFace.size(); ++t) {
        const u32 f = source.triangleFace[t];
        if (f < hiddenFaces.size() && hiddenFaces[f])
            continue;
        result.triangleFace.push_back(f);
        for (usize j = 0; j < 3; ++j) {
            const u32 v = source.triangleVertex[3 * t + j];
            result.triangleVertex.push_back(v);
            result.visiblePoints[points.pointOfVertex(v)] = 1;
        }
        if (f + 1 < source.faceEdgeFirst.size())
            for (u32 i = source.faceEdgeFirst[f]; i < source.faceEdgeFirst[f + 1]; ++i)
                edges[source.faceEdges[i]] = 1;
    }
    // Preserve the view's edge and diagonal ids even when a whole face disappears.
    for (usize e = 0; e < edges.size(); ++e)
        if (!edges[e])
            result.edgeVertex[2 * e] = result.edgeVertex[2 * e + 1] = wem::kInvalidIndex;
    for (usize d = 0; d < source.diagonalFace.size(); ++d) {
        const u32 f = source.diagonalFace[d];
        if (f < hiddenFaces.size() && hiddenFaces[f])
            result.diagonalVertex[2 * d] = result.diagonalVertex[2 * d + 1] = wem::kInvalidIndex;
    }
    result.bvh.build(result.triangleVertex, result.positions);
    return result;
}

ElementCast SourceCast(const ElementCast& source, const wem::skinning::PointTable& points,
                       std::span<const u8> lockedFaces) {
    ElementCast result = source;
    result.lockedFaces.assign(lockedFaces.begin(), lockedFaces.end());
    if (result.visiblePoints.empty())
        result.visiblePoints.assign(points.pointCount, 1);
    // A point or an edge the source shares, on a seam, is the source's.
    std::vector<u8> locked(points.pointCount, 0);
    std::vector<u8> free(points.pointCount, 0);
    for (usize k = 0; k < source.triangleVertex.size(); ++k)
        (Locked(result, source.triangleFace[k / 3]) ? locked : free)[points.pointOfVertex(source.triangleVertex[k])] = 1;
    for (u32 p = 0; p < points.pointCount; ++p)
        if (locked[p] && !free[p])
            result.visiblePoints[p] = 0;
    std::vector<u8> edges(source.edgeBorder.size(), 0);
    for (u32 f = 0; f + 1 < source.faceEdgeFirst.size(); ++f)
        if (!Locked(result, f))
            for (u32 i = source.faceEdgeFirst[f]; i < source.faceEdgeFirst[f + 1]; ++i)
                edges[source.faceEdges[i]] = 1;
    for (usize e = 0; e < edges.size(); ++e)
        if (!edges[e])
            result.edgeVertex[2 * e] = result.edgeVertex[2 * e + 1] = wem::kInvalidIndex;
    for (usize d = 0; d < source.diagonalFace.size(); ++d)
        if (Locked(result, source.diagonalFace[d]))
            result.diagonalVertex[2 * d] = result.diagonalVertex[2 * d + 1] = wem::kInvalidIndex;
    return result;
}

std::vector<u8> Unpickable(const ElementCast& cast, MeshLevel level) {
    std::vector<u8> barred;
    if (cast.visiblePoints.empty())
        return barred;
    if (level == MeshLevel::Vertex) {
        for (const u8 visible : cast.visiblePoints)
            barred.push_back(visible ? 0 : 1);
    } else if (level == MeshLevel::Polygon) {
        // A hidden face has no triangle left; a locked one keeps its own.
        barred.assign(cast.faceEdgeFirst.empty() ? 0 : cast.faceEdgeFirst.size() - 1, 1);
        for (const u32 f : cast.triangleFace)
            if (f < barred.size() && !Locked(cast, f))
                barred[f] = 0;
    } else {
        for (usize e = 0; e < cast.edgeBorder.size(); ++e)
            barred.push_back(cast.edgeVertex[2 * e] == wem::kInvalidIndex ? 1 : 0);
    }
    return barred;
}

void RefitElementCast(ElementCast& cast, const wem::Mesh& view) {
    RefitElementCast(cast, view.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex));
}

void RefitElementCast(ElementCast& cast, std::span<const Vector3f> positions) {
    // A UV edit's mesh stands where it stood: the same shape, stamp and all.
    if (positions.size() != cast.positions.size() ||
        std::memcmp(positions.data(), cast.positions.data(), positions.size_bytes()) == 0)
        return;
    cast.positions.assign(positions.begin(), positions.end());
    cast.bvh.refit(cast.positions);
    cast.stamp = NextStamp();
}

ElementPick PickVertex(std::span<const PickTarget> targets, const PickView& view) {
    ElementPick best;
    const Frame f = FrameOf(view);
    if (!f.ok)
        return best;
    // A point near the pointer first, so a silhouette vertex can be picked
    // without a surface behind it.
    Ranked ranked(kPickVertexPixels, view);
    for (const PickTarget& t : targets) {
        if (!t.cast || !t.points)
            continue;
        for (u32 p = 0; p < t.points->pointCount; ++p) {
            if (!t.cast->visiblePoints.empty() && !t.cast->visiblePoints[p])
                continue;
            const std::span<const u32> members = t.points->membersOf(p);
            if (members.empty() || members.front() >= t.cast->positions.size())
                continue;
            const Vector3f& at = t.cast->positions[members.front()];
            Vector2f px;
            if (!ToPixels(f.toClip, view.viewport, at, px))
                continue;
            const f32 d = std::hypot(px.x - view.pointer.x, px.y - view.pointer.y);
            if (!ranked.Wants(d))
                continue;
            ranked.Offer({t.mesh, p, d}, Visible(targets, f, t.mesh, at, members));
        }
    }
    // Else the corner of the face under the pointer nearest it on screen.
    const SurfaceHit s = CastSurface(targets, f);
    if (s.target && s.target->points && !s.Locked()) {
        const ElementCast& c = *s.target->cast;
        const auto [first, end] = FaceRun(c, s.hit.triangle);
        f32 nearest = std::numeric_limits<f32>::max();
        for (usize k = first * 3; k < end * 3; ++k) {
            Vector2f px;
            const u32 v = c.triangleVertex[k];
            if (v >= c.positions.size() || !ToPixels(f.toClip, view.viewport, c.positions[v], px))
                continue;
            const f32 d = std::hypot(px.x - view.pointer.x, px.y - view.pointer.y);
            if (d < nearest) {
                nearest = d;
                best = {s.target->mesh, s.target->points->pointOfVertex(v), d};
            }
        }
    }
    return ranked.Choose(best);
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
            if (!t.cast->visiblePoints.empty() && !t.cast->visiblePoints[p])
                continue;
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

bool PickFeature(std::span<const PickTarget> targets, const PickView& view,
                 std::span<const std::vector<u32>> moving, SnapFeature feature, Vector3f& at) {
    if (feature == SnapFeature::Vertex)
        return PickSnapPoint(targets, view, moving, at).Hit();
    const auto frame = FrameOf(view);
    if (!frame.ok)
        return false;
    const auto excluded = [&](u32 m, u32 v) {
        return m < moving.size() && std::binary_search(moving[m].begin(), moving[m].end(), v);
    };
    if (feature == SnapFeature::Surface || feature == SnapFeature::FaceCenter) {
        const auto hit = CastSurface(targets, frame);
        if (!hit.target)
            return false;
        const auto& c = *hit.target->cast;
        const u32 face = c.triangleFace[hit.hit.triangle];
        if (face + 1 >= c.faceEdgeFirst.size())
            return false;
        Vector3f sum{0, 0, 0};
        u32 count = 0;
        for (u32 j = c.faceEdgeFirst[face]; j < c.faceEdgeFirst[face + 1]; ++j)
            for (u32 side = 0; side < 2; ++side) {
                const u32 v = c.edgeVertex[c.faceEdges[j] * 2 + side];
                if (v >= c.positions.size() || excluded(hit.target->mesh, v))
                    return false;
                sum = sum + c.positions[v];
                ++count;
            }
        if (!count)
            return false;
        at = feature == SnapFeature::Surface ? frame.origin + frame.direction * hit.hit.distance
                                             : sum * (1.f / static_cast<f32>(count));
        return true;
    }
    f32 best = kSnapPixels;
    for (const auto& target : targets) {
        if (!target.cast)
            continue;
        const auto& c = *target.cast;
        for (usize j = 0; j + 1 < c.edgeVertex.size(); j += 2) {
            const u32 ids[] = {c.edgeVertex[j], c.edgeVertex[j + 1]};
            if (ids[0] >= c.positions.size() || ids[1] >= c.positions.size() ||
                excluded(target.mesh, ids[0]) || excluded(target.mesh, ids[1]))
                continue;
            const auto a = c.positions[ids[0]], b = c.positions[ids[1]];
            f32 d, t;
            if (!SegmentNear(frame.toClip, view, a, b, d, t) || d >= best)
                continue;
            const auto point = a + (b - a) * (feature == SnapFeature::Midpoint ? 0.5f : t);
            if (!view.through && !Visible(targets, frame, target.mesh, point, ids))
                continue;
            best = d;
            at = point;
        }
    }
    return best < kSnapPixels;
}

ElementPick PickEdge(std::span<const PickTarget> targets, const PickView& view, bool bordersOnly) {
    ElementPick best;
    const Frame f = FrameOf(view);
    if (!f.ok)
        return best;
    Ranked ranked(kPickEdgePixels, view);
    for (const PickTarget& t : targets) {
        if (!t.cast)
            continue;
        const ElementCast& c = *t.cast;
        const u32 edges = static_cast<u32>(c.edgeBorder.size());
        for (u32 e = 0; e < edges; ++e) {
            if (bordersOnly && c.edgeBorder[e] == 0)
                continue;
            const u32 a = c.edgeVertex[e * 2], b = c.edgeVertex[e * 2 + 1];
            f32 d = 0.0f, along = 0.0f;
            if (a >= c.positions.size() || b >= c.positions.size() ||
                !SegmentNear(f.toClip, view, c.positions[a], c.positions[b], d, along) ||
                !ranked.Wants(d))
                continue;
            // In sight at its closest point (`node_pick.h`'s pattern).
            const Vector3f at = c.positions[a] + (c.positions[b] - c.positions[a]) * along;
            const u32 own[2] = {a, b};
            ranked.Offer({t.mesh, e, d}, Visible(targets, f, t.mesh, at, own));
        }
    }
    // Else the edge of the face under the pointer nearest it on screen.
    const SurfaceHit s = CastSurface(targets, f);
    const u32 face = s.target ? s.target->cast->triangleFace[s.hit.triangle] : wem::kInvalidIndex;
    if (s.target && !s.Locked() && face + 1 < s.target->cast->faceEdgeFirst.size()) {
        const ElementCast& c = *s.target->cast;
        f32 nearest = std::numeric_limits<f32>::max();
        for (u32 k = c.faceEdgeFirst[face]; k < c.faceEdgeFirst[face + 1]; ++k) {
            const u32 e = c.faceEdges[k];
            if (e >= c.edgeBorder.size() || (bordersOnly && c.edgeBorder[e] == 0))
                continue;
            const u32 a = c.edgeVertex[e * 2], b = c.edgeVertex[e * 2 + 1];
            f32 d = 0.0f, along = 0.0f;
            if (a < c.positions.size() && b < c.positions.size() &&
                SegmentNear(f.toClip, view, c.positions[a], c.positions[b], d, along) && d < nearest) {
                nearest = d;
                best = {s.target->mesh, e, d};
            }
        }
    }
    return ranked.Choose(best);
}

CutPick PickCutTarget(std::span<const PickTarget> targets, const PickView& view, f32 dpi,
                      u32 divisions) {
    // Selection falls back to the nearest corner anywhere on a face. Cut
    // needs the actual distance so that corner cannot swallow the edge.
    const ElementPick vertex = PickVertex(targets, view);
    const bool nearVertex = vertex.Hit() && vertex.pixels <= kPickVertexPixels * dpi;
    const ElementPick edge = PickEdge(targets, view, false);
    if (edge.Hit() && edge.pixels <= kSnapPixels * dpi) {
        for (const PickTarget& target : targets) {
            if (target.mesh != edge.mesh || !target.cast)
                continue;
            const ElementCast& c = *target.cast;
            const Vector3f a = c.positions[c.edgeVertex[2 * edge.element]];
            const Vector3f b = c.positions[c.edgeVertex[2 * edge.element + 1]];
            // Project the geometric midpoint, which can differ from halfway on screen.
            Vector2f px;
            if (ToPixels(view.documentToRender * view.viewProjection, view.viewport, (a + b) * 0.5f, px)) {
                const f32 d = std::hypot(px.x - view.pointer.x, px.y - view.pointer.y);
                if (d <= kSnapPixels * dpi && (!nearVertex || d < vertex.pixels))
                    return {edge, false, true};
            }
            f32 distance = 0, t = 0;
            if (!nearVertex &&
                SegmentNear(view.documentToRender * view.viewProjection, view, a, b, distance, t)) {
                if (divisions > 1) {
                    const auto n = static_cast<f32>(divisions);
                    t = std::clamp(std::round(t * n), 1.0f, n - 1) / n;
                }
                return {edge, false, t == 0.5f, t};
            }
            break;
        }
    }
    return nearVertex ? CutPick{vertex, true} : CutPick{};
}

ElementPick PickDiagonal(std::span<const PickTarget> targets, const PickView& view) {
    ElementPick best;
    const Frame f = FrameOf(view);
    if (!f.ok)
        return best;
    Ranked ranked(kPickEdgePixels, view);
    const SurfaceHit s = CastSurface(targets, f);
    const u32 face = s.target ? s.target->cast->triangleFace[s.hit.triangle] : wem::kInvalidIndex;
    f32 nearest = std::numeric_limits<f32>::max();
    for (const PickTarget& t : targets) {
        if (!t.cast)
            continue;
        const ElementCast& c = *t.cast;
        for (u32 d = 0; d < c.diagonalFace.size(); ++d) {
            const u32 a = c.diagonalVertex[d * 2], b = c.diagonalVertex[d * 2 + 1];
            f32 px = 0.0f, along = 0.0f;
            if (a >= c.positions.size() || b >= c.positions.size() ||
                !SegmentNear(f.toClip, view, c.positions[a], c.positions[b], px, along))
                continue;
            // Else a diagonal of the face under the pointer, nearest first.
            if (&t == s.target && c.diagonalFace[d] == face && px < nearest) {
                nearest = px;
                best = {t.mesh, d, px};
            }
            if (!ranked.Wants(px))
                continue;
            const Vector3f at = c.positions[a] + (c.positions[b] - c.positions[a]) * along;
            const u32 own[2] = {a, b};
            ranked.Offer({t.mesh, d, px}, Visible(targets, f, t.mesh, at, own));
        }
    }
    return ranked.Choose(best);
}

ElementPick PickPolygon(std::span<const PickTarget> targets, const PickView& view, Vector3f* at) {
    const Frame f = FrameOf(view);
    if (!f.ok)
        return {};
    const SurfaceHit s = CastSurface(targets, f);
    if (!s.target || s.Locked())
        return {};
    if (at)
        *at = f.origin + f.direction * s.hit.distance;
    return {s.target->mesh, s.target->cast->triangleFace[s.hit.triangle], 0.0f};
}

std::vector<ElementRegion> PickElementsInPolygon(std::span<const PickTarget> targets, const PickView& view,
                                                 MeshLevel level, std::span<const Vector2f> polygon) {
    std::vector<ElementRegion> caught;
    const Frame f = FrameOf(view);
    const DragRegion area(polygon);
    if (!f.ok || area.Empty())
        return caught;
    const std::vector<std::vector<u8>> seen = level == MeshLevel::Polygon && !view.through
                                                  ? FacesSeen(targets, view, f, area)
                                                  : std::vector<std::vector<u8>>{};
    std::vector<ClipPoint> clip;
    std::vector<Vector2f> ring;
    for (usize ti = 0; ti < targets.size(); ++ti) {
        const PickTarget& t = targets[ti];
        if (!t.cast || !t.points)
            continue;
        const ElementCast& c = *t.cast;
        const skinning::PointTable& points = *t.points;
        clip.resize(c.positions.size());
        for (usize v = 0; v < c.positions.size(); ++v)
            clip[v] = ToClipPoint(f.toClip, c.positions[v]);
        ElementRegion region;
        region.mesh = t.mesh;
        if (level == MeshLevel::Vertex) {
            for (u32 p = 0; p < points.pointCount; ++p) {
                if (!c.visiblePoints.empty() && !c.visiblePoints[p])
                    continue;
                const std::span<const u32> members = points.membersOf(p);
                bool inside = false;
                for (const u32 v : members) {
                    Vector2f ndc;
                    if (v < clip.size() && FrontPoint(clip[v], ndc) && area.Contains(ndc)) {
                        inside = true;
                        break;
                    }
                }
                if (!inside)
                    continue;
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
                FrontSegment segment;
                if (a >= clip.size() || b >= clip.size() || !CutToFront(clip[a], clip[b], segment))
                    continue;
                f32 s = 0.5f;
                if (!area.MeetsSegment(segment.a, segment.b, view.through ? nullptr : &s))
                    continue;
                // Seen where it is inside, not at its middle, which may be out.
                const u32 own[2] = {a, b};
                const Vector3f at = c.positions[a] + (c.positions[b] - c.positions[a]) * segment.Along(s);
                if (!view.through && !Visible(targets, f, t.mesh, at, own))
                    continue;
                region.elements.push_back(e);
            }
        } else if (level == MeshLevel::Polygon) {
            // A face is caught by any of its triangles meeting the region, and,
            // unless Select Through, seen there: a ray through the region meets
            // it first or, for a face finer than the rays, its centre is in
            // sight. `TriangulateMesh` emits a face's triangles together.
            const std::vector<u8>* shown = ti < seen.size() ? &seen[ti] : nullptr;
            for (usize first = 0; first < c.triangleFace.size();) {
                const u32 face = c.triangleFace[first];
                usize end = first;
                while (end < c.triangleFace.size() && c.triangleFace[end] == face)
                    ++end;
                const std::span<const u32> own(c.triangleVertex.data() + first * 3, (end - first) * 3);
                first = end;
                if (Locked(c, face) || std::any_of(own.begin(), own.end(), [&](u32 v) { return v >= clip.size(); }))
                    continue;
                bool meets = false;
                for (usize k = 0; k < own.size() && !meets; k += 3) {
                    const ClipPoint corners[3] = {clip[own[k]], clip[own[k + 1]], clip[own[k + 2]]};
                    FrontNdc(corners, ring);
                    meets = area.MeetsPolygon(ring);
                }
                if (!meets)
                    continue;
                if (!view.through && !(shown && face < shown->size() && (*shown)[face] != 0)) {
                    Vector3f centre{0, 0, 0};
                    for (const u32 v : own)
                        centre = centre + c.positions[v];
                    if (!Visible(targets, f, t.mesh, centre * (1.0f / static_cast<f32>(own.size())), own))
                        continue;
                }
                region.elements.push_back(face);
            }
            std::sort(region.elements.begin(), region.elements.end());
            region.elements.erase(std::unique(region.elements.begin(), region.elements.end()), region.elements.end());
        }
        if (!region.elements.empty())
            caught.push_back(std::move(region));
    }
    return caught;
}

} // namespace whiteout::flakes::edit

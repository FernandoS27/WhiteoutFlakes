#include "edit/uv_pick.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/uv/layout.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

/// Two candidates this close, in pixels, are the same place: the seam-vertex
/// and stack rules decide between them.
constexpr f32 kSamePlacePx = 0.5f;

/// Even-odd, so a lasso that crosses itself reads as the eye reads it.
bool Inside(std::span<const Vector2f> polygon, const Vector2f& p) {
    bool in = false;
    for (usize i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
        const Vector2f& a = polygon[i];
        const Vector2f& b = polygon[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
            in = !in;
    }
    return in;
}

std::span<const u32> FaceWedges(const UvPickTarget& t, u32 face) {
    if (face + 1 >= t.faceOffsets.size())
        return {};
    return std::span<const u32>(t.faceWedges.data() + t.faceOffsets[face], t.faceOffsets[face + 1] - t.faceOffsets[face]);
}

bool PointInFace(const UvPickTarget& t, u32 face, const Vector2f& p) {
    const std::span<const u32> wedges = FaceWedges(t, face);
    if (wedges.size() < 3)
        return false;
    std::vector<Vector2f> polygon;
    polygon.reserve(wedges.size());
    for (const u32 w : wedges)
        polygon.push_back(t.wedgeUv[w]);
    return Inside(polygon, p);
}

/// The islands with a face under @p p.
std::vector<u32> IslandsUnder(const UvPickTarget& t, const Vector2f& p) {
    std::vector<u32> out;
    for (u32 f = 0; f + 1 < t.faceOffsets.size(); ++f)
        if (PointInFace(t, f, p)) {
            const u32 island = t.islands.islandOf(f);
            if (island != wem::kInvalidIndex)
                out.push_back(island);
        }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

f32 SegmentDistance(const Vector2f& a, const Vector2f& b, const Vector2f& p) {
    const Vector2f d = b - a;
    const f32 len2 = d.x * d.x + d.y * d.y;
    const f32 t = len2 > 0.0f ? std::clamp(((p.x - a.x) * d.x + (p.y - a.y) * d.y) / len2, 0.0f, 1.0f) : 0.0f;
    const Vector2f q = a + d * t;
    return std::sqrt((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y));
}

/// Every face of @p island's stack.
std::vector<u32> StackFaces(const UvPickTarget& t, u32 island) {
    std::vector<u32> faces;
    const u32 stack = island < t.stackOf.size() ? t.stackOf[island] : island;
    for (u32 i = 0; i < t.islands.count; ++i)
        if ((i < t.stackOf.size() ? t.stackOf[i] : i) == stack)
            for (const u32 f : t.islands.facesOf(i))
                faces.push_back(f);
    std::sort(faces.begin(), faces.end());
    return faces;
}

std::vector<u32> WedgeCorners(const UvPickTarget& t, u32 wedge) {
    const std::span<const u32> corners = t.islands.cornersOf(wedge);
    std::vector<u32> out(corners.begin(), corners.end());
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

u32 UvEdgeSide(const wem::Mesh& view, const uv::UvIslands& islands, u32 h) {
    const geom::Topology& topology = view.topology();
    if (h >= topology.halfedgeCount())
        return h;
    const geom::HalfedgeId side(h);
    const geom::HalfedgeId other = topology.opposite(side);
    if (!topology.face(other).valid() || !topology.face(side).valid())
        return h;
    const bool joined = islands.wedgeOf(side) == islands.wedgeOf(topology.next(other)) &&
                        islands.wedgeOf(topology.next(side)) == islands.wedgeOf(other);
    return joined ? std::min(h, other.value()) : h;
}

UvPickTarget MakeUvPickTarget(const wem::Mesh& view, u32 set, u32 mesh) {
    UvPickTarget t;
    t.mesh = mesh;
    if (!view.hasConnectivity())
        return t;
    t.islands = uv::BuildUvIslands(view, set);
    const geom::Topology& topology = view.topology();
    const std::span<const Vector2f> uvs = view.attributes.get<const Vector2f>(geom::names::uv(set), geom::Domain::Halfedge);

    t.wedgeUv.assign(t.islands.wedgeCount, Vector2f{0.0f, 0.0f});
    for (u32 w = 0; w < t.islands.wedgeCount; ++w) {
        const std::span<const u32> corners = t.islands.cornersOf(w);
        if (!corners.empty() && corners.front() < uvs.size())
            t.wedgeUv[w] = uvs[corners.front()];
    }

    t.faceOffsets.assign(1, 0);
    for (u32 f = 0; f < topology.faceCount(); ++f) {
        if (!topology.isDeleted(geom::FaceId(f)))
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                t.faceWedges.push_back(t.islands.wedgeOf(h));
        t.faceOffsets.push_back(static_cast<u32>(t.faceWedges.size()));
    }

    for (u32 h = 0; h < topology.halfedgeCount(); ++h) {
        const geom::HalfedgeId side(h);
        if (topology.isDeleted(side) || !topology.face(side).valid() || UvEdgeSide(view, t.islands, h) != h)
            continue;
        t.edgeHalfedge.push_back(h);
        t.edgeWedges.push_back(t.islands.wedgeOf(side));
        t.edgeWedges.push_back(t.islands.wedgeOf(topology.next(side)));
    }

    // A stack is named by its lowest island.
    t.stackOf.resize(t.islands.count);
    for (u32 i = 0; i < t.islands.count; ++i)
        t.stackOf[i] = i;
    for (const std::vector<u32>& stack : uv::FindStacks(view, t.islands, set)) {
        const u32 lowest = *std::min_element(stack.begin(), stack.end());
        for (const u32 i : stack)
            t.stackOf[i] = lowest;
    }
    return t;
}

UvPickResult PickUvAt(std::span<const UvPickTarget> targets, const Vector2f& point, f32 dotPx, f32 edgePx,
                      f32 pixelsPerUv, UvLevel level) {
    UvPickResult out;
    if (level == UvLevel::Vertex || level == UvLevel::Edge) {
        // Nearest first; among the ones in the same place, the one whose
        // island is under the pointer (the seam-vertex rule).
        struct Candidate {
            f32 px = std::numeric_limits<f32>::max();
            u32 target = wem::kInvalidIndex;
            u32 index = wem::kInvalidIndex;
            bool underPointer = false;
        };
        Candidate best;
        for (u32 ti = 0; ti < targets.size(); ++ti) {
            const UvPickTarget& t = targets[ti];
            const std::vector<u32> under = IslandsUnder(t, point);
            const auto isUnder = [&](u32 wedge) {
                const u32 island = wedge < t.islands.wedgeIsland.size() ? t.islands.wedgeIsland[wedge] : wem::kInvalidIndex;
                return std::binary_search(under.begin(), under.end(), island);
            };
            const auto consider = [&](f32 px, u32 index, bool isOnIsland) {
                const bool better = px + kSamePlacePx < best.px ||
                                    (std::abs(px - best.px) <= kSamePlacePx && isOnIsland && !best.underPointer);
                if (better)
                    best = {px, ti, index, isOnIsland};
            };
            if (level == UvLevel::Vertex) {
                for (u32 w = 0; w < t.wedgeUv.size(); ++w) {
                    const Vector2f d = t.wedgeUv[w] - point;
                    const f32 px = std::sqrt(d.x * d.x + d.y * d.y) * pixelsPerUv;
                    if (px <= dotPx)
                        consider(px, w, isUnder(w));
                }
            } else {
                for (u32 e = 0; e < t.edgeHalfedge.size(); ++e) {
                    const u32 a = t.edgeWedges[e * 2];
                    const u32 b = t.edgeWedges[e * 2 + 1];
                    if (a >= t.wedgeUv.size() || b >= t.wedgeUv.size())
                        continue;
                    const f32 px = SegmentDistance(t.wedgeUv[a], t.wedgeUv[b], point) * pixelsPerUv;
                    if (px <= edgePx)
                        consider(px, e, isUnder(a));
                }
            }
        }
        if (best.target == wem::kInvalidIndex)
            return out;
        const UvPickTarget& t = targets[best.target];
        out.mesh = t.mesh;
        if (level == UvLevel::Vertex) {
            out.elements = WedgeCorners(t, best.index);
        } else {
            out.elements = {t.edgeHalfedge[best.index]};
        }
        out.primary = out.elements.front();
        return out;
    }

    // Face and Island: the face under the pointer; the first one found, since
    // two faces in one place are a stack and the Island level takes it whole.
    for (const UvPickTarget& t : targets) {
        for (u32 f = 0; f + 1 < t.faceOffsets.size(); ++f) {
            if (!PointInFace(t, f, point))
                continue;
            out.mesh = t.mesh;
            out.primary = f;
            if (level == UvLevel::Face) {
                out.elements = {f};
            } else {
                const u32 island = t.islands.islandOf(f);
                out.elements = island == wem::kInvalidIndex ? std::vector<u32>{f} : StackFaces(t, island);
            }
            return out;
        }
    }
    return out;
}

std::vector<UvPickResult> PickUvInPolygon(std::span<const UvPickTarget> targets, std::span<const Vector2f> polygon,
                                          UvLevel level) {
    std::vector<UvPickResult> out;
    if (polygon.size() < 3)
        return out;
    for (const UvPickTarget& t : targets) {
        UvPickResult region;
        region.mesh = t.mesh;
        std::vector<u8> in(t.wedgeUv.size(), 0);
        for (u32 w = 0; w < t.wedgeUv.size(); ++w)
            in[w] = Inside(polygon, t.wedgeUv[w]) ? 1 : 0;
        switch (level) {
        case UvLevel::Vertex:
            for (u32 w = 0; w < in.size(); ++w)
                if (in[w])
                    for (const u32 c : WedgeCorners(t, w))
                        region.elements.push_back(c);
            break;
        case UvLevel::Edge:
            for (u32 e = 0; e < t.edgeHalfedge.size(); ++e) {
                const u32 a = t.edgeWedges[e * 2];
                const u32 b = t.edgeWedges[e * 2 + 1];
                if (a < in.size() && b < in.size() && in[a] && in[b])
                    region.elements.push_back(t.edgeHalfedge[e]);
            }
            break;
        case UvLevel::Face:
            for (u32 f = 0; f + 1 < t.faceOffsets.size(); ++f) {
                const std::span<const u32> wedges = FaceWedges(t, f);
                if (!wedges.empty() && std::all_of(wedges.begin(), wedges.end(),
                                                   [&](u32 w) { return w < in.size() && in[w]; }))
                    region.elements.push_back(f);
            }
            break;
        case UvLevel::Island: {
            std::vector<u32> islands;
            for (u32 f = 0; f + 1 < t.faceOffsets.size(); ++f) {
                const std::span<const u32> wedges = FaceWedges(t, f);
                if (std::any_of(wedges.begin(), wedges.end(), [&](u32 w) { return w < in.size() && in[w]; }))
                    islands.push_back(t.islands.islandOf(f));
            }
            std::sort(islands.begin(), islands.end());
            islands.erase(std::unique(islands.begin(), islands.end()), islands.end());
            for (const u32 island : islands)
                if (island != wem::kInvalidIndex)
                    for (const u32 f : StackFaces(t, island))
                        region.elements.push_back(f);
            break;
        }
        }
        std::sort(region.elements.begin(), region.elements.end());
        region.elements.erase(std::unique(region.elements.begin(), region.elements.end()), region.elements.end());
        if (!region.elements.empty())
            out.push_back(std::move(region));
    }
    return out;
}

u32 WedgeThroughFace(const wem::Mesh& view, const uv::UvIslands& islands, u32 face, u32 vertex) {
    const geom::Topology& topology = view.topology();
    if (face >= topology.faceCount())
        return wem::kInvalidIndex;
    for (const geom::HalfedgeId h : topology.fh(geom::FaceId(face)))
        if (topology.from(h).value() == vertex)
            return islands.wedgeOf(h);
    return wem::kInvalidIndex;
}

// ---- The 3D view ----------------------------------------------------------------------

UvLevel ClickLevel(UvLevel current, bool autoLevel, bool modifier, bool edgeInReach) {
    if (!autoLevel || modifier)
        return current;
    return edgeInReach ? UvLevel::Edge : UvLevel::Face;
}

namespace {

const UvViewMesh* MeshOf(std::span<const UvViewMesh> meshes, u32 mesh) {
    if (mesh >= meshes.size())
        return nullptr;
    const UvViewMesh& m = meshes[mesh];
    return m.view && m.points && m.target && m.view->hasConnectivity() ? &m : nullptr;
}

/// Every corner of @p vertices, each a corner of a face.
std::vector<u32> CornersOfVertices(const wem::Mesh& view, std::span<const u32> vertices) {
    std::vector<u32> out;
    const geom::Topology& topology = view.topology();
    for (const u32 v : vertices) {
        if (v >= topology.vertexCount())
            continue;
        for (const geom::HalfedgeId h : topology.voh(geom::VertexId(v)))
            if (topology.face(h).valid())
                out.push_back(h.value());
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

/// @p faces grown to their islands, whole.
std::vector<u32> IslandFaces(const UvPickTarget& t, std::span<const u32> faces) {
    std::vector<u32> islands;
    for (const u32 f : faces)
        if (const u32 island = t.islands.islandOf(f); island != wem::kInvalidIndex)
            islands.push_back(island);
    std::sort(islands.begin(), islands.end());
    islands.erase(std::unique(islands.begin(), islands.end()), islands.end());
    std::vector<u32> out;
    for (const u32 island : islands)
        for (const u32 f : t.islands.facesOf(island))
            out.push_back(f);
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

std::vector<u32> UvSidesOfEdges(const wem::Mesh& view, const uv::UvIslands& islands, std::span<const u32> edges) {
    std::vector<u32> out;
    const geom::Topology& topology = view.topology();
    for (const u32 e : edges)
        for (u32 side = 0; side < 2; ++side) {
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), side);
            if (h.index() < topology.halfedgeCount() && topology.face(h).valid())
                out.push_back(UvEdgeSide(view, islands, h.value()));
        }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

namespace {

/// @p h's face and the one across it are one island there.
bool Joined(const geom::Topology& topology, const uv::UvIslands& islands, geom::HalfedgeId h) {
    const geom::HalfedgeId other = topology.opposite(h);
    return topology.face(h).valid() && topology.face(other).valid() &&
           islands.wedgeOf(h) == islands.wedgeOf(topology.next(other)) &&
           islands.wedgeOf(topology.next(h)) == islands.wedgeOf(other);
}

bool IsQuad(const geom::Topology& topology, geom::FaceId face) {
    u32 sides = 0;
    for ([[maybe_unused]] const geom::HalfedgeId h : topology.fh(face))
        ++sides;
    return sides == 4;
}

/// Past @p h's head: the halfedge the grid line goes on with, or invalid where
/// the head is not four quads of one island.
geom::HalfedgeId GridStep(const geom::Topology& topology, const uv::UvIslands& islands, geom::HalfedgeId h) {
    // Round the head, one outgoing halfedge per face.
    const geom::HalfedgeId first = topology.next(h);
    geom::HalfedgeId out = first;
    geom::HalfedgeId across;
    for (u32 k = 0; k < 4; ++k) {
        if (!Joined(topology, islands, out) || !IsQuad(topology, topology.face(out)))
            return {};
        if (k == 1)
            across = out;
        out = topology.next(topology.opposite(out));
    }
    return out == first ? across : geom::HalfedgeId{};
}

} // namespace

std::vector<u32> UvLoopInWindow(const wem::Mesh& view, const uv::UvIslands& islands, u32 side) {
    std::vector<u32> out;
    if (!view.hasConnectivity())
        return out;
    const geom::Topology& topology = view.topology();
    if (side >= topology.halfedgeCount())
        return out;
    geom::HalfedgeId h(side);
    if (!topology.face(h).valid())
        h = topology.opposite(h);
    const u32 guard = topology.halfedgeCount();
    if (!Joined(topology, islands, h)) {
        // The border: round each head to the next side that is not joined.
        geom::HalfedgeId at = h;
        for (u32 steps = 0; steps < guard; ++steps) {
            out.push_back(at.value());
            geom::HalfedgeId next = topology.next(at);
            for (u32 k = 0; k < guard && Joined(topology, islands, next); ++k)
                next = topology.next(topology.opposite(next));
            at = next;
            if (at == h)
                break;
        }
    } else {
        // Both ways from the edge.
        for (const geom::HalfedgeId start : {h, topology.opposite(h)}) {
            geom::HalfedgeId at = start;
            for (u32 steps = 0; steps < guard && at.valid(); ++steps) {
                out.push_back(UvEdgeSide(view, islands, at.value()));
                at = GridStep(topology, islands, at);
                if (at == start)
                    break;
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

UvPickResult PickUvInView(std::span<const PickTarget> targets, const PickView& view,
                          std::span<const UvViewMesh> meshes, UvLevel level, bool doubleClick) {
    UvPickResult out;
    const ElementPick face = PickPolygon(targets, view);
    if (level == UvLevel::Vertex) {
        const ElementPick point = PickVertex(targets, view);
        const UvViewMesh* m = point.Hit() ? MeshOf(meshes, point.mesh) : nullptr;
        if (!m)
            return out;
        const std::span<const u32> members = m->points->membersOf(point.element);
        if (doubleClick) {
            const std::vector<u32> vertices =
                ElementsOfDoubleClick(MeshLevel::Vertex, point.element, *m->view, *m->points);
            out.elements = CornersOfVertices(*m->view, vertices);
        } else {
            // The member of the point in the face under the pointer, and that
            // face's wedge there: the seam-vertex rule. Else its first corner.
            u32 wedge = wem::kInvalidIndex;
            for (const u32 v : members) {
                if (face.Hit() && face.mesh == point.mesh)
                    wedge = WedgeThroughFace(*m->view, m->target->islands, face.element, v);
                if (wedge != wem::kInvalidIndex)
                    break;
            }
            const geom::Topology& topology = m->view->topology();
            for (const u32 v : members) {
                if (wedge != wem::kInvalidIndex)
                    break;
                for (const geom::HalfedgeId h : topology.voh(geom::VertexId(v)))
                    if (topology.face(h).valid()) {
                        wedge = m->target->islands.wedgeOf(h);
                        break;
                    }
            }
            if (wedge != wem::kInvalidIndex)
                out.elements = WedgeCorners(*m->target, wedge);
        }
        if (!out.elements.empty()) {
            out.mesh = point.mesh;
            out.primary = out.elements.front();
        }
        return out;
    }
    if (level == UvLevel::Edge) {
        const ElementPick edge = PickEdge(targets, view, false);
        const UvViewMesh* m = edge.Hit() ? MeshOf(meshes, edge.mesh) : nullptr;
        if (!m)
            return out;
        // The side whose face is under the pointer, else the side with a face
        // at all: the UV edge the click names.
        const geom::Topology& topology = m->view->topology();
        geom::HalfedgeId side = geom::Topology::halfedge(geom::EdgeId(edge.element), 0);
        const geom::HalfedgeId other = topology.opposite(side);
        const bool otherUnder = face.Hit() && face.mesh == edge.mesh && topology.face(other).valid() &&
                                topology.face(other).value() == face.element;
        if (otherUnder || !topology.face(side).valid())
            side = other;
        const u32 named = UvEdgeSide(*m->view, m->target->islands, side.value());
        if (doubleClick) {
            // The Mesh levels' loop on the same edge, as its UV edges.
            const std::vector<u32> loop = ElementsOfDoubleClick(MeshLevel::Edge, edge.element, *m->view, *m->points);
            out.elements = UvSidesOfEdges(*m->view, m->target->islands, loop);
        } else {
            out.elements = {named};
        }
        out.mesh = edge.mesh;
        out.primary = named;
        return out;
    }
    const UvViewMesh* m = face.Hit() ? MeshOf(meshes, face.mesh) : nullptr;
    if (!m)
        return out;
    std::vector<u32> faces = {face.element};
    if (doubleClick)
        faces = ElementsOfDoubleClick(MeshLevel::Polygon, face.element, *m->view, *m->points);
    // One island alone is a 3D-view click; a stack is the window's.
    out.elements = level == UvLevel::Island ? IslandFaces(*m->target, faces) : faces;
    out.mesh = face.mesh;
    out.primary = face.element;
    return out;
}

std::vector<UvPickResult> PickUvInViewPolygon(std::span<const PickTarget> targets, const PickView& view,
                                              std::span<const UvViewMesh> meshes, UvLevel level,
                                              std::span<const Vector2f> polygon) {
    std::vector<UvPickResult> out;
    const MeshLevel at = level == UvLevel::Vertex ? MeshLevel::Vertex
                         : level == UvLevel::Edge ? MeshLevel::Edge
                                                  : MeshLevel::Polygon;
    for (const ElementRegion& region : PickElementsInPolygon(targets, view, at, polygon)) {
        const UvViewMesh* m = MeshOf(meshes, region.mesh);
        if (!m)
            continue;
        UvPickResult one;
        one.mesh = region.mesh;
        switch (level) {
        case UvLevel::Vertex: {
            std::vector<u32> vertices;
            for (const u32 point : region.elements)
                for (const u32 v : m->points->membersOf(point))
                    vertices.push_back(v);
            one.elements = CornersOfVertices(*m->view, vertices);
            break;
        }
        case UvLevel::Edge:
            one.elements = UvSidesOfEdges(*m->view, m->target->islands, region.elements);
            break;
        case UvLevel::Face:
            one.elements = region.elements;
            break;
        case UvLevel::Island:
            one.elements = IslandFaces(*m->target, region.elements);
            break;
        }
        if (!one.elements.empty()) {
            one.primary = one.elements.front();
            out.push_back(std::move(one));
        }
    }
    return out;
}

} // namespace whiteout::flakes::edit

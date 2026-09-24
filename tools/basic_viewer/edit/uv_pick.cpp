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

} // namespace whiteout::flakes::edit

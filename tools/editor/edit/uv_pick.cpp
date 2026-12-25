#include "edit/uv_pick.h"

#include "edit/drag_region.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/skinning/points.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

/// Two candidates this close, in pixels, are the same place: the seam-vertex
/// and stack rules decide between them.
constexpr f32 kSamePlacePx = 0.5f;

std::span<const u32> FaceWedges(const UvPickTarget& t, u32 face) {
    if (face + 1 >= t.faceOffsets.size())
        return {};
    return std::span<const u32>(t.faceWedges.data() + t.faceOffsets[face], t.faceOffsets[face + 1] - t.faceOffsets[face]);
}

std::span<const u32> FaceEdges(const UvPickTarget& t, u32 face) {
    if (face + 1 >= t.faceOffsets.size() || t.faceEdges.size() != t.faceWedges.size())
        return {};
    return std::span<const u32>(t.faceEdges.data() + t.faceOffsets[face], t.faceOffsets[face + 1] - t.faceOffsets[face]);
}

/// Even-odd over the face's own wedges, allocating nothing: a hover runs it
/// on every face near the pointer, every frame.
bool PointInFace(const UvPickTarget& t, u32 face, const Vector2f& p) {
    const std::span<const u32> wedges = FaceWedges(t, face);
    if (wedges.size() < 3)
        return false;
    bool in = false;
    for (usize i = 0, j = wedges.size() - 1; i < wedges.size(); j = i++) {
        const Vector2f& a = t.wedgeUv[wedges[i]];
        const Vector2f& b = t.wedgeUv[wedges[j]];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
            in = !in;
    }
    return in;
}

/// The faces whose bounds may meet [@p low, @p high], ascending and once
/// each: the grid's cells over it, or every face when there is no grid.
std::vector<u32> FacesNear(const UvPickTarget& t, const Vector2f& low, const Vector2f& high) {
    std::vector<u32> out;
    if (t.gridColumns == 0 || t.gridRows == 0) {
        for (u32 f = 0; f + 1 < t.faceOffsets.size(); ++f)
            out.push_back(f);
        return out;
    }
    const f32 right = t.gridLow.x + t.gridCell * static_cast<f32>(t.gridColumns);
    const f32 bottom = t.gridLow.y + t.gridCell * static_cast<f32>(t.gridRows);
    if (high.x < t.gridLow.x || high.y < t.gridLow.y || low.x > right || low.y > bottom)
        return out;
    const auto cellOf = [&](f32 at, f32 from, u32 count) {
        return static_cast<u32>(std::clamp((at - from) / t.gridCell, 0.0f, static_cast<f32>(count - 1)));
    };
    const u32 c0 = cellOf(low.x, t.gridLow.x, t.gridColumns), c1 = cellOf(high.x, t.gridLow.x, t.gridColumns);
    const u32 r0 = cellOf(low.y, t.gridLow.y, t.gridRows), r1 = cellOf(high.y, t.gridLow.y, t.gridRows);
    for (u32 r = r0; r <= r1; ++r)
        for (u32 c = c0; c <= c1; ++c) {
            const u32 cell = r * t.gridColumns + c;
            out.insert(out.end(), t.gridFaces.begin() + t.gridOffsets[cell], t.gridFaces.begin() + t.gridOffsets[cell + 1]);
        }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

/// Classes of elements, joined pair by pair and read back as rings: what the
/// twins of a stack are kept as.
struct Rings {
    std::vector<u32> parent;

    explicit Rings(u32 count) : parent(count) {
        for (u32 i = 0; i < count; ++i)
            parent[i] = i;
    }
    u32 Find(u32 a) {
        while (parent[a] != a) {
            parent[a] = parent[parent[a]];
            a = parent[a];
        }
        return a;
    }
    void Join(u32 a, u32 b) {
        a = Find(a);
        b = Find(b);
        if (a != b)
            parent[std::max(a, b)] = std::min(a, b);
    }
    /// Per element the next of its class, ascending and round again.
    std::vector<u32> Next() {
        const u32 count = static_cast<u32>(parent.size());
        std::vector<u32> next(count);
        std::vector<u32> last(count, wem::kInvalidIndex);
        std::vector<u32> first(count, wem::kInvalidIndex);
        for (u32 i = 0; i < count; ++i) {
            const u32 root = Find(i);
            next[i] = i;
            if (last[root] != wem::kInvalidIndex)
                next[last[root]] = i;
            else
                first[root] = i;
            last[root] = i;
        }
        for (u32 i = 0; i < count; ++i)
            if (first[i] != wem::kInvalidIndex)
                next[last[i]] = first[i];
        return next;
    }
};

/// A cell of a coarse grid over UV space, as a key: twins are looked for in the
/// cells round an element's own, so points a hair apart still meet.
u64 CellKey(i64 x, i64 y) {
    return (static_cast<u64>(static_cast<u32>(x)) << 32) | static_cast<u32>(y);
}
constexpr f32 kTwinCell = 8192.0f;

/// The islands of @p faces with the point in them.
std::vector<u32> IslandsUnder(const UvPickTarget& t, std::span<const u32> faces, const Vector2f& p) {
    std::vector<u32> out;
    for (const u32 f : faces)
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

/// The grid over the faces where their wedges stand: square cells of about two
/// faces each, at most 256 a side.
void LayGrid(UvPickTarget& t) {
    t.gridLow = {0.0f, 0.0f};
    t.gridCell = 1.0f;
    t.gridColumns = t.gridRows = 0;
    t.gridOffsets.clear();
    t.gridFaces.clear();
    const u32 faces = t.faceOffsets.empty() ? 0u : static_cast<u32>(t.faceOffsets.size() - 1);
    u32 live = 0;
    for (u32 f = 0; f < faces; ++f)
        live += t.faceOffsets[f + 1] != t.faceOffsets[f] ? 1u : 0u;
    // Every wedge is a face's.
    Vector2f low{1e30f, 1e30f};
    Vector2f high{-1e30f, -1e30f};
    for (const Vector2f& p : t.wedgeUv) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    if (live == 0 || !std::isfinite(low.x) || !std::isfinite(high.x) || !std::isfinite(low.y) || !std::isfinite(high.y))
        return;
    const f32 width = high.x - low.x;
    const f32 height = high.y - low.y;
    f32 cell = std::sqrt(std::max(width * height, 1e-12f) * 2.0f / static_cast<f32>(live));
    cell = std::max({cell, width / 256.0f, height / 256.0f, 1e-9f});
    t.gridLow = low;
    t.gridCell = cell;
    t.gridColumns = std::clamp(static_cast<u32>(std::ceil(width / cell)), 1u, 256u);
    t.gridRows = std::clamp(static_cast<u32>(std::ceil(height / cell)), 1u, 256u);
    const auto cellAt = [&](f32 v, f32 from, u32 count) {
        return static_cast<u8>(std::clamp((v - from) / cell, 0.0f, static_cast<f32>(count - 1)));
    };
    struct Cells {
        u8 c0, c1, r0, r1;
    };
    std::vector<Cells> over(faces);
    t.gridOffsets.assign(static_cast<usize>(t.gridColumns) * t.gridRows + 1, 0);
    for (u32 f = 0; f < faces; ++f) {
        if (t.faceOffsets[f + 1] == t.faceOffsets[f])
            continue;
        Vector2f a{1e30f, 1e30f}, b{-1e30f, -1e30f};
        for (const u32 w : FaceWedges(t, f)) {
            a = {std::min(a.x, t.wedgeUv[w].x), std::min(a.y, t.wedgeUv[w].y)};
            b = {std::max(b.x, t.wedgeUv[w].x), std::max(b.y, t.wedgeUv[w].y)};
        }
        over[f] = {cellAt(a.x, low.x, t.gridColumns), cellAt(b.x, low.x, t.gridColumns),
                   cellAt(a.y, low.y, t.gridRows), cellAt(b.y, low.y, t.gridRows)};
        for (u32 r = over[f].r0; r <= over[f].r1; ++r)
            for (u32 c = over[f].c0; c <= over[f].c1; ++c)
                ++t.gridOffsets[r * t.gridColumns + c + 1];
    }
    for (usize i = 1; i < t.gridOffsets.size(); ++i)
        t.gridOffsets[i] += t.gridOffsets[i - 1];
    t.gridFaces.assign(t.gridOffsets.back(), 0);
    std::vector<u32> cursor(t.gridOffsets.begin(), t.gridOffsets.end() - 1);
    for (u32 f = 0; f < faces; ++f) {
        if (t.faceOffsets[f + 1] == t.faceOffsets[f])
            continue;
        for (u32 r = over[f].r0; r <= over[f].r1; ++r)
            for (u32 c = over[f].c0; c <= over[f].c1; ++c)
                t.gridFaces[cursor[r * t.gridColumns + c]++] = f;
    }
}

/// The islands' stacks, and the twins of every element in them.
void PairStacks(UvPickTarget& t, const wem::Mesh& view) {
    const geom::Topology& topology = view.topology();
    // A stack is named by its lowest island.
    std::vector<u32> alone(t.islands.count);
    for (u32 i = 0; i < t.islands.count; ++i)
        alone[i] = i;
    const std::vector<std::vector<u32>> stacks = uv::FindStacks(view, t.islands, t.islands.set);
    // None, and none before: every element is still its own twin.
    if (stacks.empty() && t.stackOf == alone && t.faceTwin.size() + 1 == t.faceOffsets.size())
        return;
    t.stackOf = std::move(alone);
    for (const std::vector<u32>& stack : stacks) {
        const u32 lowest = *std::min_element(stack.begin(), stack.end());
        for (const u32 i : stack)
            t.stackOf[i] = lowest;
    }

    // Twins: each element of a stack's lowest island joined to the same
    // element of every other island in it, within twice `FindStacks`' reach.
    const u32 faceSlots = t.faceOffsets.empty() ? 0u : static_cast<u32>(t.faceOffsets.size() - 1);
    Rings faceRings(faceSlots);
    Rings edgeRings(static_cast<u32>(t.edgeHalfedge.size()));
    Rings wedgeRings(t.islands.wedgeCount);
    if (!stacks.empty()) {
        constexpr f32 kSame = 2.0f / 131072.0f;
        const auto close = [&](const Vector2f& a, const Vector2f& b) {
            return std::abs(a.x - b.x) <= kSame && std::abs(a.y - b.y) <= kSame;
        };
        const auto cellOf = [](const Vector2f& p, i64& x, i64& y) {
            x = static_cast<i64>(std::floor(p.x * kTwinCell));
            y = static_cast<i64>(std::floor(p.y * kTwinCell));
        };
        std::vector<std::vector<u32>> wedgesOf(t.islands.count);
        for (u32 w = 0; w < t.islands.wedgeCount; ++w)
            if (w < t.islands.wedgeIsland.size() && t.islands.wedgeIsland[w] < t.islands.count)
                wedgesOf[t.islands.wedgeIsland[w]].push_back(w);
        std::vector<std::vector<u32>> edgesOf(t.islands.count);
        for (u32 e = 0; e < t.edgeHalfedge.size(); ++e) {
            const geom::FaceId f = topology.face(geom::HalfedgeId(t.edgeHalfedge[e]));
            if (const u32 island = f.valid() ? t.islands.islandOf(f.value()) : wem::kInvalidIndex;
                island != wem::kInvalidIndex)
                edgesOf[island].push_back(e);
        }
        const auto centroid = [&](u32 f) {
            Vector2f c{0.0f, 0.0f};
            const std::span<const u32> wedges = FaceWedges(t, f);
            for (const u32 w : wedges)
                c = c + t.wedgeUv[w];
            return wedges.empty() ? c : c * (1.0f / static_cast<f32>(wedges.size()));
        };
        const auto sameFace = [&](u32 f, u32 g) {
            const std::span<const u32> a = FaceWedges(t, f);
            const std::span<const u32> b = FaceWedges(t, g);
            if (a.size() != b.size())
                return false;
            for (const u32 wa : a)
                if (std::none_of(b.begin(), b.end(), [&](u32 wb) { return close(t.wedgeUv[wa], t.wedgeUv[wb]); }))
                    return false;
            return true;
        };
        const auto midpoint = [&](u32 e) {
            return (t.wedgeUv[t.edgeWedges[e * 2]] + t.wedgeUv[t.edgeWedges[e * 2 + 1]]) * 0.5f;
        };
        const auto sameEdge = [&](u32 e, u32 g) {
            const Vector2f& a0 = t.wedgeUv[t.edgeWedges[e * 2]];
            const Vector2f& a1 = t.wedgeUv[t.edgeWedges[e * 2 + 1]];
            const Vector2f& b0 = t.wedgeUv[t.edgeWedges[g * 2]];
            const Vector2f& b1 = t.wedgeUv[t.edgeWedges[g * 2 + 1]];
            return (close(a0, b0) && close(a1, b1)) || (close(a0, b1) && close(a1, b0));
        };
        // Each of @p lead's elements joined to its match among @p other's,
        // looked for in the cells round its place.
        const auto match = [&](const std::vector<u32>& lead, const std::vector<u32>& other, auto&& placeOf,
                               auto&& same, Rings& rings) {
            std::unordered_map<u64, std::vector<u32>> byCell;
            for (const u32 b : other) {
                i64 x, y;
                cellOf(placeOf(b), x, y);
                byCell[CellKey(x, y)].push_back(b);
            }
            for (const u32 a : lead) {
                i64 x, y;
                cellOf(placeOf(a), x, y);
                bool found = false;
                for (i64 dy = -1; dy <= 1 && !found; ++dy)
                    for (i64 dx = -1; dx <= 1 && !found; ++dx) {
                        const auto cell = byCell.find(CellKey(x + dx, y + dy));
                        if (cell == byCell.end())
                            continue;
                        for (const u32 b : cell->second)
                            if (same(a, b)) {
                                rings.Join(a, b);
                                found = true;
                                break;
                            }
                    }
            }
        };
        for (const std::vector<u32>& stack : stacks) {
            const u32 lead = *std::min_element(stack.begin(), stack.end());
            const std::span<const u32> leadFaces = t.islands.facesOf(lead);
            const std::vector<u32> leadFaceList(leadFaces.begin(), leadFaces.end());
            for (const u32 other : stack) {
                if (other == lead)
                    continue;
                const std::span<const u32> otherFaces = t.islands.facesOf(other);
                match(leadFaceList, std::vector<u32>(otherFaces.begin(), otherFaces.end()), centroid, sameFace,
                      faceRings);
                match(edgesOf[lead], edgesOf[other], midpoint, sameEdge, edgeRings);
                match(wedgesOf[lead], wedgesOf[other], [&](u32 w) { return t.wedgeUv[w]; },
                      [&](u32 a, u32 b) { return close(t.wedgeUv[a], t.wedgeUv[b]); }, wedgeRings);
            }
        }
    }
    t.faceTwin = faceRings.Next();
    t.edgeTwin = edgeRings.Next();
    t.wedgeTwin = wedgeRings.Next();
}

} // namespace

bool UvSidesAgree(const wem::Mesh& view, u32 set, u32 edge) {
    const geom::Topology& topology = view.topology();
    const std::span<const Vector2f> uvs =
        view.attributes.get<const Vector2f>(geom::names::uv(set), geom::Domain::Halfedge);
    const geom::HalfedgeId h0 = geom::Topology::halfedge(geom::EdgeId(edge), 0);
    const geom::HalfedgeId h1 = geom::Topology::halfedge(geom::EdgeId(edge), 1);
    if (!topology.face(h0).valid() || !topology.face(h1).valid())
        return false;
    const auto same = [&](geom::HalfedgeId a, geom::HalfedgeId b) {
        return a.index() < uvs.size() && b.index() < uvs.size() && uvs[a.index()].x == uvs[b.index()].x &&
               uvs[a.index()].y == uvs[b.index()].y;
    };
    return same(h0, topology.next(h1)) && same(topology.next(h0), h1);
}

bool UvMarkPending(const wem::Mesh& view, const uv::UvIslands& islands, u32 set, u32 edge) {
    const std::span<const u8> marks = view.attributes.get<const u8>(geom::names::uvSeam(set), geom::Domain::Edge);
    if (edge >= marks.size() || marks[edge] == 0)
        return false;
    const geom::Topology& topology = view.topology();
    const geom::HalfedgeId h0 = geom::Topology::halfedge(geom::EdgeId(edge), 0);
    const geom::HalfedgeId h1 = geom::Topology::halfedge(geom::EdgeId(edge), 1);
    const geom::FaceId a = topology.face(h0);
    const geom::FaceId b = topology.face(h1);
    const bool splits = islands.wedgeOf(h0) != islands.wedgeOf(topology.next(h1)) ||
                        islands.wedgeOf(topology.next(h0)) != islands.wedgeOf(h1);
    return a.valid() && b.valid() && islands.islandOf(a.value()) == islands.islandOf(b.value()) && splits &&
           UvSidesAgree(view, set, edge);
}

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

    std::vector<u32> edgeOfSide(topology.halfedgeCount(), wem::kInvalidIndex);
    for (u32 h = 0; h < topology.halfedgeCount(); ++h) {
        const geom::HalfedgeId side(h);
        if (topology.isDeleted(side) || !topology.face(side).valid() || UvEdgeSide(view, t.islands, h) != h)
            continue;
        edgeOfSide[h] = static_cast<u32>(t.edgeHalfedge.size());
        t.edgeHalfedge.push_back(h);
        t.edgeWedges.push_back(t.islands.wedgeOf(side));
        t.edgeWedges.push_back(t.islands.wedgeOf(topology.next(side)));
    }
    t.faceEdges.reserve(t.faceWedges.size());
    for (u32 f = 0; f < topology.faceCount(); ++f)
        if (!topology.isDeleted(geom::FaceId(f)))
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                t.faceEdges.push_back(edgeOfSide[UvEdgeSide(view, t.islands, h.value())]);

    const std::span<const u8> marks = view.attributes.get<const u8>(geom::names::uvSeam(set), geom::Domain::Edge);
    t.meshEdges.assign(topology.edgeCount(), 0);
    for (u32 e = 0; e < topology.edgeCount(); ++e) {
        const geom::HalfedgeId h0 = geom::Topology::halfedge(geom::EdgeId(e), 0);
        const geom::HalfedgeId h1 = geom::Topology::halfedge(geom::EdgeId(e), 1);
        if (topology.isDeleted(geom::EdgeId(e)))
            continue;
        u8 state = 0;
        if (!topology.face(h0).valid() || !topology.face(h1).valid()) {
            state = UvPickTarget::kEdgeBorder;
        } else if (t.islands.wedgeOf(h0) != t.islands.wedgeOf(topology.next(h1)) ||
                   t.islands.wedgeOf(topology.next(h0)) != t.islands.wedgeOf(h1)) {
            state = UvPickTarget::kEdgeCut;
        }
        if (e < marks.size() && marks[e] != 0) {
            state |= UvPickTarget::kEdgeMarked;
            // A mark cuts its wedges before any solve moves a corner: a slit
            // whose sides still agree is pending, not open.
            if (!(state & UvPickTarget::kEdgeBorder) && UvMarkPending(view, t.islands, set, e))
                state |= UvPickTarget::kEdgePending;
        }
        t.meshEdges[e] = state;
    }

    LayGrid(t);
    PairStacks(t, view);
    return t;
}

bool MoveUvPickTarget(UvPickTarget& t, const wem::Mesh& view, std::span<const u32> corners) {
    if (!view.hasConnectivity())
        return false;
    const geom::Topology& topology = view.topology();
    const std::span<const Vector2f> uvs =
        view.attributes.get<const Vector2f>(geom::names::uv(t.islands.set), geom::Domain::Halfedge);
    const u32 count = topology.halfedgeCount();
    if (t.islands.wedgeOfCorner.size() != count || uvs.size() < count)
        return false;
    const auto was = [&](geom::HalfedgeId h) { return t.wedgeUv[t.islands.wedgeOf(h)]; };
    const auto now = [&](geom::HalfedgeId h) { return uvs[h.index()]; };
    // To the bit, which is what cuts, and as numbers, which a mark waits on.
    const auto agree = [](const Vector2f& a, const Vector2f& b) {
        return (std::memcmp(&a, &b, sizeof(Vector2f)) == 0 ? 1 : 0) | (a.x == b.x && a.y == b.y ? 2 : 0);
    };
    const auto same = [&](geom::HalfedgeId a, geom::HalfedgeId b) {
        return agree(was(a), was(b)) == agree(now(a), now(b));
    };
    for (const u32 c : corners) {
        const geom::HalfedgeId corner(c);
        if (c >= count || t.islands.wedgeOf(corner) == wem::kInvalidIndex)
            return false;
        for (const geom::HalfedgeId h : {corner, topology.prev(corner)}) {
            const geom::HalfedgeId other = topology.opposite(h);
            if (topology.face(other).valid() && !(same(h, topology.next(other)) && same(topology.next(h), other)))
                return false;
        }
    }
    for (const u32 c : corners)
        t.wedgeUv[t.islands.wedgeOf(geom::HalfedgeId(c))] = uvs[c];
    LayGrid(t);
    PairStacks(t, view);
    return true;
}

std::vector<u32> UvTwinRing(const UvPickTarget& t, UvLevel level, u32 element) {
    std::vector<u32> out;
    const auto walk = [&](const std::vector<u32>& next, u32 start, auto&& spell) {
        if (start >= next.size())
            return;
        u32 at = start;
        do {
            out.push_back(spell(at));
            at = next[at];
        } while (at != start && out.size() <= next.size());
    };
    switch (level) {
    case UvLevel::Face:
        walk(t.faceTwin, element, [](u32 f) { return f; });
        break;
    case UvLevel::Edge: {
        const auto it = std::lower_bound(t.edgeHalfedge.begin(), t.edgeHalfedge.end(), element);
        if (it != t.edgeHalfedge.end() && *it == element)
            walk(t.edgeTwin, static_cast<u32>(it - t.edgeHalfedge.begin()), [&](u32 e) { return t.edgeHalfedge[e]; });
        break;
    }
    case UvLevel::Vertex: {
        const u32 w = element < t.islands.wedgeOfCorner.size() ? t.islands.wedgeOfCorner[element] : wem::kInvalidIndex;
        if (w != wem::kInvalidIndex)
            walk(t.wedgeTwin, w, [&](u32 v) {
                const std::span<const u32> corners = t.islands.cornersOf(v);
                return corners.empty() ? wem::kInvalidIndex : corners.front();
            });
        break;
    }
    case UvLevel::Island: {
        const u32 island = t.islands.islandOf(element);
        if (island == wem::kInvalidIndex)
            break;
        const u32 stack = island < t.stackOf.size() ? t.stackOf[island] : island;
        for (u32 i = island, k = 0; k < t.islands.count; ++k, i = (i + 1) % t.islands.count)
            if ((i < t.stackOf.size() ? t.stackOf[i] : i) == stack && !t.islands.facesOf(i).empty())
                out.push_back(t.islands.facesOf(i).front());
        break;
    }
    }
    return out;
}

std::vector<u32> UvElementsOf(const UvPickTarget& t, UvLevel level, u32 element) {
    switch (level) {
    case UvLevel::Vertex: {
        const u32 w = element < t.islands.wedgeOfCorner.size() ? t.islands.wedgeOfCorner[element] : wem::kInvalidIndex;
        return w == wem::kInvalidIndex ? std::vector<u32>{} : WedgeCorners(t, w);
    }
    case UvLevel::Island: {
        const std::span<const u32> faces = t.islands.facesOf(t.islands.islandOf(element));
        return std::vector<u32>(faces.begin(), faces.end());
    }
    case UvLevel::Edge:
    case UvLevel::Face:
        break;
    }
    return {element};
}

void AddUvTwins(UvPickResult& pick, const UvPickTarget& target, UvLevel level) {
    if (pick.empty() || level == UvLevel::Island)
        return;
    std::vector<u32> out;
    for (const u32 element : pick.elements) {
        for (const u32 twin : UvTwinRing(target, level, element))
            for (const u32 e : UvElementsOf(target, level, twin))
                out.push_back(e);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    pick.elements = std::move(out);
}

UvPickResult PickUvAt(std::span<const UvPickTarget* const> targets, const Vector2f& point, f32 dotPx, f32 edgePx,
                      f32 pixelsPerUv, UvLevel level, std::span<const std::vector<u8>> shown) {
    UvPickResult out;
    // Isolate's islands only: a hidden face is never near anything.
    const auto nearFaces = [&](u32 ti, const Vector2f& low, const Vector2f& high) {
        std::vector<u32> faces = FacesNear(*targets[ti], low, high);
        if (ti < shown.size() && !shown[ti].empty()) {
            const UvPickTarget& t = *targets[ti];
            std::erase_if(faces, [&](u32 f) {
                const u32 island = t.islands.islandOf(f);
                return island >= shown[ti].size() || !shown[ti][island];
            });
        }
        return faces;
    };
    if (level == UvLevel::Vertex || level == UvLevel::Edge) {
        // Nearest first; among the ones in the same place, the one whose
        // island is under the pointer (the seam-vertex rule). Only the faces
        // near the pointer can hold anything within reach.
        struct Candidate {
            f32 px = std::numeric_limits<f32>::max();
            u32 target = wem::kInvalidIndex;
            u32 index = wem::kInvalidIndex;
            bool underPointer = false;
        };
        Candidate best;
        const f32 reach = (level == UvLevel::Vertex ? dotPx : edgePx) / std::max(pixelsPerUv, 1e-6f);
        for (u32 ti = 0; ti < targets.size(); ++ti) {
            const UvPickTarget& t = *targets[ti];
            const std::vector<u32> nearby =
                nearFaces(ti, Vector2f{point.x - reach, point.y - reach}, Vector2f{point.x + reach, point.y + reach});
            const std::vector<u32> under = IslandsUnder(t, nearby, point);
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
            // The near faces' wedges or UV edges, ascending, as a walk over
            // all of them would meet them.
            std::vector<u32> candidates;
            for (const u32 f : nearby) {
                const std::span<const u32> items = level == UvLevel::Vertex ? FaceWedges(t, f) : FaceEdges(t, f);
                candidates.insert(candidates.end(), items.begin(), items.end());
            }
            std::sort(candidates.begin(), candidates.end());
            candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
            if (level == UvLevel::Vertex) {
                for (const u32 w : candidates) {
                    if (w >= t.wedgeUv.size())
                        continue;
                    const Vector2f d = t.wedgeUv[w] - point;
                    const f32 px = std::sqrt(d.x * d.x + d.y * d.y) * pixelsPerUv;
                    if (px <= dotPx)
                        consider(px, w, isUnder(w));
                }
            } else {
                for (const u32 e : candidates) {
                    if (e >= t.edgeHalfedge.size())
                        continue;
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
        const UvPickTarget& t = *targets[best.target];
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
    for (u32 ti = 0; ti < targets.size(); ++ti) {
        const UvPickTarget& t = *targets[ti];
        for (const u32 f : nearFaces(ti, point, point)) {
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

UvPickResult PickUvAt(std::span<const UvPickTarget> targets, const Vector2f& point, f32 dotPx, f32 edgePx,
                      f32 pixelsPerUv, UvLevel level) {
    std::vector<const UvPickTarget*> pointers;
    for (const UvPickTarget& t : targets)
        pointers.push_back(&t);
    return PickUvAt(pointers, point, dotPx, edgePx, pixelsPerUv, level);
}

std::vector<UvPickResult> PickUvInPolygon(std::span<const UvPickTarget* const> targets,
                                          std::span<const Vector2f> polygon, UvLevel level,
                                          std::span<const std::vector<u8>> shown) {
    std::vector<UvPickResult> out;
    const DragRegion area(polygon);
    if (area.Empty())
        return out;
    std::vector<Vector2f> ring;
    for (u32 ti = 0; ti < targets.size(); ++ti) {
        const UvPickTarget& t = *targets[ti];
        UvPickResult region;
        region.mesh = t.mesh;
        // A wedge of an island Isolate hides is never inside.
        const bool filtered = ti < shown.size() && !shown[ti].empty();
        const auto hidden = [&](u32 island) {
            return filtered && (island >= shown[ti].size() || !shown[ti][island]);
        };
        const auto wedgeHidden = [&](u32 w) {
            return hidden(w < t.islands.wedgeIsland.size() ? t.islands.wedgeIsland[w] : wem::kInvalidIndex);
        };
        // Crossing (drag_region.h): a face with any part inside.
        const auto faceMeets = [&](u32 f) {
            const std::span<const u32> wedges = FaceWedges(t, f);
            ring.clear();
            for (const u32 w : wedges) {
                if (w >= t.wedgeUv.size())
                    return false;
                ring.push_back(t.wedgeUv[w]);
            }
            return !hidden(t.islands.islandOf(f)) && area.MeetsPolygon(ring);
        };
        switch (level) {
        case UvLevel::Vertex:
            for (u32 w = 0; w < t.wedgeUv.size(); ++w)
                if (area.Contains(t.wedgeUv[w]) && !wedgeHidden(w))
                    for (const u32 c : WedgeCorners(t, w))
                        region.elements.push_back(c);
            break;
        case UvLevel::Edge:
            for (u32 e = 0; e < t.edgeHalfedge.size(); ++e) {
                const u32 a = t.edgeWedges[e * 2];
                const u32 b = t.edgeWedges[e * 2 + 1];
                if (a < t.wedgeUv.size() && b < t.wedgeUv.size() && !wedgeHidden(a) &&
                    area.MeetsSegment(t.wedgeUv[a], t.wedgeUv[b]))
                    region.elements.push_back(t.edgeHalfedge[e]);
            }
            break;
        case UvLevel::Face:
            for (u32 f = 0; f + 1 < t.faceOffsets.size(); ++f)
                if (faceMeets(f))
                    region.elements.push_back(f);
            break;
        case UvLevel::Island: {
            std::vector<u32> islands;
            for (u32 f = 0; f + 1 < t.faceOffsets.size(); ++f)
                if (faceMeets(f))
                    islands.push_back(t.islands.islandOf(f));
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

std::vector<UvPickResult> PickUvInPolygon(std::span<const UvPickTarget> targets, std::span<const Vector2f> polygon,
                                          UvLevel level) {
    std::vector<const UvPickTarget*> pointers;
    for (const UvPickTarget& t : targets)
        pointers.push_back(&t);
    return PickUvInPolygon(pointers, polygon, level);
}

namespace {

/// A polygon's inradius, near enough: twice its area over its perimeter,
/// exact for a triangle and for anything regular.
f32 Inradius(std::span<const Vector2f> ring) {
    f32 area = 0.0f;
    f32 perimeter = 0.0f;
    for (usize i = 0; i < ring.size(); ++i) {
        const Vector2f& a = ring[i];
        const Vector2f& b = ring[(i + 1) % ring.size()];
        area += a.x * b.y - b.x * a.y;
        perimeter += (b - a).length();
    }
    return perimeter > 0.0f ? std::abs(area) / perimeter : 0.0f;
}

} // namespace

f32 UvAutoEdgeReach(std::span<const UvPickTarget* const> targets, const Vector2f& point, f32 pixelsPerUv,
                    f32 maxPx, std::span<const std::vector<u8>> shown) {
    const UvPickResult face = PickUvAt(targets, point, 0.0f, 0.0f, pixelsPerUv, UvLevel::Face, shown);
    if (face.empty())
        return maxPx;
    for (const UvPickTarget* target : targets) {
        if (target->mesh != face.mesh)
            continue;
        std::vector<Vector2f> ring;
        for (const u32 w : FaceWedges(*target, face.primary))
            ring.push_back(target->wedgeUv[w] * pixelsPerUv);
        return std::min(maxPx, Inradius(ring) / 3.0f);
    }
    return maxPx;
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
        // The line the Mesh levels' loop finds through the edge, triangles and
        // all, as far as it stays inside this island: on from the edge
        // through the wedges its pieces share.
        const wem::skinning::PointTable points = wem::skinning::BuildPointTable(view);
        const std::vector<u32> loop =
            geom::EdgeLoop(view, points, geom::Topology::edge(h), geom::JoinDiagonals(view)).edges;
        const u32 island = islands.islandOf(topology.face(h).value());
        struct Piece {
            geom::HalfedgeId side;
            u32 ends[2];
            bool taken = false;
        };
        std::vector<Piece> pieces;
        for (const u32 e : loop) {
            const geom::HalfedgeId side = geom::Topology::halfedge(geom::EdgeId(e), 0);
            if (Joined(topology, islands, side) && islands.islandOf(topology.face(side).value()) == island)
                pieces.push_back({side, {islands.wedgeOf(side), islands.wedgeOf(topology.next(side))}});
        }
        std::vector<u32> reached = {islands.wedgeOf(h), islands.wedgeOf(topology.next(h))};
        for (bool grew = true; grew;) {
            grew = false;
            for (Piece& piece : pieces) {
                if (piece.taken || (std::find(reached.begin(), reached.end(), piece.ends[0]) == reached.end() &&
                                    std::find(reached.begin(), reached.end(), piece.ends[1]) == reached.end()))
                    continue;
                piece.taken = true;
                grew = true;
                reached.insert(reached.end(), {piece.ends[0], piece.ends[1]});
                out.push_back(UvEdgeSide(view, islands, piece.side.value()));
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
            // A click on the model names the edge, and a seam edge is two UV
            // edges, one per side: both (EDIT_MODE_UV_AUDIT.md S5).
            const u32 one[] = {edge.element};
            out.elements = UvSidesOfEdges(*m->view, m->target->islands, one);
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

f32 ViewAutoEdgeReach(std::span<const PickTarget> targets, const PickView& view, std::span<const UvViewMesh> meshes,
                      f32 maxPx) {
    const ElementPick face = PickPolygon(targets, view);
    const UvViewMesh* m = face.Hit() ? MeshOf(meshes, face.mesh) : nullptr;
    const PickTarget* target = nullptr;
    for (const PickTarget& t : targets)
        if (t.mesh == face.mesh)
            target = &t;
    return m && target ? FaceEdgeReach(*target, *m->view, face.element, view, maxPx) : maxPx;
}

f32 FaceEdgeReach(const PickTarget& target, const wem::Mesh& mesh, u32 face, const PickView& view, f32 maxPx) {
    if (!target.cast || !mesh.hasConnectivity() || face >= mesh.topology().faceCount())
        return maxPx;
    // Its outline in pixels, projected as the pick projects.
    const Matrix44f toClip = view.documentToRender * view.viewProjection;
    const auto& c = toClip.data;
    const geom::Topology& topology = mesh.topology();
    std::vector<Vector2f> ring;
    for (const geom::HalfedgeId h : topology.fh(geom::FaceId(face))) {
        const u32 v = topology.from(h).value();
        if (v >= target.cast->positions.size())
            return maxPx;
        const Vector3f& p = target.cast->positions[v];
        const f32 x = p.x * c[0][0] + p.y * c[1][0] + p.z * c[2][0] + c[3][0];
        const f32 y = p.x * c[0][1] + p.y * c[1][1] + p.z * c[2][1] + c[3][1];
        const f32 w = p.x * c[0][3] + p.y * c[1][3] + p.z * c[2][3] + c[3][3];
        if (!(w > 1e-6f))
            return maxPx;
        ring.push_back(Vector2f{x / w * 0.5f * view.viewport.x, y / w * 0.5f * view.viewport.y});
    }
    return std::min(maxPx, Inradius(ring) / 3.0f);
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

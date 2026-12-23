#include "edit/skin_path.h"

#include "edit/element_view.h"

#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/select.h>

#include <algorithm>
#include <limits>
#include <queue>
#include <unordered_map>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace skinning = ::whiteout::models::wem::skinning;

/// The sight lines one hover asks: a mesh of hair cards is all border, and past
/// this every edge that could be the outline is drawn.
constexpr usize kMostSightLines = 4000;
/// How far to either side of an edge they pass, by its distance: some three
/// pixels.
constexpr f32 kBesideEdge = 0.003f;

void SortUnique(std::vector<u32>& list) {
    std::sort(list.begin(), list.end());
    list.erase(std::unique(list.begin(), list.end()), list.end());
}

} // namespace

std::vector<u32> PointPath(const skinning::PointTable& points, std::span<const Vector3f> positions,
                           std::span<const u32> from, u32 to) {
    if (to >= points.pointCount)
        return {};
    const auto placeOf = [&](u32 point) {
        const std::span<const u32> members = points.membersOf(point);
        return !members.empty() && members.front() < positions.size() ? positions[members.front()]
                                                                      : Vector3f{0, 0, 0};
    };
    std::vector<f32> length(points.pointCount, std::numeric_limits<f32>::max());
    std::vector<u32> before(points.pointCount, wem::kInvalidIndex);
    using Reached = std::pair<f32, u32>;
    std::priority_queue<Reached, std::vector<Reached>, std::greater<>> open;
    for (const u32 p : from)
        if (p < points.pointCount && length[p] > 0.0f) {
            length[p] = 0.0f;
            open.push({0.0f, p});
        }
    while (!open.empty()) {
        const auto [at, point] = open.top();
        open.pop();
        if (at > length[point])
            continue;
        if (point == to) {
            std::vector<u32> way;
            for (u32 p = to; p != wem::kInvalidIndex; p = before[p])
                way.push_back(p);
            std::reverse(way.begin(), way.end());
            return way;
        }
        for (const u32 next : points.ringOf(point)) {
            const f32 there = at + (placeOf(next) - placeOf(point)).length();
            if (there < length[next]) {
                length[next] = there;
                before[next] = point;
                open.push({there, next});
            }
        }
    }
    return {};
}

std::vector<u32> PointLoops(const wem::Mesh& mesh, const skinning::PointTable& points, std::span<const u32> selected,
                            bool ring) {
    std::vector<u8> in(points.pointCount, 0);
    for (const u32 p : selected)
        if (p < in.size())
            in[p] = 1;
    // On a copy with its edges built, which a mesh the Mesh workspace has not
    // touched has none of: a command, not a frame.
    const PreparedMesh view = PrepareView(mesh, {});
    const wem::Mesh& walked = *view.copy;
    const geom::Topology& topology = walked.topology();
    // The document's point each of the copy's vertices is.
    std::vector<u32> pointOf(topology.vertexCount(), wem::kInvalidIndex);
    const std::vector<u32>& vertexOf = view.report.vertexOf;
    for (u32 v = 0; v < points.vertexCount; ++v) {
        const u32 now = v < vertexOf.size() ? vertexOf[v] : v;
        if (now < pointOf.size())
            pointOf[now] = points.pointOfVertex(v);
    }
    const auto endsOf = [&](u32 e) {
        const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
        return std::pair{pointOf[topology.from(h).value()], pointOf[topology.to(h).value()]};
    };
    const std::vector<u8> diagonals = geom::JoinDiagonals(walked);
    std::vector<u8> done(topology.edgeCount(), 0);
    std::vector<u32> out;
    for (u32 e = 0; e < topology.edgeCount(); ++e) {
        if (done[e] || topology.isDeleted(geom::EdgeId(e)) || (e < diagonals.size() && diagonals[e]))
            continue;
        const auto [a, b] = endsOf(e);
        if (a >= in.size() || b >= in.size() || !in[a] || !in[b])
            continue;
        const geom::ElementSet set = ring ? geom::EdgeRing(walked, view.points, geom::EdgeId(e), diagonals)
                                          : geom::EdgeLoop(walked, view.points, geom::EdgeId(e), diagonals);
        for (const u32 each : set.edges) {
            done[each] = 1;
            const auto [c, d] = endsOf(each);
            for (const u32 p : {c, d})
                if (p != wem::kInvalidIndex)
                    out.push_back(p);
        }
    }
    SortUnique(out);
    return out;
}

SkinShape ShapeOfHit(const SkinCast& cast, const skinning::PointTable& points, const SkinHit& hit,
                     SkinPickMode mode) {
    SkinShape shape;
    if (!hit.Hit() || mode == SkinPickMode::Point || !cast.Ready(hit.mesh))
        return shape;
    const SkinMeshCast& mesh = cast.Of(hit.mesh);
    const auto islandOf = [&](u32 face) {
        return face < points.faceIsland.size() ? points.faceIsland[face] : wem::kInvalidIndex;
    };
    const u32 island = islandOf(hit.face);
    shape.taken.assign(mesh.triangleFace.size(), 0);
    std::unordered_map<u64, u32> met;
    for (u32 t = 0; t < mesh.triangleFace.size(); ++t) {
        const u32 face = mesh.triangleFace[t];
        if ((mode == SkinPickMode::Face && face != hit.face) || (mode == SkinPickMode::Island && islandOf(face) != island))
            continue;
        shape.taken[t] = 1;
        for (u32 side = 0; side < 3; ++side) {
            const u32 a = mesh.triangleVertex[t * 3 + side];
            const u32 b = mesh.triangleVertex[t * 3 + (side + 1) % 3];
            const auto [low, high] = std::minmax(points.pointOfVertex(a), points.pointOfVertex(b));
            if (low == high)
                continue;
            const auto [entry, fresh] =
                met.try_emplace((static_cast<u64>(low) << 32) | high, static_cast<u32>(shape.edges.size()));
            if (fresh)
                shape.edges.push_back({a, b, t, wem::kInvalidIndex});
            else if (shape.edges[entry->second].second == wem::kInvalidIndex)
                shape.edges[entry->second].second = t;
        }
    }
    return shape;
}

std::vector<std::array<Vector3f, 2>> SeenOutline(const SkinShape& shape, const SkinCast& cast, u32 mesh,
                                                 const Vector3f& eye, const Vector3f& along) {
    std::vector<std::array<Vector3f, 2>> out;
    if (!cast.Ready(mesh))
        return out;
    const SkinMeshCast& posed = cast.Of(mesh);
    const bool flat = along.length_squared() > 0.0f;
    const auto facing = [&](u32 triangle) {
        const Vector3f& a = posed.posed[posed.triangleVertex[triangle * 3 + 0]];
        const Vector3f& b = posed.posed[posed.triangleVertex[triangle * 3 + 1]];
        const Vector3f& c = posed.posed[posed.triangleVertex[triangle * 3 + 2]];
        return ::whiteout::cross(b - a, c - a).dot(flat ? along * -1.0f : eye - a) > 0.0f;
    };
    std::vector<const SkinShape::Edge*> kept;
    for (const SkinShape::Edge& e : shape.edges)
        if (e.second == wem::kInvalidIndex || facing(e.first) != facing(e.second))
            kept.push_back(&e);
    // Whether the shape is what is seen at @p at.
    const auto shows = [&](const Vector3f& at) {
        const Vector3f from = flat ? at - along * (at - eye).dot(along) : eye;
        const Vector3f ray = at - from;
        f32 nearest = std::numeric_limits<f32>::max();
        bool ours = false;
        for (u32 m = 0; m < cast.MeshCount(); ++m) {
            if (!cast.Ready(m))
                continue;
            const geom::RayHit hit = cast.Of(m).bvh.raycast(from, ray, 1e-4f, nearest);
            if (!hit.hit() || hit.distance >= nearest)
                continue;
            nearest = hit.distance;
            ours = m == mesh && hit.triangle < shape.taken.size() && shape.taken[hit.triangle] != 0;
        }
        return ours;
    };
    const bool ask = kept.size() * 2 <= kMostSightLines;
    for (const SkinShape::Edge* e : kept) {
        const Vector3f& a = posed.posed[e->a];
        const Vector3f& b = posed.posed[e->b];
        if (ask) {
            const Vector3f middle = (a + b) * 0.5f;
            const Vector3f sight = flat ? along : middle - eye;
            const Vector3f across = ::whiteout::cross(sight, b - a);
            const f32 length = across.length();
            if (!(length > 0.0f))
                continue;
            const f32 reach = std::min(kBesideEdge * (middle - eye).length(), 0.25f * (b - a).length());
            const Vector3f beside = across * (reach / length);
            if (shows(middle + beside) == shows(middle - beside))
                continue;
        }
        out.push_back({a, b});
    }
    return out;
}

} // namespace whiteout::flakes::edit

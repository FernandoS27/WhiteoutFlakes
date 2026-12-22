#include "edit/element_selection.h"

#include "edit/select_combine.h"

#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/geometry/topology.h>

#include <algorithm>
#include <functional>
#include <iterator>
#include <limits>
#include <queue>
#include <span>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace skinning = ::whiteout::models::wem::skinning;

geom::ElementLevel WalkerLevel(MeshLevel level) {
    return level == MeshLevel::Vertex   ? geom::ElementLevel::Vertex
           : level == MeshLevel::Edge   ? geom::ElementLevel::Edge
           : level == MeshLevel::Border ? geom::ElementLevel::Border
                                        : geom::ElementLevel::Face;
}

/// The walkers' form of @p selection at @p level.
geom::ElementSet ToSet(const ElementSelection& selection, MeshLevel level) {
    geom::ElementSet set;
    const std::vector<u32>& items = selection.At(level).Items();
    if (level == MeshLevel::Vertex)
        set.vertices = items;
    else if (level == MeshLevel::Polygon)
        set.faces = items;
    else
        set.edges = items;
    return set;
}

const std::vector<u32>& ListOf(const geom::ElementSet& set, MeshLevel level) {
    return level == MeshLevel::Vertex ? set.vertices : level == MeshLevel::Polygon ? set.faces : set.edges;
}

/// Every member of the points of @p vertices: a vertex selects its point.
std::vector<u32> WholePoints(const skinning::PointTable& points, std::span<const u32> vertices) {
    std::vector<u32> out;
    for (const u32 v : vertices) {
        const u32 p = points.pointOfVertex(v);
        if (p == wem::kInvalidIndex) {
            out.push_back(v);
            continue;
        }
        for (const u32 m : points.membersOf(p))
            out.push_back(m);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

/// Replace @p level's list with @p items; false when it was already that.
bool Replace(ElementSelection& selection, MeshLevel level, const std::vector<u32>& items) {
    IndexSelection& at = selection.At(level);
    if (at.Items() == items)
        return false;
    const u32 primary = at.Primary();
    at.SetAll(items);
    // The primary stays where it was while it is still selected.
    if (primary != wem::kInvalidIndex && at.Contains(primary))
        at.Add(primary);
    return true;
}

/// Every element of @p level in @p view.
std::vector<u32> AllOf(MeshLevel level, const wem::Mesh& view) {
    std::vector<u32> out;
    const geom::Topology& topology = view.topology();
    if (level == MeshLevel::Vertex) {
        for (u32 v = 0; v < topology.vertexCount(); ++v)
            if (!topology.isDeleted(geom::VertexId(v)))
                out.push_back(v);
    } else if (level == MeshLevel::Polygon) {
        for (u32 f = 0; f < topology.faceCount(); ++f)
            if (!topology.isDeleted(geom::FaceId(f)))
                out.push_back(f);
    } else {
        for (u32 e = 0; e < topology.edgeCount(); ++e) {
            if (topology.isDeleted(geom::EdgeId(e)))
                continue;
            if (level == MeshLevel::Border && !topology.isBoundary(geom::EdgeId(e)))
                continue;
            out.push_back(e);
        }
    }
    return out;
}

/// The union of @p walk over each selected edge, sorted.
template <class Walk>
std::vector<u32> OverEdges(const std::vector<u32>& edges, Walk walk, bool faces) {
    std::vector<u32> out;
    for (const u32 e : edges) {
        const geom::ElementSet set = walk(geom::EdgeId(e));
        const std::vector<u32>& list = faces ? set.faces : set.edges;
        out.insert(out.end(), list.begin(), list.end());
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

/// The border loops @p edges reach: every loop with a border edge among them,
/// whole, sorted. With @p within, only the loops all of whose edges are among
/// them.
std::vector<u32> BorderLoopsOf(const wem::Mesh& view, const skinning::PointTable& points,
                               const std::vector<u32>& edges, bool within) {
    const geom::Topology& topology = view.topology();
    std::vector<u32> sorted = edges;
    std::sort(sorted.begin(), sorted.end());
    std::vector<u32> out;
    for (const u32 e : sorted) {
        if (e >= topology.edgeCount() || topology.isDeleted(geom::EdgeId(e)) || !topology.isBoundary(geom::EdgeId(e)) ||
            std::binary_search(out.begin(), out.end(), e))
            continue;
        const std::vector<u32> loop = geom::BorderLoop(view, points, geom::EdgeId(e)).edges;
        if (within && !std::all_of(loop.begin(), loop.end(),
                                   [&](u32 x) { return std::binary_search(sorted.begin(), sorted.end(), x); }))
            continue;
        out.insert(out.end(), loop.begin(), loop.end());
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    }
    return out;
}

} // namespace

std::vector<u32> ShortestPath(MeshLevel level, std::span<const u32> from, u32 to, const wem::Mesh& view,
                              const skinning::PointTable& points, std::span<const u8> barred, bool partialLoop) {
    if (from.empty() || !view.hasConnectivity() || level == MeshLevel::Mesh || level == MeshLevel::Border ||
        (partialLoop && level != MeshLevel::Edge))
        return {};
    const geom::Topology& topology = view.topology();
    const auto positions = view.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    if (positions.size() < topology.vertexCount())
        return {};
    // A point, an edge or a face: what the way is made of, by one number.
    const bool byPoint = level == MeshLevel::Vertex;
    const u32 count = byPoint                     ? points.pointCount
                      : level == MeshLevel::Edge ? topology.edgeCount()
                                                 : topology.faceCount();
    const auto nodeOf = [&](u32 element) { return byPoint ? points.pointOfVertex(element) : element; };
    std::vector<u8> loop;
    if (partialLoop) {
        loop.resize(count);
        for (const u32 e : ElementsOfDoubleClick(level, from.front(), view, points))
            loop[e] = 1;
    }
    const auto open = [&](u32 node) {
        return node < count && (node >= barred.size() || !barred[node]) && (loop.empty() || loop[node]);
    };
    const u32 target = nodeOf(to);
    if (!open(target))
        return {};

    const auto endsOf = [&](u32 e) {
        const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
        return std::pair{points.pointOfVertex(topology.from(h).value()), points.pointOfVertex(topology.to(h).value())};
    };
    const auto placeOf = [&](u32 point) { return positions[points.membersOf(point).front()]; };
    const auto middleOf = [&](u32 e) {
        const auto [a, b] = endsOf(e);
        return (placeOf(a) + placeOf(b)) * 0.5f;
    };
    const auto centreOf = [&](u32 node) {
        if (byPoint)
            return placeOf(node);
        if (level == MeshLevel::Edge)
            return middleOf(node);
        Vector3f sum{0, 0, 0};
        u32 corners = 0;
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(node))) {
            sum = sum + positions[topology.to(h).value()];
            ++corners;
        }
        return corners ? sum * (1.0f / static_cast<f32>(corners)) : sum;
    };
    // The edges round each point, across the twins a seam keeps apart.
    std::vector<u32> first, around;
    if (level != MeshLevel::Polygon) {
        first.assign(static_cast<usize>(points.pointCount) + 1, 0);
        const auto eachEdge = [&](auto&& visit) {
            for (u32 e = 0; e < topology.edgeCount(); ++e)
                if (!topology.isDeleted(geom::EdgeId(e)))
                    if (const auto [a, b] = endsOf(e); a != b)
                        visit(e, a, b);
        };
        eachEdge([&](u32, u32 a, u32 b) {
            ++first[a + 1];
            ++first[b + 1];
        });
        for (u32 p = 0; p < points.pointCount; ++p)
            first[p + 1] += first[p];
        around.resize(first.back());
        std::vector<u32> filled(first.begin(), first.end() - 1);
        eachEdge([&](u32 e, u32 a, u32 b) {
            around[filled[a]++] = e;
            around[filled[b]++] = e;
        });
    }

    // Dijkstra's search, from every start at once.
    constexpr f32 kTie = 1e-4f; // of a way's length: two this close are equal
    std::vector<f32> length(count, std::numeric_limits<f32>::infinity());
    std::vector<u32> previous(count, wem::kInvalidIndex);
    std::vector<u8> settled(count, 0);
    using Reached = std::pair<f32, u32>;
    std::priority_queue<Reached, std::vector<Reached>, std::greater<>> queue;
    for (const u32 element : from)
        if (const u32 node = nodeOf(element); open(node) && length[node] != 0.0f) {
            length[node] = 0.0f;
            queue.push({0.0f, node});
        }
    // How little the way turns at @p at on to @p next: 1 straight on. A start
    // has no way into it to turn from.
    const auto straight = [&](u32 at, const Vector3f& centre, const Vector3f& next) {
        if (previous[at] == wem::kInvalidIndex)
            return 1.0f;
        const Vector3f in = centre - centreOf(previous[at]);
        const Vector3f out = next - centre;
        const f32 size = in.length() * out.length();
        return size > 0.0f ? in.dot(out) / size : -1.0f;
    };
    while (!queue.empty() && !settled[target]) {
        const u32 at = queue.top().second;
        queue.pop();
        if (settled[at])
            continue;
        settled[at] = 1;
        const Vector3f centre = centreOf(at);
        const auto reach = [&](u32 next, const Vector3f& across) {
            if (!open(next) || settled[next])
                return;
            const Vector3f there = centreOf(next);
            const f32 whole = length[at] + (across - centre).length() + (there - across).length();
            const f32 slack = whole * kTie;
            if (whole > length[next] + slack)
                return;
            if (whole >= length[next] - slack &&
                (previous[next] == wem::kInvalidIndex ||
                 straight(at, centre, there) <= straight(previous[next], centreOf(previous[next]), there)))
                return;
            length[next] = std::min(length[next], whole);
            previous[next] = at;
            queue.push({length[next], next});
        };
        if (level == MeshLevel::Polygon) {
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(at)))
                if (const geom::HalfedgeId other = geom::Topology::opposite(h); !topology.isBoundary(other))
                    reach(topology.face(other).value(), middleOf(geom::Topology::edge(h).value()));
        } else if (byPoint) {
            for (u32 i = first[at]; i < first[at + 1]; ++i) {
                const auto [a, b] = endsOf(around[i]);
                reach(a == at ? b : a, centre);
            }
        } else {
            const auto [a, b] = endsOf(at);
            for (const u32 p : {a, b})
                for (u32 i = first[p]; i < first[p + 1]; ++i)
                    reach(around[i], placeOf(p));
        }
    }
    if (!settled[target])
        return {};
    std::vector<u32> path;
    for (u32 at = target; at != wem::kInvalidIndex; at = previous[at]) {
        if (byPoint) {
            const auto members = points.membersOf(at);
            path.insert(path.end(), members.begin(), members.end());
        } else {
            path.push_back(at);
        }
    }
    std::sort(path.begin(), path.end());
    return path;
}

bool SelectPath(ElementSelection& selection, MeshLevel level, const wem::Mesh& view,
                const skinning::PointTable& points, bool partialLoop, std::span<const u8> barred) {
    std::vector<u32> ends = selection.At(level).Items();
    if (level == MeshLevel::Vertex) {
        // One member stands for each point.
        for (u32& v : ends) {
            const u32 point = points.pointOfVertex(v);
            if (point == wem::kInvalidIndex)
                return false;
            v = points.membersOf(point).front();
        }
        std::sort(ends.begin(), ends.end());
        ends.erase(std::unique(ends.begin(), ends.end()), ends.end());
    }
    if (ends.size() != 2)
        return false;
    const std::vector<u32> path =
        ShortestPath(level, std::span(ends).first(1), ends.back(), view, points, barred, partialLoop);
    if (path.empty())
        return false;
    selection.At(level).SetAll(path);
    return true;
}

bool RunElementCommand(ElementSelection& selection, MeshLevel level, ElementCommand command,
                       const wem::Mesh& view, const skinning::PointTable& points, LinkStops stops,
                       f32 angle) {
    if (level == MeshLevel::Mesh || !view.hasConnectivity())
        return false;
    const geom::ElementSet set = ToSet(selection, level);
    std::vector<u32> result;
    // Loop and Ring walk a triangulated mesh as the quads To Quads would make
    // of it: a game's mesh is triangles, and has no loop otherwise.
    const std::vector<u8> diagonals = command == ElementCommand::Loop || command == ElementCommand::Ring
                                          ? geom::JoinDiagonals(view)
                                          : std::vector<u8>{};
    switch (command) {
    case ElementCommand::All:
        result = AllOf(level, view);
        break;
    case ElementCommand::None:
        break;
    case ElementCommand::Invert: {
        const std::vector<u32> all = AllOf(level, view);
        std::set_difference(all.begin(), all.end(), selection.At(level).Items().begin(),
                            selection.At(level).Items().end(), std::back_inserter(result));
        break;
    }
    case ElementCommand::Grow:
        result = ListOf(geom::Grow(view, points, set), level);
        break;
    case ElementCommand::Shrink:
        result = ListOf(geom::Shrink(view, points, set), level);
        break;
    case ElementCommand::Linked:
        // By Angle reads the angle; the other stops do not (§3.17).
        result = ListOf(
            geom::LinkedByAngle(view, points, set, static_cast<geom::LinkDelimit>(stops), angle), level);
        break;
    case ElementCommand::Sharp:
        // Select Sharp: the edges whose faces fold more than the angle, which
        // is what Hard takes as its input (§3.17).
        result = ListOf(geom::SharpEdges(view, angle), level);
        break;
    case ElementCommand::Loop:
        if (level == MeshLevel::Edge) {
            result = OverEdges(
                set.edges, [&](geom::EdgeId e) { return geom::EdgeLoop(view, points, e, diagonals); }, false);
        } else if (level == MeshLevel::Polygon) {
            // A face loop runs through an edge two selected faces share.
            const geom::Topology& topology = view.topology();
            std::vector<u32> shared;
            for (const u32 f : set.faces) {
                if (f >= topology.faceCount() || topology.isDeleted(geom::FaceId(f)))
                    continue;
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
                    const geom::HalfedgeId o = geom::Topology::opposite(h);
                    if (topology.isBoundary(o))
                        continue;
                    if (std::binary_search(set.faces.begin(), set.faces.end(), topology.face(o).value()))
                        shared.push_back(geom::Topology::edge(h).value());
                }
            }
            result = OverEdges(
                shared, [&](geom::EdgeId e) { return geom::FaceLoop(view, points, e, diagonals); }, true);
            // The faces it started from stay.
            result.insert(result.end(), set.faces.begin(), set.faces.end());
            std::sort(result.begin(), result.end());
            result.erase(std::unique(result.begin(), result.end()), result.end());
        } else {
            return false;
        }
        break;
    case ElementCommand::Ring:
        if (level != MeshLevel::Edge)
            return false;
        result = OverEdges(
            set.edges, [&](geom::EdgeId e) { return geom::EdgeRing(view, points, e, diagonals); }, false);
        break;
    }
    // The Border level's element is a whole loop (SEL-1): Grow and Linked walk
    // the edges and keep the loops they reach, never an inner edge; Shrink keeps
    // a loop that was whole, which has no end to give up.
    if (level == MeshLevel::Border && (command == ElementCommand::Grow || command == ElementCommand::Linked))
        result = BorderLoopsOf(view, points, result, false);
    if (level == MeshLevel::Border && command == ElementCommand::Shrink) {
        std::vector<u32> whole = BorderLoopsOf(view, points, set.edges, true);
        for (const u32 e : result)
            if (view.topology().isBoundary(geom::EdgeId(e)))
                whole.push_back(e);
        std::sort(whole.begin(), whole.end());
        whole.erase(std::unique(whole.begin(), whole.end()), whole.end());
        result = std::move(whole);
    }
    if (level == MeshLevel::Vertex)
        result = WholePoints(points, result);
    return Replace(selection, level, result);
}

bool ConvertElementSelection(ElementSelection& selection, MeshLevel from, MeshLevel to, bool enclosed,
                             const wem::Mesh& view, const skinning::PointTable& points) {
    if (from == MeshLevel::Mesh || to == MeshLevel::Mesh || from == to || !view.hasConnectivity())
        return false;
    const geom::ElementSet converted =
        geom::Convert(view, points, ToSet(selection, from), WalkerLevel(from), WalkerLevel(to),
                      enclosed ? geom::ConvertRule::Enclosed : geom::ConvertRule::Touching);
    std::vector<u32> result = ListOf(converted, to);
    // Enclosed takes a loop only when it encloses each of its edges, which it
    // does when it encloses both their ends: one corner point encloses none
    // (SEL-7).
    if (to == MeshLevel::Border && enclosed && from != MeshLevel::Edge) {
        const geom::ElementSet edges = geom::Convert(view, points, ToSet(selection, from), WalkerLevel(from),
                                                     geom::ElementLevel::Edge, geom::ConvertRule::Enclosed);
        result = BorderLoopsOf(view, points, edges.edges, true);
    }
    if (to == MeshLevel::Vertex)
        result = WholePoints(points, result);
    return Replace(selection, to, result);
}

std::vector<u32> ElementsOfPick(MeshLevel level, u32 element, const wem::Mesh& view,
                                const skinning::PointTable& points) {
    if (element == wem::kInvalidIndex)
        return {};
    if (level == MeshLevel::Vertex) {
        // The pick names a point.
        std::vector<u32> members;
        if (element < points.pointCount)
            for (const u32 m : points.membersOf(element))
                members.push_back(m);
        std::sort(members.begin(), members.end());
        return members;
    }
    if (level == MeshLevel::Border && view.hasConnectivity())
        return geom::BorderLoop(view, points, geom::EdgeId(element)).edges;
    return {element};
}

std::vector<u32> ElementsOfDoubleClick(MeshLevel level, u32 element, const wem::Mesh& view,
                                       const skinning::PointTable& points) {
    if (element == wem::kInvalidIndex || !view.hasConnectivity())
        return {};
    switch (level) {
    case MeshLevel::Edge:
        return geom::EdgeLoop(view, points, geom::EdgeId(element), geom::JoinDiagonals(view)).edges;
    case MeshLevel::Border:
        return geom::BorderLoop(view, points, geom::EdgeId(element)).edges;
    case MeshLevel::Vertex: {
        geom::ElementSet seed;
        seed.vertices = ElementsOfPick(level, element, view, points);
        return WholePoints(points, geom::Linked(view, points, seed, geom::LinkDelimit::None).vertices);
    }
    case MeshLevel::Polygon: {
        geom::ElementSet seed;
        seed.faces = {element};
        return geom::Linked(view, points, seed, geom::LinkDelimit::None).faces;
    }
    case MeshLevel::Mesh:
        break;
    }
    return {};
}

bool CombineElements(ElementSelection& selection, MeshLevel level, SelectCombine combine,
                     const std::vector<u32>& elements) {
    return CombineInto(selection.At(level), combine, elements);
}

} // namespace whiteout::flakes::edit

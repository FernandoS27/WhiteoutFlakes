#include "edit/element_selection.h"

#include "edit/select_combine.h"

#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/geometry/topology.h>

#include <algorithm>
#include <iterator>
#include <span>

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

bool SelectPath(ElementSelection& selection, MeshLevel level, const wem::Mesh& view,
                const skinning::PointTable& points, bool partialLoop) {
    if (!view.hasConnectivity() || level == MeshLevel::Mesh || level == MeshLevel::Border ||
        (partialLoop && level != MeshLevel::Edge))
        return false;
    const auto& topology = view.topology();
    auto ends = selection.At(level).Items();
    if (level == MeshLevel::Vertex) {
        for (u32& v : ends) {
            if (v >= topology.vertexCount())
                return false;
            v = points.pointOfVertex(v);
        }
        std::sort(ends.begin(), ends.end());
        ends.erase(std::unique(ends.begin(), ends.end()), ends.end());
    }
    const u32 count = level == MeshLevel::Vertex ? points.pointCount
                      : level == MeshLevel::Edge ? topology.edgeCount()
                                                 : topology.faceCount();
    if (ends.size() != 2 || ends.back() >= count)
        return false;

    // Bipartite edge/point graph avoids building a clique at every high-valence point.
    std::vector<std::vector<u32>> graph(count + (level == MeshLevel::Edge ? points.pointCount : 0));
    const auto link = [&](u32 a, u32 b) {
        graph[a].push_back(b);
        graph[b].push_back(a);
    };
    std::vector<u8> allowed;
    if (partialLoop) {
        allowed.resize(count);
        for (u32 e : ElementsOfDoubleClick(level, ends.front(), view, points))
            allowed[e] = 1;
    }
    for (u32 e = 0; e < topology.edgeCount(); ++e) {
        const geom::EdgeId edge(e);
        if (topology.isDeleted(edge) || (partialLoop && !allowed[e]))
            continue;
        const auto h = geom::Topology::halfedge(edge, 0);
        if (level == MeshLevel::Polygon) {
            if (!topology.isBoundary(edge))
                link(topology.face(h).value(), topology.face(geom::Topology::opposite(h)).value());
            continue;
        }
        const u32 a = points.pointOfVertex(topology.from(h).value());
        const u32 b = points.pointOfVertex(topology.to(h).value());
        if (level == MeshLevel::Vertex)
            link(a, b);
        else {
            link(e, count + a);
            link(e, count + b);
        }
    }
    std::vector<u32> previous(graph.size(), wem::kInvalidIndex), queue{ends.front()};
    previous[ends.front()] = ends.front();
    for (usize i = 0; i < queue.size() && previous[ends.back()] == wem::kInvalidIndex; ++i)
        for (u32 next : graph[queue[i]])
            if (previous[next] == wem::kInvalidIndex) {
                previous[next] = queue[i];
                queue.push_back(next);
            }
    if (previous[ends.back()] == wem::kInvalidIndex)
        return false;
    std::vector<u32> path;
    for (u32 at = ends.back();; at = previous[at]) {
        if (level == MeshLevel::Vertex) {
            const auto members = points.membersOf(at);
            path.insert(path.end(), members.begin(), members.end());
        } else if (at < count)
            path.push_back(at);
        if (at == ends.front())
            break;
    }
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

#include "edit/element_view.h"

#include "core/mesh_overlay.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <cstddef>
#include <cstring>
#include <numeric>
#include <span>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace skinning = ::whiteout::models::wem::skinning;

/// Identity maps over @p mesh, as a modelled mesh's report holds them.
geom::PrepareReport IdentityReport(const wem::Mesh& mesh) {
    geom::PrepareReport report;
    report.vertexOf.resize(mesh.vertexCount());
    std::iota(report.vertexOf.begin(), report.vertexOf.end(), 0u);
    report.faceOf.resize(mesh.faceSet().faceCount());
    std::iota(report.faceOf.begin(), report.faceOf.end(), 0u);
    return report;
}

} // namespace

const wem::Mesh* PreparedMesh::PreparedOf(const wem::Mesh& document) const {
    return origin && !geom::IsModelled(document) && wem::SameReflected(document, origin->source) ? &origin->copy
                                                                                                  : nullptr;
}

PreparedMesh PrepareView(wem::Mesh document, const ViewKey& key) {
    auto origin = std::make_shared<PreparedMesh::Origin>();
    origin->source = std::move(document);
    origin->copy = origin->source;
    origin->report = geom::PrepareForModelling(origin->copy);
    origin->copy.ensureConnectivity();
    PreparedMesh view;
    view.origin = std::move(origin);
    GiveBack(view);
    view.key = key;
    return view;
}

PreparedMesh ModelledView(wem::Mesh& document, const ViewKey& key) {
    PreparedMesh view;
    document.ensureConnectivity();
    view.report = IdentityReport(document);
    view.points = skinning::BuildPointTable(document, &view.joins);
    view.cast = BuildElementCast(document);
    view.key = key;
    return view;
}

bool SameNumbering(const wem::Mesh& a, const wem::Mesh& b) {
    if (!a.hasConnectivity() || !b.hasConnectivity()) {
        const auto asBuilt = [](const wem::Mesh& mesh) { return !mesh.hasConnectivity() || !geom::NumberingDirty(mesh); };
        return asBuilt(a) && asBuilt(b) && wem::SameReflected(a.faceSet(), b.faceSet());
    }
    std::vector<std::span<const std::byte>> arrays;
    a.topology().forEachArray([&](const auto& of) { arrays.push_back(std::as_bytes(std::span(of.data(), of.size()))); });
    usize next = 0;
    bool same = true;
    b.topology().forEachArray([&](const auto& of) {
        const std::span<const std::byte> mine = arrays[next++];
        const std::span<const std::byte> other = std::as_bytes(std::span(of.data(), of.size()));
        same = same && mine.size() == other.size() &&
               (mine.data() == other.data() || std::memcmp(mine.data(), other.data(), mine.size()) == 0);
    });
    return same;
}

bool TakeOver(PreparedMesh& view, const wem::Mesh& document) {
    if (!view.copy || !SameNumbering(*view.copy, document))
        return false;
    view.copy.reset();
    view.asCopy = true;
    view.report = IdentityReport(document);
    return true;
}

void GiveBack(PreparedMesh& view) {
    view.copy = std::shared_ptr<const wem::Mesh>(view.origin, &view.origin->copy);
    view.report = view.origin->report;
    if (view.asCopy)
        RefitElementCast(view.cast, *view.copy);
    else
        view.cast = BuildElementCast(*view.copy);
    if (!view.asCopy || !view.joins.follow(view.points, *view.copy))
        view.points = skinning::BuildPointTable(*view.copy, &view.joins);
    view.asCopy = false;
    view.posedAt = 0;
}

PreparedElements AsPrepared(const wem::DrawnElements& drawn, const wem::Mesh& copy,
                            const geom::PrepareReport& report) {
    auto made = std::make_shared<wem::DrawnElements>();
    wem::DrawnElements& to = *made;
    PreparedElements out{std::move(made)};
    to.triangles = drawn.triangles;
    to.vertices.reserve(drawn.vertices.size());
    for (const u32 v : drawn.vertices)
        to.vertices.push_back(v < report.vertexOf.size() ? report.vertexOf[v] : wem::kInvalidIndex);
    to.triangleFaces.reserve(drawn.triangleFaces.size());
    for (const u32 f : drawn.triangleFaces)
        to.triangleFaces.push_back(f < report.faceOf.size() ? report.faceOf[f] : wem::kInvalidIndex);
    to.halfedges.assign(drawn.vertices.size(), geom::HalfedgeId{});
    if (!copy.hasConnectivity()) {
        out.whole = false;
        return out;
    }
    // Each vertex's corner, in the faces it draws: all of them are one value,
    // or the file would have drawn it twice.
    const geom::Topology& topology = copy.topology();
    for (usize t = 0; t < to.triangleFaces.size() && t * 3 + 2 < drawn.triangles.size(); ++t) {
        const u32 face = to.triangleFaces[t];
        for (usize k = 0; k < 3; ++k) {
            const u32 at = drawn.triangles[t * 3 + k];
            bool found = false;
            if (at < to.vertices.size() && face < topology.faceCount())
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(face)))
                    if (topology.from(h).value() == to.vertices[at]) {
                        to.halfedges[at] = h;
                        found = true;
                        break;
                    }
            out.whole = out.whole && found;
        }
    }
    return out;
}

DrawnMap MapDrawn(u32 geoset, std::shared_ptr<const wem::DrawnElements> elements, const wem::Mesh& viewMesh) {
    DrawnMap map;
    map.geoset = geoset;
    map.of = std::move(elements);
    const wem::DrawnElements& drawn = *map.of;
    map.vertexOf = drawn.vertices;
    map.faceOf = drawn.triangleFaces;
    // The renderer's own edge list, in its order, each through its two ends:
    // two drawn edges across a seam are one prepared edge, and a diagonal is
    // none.
    const std::vector<renderer::core::MeshEdge> edges =
        renderer::core::BuildMeshEdges(drawn.triangles, static_cast<u32>(drawn.vertices.size()));
    map.edgeOf.assign(edges.size(), wem::kInvalidIndex);
    map.edgeEnds.assign(edges.size() * 2, wem::kInvalidIndex);
    for (usize e = 0; e < edges.size(); ++e) {
        map.edgeEnds[e * 2] = edges[e].a < map.vertexOf.size() ? map.vertexOf[edges[e].a] : wem::kInvalidIndex;
        map.edgeEnds[e * 2 + 1] = edges[e].b < map.vertexOf.size() ? map.vertexOf[edges[e].b] : wem::kInvalidIndex;
    }
    if (!viewMesh.hasConnectivity())
        return map;
    const geom::Topology& topology = viewMesh.topology();
    for (usize e = 0; e < edges.size(); ++e) {
        const u32 a = map.edgeEnds[e * 2];
        const u32 b = map.edgeEnds[e * 2 + 1];
        if (a == wem::kInvalidIndex || b == wem::kInvalidIndex || a == b || a >= topology.vertexCount() ||
            b >= topology.vertexCount())
            continue;
        const geom::HalfedgeId h = topology.findHalfedge(geom::VertexId(a), geom::VertexId(b));
        if (h.valid())
            map.edgeOf[e] = geom::Topology::edge(h).value();
    }
    return map;
}

bool SelectionSurvives(const ViewKey& have, const ViewKey& want, bool modelled, bool stamped) {
    if (have.meshNumbering != want.meshNumbering)
        return false;
    if (stamped || modelled)
        return true;
    return have.topology == want.topology && have.positions == want.positions && have.skinPrint == want.skinPrint;
}

} // namespace whiteout::flakes::edit

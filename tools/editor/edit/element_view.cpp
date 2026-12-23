#include "edit/element_view.h"

#include "core/mesh_overlay.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/topology.h>

#include <numeric>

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

PreparedMesh PrepareView(wem::Mesh document, const ViewKey& key) {
    PreparedMesh view;
    view.copy = std::make_unique<wem::Mesh>(std::move(document));
    view.report = geom::PrepareForModelling(*view.copy);
    view.copy->ensureConnectivity();
    view.points = skinning::BuildPointTable(*view.copy);
    view.cast = BuildElementCast(*view.copy);
    view.key = key;
    return view;
}

PreparedMesh ModelledView(wem::Mesh& document, const ViewKey& key) {
    PreparedMesh view;
    document.ensureConnectivity();
    view.report = IdentityReport(document);
    view.points = skinning::BuildPointTable(document);
    view.cast = BuildElementCast(document);
    view.key = key;
    return view;
}

DrawnMap MapDrawn(u32 geoset, const wem::DrawnElements& drawn, const PreparedMesh& view,
                  const wem::Mesh& viewMesh) {
    DrawnMap map;
    map.geoset = geoset;
    const std::vector<u32>& vertexOf = view.report.vertexOf;
    const std::vector<u32>& faceOf = view.report.faceOf;
    map.vertexOf.reserve(drawn.vertices.size());
    for (const u32 v : drawn.vertices)
        map.vertexOf.push_back(v < vertexOf.size() ? vertexOf[v] : wem::kInvalidIndex);
    map.faceOf.reserve(drawn.triangleFaces.size());
    for (const u32 f : drawn.triangleFaces)
        map.faceOf.push_back(f < faceOf.size() ? faceOf[f] : wem::kInvalidIndex);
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
    return have == want;
}

} // namespace whiteout::flakes::edit

#include "edit/mesh_stats.h"

#include "io/wem/wem_profiles.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/skinning/points.h>

#include <algorithm>
#include <numeric>
#include <set>
#include <unordered_map>

namespace whiteout::flakes::edit {

namespace {

/// Union-find over points, for the parts count.
u32 Root(std::vector<u32>& parent, u32 p) {
    while (parent[p] != p) {
        parent[p] = parent[parent[p]];
        p = parent[p];
    }
    return p;
}

void CountSurface(const wem::Mesh& mesh, MeshStats& stats) {
    const wem::geom::FaceSet& faces = mesh.faceSet();
    if (faces.faceCount() == 0)
        return;
    const wem::skinning::PointTable points = wem::skinning::BuildPointTable(mesh);
    const auto pointOf = [&](u32 v) { return v < points.pointOf.size() ? points.pointOf[v] : v; };
    std::vector<u32> parent(points.pointCount);
    std::iota(parent.begin(), parent.end(), 0u);
    std::unordered_map<u64, u32> uses;
    usize base = 0;
    for (const u32 valence : faces.faceValence) {
        for (u32 c = 0; c < valence; ++c) {
            const u32 a = pointOf(faces.cornerVertex[base + c]);
            const u32 b = pointOf(faces.cornerVertex[base + (c + 1) % valence]);
            if (a == b || a >= parent.size() || b >= parent.size())
                continue;
            ++uses[(static_cast<u64>((std::min)(a, b)) << 32) | (std::max)(a, b)];
            parent[Root(parent, a)] = Root(parent, b);
        }
        base += valence;
    }
    for (const auto& [edge, count] : uses) {
        stats.openEdges += count == 1 ? 1u : 0u;
        stats.nonManifoldEdges += count > 2 ? 1u : 0u;
    }
    // Only points a face reaches count as a part: a stray vertex is not one.
    std::set<u32> roots;
    base = 0;
    for (const u32 valence : faces.faceValence) {
        if (valence > 0 && faces.cornerVertex[base] < points.pointOf.size())
            roots.insert(Root(parent, pointOf(faces.cornerVertex[base])));
        base += valence;
    }
    stats.parts += static_cast<u32>(roots.size());
}

} // namespace

u32 TriangleCount(const wem::Mesh& mesh) {
    const wem::geom::FaceSet& faces = mesh.faceSet();
    u32 count = 0;
    for (const u32 valence : faces.faceValence)
        count += valence >= 3 ? valence - 2 : 0;
    return count;
}

MeshStats CountMeshes(const wem::Model& model, std::span<const u32> meshes, bool surface) {
    MeshStats stats;
    std::set<u32> bones;
    for (const u32 m : meshes) {
        if (m >= model.meshes.size())
            continue;
        const wem::Mesh& mesh = model.meshes[m];
        stats.vertices += mesh.vertexCount();
        stats.faces += mesh.faceCount();
        stats.triangles += TriangleCount(mesh);
        for (const u32 valence : mesh.faceSet().faceValence) {
            stats.quads += valence == 4 ? 1u : 0u;
            stats.ngons += valence > 4 ? 1u : 0u;
        }
        for (u32 v = 0; v < mesh.skin.vertexCount(); ++v) {
            u32 weighted = 0;
            for (const auto& influence : mesh.skin.forVertex(v))
                if (influence.weight > 0.0f) {
                    bones.insert(influence.bone);
                    ++weighted;
                }
            stats.unweighted += weighted == 0 ? 1u : 0u;
            stats.maxInfluences = (std::max)(stats.maxInfluences, weighted);
        }
        u32 sets = 0;
        while (mesh.attributes.has(wem::geom::names::uv(sets), wem::geom::Domain::Halfedge))
            ++sets;
        stats.uvSets = (std::max)(stats.uvSets, sets);
        stats.tangents = stats.tangents && mesh.attributes.has(wem::geom::names::kTangent, wem::geom::Domain::Halfedge);
        const wem::geom::RepairLog::Stats repaired = mesh.repairLog.stats();
        stats.importSplits += repaired.verticesAdded;
        stats.importDroppedFaces += repaired.facesDropped;
        if (surface)
            CountSurface(mesh, stats);
    }
    stats.bones.assign(bones.begin(), bones.end());
    return stats;
}

u32 WrittenVertices(const wem::Document& document, u32 model, std::span<const u32> meshes, wem::ProfileId profile) {
    static const wem::MdxConverter converter;
    u32 total = 0;
    for (const u32 m : meshes) {
        if (model >= document.models.size() || m >= document.models[model].meshes.size())
            continue;
        u32 written = 0;
        converter.checkGeoset(document, model, document.models[model].meshes[m], profile,
                              io::MdxVersionForWemProfile(profile), &written);
        total += written;
    }
    return total;
}

} // namespace whiteout::flakes::edit

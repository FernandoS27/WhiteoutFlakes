#include "edit/mesh_stats.h"

#include "edit/edit_session.h"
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
    // Per edge between two points: how many faces hold it, a vertex at each
    // end, and the first few of those faces.
    struct EdgeUse {
        u32 count = 0;
        u32 from = 0;
        u32 to = 0;
        std::vector<u32> faces;
    };
    std::unordered_map<u64, EdgeUse> uses;
    usize base = 0;
    for (u32 f = 0; f < faces.faceValence.size(); ++f) {
        const u32 valence = faces.faceValence[f];
        for (u32 c = 0; c < valence; ++c) {
            const u32 va = faces.cornerVertex[base + c];
            const u32 vb = faces.cornerVertex[base + (c + 1) % valence];
            const u32 a = pointOf(va);
            const u32 b = pointOf(vb);
            if (a == b || a >= parent.size() || b >= parent.size())
                continue;
            EdgeUse& use = uses[(static_cast<u64>((std::min)(a, b)) << 32) | (std::max)(a, b)];
            if (use.count++ == 0) {
                use.from = va;
                use.to = vb;
            }
            if (use.faces.size() < 8)
                use.faces.push_back(f);
            parent[Root(parent, a)] = Root(parent, b);
        }
        base += valence;
    }
    std::vector<u64> open, many;
    for (const auto& [edge, use] : uses) {
        if (use.count == 1)
            open.push_back(edge);
        else if (use.count > 2)
            many.push_back(edge);
    }
    stats.openEdges += static_cast<u32>(open.size());
    stats.nonManifoldEdges += static_cast<u32>(many.size());
    // In point order, so the same mesh lists the same edges every time.
    const std::span<const Vector3f> at =
        mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
    const auto keep = [&](std::vector<u64>& keys, std::vector<SurfaceEdge>& into) {
        std::sort(keys.begin(), keys.end());
        for (const u64 key : keys) {
            if (into.size() >= MeshStats::kSurfaceEdgesKept)
                break;
            const EdgeUse& use = uses.at(key);
            if (use.from < at.size() && use.to < at.size())
                into.push_back({at[use.from], at[use.to], use.faces});
        }
    };
    keep(open, stats.openAt);
    keep(many, stats.nonManifoldAt);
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

Shown<MeshNumbersKey, MeshNumbers> LatestMeshNumbers(EditSession& session, const std::vector<u32>& meshes, bool held) {
    /// The meshes, which share their arrays with the document's, and the nodes
    /// their skins are written by, as a document of one model.
    struct Input {
        wem::Document document;
        wem::ProfileId profile;
    };
    auto& numbers = session.State<DerivedValue<MeshNumbersKey, MeshNumbers>>();
    const MeshNumbersKey key{session.Generation(), meshes};
    if (held)
        return numbers.Last(key);
    return numbers.Latest(
        key, session.Workers(),
        [&] {
            const wem::Model& from = session.Document().models[session.ModelIndex()];
            Input input{{}, session.DrawnProfile()};
            wem::Model& model = input.document.models.emplace_back();
            model.nodes = from.nodes;
            for (const u32 m : meshes)
                if (m < from.meshes.size())
                    model.meshes.push_back(from.meshes[m]);
            return input;
        },
        [](Input input) {
            std::vector<u32> all(input.document.models[0].meshes.size());
            std::iota(all.begin(), all.end(), 0u);
            return MeshNumbers{CountMeshes(input.document.models[0], all, false),
                               WrittenVertices(input.document, 0, all, input.profile)};
        });
}

} // namespace whiteout::flakes::edit

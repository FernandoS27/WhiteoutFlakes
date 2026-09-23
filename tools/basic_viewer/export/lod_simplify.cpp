#include "lod_simplify.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/render_view.h>
#include <whiteout/models/wem/skinning/points.h>

#if WDX_HAVE_MESHOPT
#include <meshoptimizer.h>
#endif

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

#if WDX_HAVE_MESHOPT

static_assert(sizeof(Vector3f) == 3 * sizeof(f32), "positions are read as packed floats");

/// Whether @p desc asks for a second UV set.
bool AsksSecondUvSet(const geom::RenderMeshDesc& desc) {
    return std::any_of(desc.attributes.begin(), desc.attributes.end(),
                       [](const geom::AttrRequest& a) { return a.name == geom::names::uv(1); });
}

void Grow(wem::Extent& box, const Vector3f& p, bool& first) {
    if (first) {
        box.minimum = box.maximum = p;
        first = false;
        return;
    }
    box.minimum = {std::min(box.minimum.x, p.x), std::min(box.minimum.y, p.y),
                   std::min(box.minimum.z, p.z)};
    box.maximum = {std::max(box.maximum.x, p.x), std::max(box.maximum.y, p.y),
                   std::max(box.maximum.z, p.z)};
}

/// EDIT_MODE_MODELLING_DESIGN.md §8.3's body.
bool Simplify(const wem::Mesh& lod0, u32 targetTriangles, bool lockBorders, wem::Mesh& out,
              io::LodReport& report, const LodWeights& weights) {
    // 1. A prepared copy (§2.2). On an unwelded mesh every seam is a border, and
    //    locking or keeping borders would freeze every one of them.
    wem::Mesh prepared = lod0;
    geom::PrepareForModelling(prepared);

    // 2. The vertices the export draws, cut as `toMdx` cuts them.
    const geom::RenderMeshDesc desc = wem::MdxGeosetRenderDesc(prepared, wem::ProfileId::Wc3Reforged);
    const geom::RenderMesh view = geom::BuildRenderMesh(prepared, desc);
    const u32 vertexCount = view.vertexCount();
    if (vertexCount == 0 || view.indices.size() < 3) {
        report.stoppedBecause = "nothing drawn";
        return false;
    }
    const std::vector<Vector3f> positions = view.vertices.getPositions();
    const std::vector<Vector3f> normals = view.vertices.getNormals();
    const std::vector<Vector2f> uv0 = view.vertices.getUVs(0);
    const bool secondUv = AsksSecondUvSet(desc);
    const std::vector<Vector2f> uv1 = secondUv ? view.vertices.getUVs(1) : std::vector<Vector2f>{};
    const bool tangents = prepared.attributes.has(geom::names::kTangent, geom::Domain::Halfedge);
    const std::vector<Vector4f> tangent =
        tangents ? view.vertices.getTangents() : std::vector<Vector4f>{};
    if (positions.size() != vertexCount) {
        report.stoppedBecause = "the render view has no positions";
        return false;
    }

    // The attributes meshoptimizer keeps, one row per render vertex.
    const u32 stride = 3 + 2 + (secondUv ? 2u : 0u);
    std::vector<f32> attributes(static_cast<usize>(vertexCount) * stride, 0.0f);
    for (u32 v = 0; v < vertexCount; ++v) {
        f32* row = &attributes[static_cast<usize>(v) * stride];
        if (v < normals.size()) {
            row[0] = normals[v].x;
            row[1] = normals[v].y;
            row[2] = normals[v].z;
        }
        if (v < uv0.size()) {
            row[3] = uv0[v].x;
            row[4] = uv0[v].y;
        }
        if (secondUv && v < uv1.size()) {
            row[5] = uv1[v].x;
            row[6] = uv1[v].y;
        }
    }
    std::vector<f32> attributeWeights = {weights.normal, weights.normal, weights.normal,
                                         weights.uv0,    weights.uv0};
    if (secondUv) {
        attributeWeights.push_back(weights.uv1);
        attributeWeights.push_back(weights.uv1);
    }

    // Locked: the render vertices of points whose members bind differently --
    // the creases the weld kept apart (meshoptimizer locks every wedge at a
    // locked position) -- and any vertex two sections share, so the boundary
    // between two geosets' faces cannot open.
    std::vector<unsigned char> lock(vertexCount, 0);
    const wem::skinning::PointTable points = wem::skinning::BuildPointTable(prepared);
    std::vector<u8> lockedPoint(points.pointCount, 0);
    for (const u32 p : wem::skinning::DisagreeingPoints(prepared, points))
        if (p < lockedPoint.size())
            lockedPoint[p] = 1;
    for (u32 v = 0; v < vertexCount; ++v) {
        const u32 wemVertex = view.vertexToWemVertex[v];
        if (wemVertex < points.pointOf.size() && points.pointOf[wemVertex] < lockedPoint.size() &&
            lockedPoint[points.pointOf[wemVertex]] != 0)
            lock[v] = meshopt_SimplifyVertex_Lock;
    }
    std::vector<u32> rangeOf(vertexCount, ~0u);
    for (u32 r = 0; r < view.ranges.size(); ++r) {
        const geom::RenderRange& range = view.ranges[r];
        for (u32 i = 0; i < range.indexCount; ++i) {
            const u32 v = view.indices[range.firstIndex + i];
            if (rangeOf[v] == ~0u)
                rangeOf[v] = r;
            else if (rangeOf[v] != r)
                lock[v] = meshopt_SimplifyVertex_Lock;
        }
    }

    // 3. Each section to its share of the target, the count deciding
    //    (`target_error` is FLT_MAX).
    const u32 total = static_cast<u32>(view.indices.size() / 3);
    const unsigned int options = (lockBorders ? meshopt_SimplifyLockBorder : 0u) |
                                 (view.ranges.size() > 1 ? meshopt_SimplifySparse : 0u);
    std::vector<u32> kept;
    std::vector<u32> keptSection;
    f32 worst = 0.0f;
    for (const geom::RenderRange& range : view.ranges) {
        const u32 triangles = range.indexCount / 3;
        if (triangles == 0)
            continue;
        const u32 share = static_cast<u32>(std::lround(static_cast<f64>(targetTriangles) *
                                                       triangles / std::max<u32>(total, 1u)));
        std::vector<u32> destination(range.indexCount);
        f32 error = 0.0f;
        const usize count = meshopt_simplifyWithAttributes(
            destination.data(), &view.indices[range.firstIndex], range.indexCount,
            reinterpret_cast<const f32*>(positions.data()), vertexCount, sizeof(Vector3f),
            attributes.data(), stride * sizeof(f32), attributeWeights.data(), stride, lock.data(),
            static_cast<usize>(std::max<u32>(share, 1u)) * 3, FLT_MAX, options, &error);
        worst = std::max(worst, error);
        for (usize i = 0; i < count; ++i)
            kept.push_back(destination[i]);
        for (usize t = 0; t < count / 3; ++t)
            keptSection.push_back(range.section);
    }
    if (kept.empty()) {
        report.stoppedBecause = "every triangle collapsed";
        return false;
    }

    // 4. A WEM mesh from the kept render vertices, one WEM vertex each, as an
    //    import makes them: position and every corner value from the render
    //    vertex, the tangent included, the skin from its WEM vertex unchanged
    //    (the output indexes the input), and the face set through the build's
    //    repair, so the result is Structural- and Manifold-clean. The tangent
    //    is the one the export writes for LOD 0: recomputed over the coarser
    //    faces, a vertex's corners split at every face-normal break and the
    //    level wrote up to three times LOD 0's vertices.
    geom::MeshBuilder builder;
    for (const wem::MeshSection& section : prepared.sections)
        builder.addSection(section);
    std::vector<u32> used(vertexCount, 0);
    for (const u32 v : kept)
        used[v] = 1;
    std::vector<u32> newOf(vertexCount, ~0u);
    for (u32 v = 0; v < vertexCount; ++v) {
        if (used[v] == 0)
            continue;
        newOf[v] = builder.addVertex(positions[v]).index();
        const u32 wemVertex = view.vertexToWemVertex[v];
        if (wemVertex < prepared.skin.vertexCount())
            for (const geom::Influence& influence : prepared.skin.forVertex(wemVertex))
                builder.addInfluence(geom::VertexId(newOf[v]), influence.bone, influence.weight);
    }
    for (usize t = 0; t < kept.size() / 3; ++t) {
        const u32 corners[3] = {kept[t * 3], kept[t * 3 + 1], kept[t * 3 + 2]};
        const geom::FaceId face =
            builder.addTriangle(geom::VertexId(newOf[corners[0]]), geom::VertexId(newOf[corners[1]]),
                                geom::VertexId(newOf[corners[2]]), keptSection[t]);
        for (u32 c = 0; c < 3; ++c) {
            const u32 v = corners[c];
            if (v < normals.size())
                builder.setCornerAttr(face, c, geom::names::kNormal, normals[v]);
            if (v < uv0.size())
                builder.setCornerAttr(face, c, geom::names::uv(0), uv0[v]);
            if (secondUv && v < uv1.size())
                builder.setCornerAttr(face, c, geom::names::uv(1), uv1[v]);
            if (tangents && v < tangent.size())
                builder.setCornerAttr(face, c, geom::names::kTangent, tangent[v]);
        }
    }
    geom::MeshBuilder::BuildOutcome built = builder.build();
    out = std::move(built.mesh);
    out.name = lod0.name;
    out.lodLevel = lod0.lodLevel;

    bool firstMesh = true;
    std::vector<u8> sectionSeen(out.sections.size(), 0);
    for (usize t = 0; t < kept.size() / 3; ++t) {
        for (u32 c = 0; c < 3; ++c) {
            const Vector3f& p = positions[kept[t * 3 + c]];
            Grow(out.bounds, p, firstMesh);
            const u32 s = keptSection[t];
            if (s < out.sections.size()) {
                bool first = sectionSeen[s] == 0;
                Grow(out.sections[s].bounds, p, first);
                sectionSeen[s] = 1;
            }
        }
    }

    // 5. The report.
    report.triangles = static_cast<u32>(kept.size() / 3);
    report.error = worst;
    if (report.triangles > targetTriangles)
        report.stoppedBecause = "stopped at " + std::to_string(report.triangles) +
                                (lockBorders ? ": topology and locked borders" : ": topology");
    return true;
}

#endif // WDX_HAVE_MESHOPT

} // namespace

io::LodSimplifier MakeLodSimplifier() {
#if WDX_HAVE_MESHOPT
    return [](const wem::Mesh& lod0, u32 targetTriangles, bool lockBorders, wem::Mesh& out,
              io::LodReport& report) {
        return Simplify(lod0, targetTriangles, lockBorders, out, report, LodWeights{});
    };
#else
    return {};
#endif
}

bool LodSimplifierAvailable() {
#if WDX_HAVE_MESHOPT
    return true;
#else
    return false;
#endif
}

} // namespace whiteout::flakes

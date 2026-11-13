#include "uv_charts.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/triangulation.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/geometry/uv/seams.h>

#if WDX_HAVE_XATLAS
#include <xatlas.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

/// What both functions say when this build has no xatlas. A key, not a
/// sentence: the catalogue holds the sentence and the UI translates it.
constexpr const char* kUnavailable = "edit.uv.seams.from_shape.unavailable";

/// The map the occlusion unwrap lays out for, and what its overlap is measured
/// on. D§9.2's own number.
constexpr u32 kOcclusionResolution = 1024;

/// One mesh flattened into a triangle list, and where each triangle came from.
struct Triangles {
    std::vector<u32> indices;    ///< 3 vertex ids per triangle.
    std::vector<u32> faceOf;     ///< One face id per triangle.
};

/// @p view's faces as the export draws them: through `TriangulateFace`, so the
/// charting, the picture and the file all cut a polygon the same way.
Triangles TrianglesOf(const wem::Mesh& view) {
    Triangles out;
    const geom::Topology& topology = view.topology();
    const std::span<const Vector3f> positions =
        view.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);

    std::vector<u32> loop;
    std::vector<u32> cut;
    for (u32 f = 0; f < topology.faceCount(); ++f) {
        const geom::FaceId face{f};
        if (topology.isDeleted(face)) {
            continue;
        }
        loop.clear();
        const geom::HalfedgeId first = topology.halfedge(face);
        geom::HalfedgeId walk = first;
        do {
            loop.push_back(topology.from(walk).value());
            walk = topology.next(walk);
        } while (walk != first && loop.size() < topology.halfedgeCount());
        if (loop.size() < 3) {
            continue;
        }
        cut.clear();
        geom::TriangulateFace(loop, positions, view.triangulation.row(f), cut);
        for (u32 i = 0; i + 2 < cut.size(); i += 3) {
            out.indices.insert(out.indices.end(),
                               {loop[cut[i]], loop[cut[i + 1]], loop[cut[i + 2]]});
            out.faceOf.push_back(f);
        }
    }
    return out;
}

/// Every live face of @p view, for the whole-mesh callers.
std::vector<geom::FaceId> AllFaces(const wem::Mesh& view) {
    std::vector<geom::FaceId> faces;
    const geom::Topology& topology = view.topology();
    for (u32 f = 0; f < topology.faceCount(); ++f) {
        const geom::FaceId face{f};
        if (!topology.isDeleted(face)) {
            faces.push_back(face);
        }
    }
    return faces;
}

#if WDX_HAVE_XATLAS

// A named function: clang can't convert a variadic lambda to a function pointer.
int PrintToStderr(const char* format, ...) {
    va_list args;
    va_start(args, format);
    const int written = std::vfprintf(stderr, format, args);
    va_end(args);
    return written;
}

/// xatlas prints through a callback; it goes to stderr once, and it is never
/// verbose. Registered on the first call because xatlas keeps it globally.
void InstallPrinter() {
    static const bool once = [] {
        xatlas::SetPrint(PrintToStderr, false);
        return true;
    }();
    (void)once;
}

/// An atlas that frees itself: xatlas hands back a raw `Atlas*` and every exit
/// from the charting has to destroy it. A refusal is a value here, so there are
/// several exits.
class AtlasHandle {
public:
    AtlasHandle() : atlas_(xatlas::Create()) {}
    ~AtlasHandle() {
        if (atlas_ != nullptr) {
            xatlas::Destroy(atlas_);
        }
    }
    AtlasHandle(const AtlasHandle&) = delete;
    AtlasHandle& operator=(const AtlasHandle&) = delete;

    xatlas::Atlas* get() const {
        return atlas_;
    }

private:
    xatlas::Atlas* atlas_ = nullptr;
};

#endif // WDX_HAVE_XATLAS

/// The texels two islands both claim, as a share of the texels claimed at all.
///
/// Rasterised by the centre-inside rule at @p resolution, which is the rule the
/// packer's own mask uses: a texel belongs to the island whose triangle covers
/// its centre.
f32 OverlapOf(const wem::Mesh& view, const uv::UvIslands& islands, u32 set, u32 resolution) {
    const std::span<const Vector2f> uvs =
        view.attributes.get<const Vector2f>(geom::names::uv(set), geom::Domain::Halfedge);
    if (uvs.empty() || islands.count == 0) {
        return 0.0f;
    }
    const geom::Topology& topology = view.topology();
    const Triangles triangles = TrianglesOf(view);

    // One owner per texel, and a second visit by a different island is the
    // overlap. `kInvalidId` is "nobody has claimed it".
    std::vector<u32> owner(static_cast<usize>(resolution) * resolution, geom::kInvalidId);
    u32 covered = 0;
    u32 shared = 0;

    // The corner of each triangle, so the UVs come from the halfedges and not
    // from the vertices: a wedge is a corner, and two islands meet at one
    // vertex with two different UVs.
    std::vector<Vector2f> cornerUv(topology.halfedgeCount());
    std::vector<u32> cornerFace(topology.halfedgeCount(), geom::kInvalidId);
    for (u32 h = 0; h < topology.halfedgeCount(); ++h) {
        const geom::HalfedgeId corner{h};
        if (topology.isDeleted(corner) || !topology.face(corner).valid()) {
            continue;
        }
        cornerFace[h] = topology.face(corner).value();
        if (h < uvs.size()) {
            cornerUv[h] = uvs[h];
        }
    }

    // A triangle's three UVs, found by matching its vertices against the face's
    // corners. A face has few corners, so the walk is cheaper than a table.
    for (usize t = 0; t + 2 < triangles.indices.size(); t += 3) {
        const u32 face = triangles.faceOf[t / 3];
        const u32 island = islands.islandOfFace.size() > face ? islands.islandOfFace[face]
                                                              : geom::kInvalidId;
        if (island == geom::kInvalidId) {
            continue;
        }
        Vector2f p[3];
        bool found = true;
        for (u32 k = 0; k < 3; ++k) {
            const u32 want = triangles.indices[t + k];
            const geom::HalfedgeId first = topology.halfedge(geom::FaceId{face});
            geom::HalfedgeId walk = first;
            bool hit = false;
            do {
                if (topology.from(walk).value() == want) {
                    p[k] = cornerUv[walk.index()];
                    hit = true;
                    break;
                }
                walk = topology.next(walk);
            } while (walk != first);
            found = found && hit;
        }
        if (!found) {
            continue;
        }

        const f32 scale = static_cast<f32>(resolution);
        f32 minX = std::min({p[0].x, p[1].x, p[2].x}) * scale;
        f32 maxX = std::max({p[0].x, p[1].x, p[2].x}) * scale;
        f32 minY = std::min({p[0].y, p[1].y, p[2].y}) * scale;
        f32 maxY = std::max({p[0].y, p[1].y, p[2].y}) * scale;
        const i32 x0 = std::max(0, static_cast<i32>(std::floor(minX)));
        const i32 x1 = std::min(static_cast<i32>(resolution) - 1, static_cast<i32>(std::ceil(maxX)));
        const i32 y0 = std::max(0, static_cast<i32>(std::floor(minY)));
        const i32 y1 = std::min(static_cast<i32>(resolution) - 1, static_cast<i32>(std::ceil(maxY)));

        const Vector2f a{p[0].x * scale, p[0].y * scale};
        const Vector2f b{p[1].x * scale, p[1].y * scale};
        const Vector2f c{p[2].x * scale, p[2].y * scale};
        const f32 area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::abs(area) < 1e-12f) {
            continue;
        }
        for (i32 y = y0; y <= y1; ++y) {
            for (i32 x = x0; x <= x1; ++x) {
                const f32 px = static_cast<f32>(x) + 0.5f;
                const f32 py = static_cast<f32>(y) + 0.5f;
                const f32 w0 = ((b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x)) / area;
                const f32 w1 = ((c.x - b.x) * (py - b.y) - (c.y - b.y) * (px - b.x)) / area;
                const f32 w2 = ((a.x - c.x) * (py - c.y) - (a.y - c.y) * (px - c.x)) / area;
                if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) {
                    continue;
                }
                u32& slot = owner[static_cast<usize>(y) * resolution + static_cast<usize>(x)];
                if (slot == geom::kInvalidId) {
                    slot = island;
                    ++covered;
                } else if (slot != island) {
                    ++shared;
                    slot = island;
                }
            }
        }
    }
    return covered == 0 ? 0.0f : static_cast<f32>(shared) / static_cast<f32>(covered);
}

} // namespace

bool ShapeChartsAvailable() {
#if WDX_HAVE_XATLAS
    return true;
#else
    return false;
#endif
}

ChartsResult ChartsFromShape(wem::Mesh& view, std::span<const geom::FaceId> faces, u32 set,
                             f32 detail) {
    ChartsResult result;
#if !WDX_HAVE_XATLAS
    (void)view;
    (void)faces;
    (void)set;
    (void)detail;
    result.whyNot = kUnavailable;
    return result;
#else
    InstallPrinter();

    const geom::Topology& topology = std::as_const(view).topology();
    const std::span<const Vector3f> positions =
        std::as_const(view).attributes.get<const Vector3f>(geom::names::kPosition,
                                                           geom::Domain::Vertex);
    if (positions.empty() || topology.faceCount() == 0) {
        result.whyNot = kUnavailable;
        return result;
    }

    const Triangles triangles = TrianglesOf(view);
    if (triangles.faceOf.empty()) {
        return result;
    }

    // The faces asked for; everything else is ignored rather than removed, so
    // the vertex ids stay the mesh's own.
    std::vector<u8> asked(topology.faceCount(), 0);
    for (const geom::FaceId face : faces) {
        if (face.valid() && face.index() < asked.size()) {
            asked[face.index()] = 1;
        }
    }

    // The regions the mesh already makes: a mark, a section border, a mesh
    // border. xatlas is told they are different materials, which it never joins
    // a chart across -- so a run cannot cross a decision already taken.
    const uv::UvIslands regions = uv::BuildUvIslands(view, set);

    // A byte array, not `std::vector<bool>`: that one is a bitfield and its
    // storage is not an array of `bool` for xatlas to read.
    std::vector<u8> ignore(triangles.faceOf.size(), 0);
    std::vector<u32> material(triangles.faceOf.size(), 0);
    for (usize t = 0; t < triangles.faceOf.size(); ++t) {
        const u32 face = triangles.faceOf[t];
        ignore[t] = asked[face] == 0 ? 1u : 0u;
        material[t] = face < regions.islandOfFace.size() ? regions.islandOfFace[face] : 0;
    }

    xatlas::MeshDecl decl;
    decl.vertexCount = topology.vertexCount();
    decl.vertexPositionData = positions.data();
    decl.vertexPositionStride = sizeof(Vector3f);
    decl.indexCount = static_cast<u32>(triangles.indices.size());
    decl.indexData = triangles.indices.data();
    decl.indexFormat = xatlas::IndexFormat::UInt32;
    decl.faceIgnoreData =
        ignore.empty() ? nullptr : reinterpret_cast<const bool*>(ignore.data());
    decl.faceMaterialData = material.data();
    decl.epsilon = geom::CoincidenceTolerance(view);

    AtlasHandle atlas;

    const xatlas::AddMeshError added = xatlas::AddMesh(atlas.get(), decl, 1);
    if (added != xatlas::AddMeshError::Success) {
        result.whyNot = xatlas::StringForEnum(added);
        return result;
    }
    xatlas::AddMeshJoin(atlas.get());

    xatlas::ChartOptions options;
    options.maxCost = detail;
    xatlas::ComputeCharts(atlas.get(), options);
    // xatlas fills `Atlas::meshes` only once the charts are packed. Its layout
    // is thrown away -- the flattening and the pack are ours -- so the pack is
    // the cheapest one it offers; the charts themselves are fixed by now.
    xatlas::PackOptions pack;
    pack.resolution = 64;
    pack.bilinear = false;
    pack.blockAlign = true;
    pack.rotateCharts = false;
    pack.rotateChartsToAxis = false;
    xatlas::PackCharts(atlas.get(), pack);
    if (atlas.get()->meshCount == 0) {
        return result;
    }

    // Which chart each face landed in. A polygon's triangles can in principle
    // split, so a face takes the chart of its first triangle: the marks this
    // writes are between faces, and a cut inside one is not something the mesh
    // can hold.
    const xatlas::Mesh& charted = atlas.get()->meshes[0];
    std::vector<u32> chartOfFace(topology.faceCount(), geom::kInvalidId);
    for (u32 c = 0; c < charted.chartCount; ++c) {
        const xatlas::Chart& chart = charted.chartArray[c];
        for (u32 i = 0; i < chart.faceCount; ++i) {
            const u32 triangle = chart.faceArray[i];
            if (triangle >= triangles.faceOf.size()) {
                continue;
            }
            const u32 face = triangles.faceOf[triangle];
            if (face < chartOfFace.size() && chartOfFace[face] == geom::kInvalidId) {
                chartOfFace[face] = c;
            }
        }
    }
    result.charts = charted.chartCount;

    // A chart border is every interior edge whose two faces landed apart. An
    // edge with an unasked face on one side is not one: the border there is the
    // edge of the selection, which already cuts.
    std::vector<geom::EdgeId> borders;
    for (u32 e = 0; e < topology.edgeCount(); ++e) {
        const geom::EdgeId edge{e};
        if (topology.isDeleted(edge)) {
            continue;
        }
        const geom::FaceId fa = topology.face(geom::Topology::halfedge(edge, 0));
        const geom::FaceId fb = topology.face(geom::Topology::halfedge(edge, 1));
        if (!fa.valid() || !fb.valid()) {
            continue;
        }
        if (asked[fa.index()] == 0 || asked[fb.index()] == 0) {
            continue;
        }
        const u32 ca = chartOfFace[fa.index()];
        const u32 cb = chartOfFace[fb.index()];
        if (ca != geom::kInvalidId && cb != geom::kInvalidId && ca != cb) {
            borders.push_back(edge);
        }
    }
    uv::ApplyMarks(view, set, borders, true);
    return result;
#endif
}

OcclusionResult UnwrapForOcclusion(wem::Mesh& view, u32 set, u32 padding, f32 detail) {
    OcclusionResult result;
    if (!ShapeChartsAvailable()) {
        result.whyNot = kUnavailable;
        return result;
    }

    // 1. The set has to exist before anything can be written into it; a set the
    //    file never held is born zero-filled and free, which is what a fresh
    //    unwrap wants.
    uv::EnsureUvSet(view, set);

    // 2. The set is made whole, not edited (D§9.2 step 2): a set Add just made
    //    is a copy of set 0, and its marks, pins and layout are set 0's. Left
    //    in place they would wall the charts along another map's seams.
    for (const std::string& name : {geom::names::uvSeam(set), geom::names::uvPin(set)}) {
        for (const geom::Domain domain : {geom::Domain::Edge, geom::Domain::Halfedge}) {
            if (view.attributes.has(name, domain)) {
                const std::span<u8> bits = view.attributes.get<u8>(name, domain);
                std::fill(bits.begin(), bits.end(), static_cast<u8>(0));
            }
        }
    }
    {
        const std::span<Vector2f> uvs = view.attributes.getOrCreate<Vector2f>(
            geom::names::uv(set), geom::Domain::Halfedge, geom::AttrType::F32x2);
        std::fill(uvs.begin(), uvs.end(), Vector2f{0.0f, 0.0f});
    }

    // 3. Charts by shape, over every face.
    const std::vector<geom::FaceId> faces = AllFaces(view);
    const ChartsResult charts = ChartsFromShape(view, faces, set, detail);
    if (!charts.ok()) {
        result.whyNot = charts.whyNot;
        return result;
    }

    // 4. Every island flattened on its own. `holdCurrent` off: the layout this
    //    replaces is whatever the set happened to hold, and holding it would
    //    pin the solve to a map nobody laid out.
    uv::UvIslands islands = uv::BuildUvIslands(view, set);
    uv::LscmOptions solve;
    solve.holdCurrent = false;
    for (u32 island = 0; island < islands.count; ++island) {
        uv::Lscm(view, islands, island, set, solve);
    }

    // 5. Free every face, so the pack may place all of them: an occlusion map
    //    is made here and now and has nothing already painted to respect.
    const std::span<u8> free = view.attributes.getOrCreate<u8>(
        geom::names::uvFree(set), geom::Domain::Face, geom::AttrType::Bool);
    std::fill(free.begin(), free.end(), static_cast<u8>(1));

    islands = uv::BuildUvIslands(view, set);
    uv::PackOptions pack;
    pack.resolution = kOcclusionResolution;
    pack.padding = padding;
    // No stacking: every chart is flattened alone, so congruent ones come out
    // on the same spot, and a shared texel is two surfaces' light in one.
    pack.keepStacks = false;
    const uv::PackResult packed = uv::Pack(view, islands, set, pack);

    result.islands = islands.count;
    result.coverage = packed.coverage;
    result.overlap = OverlapOf(view, islands, set, kOcclusionResolution);
    return result;
}

} // namespace whiteout::flakes

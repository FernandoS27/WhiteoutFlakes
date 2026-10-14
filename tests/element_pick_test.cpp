// G26, the element levels' pick (EDIT_MODE_MODELLING_DESIGN.md §4.4,
// EDIT_MODE_MODELLING_PLAN.md MV1).
//
// Every fixture is an `.mdx` geoset imported as the viewer imports one, so the
// document mesh is unmodelled -- split at its seams -- and the pick runs on its
// prepared view, as a level does:
//   - an edge across a seam is one edge, and the two drawn edges it is map to it;
//   - a diagonal is never picked, and maps to no edge;
//   - a twin point the weld kept apart comes with its point;
//   - a marquee takes what it crosses, and what is behind only under Select
//     Through.
// The camera is an orthographic one looking down -Z at the fixture's plane.

#include "core/mesh_overlay.h"
#include "edit/element_pick.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/ops.h>
#include <whiteout/models/wem/geometry/topology.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace mdx = ::whiteout::mdx;

namespace {

/// Quads of side 1 along +X, @p columns of them in one row, two triangles each.
/// @p seam: the vertices at x = seam are doubled for the quads to their right,
/// with a shifted UV (a texture seam). @p splitBone: the doubles bind bone 1
/// instead of 0 and keep their UV (a binding the weld keeps apart).
mdx::Geoset Strip(u32 columns, i32 seam = -1, bool splitBone = false) {
    mdx::Geoset g;
    const auto add = [&](f32 x, f32 y, f32 u, u8 group) {
        g.vertexPositions.push_back(Vector3f{x, y, 0});
        g.vertexNormals.push_back(Vector3f{0, 0, 1});
        g.vertexGroups.push_back(group);
        return static_cast<u16>(g.vertexPositions.size() - 1);
    };
    std::vector<Vector2f> uvs;
    std::vector<u16> bottom, top, bottomRight, topRight;
    for (u32 x = 0; x <= columns; ++x) {
        const f32 u = static_cast<f32>(x) / static_cast<f32>(columns);
        bottom.push_back(add(static_cast<f32>(x), 0, u, 0));
        uvs.push_back({u, 0});
        top.push_back(add(static_cast<f32>(x), 1, u, 0));
        uvs.push_back({u, 1});
        bottomRight.push_back(bottom.back());
        topRight.push_back(top.back());
        if (static_cast<i32>(x) == seam) {
            const f32 shifted = splitBone ? u : u + 0.5f;
            const u8 group = splitBone ? 1 : 0;
            bottomRight.back() = add(static_cast<f32>(x), 0, shifted, group);
            uvs.push_back({shifted, 0});
            topRight.back() = add(static_cast<f32>(x), 1, shifted, group);
            uvs.push_back({shifted, 1});
        }
    }
    for (u32 x = 0; x < columns; ++x) {
        // The quad's left side uses the right-hand copy of its column.
        const u16 a = bottomRight[x], b = bottom[x + 1], c = top[x + 1], d = topRight[x];
        for (const u16 v : {a, b, c, a, c, d})
            g.faces.push_back(v);
    }
    g.textureCoordinateSets.push_back(uvs);
    g.materialId = 0;
    g.matrixIndices = {0, 1};
    g.matrixGroups = {1, 1};
    return g;
}

wem::Document Import(mdx::Geoset geoset) {
    mdx::Model model;
    model.version = 800;
    model.modelName = "elements";
    mdx::Texture texture;
    texture.fileName = "textures/t.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    mdx::Layer::SubTexture sub;
    sub.textureId = 0;
    layer.subTextures.push_back(sub);
    material.layers.push_back(layer);
    model.materials.push_back(material);
    for (u32 b = 0; b < 2; ++b) {
        mdx::Bone bone;
        bone.node.name = b == 0 ? "root" : "other";
        bone.node.objectId = b;
        bone.node.parentId = b == 0 ? mdx::Node::NO_PARENT : 0;
        model.bones.push_back(bone);
        model.pivotPoints.push_back(Vector3f{0, 0, 0});
    }
    model.geosets.push_back(std::move(geoset));
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

// The camera: orthographic, 200 pixels to a unit, centred on (kCx, kCy).
constexpr f32 kScale = 0.4f;
constexpr f32 kCx = 1.5f;
constexpr f32 kCy = 0.5f;

Matrix44f Ortho() {
    Matrix44f m = Matrix44f::identity();
    m.data[0][0] = kScale;
    m.data[3][0] = -kCx * kScale;
    m.data[1][1] = kScale;
    m.data[3][1] = -kCy * kScale;
    m.data[2][2] = 0.01f;
    return m;
}

Vector2f Ndc(f32 x, f32 y) {
    return {(x - kCx) * kScale, (y - kCy) * kScale};
}

/// The pointer over document point (@p x, @p y).
edit::PickView ViewAt(f32 x, f32 y) {
    edit::PickView v;
    v.viewProjection = Ortho();
    v.viewport = {1000.0f, 1000.0f};
    const Vector2f n = Ndc(x, y);
    v.pointer = {(n.x * 0.5f + 0.5f) * 1000.0f, (0.5f - n.y * 0.5f) * 1000.0f};
    v.origin = {x, y, 10.0f};
    v.direction = {0, 0, -1};
    v.eye = {kCx, kCy, 10.0f};
    return v;
}

std::vector<edit::PickTarget> TargetsOf(const edit::PreparedMesh& view) {
    return {{0, &view.points, &view.cast}};
}

Vector3f PositionOf(const edit::PreparedMesh& view, u32 vertex) {
    return view.cast.positions[vertex];
}

/// Dissolves the edge between the vertices at @p a and @p b of @p mesh.
bool DissolveBetween(wem::Mesh& mesh, Vector3f a, Vector3f b) {
    if (!mesh.ensureConnectivity().ok())
        return false;
    const auto positions = std::as_const(mesh).attributes.get<const Vector3f>(geom::names::kPosition,
                                                                              geom::Domain::Vertex);
    const geom::Topology& topology = std::as_const(mesh).topology();
    for (u32 va = 0; va < positions.size(); ++va) {
        if (!(positions[va] == a))
            continue;
        for (u32 vb = 0; vb < positions.size(); ++vb) {
            if (!(positions[vb] == b))
                continue;
            const geom::HalfedgeId h = topology.findHalfedge(geom::VertexId(va), geom::VertexId(vb));
            if (!h.valid())
                continue;
            const bool ok = geom::DissolveEdge(mesh, geom::Topology::edge(h));
            mesh.invalidateConnectivity();
            return ok;
        }
    }
    return false;
}

} // namespace

TEST_CASE("An edge across a seam is one edge", "[elements][pick]") {
    wem::Document document = Import(Strip(3, /*seam=*/2));
    wem::Mesh& mesh = document.models[0].meshes[0];
    REQUIRE(mesh.vertexCount() == 10u); // the seam's column twice
    REQUIRE_FALSE(geom::IsModelled(mesh));
    const edit::PreparedMesh view = edit::PrepareView(mesh, {});
    CHECK(view.copy->vertexCount() == 8u); // welded across the seam
    // Nothing was written: the document mesh is as it was.
    CHECK(mesh.vertexCount() == 10u);
    CHECK_FALSE(geom::IsModelled(mesh));

    const std::vector<edit::PickTarget> targets = TargetsOf(view);
    const edit::ElementPick pick = edit::PickEdge(targets, ViewAt(2.0f, 0.5f), false);
    REQUIRE(pick.Hit());
    const u32 a = view.cast.edgeVertex[pick.element * 2], b = view.cast.edgeVertex[pick.element * 2 + 1];
    CHECK(PositionOf(view, a).x == 2.0f);
    CHECK(PositionOf(view, b).x == 2.0f);

    // The two drawn edges the seam is, one each side, are that one edge.
    const std::vector<wem::DrawnElements> drawn = wem::MdxGeosetElements(document, 0, wem::ProfileId::Wc3Classic);
    REQUIRE(drawn.size() == 1);
    const edit::DrawnMap map = edit::MapDrawn(0, drawn[0], view, *view.copy);
    const auto edges = renderer::core::BuildMeshEdges(drawn[0].triangles, static_cast<u32>(drawn[0].vertices.size()));
    CHECK(map.edgeOf.size() == edges.size());
    CHECK(std::count(map.edgeOf.begin(), map.edgeOf.end(), pick.element) == 2);
    // And the seam's four drawn vertices are its two points' vertices.
    std::vector<u32> prepared;
    for (u32 v = 0; v < drawn[0].vertices.size(); ++v)
        if (PositionOf(view, map.vertexOf[v]).x == 2.0f)
            prepared.push_back(map.vertexOf[v]);
    std::sort(prepared.begin(), prepared.end());
    prepared.erase(std::unique(prepared.begin(), prepared.end()), prepared.end());
    CHECK(prepared.size() == 2);
}

TEST_CASE("A diagonal is never picked and maps to no edge", "[elements][pick]") {
    wem::Document document = Import(Strip(3));
    wem::Mesh& mesh = document.models[0].meshes[0];
    // Each quad's two triangles joined into one face: its diagonal is no edge.
    for (f32 x = 0; x < 3; ++x)
        REQUIRE(DissolveBetween(mesh, {x, 0, 0}, {x + 1, 1, 0}));
    const edit::PreparedMesh view = edit::PrepareView(mesh, {});
    REQUIRE(view.copy->faceSet().faceCount() == 3u);
    const std::vector<edit::PickTarget> targets = TargetsOf(view);
    // The middle of a quad, on its diagonal and 100 pixels from any edge.
    CHECK_FALSE(edit::PickEdge(targets, ViewAt(0.5f, 0.5f), false).Hit());
    CHECK(edit::PickEdge(targets, ViewAt(0.5f, 0.0f), false).Hit());
    // It still picks as the polygon it is inside.
    const edit::ElementPick face = edit::PickPolygon(targets, ViewAt(0.5f, 0.5f));
    REQUIRE(face.Hit());

    const std::vector<wem::DrawnElements> drawn = wem::MdxGeosetElements(document, 0, wem::ProfileId::Wc3Classic);
    REQUIRE(drawn.size() == 1);
    const edit::DrawnMap map = edit::MapDrawn(0, drawn[0], view, *view.copy);
    CHECK(std::count(map.edgeOf.begin(), map.edgeOf.end(), wem::kInvalidIndex) == 3);
    // The quad's two drawn triangles are its one face.
    CHECK(std::count(map.faceOf.begin(), map.faceOf.end(), face.element) == 2);
}

TEST_CASE("A twin point the weld kept apart comes with its point", "[elements][pick]") {
    wem::Document document = Import(Strip(2, /*seam=*/1, /*splitBone=*/true));
    wem::Mesh& mesh = document.models[0].meshes[0];
    const edit::PreparedMesh view = edit::PrepareView(mesh, {});
    // Bound differently, the column's two copies stay two vertices (rule 1).
    CHECK(view.copy->vertexCount() == 8u);
    CHECK(view.report.keptBinding > 0u);
    const std::vector<edit::PickTarget> targets = TargetsOf(view);
    const edit::ElementPick pick = edit::PickVertex(targets, ViewAt(1.0f, 0.0f));
    REQUIRE(pick.Hit());
    const std::vector<u32> members = edit::ElementsOfPick(edit::MeshLevel::Vertex, pick.element, *view.copy, view.points);
    REQUIRE(members.size() == 2);
    for (const u32 v : members) {
        CHECK(PositionOf(view, v).x == 1.0f);
        CHECK(PositionOf(view, v).y == 0.0f);
    }
    // The drawn copies map to the twins they are, not to whichever vertex sits
    // at their position: each drawn vertex keeps its own binding.
    const std::vector<wem::DrawnElements> drawn = wem::MdxGeosetElements(document, 0, wem::ProfileId::Wc3Classic);
    REQUIRE(drawn.size() == 1);
    const edit::DrawnMap map = edit::MapDrawn(0, drawn[0], view, *view.copy);
    const auto groups = [](const wem::Mesh& m, u32 v) {
        const u32 begin = m.skin.offsets[v], end = m.skin.offsets[v + 1];
        std::vector<u32> bones;
        for (u32 i = begin; i < end; ++i)
            bones.push_back(m.skin.influences[i].bone);
        return bones;
    };
    std::vector<u32> atSeam;
    for (u32 d = 0; d < drawn[0].vertices.size(); ++d) {
        REQUIRE(map.vertexOf[d] != wem::kInvalidIndex);
        CHECK(groups(*view.copy, map.vertexOf[d]) == groups(mesh, drawn[0].vertices[d]));
        if (PositionOf(view, map.vertexOf[d]).x == 1.0f)
            atSeam.push_back(map.vertexOf[d]);
    }
    std::sort(atSeam.begin(), atSeam.end());
    atSeam.erase(std::unique(atSeam.begin(), atSeam.end()), atSeam.end());
    CHECK(atSeam.size() == 4); // two points, two twins each

    // A marquee round it catches the point, and so both.
    const Vector2f lo = Ndc(0.9f, -0.1f), hi = Ndc(1.1f, 0.1f);
    const std::vector<Vector2f> box = {lo, {hi.x, lo.y}, hi, {lo.x, hi.y}};
    const std::vector<edit::ElementRegion> caught =
        edit::PickElementsInPolygon(targets, ViewAt(1.0f, 0.0f), edit::MeshLevel::Vertex, box);
    REQUIRE(caught.size() == 1);
    REQUIRE(caught[0].elements.size() == 1);
    CHECK(caught[0].elements[0] == pick.element);
}

namespace {

std::vector<Vector2f> Box(f32 x0, f32 y0, f32 x1, f32 y1) {
    const Vector2f lo = Ndc(x0, y0), hi = Ndc(x1, y1);
    return {lo, {hi.x, lo.y}, hi, {lo.x, hi.y}};
}

} // namespace

TEST_CASE("A marquee takes what it crosses", "[elements][pick]") {
    wem::Document document = Import(Strip(3));
    wem::Mesh& mesh = document.models[0].meshes[0];
    for (f32 x = 0; x < 3; ++x)
        REQUIRE(DissolveBetween(mesh, {x, 0, 0}, {x + 1, 1, 0}));
    const edit::PreparedMesh view = edit::PrepareView(mesh, {});
    const std::vector<edit::PickTarget> targets = TargetsOf(view);
    // Half of the first quad: that face.
    const std::vector<edit::ElementRegion> half =
        edit::PickElementsInPolygon(targets, ViewAt(0, 0), edit::MeshLevel::Polygon, Box(-0.1f, -0.1f, 0.6f, 1.1f));
    REQUIRE(half.size() == 1);
    CHECK(half[0].elements.size() == 1);
    // Inside it, holding no point of it: still that face.
    const std::vector<edit::ElementRegion> within =
        edit::PickElementsInPolygon(targets, ViewAt(0, 0), edit::MeshLevel::Polygon, Box(0.2f, 0.2f, 0.8f, 0.8f));
    REQUIRE(within.size() == 1);
    CHECK(within[0].elements == half[0].elements);
    // A little past it: the next one too.
    const std::vector<edit::ElementRegion> past =
        edit::PickElementsInPolygon(targets, ViewAt(0, 0), edit::MeshLevel::Polygon, Box(-0.1f, -0.1f, 1.1f, 1.1f));
    REQUIRE(past.size() == 1);
    CHECK(past[0].elements.size() == 2);
    // The edges: the first quad's four and the two the box reaches into,
    // never a diagonal.
    const std::vector<edit::ElementRegion> edges =
        edit::PickElementsInPolygon(targets, ViewAt(0, 0), edit::MeshLevel::Edge, Box(-0.1f, -0.1f, 1.1f, 1.1f));
    REQUIRE(edges.size() == 1);
    CHECK(edges[0].elements.size() == 6);
    // A box across the middle of the first quad's top edge alone, its ends out.
    const std::vector<edit::ElementRegion> across =
        edit::PickElementsInPolygon(targets, ViewAt(0, 0), edit::MeshLevel::Edge, Box(0.4f, 0.9f, 0.6f, 1.1f));
    REQUIRE(across.size() == 1);
    CHECK(across[0].elements.size() == 1);
}

TEST_CASE("A marquee leaves out the face behind unless Select Through", "[elements][pick]") {
    // The same strip twice, the second a unit behind the first.
    wem::Document front = Import(Strip(3));
    mdx::Geoset lower = Strip(3);
    for (Vector3f& p : lower.vertexPositions)
        p.z = -1.0f;
    wem::Document back = Import(std::move(lower));
    const edit::PreparedMesh shell = edit::PrepareView(front.models[0].meshes[0], {});
    const edit::PreparedMesh under = edit::PrepareView(back.models[0].meshes[0], {});
    const std::vector<edit::PickTarget> targets = {{0, &shell.points, &shell.cast}, {1, &under.points, &under.cast}};
    edit::PickView view = ViewAt(0, 0);
    view.sight = {0, 0, -1};
    // Inside the first quad's lower triangle, holding no point.
    const std::vector<Vector2f> box = Box(0.5f, 0.1f, 0.9f, 0.3f);
    const std::vector<edit::ElementRegion> seen =
        edit::PickElementsInPolygon(targets, view, edit::MeshLevel::Polygon, box);
    REQUIRE(seen.size() == 1);
    CHECK(seen[0].mesh == 0);
    CHECK(seen[0].elements.size() == 1);
    view.through = true;
    const std::vector<edit::ElementRegion> both =
        edit::PickElementsInPolygon(targets, view, edit::MeshLevel::Polygon, box);
    REQUIRE(both.size() == 2);
    CHECK(both[1].mesh == 1);
}

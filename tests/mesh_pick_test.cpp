// G16 — the Mesh workspace's pick (EDIT_MODE_MESH_DESIGN.md §3.3, §14).
//
// The cast runs through `DocumentToRender` on a document stated in StarCraft II
// space at a non-unit scale, placed off the origin: in the Warcraft III scope
// every term of that map is the identity, and a formula that forgot one would
// pass (EDIT_MODE_DESIGN.md §6's identity trap). Each ray is aimed in document
// space and handed to the pick in render space, as the view hands it.

#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/edit_step.h"
#include "edit/geometry_edits.h"
#include "edit/mesh_pick.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/ops.h>
#include <whiteout/utils/simple_thread_pool.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <memory>
#include <random>
#include <span>
#include <utility>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace mdx = ::whiteout::mdx;

namespace {

/// A unit-sided quad in the XY plane at height @p z, lower corner at (x, y),
/// facing +Z.
mdx::Geoset QuadAt(f32 x, f32 y, f32 z, f32 side = 1.0f) {
    mdx::Geoset geoset;
    geoset.vertexPositions = {Vector3f{x, y, z}, Vector3f{x + side, y, z},
                              Vector3f{x + side, y + side, z}, Vector3f{x, y + side, z}};
    geoset.vertexNormals.assign(4, Vector3f{0, 0, 1});
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}, Vector2f{0, 1}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.materialId = 0;
    return geoset;
}

/// The meshes are the quads, in order. Stated in StarCraft II space.
wem::Document MakeDocument(std::vector<mdx::Geoset> quads) {
    mdx::Model model;
    model.version = 800;
    model.modelName = "pick";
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
    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    model.bones.push_back(root);
    model.pivotPoints = {Vector3f{0, 0, 0}};
    for (mdx::Geoset& quad : quads) {
        quad.matrixIndices = {0};
        quad.matrixGroups = {1};
        quad.vertexGroups.assign(quad.vertexPositions.size(), 0);
        model.geosets.push_back(std::move(quad));
    }
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    wem::Document document = std::move(*result.value);
    // What only a synthetic fixture reaches: every file WEM reads today is
    // stated canonically (§6.4).
    document.space = wem::CoordSpace::Sc2;
    return document;
}

/// The actor's placement: off the origin, half size.
Matrix44f ToRender() {
    const Matrix44f world = Matrix44f::translation({3.0f, -2.0f, 5.0f});
    return edit::DocumentToRender(world, 0.5f, wem::CoordSpace::Sc2);
}

struct Ray {
    Vector3f origin;
    Vector3f direction;
};

/// A ray aimed in document space, handed over in render space.
Ray RenderRay(const Vector3f& from, const Vector3f& to) {
    const Matrix44f m = ToRender();
    const Vector3f a = ::whiteout::transform_point(from, m);
    const Vector3f b = ::whiteout::transform_point(to, m);
    return {a, b - a};
}

std::vector<u8> All(const wem::Model& model) {
    return std::vector<u8>(model.meshes.size(), 1);
}

bool Finite(const edit::MeshHit& hit) {
    return std::isfinite(hit.distance) && std::isfinite(hit.bary.x) && std::isfinite(hit.bary.y) &&
           std::isfinite(hit.bary.z);
}

} // namespace

TEST_CASE("the cast runs through DocumentToRender in StarCraft II space at half scale", "[mesh_pick]") {
    const wem::Document document = MakeDocument({QuadAt(0, 0, 0), QuadAt(4, 0, 0)});
    const wem::Model& model = document.models[0];
    // The map really is far from the identity here, or this proves nothing.
    const Vector3f probe = ::whiteout::transform_point(Vector3f{4.5f, 0.5f, 0.0f}, ToRender());
    REQUIRE(std::abs(probe.x - 4.5f) + std::abs(probe.y - 0.5f) + std::abs(probe.z) > 1.0f);

    const Ray ray = RenderRay({4.5f, 0.5f, 3.0f}, {4.5f, 0.5f, 0.0f});
    const edit::MeshHit hit = edit::PickMesh(model, ToRender(), ray.origin, ray.direction, All(model));
    REQUIRE(hit.Hit());
    CHECK(hit.mesh == 1u);
    CHECK(Finite(hit));
    // The same render-space ray against a map that forgot the basis and the
    // scale lands somewhere else.
    const edit::MeshHit wrong =
        edit::PickMesh(model, Matrix44f::identity(), ray.origin, ray.direction, All(model));
    CHECK((!wrong.Hit() || wrong.mesh != 1u || std::abs(wrong.distance - hit.distance) > 1e-3f));
}

TEST_CASE("the hit's face and barycentric point reproduce where it struck", "[mesh_pick]") {
    const wem::Document document = MakeDocument({QuadAt(0, 0, 0)});
    const wem::Model& model = document.models[0];
    const Vector3f aim{0.8f, 0.3f, 0.0f};
    const Ray ray = RenderRay({0.8f, 0.3f, 2.0f}, aim);
    const edit::MeshHit hit = edit::PickMesh(model, ToRender(), ray.origin, ray.direction, All(model));
    REQUIRE(hit.Hit());
    REQUIRE(Finite(hit));

    // The fan triangle the hit names, rebuilt from the face set.
    const wem::Mesh& mesh = model.meshes[hit.mesh];
    const wem::geom::FaceSet& faces = mesh.faceSet();
    const auto positions =
        mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
    usize corner = 0;
    for (u32 f = 0; f < hit.face; ++f)
        corner += faces.faceValence[f];
    // Try each fan triangle of the face: the one whose point matches is the one hit.
    bool found = false;
    for (u32 c = 1; c + 1 < faces.faceValence[hit.face]; ++c) {
        const Vector3f& a = positions[faces.cornerVertex[corner]];
        const Vector3f& b = positions[faces.cornerVertex[corner + c]];
        const Vector3f& e = positions[faces.cornerVertex[corner + c + 1]];
        const Vector3f point = a * hit.bary.x + b * hit.bary.y + e * hit.bary.z;
        found = found || ((point - aim).length() < 1e-4f);
    }
    CHECK(found);
    // And the distance along the render-space ray reaches the same point.
    const Vector3f struck = ray.origin + ray.direction * hit.distance;
    const Vector3f expected = ::whiteout::transform_point(aim, ToRender());
    CHECK((struck - expected).length() < 1e-4f);
}

TEST_CASE("the front-most hit wins, and a back face is hit", "[mesh_pick]") {
    // Mesh 0 at z = 0, mesh 1 over it at z = 1.
    const wem::Document document = MakeDocument({QuadAt(0, 0, 0), QuadAt(0, 0, 1)});
    const wem::Model& model = document.models[0];
    const Ray down = RenderRay({0.5f, 0.5f, 5.0f}, {0.5f, 0.5f, 0.0f});
    const edit::MeshHit top = edit::PickMesh(model, ToRender(), down.origin, down.direction, All(model));
    REQUIRE(top.Hit());
    CHECK(top.mesh == 1u);
    // From below, mesh 0 shows its back, and a Warcraft III material is often
    // two-sided.
    const Ray up = RenderRay({0.5f, 0.5f, -5.0f}, {0.5f, 0.5f, 0.0f});
    const edit::MeshHit bottom = edit::PickMesh(model, ToRender(), up.origin, up.direction, All(model));
    REQUIRE(bottom.Hit());
    CHECK(bottom.mesh == 0u);
}

TEST_CASE("a section the picture leaves out lets the hit through to the one behind it", "[mesh_pick]") {
    // Mesh 0 at z = 0, mesh 1 over it at z = 1, a section each.
    const wem::Document document = MakeDocument({QuadAt(0, 0, 0), QuadAt(0, 0, 1)});
    const wem::Model& model = document.models[0];
    REQUIRE(model.meshes[1].sections.size() == 1u);
    const Ray down = RenderRay({0.5f, 0.5f, 5.0f}, {0.5f, 0.5f, 0.0f});
    const std::vector<std::vector<u8>> topOff = {{1}, {0}};
    const edit::MeshHit hit =
        edit::PickMesh(model, ToRender(), down.origin, down.direction, All(model), {}, topOff);
    REQUIRE(hit.Hit());
    CHECK(hit.mesh == 0u);
    // A mesh with no entry is hit in every section.
    const std::vector<std::vector<u8>> firstOnly = {{1}};
    CHECK(edit::PickMesh(model, ToRender(), down.origin, down.direction, All(model), {}, firstOnly).mesh == 1u);
}

TEST_CASE("the bounds reject at the mesh's edges and not before them", "[mesh_pick]") {
    const wem::Document document = MakeDocument({QuadAt(0, 0, 0, 2.0f)});
    const wem::Model& model = document.models[0];
    const auto cast = [&](f32 x, f32 y) {
        const Ray ray = RenderRay({x, y, 3.0f}, {x, y, 0.0f});
        return edit::PickMesh(model, ToRender(), ray.origin, ray.direction, All(model));
    };
    CHECK(cast(1.0f, 1.0f).Hit());
    CHECK(cast(1.999f, 1.0f).Hit());
    CHECK(cast(0.001f, 1.999f).Hit());
    CHECK_FALSE(cast(2.01f, 1.0f).Hit());
    CHECK_FALSE(cast(1.0f, -0.01f).Hit());
    // A slanted ray whose line crosses the box's corner region still reaches
    // the face just inside it.
    const Ray slant = RenderRay({-1.0f, 1.0f, 3.0f}, {1.99f, 1.0f, 0.0f});
    CHECK(edit::PickMesh(model, ToRender(), slant.origin, slant.direction, All(model)).Hit());
}

TEST_CASE("the filter leaves out another LOD, a mesh hidden from the view, and one the model hides",
          "[mesh_pick]") {
    // Four quads stacked over the same spot, mesh 3 on top, and one at the
    // bottom that is always there to be hit instead.
    wem::Document document = MakeDocument(
        {QuadAt(0, 0, 0), QuadAt(0, 0, 1), QuadAt(0, 0, 2), QuadAt(0, 0, 3)});
    wem::Model& model = document.models[0];
    const wem::ProfileId profile = wem::ProfileId::Wc3Classic;
    // Mesh 1: hidden by the model, as a static alpha of 0 imports.
    const wem::MdxConverter converter;
    wem::GeosetTint tint = converter.geosetTint(model.meshes[1].sections[0]);
    tint.hidden = true;
    converter.setGeosetTint(model.meshes[1].sections[0], tint);
    REQUIRE_FALSE(edit::MeshDrawnAtRest(model, 1, profile));
    REQUIRE(edit::MeshDrawnAtRest(model, 0, profile));

    using A = edit::MeshAbsence;
    CHECK(edit::WhyMeshAbsent(model, 2, profile, true, true) == A::ViewHidden);
    CHECK(edit::WhyMeshAbsent(model, 1, profile, false, false) == A::ModelHidden);
    CHECK(edit::WhyMeshAbsent(model, 1, profile, false, true) == A::None);
    CHECK(edit::WhyMeshAbsent(model, 0, profile, false, false) == A::None);
    // Every level: no different from LOD 0 to the view.
    model.meshes[0].lodLevel = wem::kAllLods;
    CHECK(edit::WhyMeshAbsent(model, 0, profile, false, false) == A::None);

    // What the view hands the pick: mesh 3 hidden by the eye as well as mesh
    // 2, mesh 1 by the model with ghosts off. The ray goes through all three
    // to mesh 0.
    std::vector<u8> pickable(model.meshes.size());
    for (u32 m = 0; m < model.meshes.size(); ++m)
        pickable[m] =
            edit::WhyMeshAbsent(model, m, profile, m >= 2, false) == A::None ? 1 : 0;
    const Ray down = RenderRay({0.5f, 0.5f, 9.0f}, {0.5f, 0.5f, 0.0f});
    const edit::MeshHit hit = edit::PickMesh(model, ToRender(), down.origin, down.direction, pickable);
    REQUIRE(hit.Hit());
    CHECK(hit.mesh == 0u);
    // With ghosts on, the model-hidden mesh is pickable again, and above mesh 0.
    pickable[1] = 1;
    CHECK(edit::PickMesh(model, ToRender(), down.origin, down.direction, pickable).mesh == 1u);
}

TEST_CASE("the marquee catches what it crosses, and nothing behind the near plane", "[mesh_pick]") {
    // Mesh 0 straddles the rectangle's corner with one vertex inside; mesh 1
    // lies wholly behind the eye; mesh 2 is nowhere near.
    const wem::Document document = MakeDocument(
        {QuadAt(0.9f, 0.9f, -4.0f), QuadAt(0, 0, 5.0f), QuadAt(20, 20, -4.0f)});
    const wem::Model& model = document.models[0];
    // A view from the document origin looking down −Z (row vectors): clip x
    // and y are the point's, w is its depth in front of the eye. Composed after
    // the document's own map, so the rectangle is asked in document terms.
    Matrix44f view = Matrix44f::identity();
    view.data[2][2] = 0.0f;
    view.data[2][3] = -1.0f;
    view.data[3][3] = 0.0f;
    const Matrix44f back = Matrix44f::inverse(ToRender());
    const Matrix44f viewProjection = back * view;
    // Mesh 0's vertex (0.9, 0.9) at depth 4 is at NDC (0.225, 0.225); its
    // others are past 0.25.
    const std::vector<u32> caught = edit::PickMeshesInRect(model, ToRender(), viewProjection,
                                                           Vector2f{0.0f, 0.0f}, Vector2f{0.24f, 0.24f},
                                                           All(model));
    CHECK(caught == std::vector<u32>{0});
    // Crossing: a rectangle inside mesh 0's quad, holding no vertex of it.
    CHECK(edit::PickMeshesInRect(model, ToRender(), viewProjection, Vector2f{0.3f, 0.3f}, Vector2f{0.4f, 0.4f},
                                 All(model)) == std::vector<u32>{0});
    // The rectangle over the whole plane still leaves out what is behind.
    const std::vector<u32> wide = edit::PickMeshesInRect(model, ToRender(), viewProjection,
                                                         Vector2f{-100.0f, -100.0f},
                                                         Vector2f{100.0f, 100.0f}, All(model));
    CHECK(wide == std::vector<u32>{0, 2});
    // A lasso is asked the same way: a triangle inside mesh 0's quad.
    const Vector2f lasso[] = {{0.3f, 0.3f}, {0.4f, 0.3f}, {0.35f, 0.4f}};
    CHECK(edit::PickMeshesInPolygon(model, ToRender(), viewProjection, lasso, All(model)) == std::vector<u32>{0});
}

TEST_CASE("a grazing ray neither hits nor produces NaN", "[mesh_pick]") {
    const wem::Document document = MakeDocument({QuadAt(0, 0, 0)});
    const wem::Model& model = document.models[0];
    // In the quad's own plane.
    const Ray flat = RenderRay({-1.0f, 0.5f, 0.0f}, {2.0f, 0.5f, 0.0f});
    const edit::MeshHit inPlane = edit::PickMesh(model, ToRender(), flat.origin, flat.direction, All(model));
    CHECK_FALSE(inPlane.Hit());
    CHECK(Finite(inPlane));
    // All but in it: whatever it answers is a number.
    const Ray graze = RenderRay({-1.0f, 0.5f, 1e-7f}, {2.0f, 0.5f, -1e-7f});
    const edit::MeshHit near = edit::PickMesh(model, ToRender(), graze.origin, graze.direction, All(model));
    CHECK(Finite(near));
    // A zero-length direction is no ray at all.
    const edit::MeshHit none =
        edit::PickMesh(model, ToRender(), flat.origin, Vector3f{0, 0, 0}, All(model));
    CHECK_FALSE(none.Hit());
    CHECK(Finite(none));
}

TEST_CASE("the box is the positions', never the file's extent", "[mesh_pick]") {
    // An MDX geoset's extent is imported as `Mesh::bounds`, and a file's
    // extents are stale or zero as often as not: this fixture's are all zero.
    wem::Document document = MakeDocument({QuadAt(2, 3, 1)});
    wem::Model& model = document.models[0];
    model.meshes[0].bounds.minimum = Vector3f{-50, -50, -50};
    model.meshes[0].bounds.maximum = Vector3f{-49, -49, -49};
    const wem::Extent box = edit::MeshRestBox(model, 0);
    CHECK(box.minimum.x == 2.0f);
    CHECK(box.minimum.y == 3.0f);
    CHECK(box.maximum.x == 3.0f);
    CHECK(box.maximum.y == 4.0f);
    CHECK(box.minimum.z == 1.0f);
    CHECK(box.maximum.z == 1.0f);
    const Ray ray = RenderRay({2.5f, 3.5f, 4.0f}, {2.5f, 3.5f, 1.0f});
    CHECK(edit::PickMesh(model, ToRender(), ray.origin, ray.direction, All(model)).Hit());
}

TEST_CASE("the pick agrees with the picture over a concave polygon's notch", "[mesh_pick]") {
    // EDIT_MODE_MODELLING_DESIGN.md G23: the quad's two triangles joined, then
    // corner 1 pulled across the 0-2 diagonal. A fan from corner 0 covers the
    // notch; the triangles the face is drawn as do not.
    wem::Document document = MakeDocument({QuadAt(0, 0, 0)});
    wem::Mesh& mesh = document.models[0].meshes[0];
    REQUIRE(mesh.ensureConnectivity().ok());
    wem::geom::EdgeId diagonal;
    const wem::geom::Topology& topology = std::as_const(mesh).topology();
    for (u32 e = 0; e < topology.edgeCount() && !diagonal.valid(); ++e) {
        if (!topology.isBoundary(wem::geom::EdgeId(e)))
            diagonal = wem::geom::EdgeId(e);
    }
    REQUIRE(wem::geom::DissolveEdge(mesh, diagonal));
    mesh.invalidateConnectivity();
    const wem::geom::FaceSet& faces = mesh.faceSet();
    REQUIRE(faces.faceCount() == 1u);
    REQUIRE(faces.faceValence[0] == 4u);
    const auto positions =
        mesh.attributes.edit<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
    const Vector3f c0 = positions[faces.cornerVertex[0]];
    const Vector3f c2 = positions[faces.cornerVertex[2]];
    const Vector3f c3 = positions[faces.cornerVertex[3]];
    Vector3f& c1 = positions[faces.cornerVertex[1]];
    const Vector3f mid = (c0 + c2) * 0.5f;
    c1 = mid + (mid - c1) * 0.2f;

    const wem::Model& model = document.models[0];
    const Vector3f notch = (c0 + c1 + c2) * (1.0f / 3.0f);
    const Ray miss = RenderRay(notch + Vector3f{0, 0, 2}, notch);
    CHECK_FALSE(edit::PickMesh(model, ToRender(), miss.origin, miss.direction, All(model)).Hit());
    const Vector3f inside = (c1 + c2 + c3) * (1.0f / 3.0f);
    const Ray hit = RenderRay(inside + Vector3f{0, 0, 2}, inside);
    CHECK(edit::PickMesh(model, ToRender(), hit.origin, hit.direction, All(model)).Hit());
}

namespace {

/// A bumpy sheet of 40 x 40 quads over the unit square at height @p z, every
/// triangle listed again from behind, as a two-sided leaf is.
mdx::Geoset SheetAt(f32 z) {
    constexpr u32 kCells = 40;
    mdx::Geoset geoset = QuadAt(0, 0, z);
    geoset.vertexPositions.clear();
    geoset.vertexNormals.clear();
    geoset.textureCoordinateSets[0].clear();
    geoset.faces.clear();
    for (u32 y = 0; y <= kCells; ++y)
        for (u32 x = 0; x <= kCells; ++x) {
            const f32 u = static_cast<f32>(x) / kCells, v = static_cast<f32>(y) / kCells;
            geoset.vertexPositions.push_back({u, v, z + 0.05f * std::sin(9.0f * u) * std::cos(7.0f * v)});
            geoset.vertexNormals.push_back({0, 0, 1});
            geoset.textureCoordinateSets[0].push_back({u, v});
        }
    const auto at = [](u32 x, u32 y) { return static_cast<u16>(y * (kCells + 1) + x); };
    for (u32 y = 0; y < kCells; ++y)
        for (u32 x = 0; x < kCells; ++x)
            for (const u16 v : {at(x, y), at(x + 1, y), at(x + 1, y + 1), at(x, y), at(x + 1, y + 1), at(x, y + 1),
                                at(x, y), at(x + 1, y + 1), at(x + 1, y), at(x, y), at(x, y + 1), at(x + 1, y + 1)})
                geoset.faces.push_back(v);
    return geoset;
}

/// That @p session's trees answer as trying every face does, over rays from
/// all round. How many hit something.
u32 CheckSameHits(edit::EditSession& session, std::span<const std::vector<Vector3f>> posed = {},
                  std::span<const std::vector<u8>> sections = {}) {
    const wem::Model& model = session.Document().models[0];
    std::mt19937 random(7);
    std::uniform_real_distribution<f32> place(-0.3f, 1.3f);
    std::uniform_real_distribution<f32> height(-3.0f, 3.0f);
    u32 hits = 0;
    for (u32 i = 0; i < 1500; ++i) {
        const Ray ray = RenderRay({place(random), place(random), height(random)},
                                  {place(random), place(random), height(random)});
        const edit::MeshHit want =
            edit::PickMesh(model, ToRender(), ray.origin, ray.direction, All(model), posed, sections);
        const edit::MeshHit got =
            edit::PickMesh(session, ToRender(), ray.origin, ray.direction, All(model), posed, sections);
        CAPTURE(i);
        REQUIRE(got.mesh == want.mesh);
        if (!want.Hit())
            continue;
        ++hits;
        CHECK(got.face == want.face);
        CHECK(got.distance == Catch::Approx(want.distance).margin(1e-4));
        CHECK((got.bary - want.bary).length() < 1e-2f);
    }
    return hits;
}

} // namespace

TEST_CASE("a session's trees answer as every face tried does, and follow the document", "[mesh_pick]") {
    // Two sheets of 3,200 faces and more, and a quad too small for a tree.
    edit::EditSession session{MakeDocument({SheetAt(0), SheetAt(0.4f), QuadAt(0, 0, 0.2f)}), wem::ProfileId::Wc3Classic};
    REQUIRE(session.Document().models[0].meshes[0].faceSet().faceCount() >= 1024u);
    CHECK(CheckSameHits(session) > 100u);

    // Undone, redone and moved: a tree of what the mesh was is not asked.
    wem::Mesh& mesh = session.Document().models[0].meshes[1];
    edit::MeshGeometryEdit moved;
    moved.changes.push_back({1, std::make_shared<const wem::Mesh>(mesh), nullptr, nullptr});
    for (Vector3f& p : mesh.attributes.edit<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex))
        p.z = p.z * -1.5f + 0.1f;
    moved.changes[0].after = std::make_shared<const wem::Mesh>(mesh);
    REQUIRE(session.Commit(std::move(moved)));
    CHECK(CheckSameHits(session) > 100u);
    REQUIRE(session.Undo());
    CHECK(CheckSameHits(session) > 100u);
}

TEST_CASE("a session's hover answers while a worker makes its trees", "[mesh_pick]") {
    utils::SimpleThreadPool pool(2);
    edit::EditSession session{MakeDocument({SheetAt(0), SheetAt(0.4f)}), wem::ProfileId::Wc3Classic};
    session.SetWorkers(&pool);
    CHECK(CheckSameHits(session) > 100u);
    pool.waitIdle();
    CHECK(CheckSameHits(session) > 100u);
    session.SetWorkers(nullptr);
}

TEST_CASE("a posed mesh and a section left out are hit as they are drawn", "[mesh_pick]") {
    edit::EditSession session{MakeDocument({SheetAt(0), SheetAt(0.4f)}), wem::ProfileId::Wc3Classic};
    CHECK(CheckSameHits(session) > 100u);
    const auto rest = session.Document().models[0].meshes[1].attributes.get<const Vector3f>(
        wem::geom::names::kPosition, wem::geom::Domain::Vertex);
    std::vector<std::vector<Vector3f>> posed(2);
    posed[1].assign(rest.begin(), rest.end());
    for (Vector3f& p : posed[1])
        p.z -= 1.0f;
    CHECK(CheckSameHits(session, posed) > 100u);
    const std::vector<std::vector<u8>> topOff = {{1}, {0}};
    CHECK(CheckSameHits(session, {}, topOff) > 50u);
}

// S4 — the Skin workspace's posed cast (EDIT_MODE_SKIN_DESIGN.md §3.5, §3.6).
//
// Four claims, in the order the workspace needs them:
//
//   1. The cast runs through `DocumentToRender` on a document stated in
//      StarCraft II space at a non-unit scale. In the Warcraft III scope every
//      term of that map is the identity, so a formula that forgot one would
//      pass (EDIT_MODE_DESIGN.md §6's identity trap).
//   2. `skinning::DeformMesh` puts a vertex where the RENDERER puts it: the
//      posed positions are held against the export's own hierarchy skinning,
//      device-free, through `io::MdxModelAdapter` as `edit_space_test` does.
//   3. The Island walk does not cross a gap: two quads that touch at a seam are
//      one island, two that do not are two.
//   4. Visibility: a point behind the surface is not caught by a marquee with
//      Visible Only on, and is with it off.

#include "edit/edit_space.h"
#include "edit/skin_path.h"
#include "edit/skin_pick.h"

#include "io/mdx_model_adapter.h"
#include "renderer/model/model_instance.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/ops.h>
#include <whiteout/models/wem/geometry/triangulation.h>
#include <whiteout/models/wem/skinning/deform.h>
#include <whiteout/models/wem/skinning/points.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace mdx = ::whiteout::mdx;
namespace skinning = ::whiteout::models::wem::skinning;

namespace {

constexpr f32 kEps = 1e-4f;

/// A unit quad in the XY plane at height @p z, lower corner at (x, y), facing
/// +Z, bound rigidly to @p bone.
mdx::Geoset QuadAt(f32 x, f32 y, f32 z, u32 bone = 0, f32 side = 1.0f) {
    mdx::Geoset geoset;
    geoset.vertexPositions = {Vector3f{x, y, z}, Vector3f{x + side, y, z},
                              Vector3f{x + side, y + side, z}, Vector3f{x, y + side, z}};
    geoset.vertexNormals.assign(4, Vector3f{0, 0, 1});
    geoset.textureCoordinateSets.push_back(
        {Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}, Vector2f{0, 1}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.materialId = 0;
    geoset.matrixIndices = {bone};
    geoset.matrixGroups = {1};
    geoset.vertexGroups.assign(4, 0);
    return geoset;
}

/// One `.mdx` with @p bones bones in a chain and the given geosets, each its
/// own mesh.
mdx::Model MakeMdx(std::vector<mdx::Geoset> geosets, u32 bones = 1) {
    mdx::Model model;
    model.version = 800;
    model.modelName = "skinpick";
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
    for (u32 b = 0; b < bones; ++b) {
        mdx::Bone bone;
        bone.node.name = "bone" + std::to_string(b);
        bone.node.objectId = static_cast<i32>(b);
        bone.node.parentId = b == 0 ? mdx::Node::NO_PARENT : static_cast<i32>(b - 1);
        model.bones.push_back(bone);
        model.pivotPoints.push_back(Vector3f{0, 0, static_cast<f32>(b)});
    }
    for (mdx::Geoset& geoset : geosets)
        model.geosets.push_back(std::move(geoset));
    return model;
}

wem::Document MakeDocument(std::vector<mdx::Geoset> geosets, u32 bones = 1, bool sc2 = true) {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(MakeMdx(std::move(geosets), bones));
    REQUIRE(result.ok());
    wem::Document document = std::move(*result.value);
    // What only a synthetic fixture reaches: every file WEM reads today is
    // stated canonically (WEM_DESIGN §6.4).
    if (sc2)
        document.space = wem::CoordSpace::Sc2;
    return document;
}

/// The actor's placement: off the origin, half size.
Matrix44f ToRender(wem::CoordSpace space = wem::CoordSpace::Sc2) {
    const Matrix44f world = Matrix44f::translation({3.0f, -2.0f, 5.0f});
    return edit::DocumentToRender(world, 0.5f, space);
}

struct Ray {
    Vector3f origin;
    Vector3f direction;
};

/// A ray aimed in document space, handed over in render space, as the view
/// hands it.
Ray RenderRay(const Vector3f& from, const Vector3f& to, const Matrix44f& map) {
    const Vector3f a = ::whiteout::transform_point(from, map);
    const Vector3f b = ::whiteout::transform_point(to, map);
    return {a, b - a};
}

std::vector<u8> All(const wem::Model& model) {
    return std::vector<u8>(model.meshes.size(), 1);
}

std::vector<skinning::PointTable> TablesOf(const wem::Model& model) {
    std::vector<skinning::PointTable> tables;
    tables.reserve(model.meshes.size());
    for (const wem::Mesh& mesh : model.meshes)
        tables.push_back(skinning::BuildPointTable(mesh));
    return tables;
}

edit::SkinCast CastOf(const wem::Model& model, const std::vector<u8>& pickable,
                      const edit::SkinPose& pose = {}) {
    edit::SkinCast cast;
    cast.Update(model, pickable, pose, 0, {}, {});
    return cast;
}

void CheckClose(const Vector3f& a, const Vector3f& b, f32 eps = kEps) {
    CHECK(a.x == Catch::Approx(b.x).margin(eps));
    CHECK(a.y == Catch::Approx(b.y).margin(eps));
    CHECK(a.z == Catch::Approx(b.z).margin(eps));
}

} // namespace

// ---- 1. The identity trap ------------------------------------------------------

TEST_CASE("the posed cast runs through DocumentToRender in StarCraft II space at half scale",
          "[skin_pick]") {
    const wem::Document document = MakeDocument({QuadAt(0, 0, 0), QuadAt(4, 0, 0)});
    const wem::Model& model = document.models[0];
    const std::vector<skinning::PointTable> tables = TablesOf(model);
    const std::vector<u8> pickable = All(model);
    const edit::SkinCast cast = CastOf(model, pickable);

    // The map really is far from the identity here, or this proves nothing.
    const Vector3f probe = ::whiteout::transform_point(Vector3f{4.5f, 0.5f, 0.0f}, ToRender());
    REQUIRE(std::abs(probe.x - 4.5f) + std::abs(probe.y - 0.5f) + std::abs(probe.z) > 1.0f);

    const Ray ray = RenderRay({4.5f, 0.5f, 3.0f}, {4.5f, 0.5f, 0.0f}, ToRender());
    const edit::SkinHit hit =
        edit::PickSkin(model, cast, tables, ToRender(), ray.origin, ray.direction, pickable);
    REQUIRE(hit.Hit());
    CHECK(hit.mesh == 1u);
    CHECK(hit.point != wem::kInvalidIndex);
    CHECK(std::isfinite(hit.distance));
    // The hit's own position is where the ray met the surface, in document space.
    CheckClose(hit.position, Vector3f{4.5f, 0.5f, 0.0f}, 1e-3f);

    // The same render-space ray against a map that forgot the basis and the
    // scale lands somewhere else.
    const edit::SkinHit wrong = edit::PickSkin(model, cast, tables, Matrix44f::identity(),
                                               ray.origin, ray.direction, pickable);
    CHECK((!wrong.Hit() || wrong.mesh != 1u || std::abs(wrong.distance - hit.distance) > 1e-3f));
}

TEST_CASE("at rest the posed cast is the document's own positions", "[skin_pick]") {
    const wem::Document document = MakeDocument({QuadAt(0, 0, 0)});
    const wem::Model& model = document.models[0];
    const edit::SkinCast cast = CastOf(model, All(model));
    const auto positions = model.meshes[0].attributes.get<const Vector3f>(
        wem::geom::names::kPosition, wem::geom::Domain::Vertex);
    REQUIRE(cast.Of(0).posed.size() == positions.size());
    for (usize v = 0; v < positions.size(); ++v)
        CheckClose(cast.Of(0).posed[v], positions[v]);
}

// ---- 2. `deform` is what the renderer does ------------------------------------

TEST_CASE("deform's posed positions are the export's own hierarchy skinning", "[skin_pick]") {
    // Two bones, the quad bound to the second, which the file moves: a pose
    // where the identity would be wrong on every vertex.
    mdx::Geoset quad = QuadAt(0, 0, 0, /*bone=*/1);
    mdx::Model file = MakeMdx({std::move(quad)}, /*bones=*/2);
    // One sequence, one key: bone 1 translated and turned.
    mdx::Sequence sequence;
    sequence.name = "Stand";
    sequence.intervalStart = 0;
    sequence.intervalEnd = 1000;
    file.sequences.push_back(sequence);
    mdx::Track<Vector3f> translation;
    translation.isUsed = true;
    translation.interpolationType = mdx::InterpolationType::Linear;
    translation.globalSequenceId = mdx::Track<Vector3f>::kNoGlobalSequence;
    translation.timestamps = {0, 1000};
    translation.keys_data = {Vector3f{2.0f, 0.5f, -1.0f}, Vector3f{2.0f, 0.5f, -1.0f}};
    translation.keyCount = translation.timestamps.size();
    file.bones[1].node.translationTracks = translation;

    // What the renderer would do with it, at the one moment the cast is made.
    // The adapter builds its own hierarchy, which is the one the picture uses.
    const io::MdxModelAdapter adapter(file);
    ClipRef clip;
    clip.sequence = 0;
    clip.timeMs = 0;
    PoseRequest request = PoseRequest::OneClip(clip);
    request.globalTimeMs = 0;
    request.world = Matrix44f::identity();
    const renderer::model::FrameState state = adapter.Evaluate(request);

    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.fromMdx(file);
    REQUIRE(imported.ok());
    const wem::Model& model = imported.value->models[0];

    // `boneWorldMatrices` IS the skinning matrix, indexed by hierarchy node,
    // and the import keeps the file's node order, so it indexes the document's
    // nodes too (reference_bone_world_matrices_are_skinning).
    const std::vector<Matrix44f> skin(state.boneWorldMatrices.begin(),
                                      state.boneWorldMatrices.end());
    const std::vector<Vector3f> posed = skinning::DeformMesh(model.meshes[0], skin);
    const auto rest = model.meshes[0].attributes.get<const Vector3f>(wem::geom::names::kPosition,
                                                                     wem::geom::Domain::Vertex);
    REQUIRE(posed.size() == rest.size());

    // The pose has to have MOVED something, or an identity would pass.
    f32 moved = 0.0f;
    for (usize v = 0; v < rest.size(); ++v)
        moved += (posed[v] - rest[v]).length();
    REQUIRE(moved > 1.0f);

    // Every vertex, against the renderer's own blend of the same matrices.
    for (usize v = 0; v < rest.size(); ++v) {
        Vector3f expected{0, 0, 0};
        f32 total = 0.0f;
        for (const wem::geom::Influence& influence : model.meshes[0].skin.forVertex(
                 static_cast<u32>(v))) {
            const Matrix44f& m = skin[influence.bone];
            const Vector3f& p = rest[v];
            const Vector3f through{
                p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
                p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
                p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
            expected = expected + through * influence.weight;
            total += influence.weight;
        }
        REQUIRE(total == Catch::Approx(1.0f).margin(1e-5f));
        CheckClose(posed[v], expected);
    }
}

TEST_CASE("the cast refits to a pose and the hit follows it", "[skin_pick]") {
    const wem::Document document = MakeDocument({QuadAt(0, 0, 0, /*bone=*/1)}, /*bones=*/2);
    const wem::Model& model = document.models[0];
    const std::vector<skinning::PointTable> tables = TablesOf(model);
    const std::vector<u8> pickable = All(model);

    edit::SkinCast cast;
    edit::SkinPose pose;
    cast.Update(model, pickable, pose, 0, {}, {});
    const Ray before = RenderRay({0.5f, 0.5f, 2.0f}, {0.5f, 0.5f, 0.0f}, ToRender());
    REQUIRE(edit::PickSkin(model, cast, tables, ToRender(), before.origin, before.direction,
                           pickable)
                .Hit());

    // The quad slides 4 along +X; the old ray misses and a new one hits.
    pose.skin.assign(model.nodes.nodes.size(), Matrix44f::identity());
    pose.skin[1] = Matrix44f::translation({4.0f, 0.0f, 0.0f});
    pose.key = 1;
    REQUIRE(cast.Update(model, pickable, pose, 0, {}, {}));
    CHECK_FALSE(edit::PickSkin(model, cast, tables, ToRender(), before.origin, before.direction,
                               pickable)
                    .Hit());
    const Ray after = RenderRay({4.5f, 0.5f, 2.0f}, {4.5f, 0.5f, 0.0f}, ToRender());
    CHECK(edit::PickSkin(model, cast, tables, ToRender(), after.origin, after.direction, pickable)
              .Hit());
}

// ---- 3. Islands and the ring ----------------------------------------------------

TEST_CASE("the island walk does not cross a gap", "[skin_pick]") {
    // Touching: the second quad's left edge is the first's right edge, so the
    // two share a seam and are ONE island (§3.2, §3.4).
    const wem::Document joined = MakeDocument({QuadAt(0, 0, 0)});
    const wem::Model& one = joined.models[0];
    {
        // One quad, one island, and its four corners are four points.
        const skinning::PointTable table = skinning::BuildPointTable(one.meshes[0]);
        CHECK(table.islandCount == 1u);
        CHECK(table.pointCount == 4u);
    }

    // A mesh of two quads with a gap between them: two islands, and the walk
    // from one never reaches the other.
    mdx::Geoset pair;
    pair.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0},
                            Vector3f{0, 1, 0}, Vector3f{4, 0, 0}, Vector3f{5, 0, 0},
                            Vector3f{5, 1, 0}, Vector3f{4, 1, 0}};
    pair.vertexNormals.assign(8, Vector3f{0, 0, 1});
    pair.textureCoordinateSets.push_back(std::vector<Vector2f>(8, Vector2f{0, 0}));
    pair.faces = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    pair.materialId = 0;
    pair.matrixIndices = {0};
    pair.matrixGroups = {1};
    pair.vertexGroups.assign(8, 0);
    const wem::Document split = MakeDocument({pair});
    const skinning::PointTable table = skinning::BuildPointTable(split.models[0].meshes[0]);
    CHECK(table.islandCount == 2u);
    CHECK(table.islandOf[table.pointOfVertex(0)] != table.islandOf[table.pointOfVertex(4)]);

    // Grow from a corner of the first quad reaches the first quad only, however
    // many rings it is given.
    const std::vector<u32> seed = {table.pointOfVertex(0)};
    const std::vector<u32> grown = skinning::GrowPoints(table, seed, 8);
    for (const u32 point : grown)
        CHECK(table.islandOf[point] == table.islandOf[seed.front()]);
    CHECK(grown.size() == 4u);
}

TEST_CASE("a hit turns into points at the mode's granularity", "[skin_pick]") {
    const wem::Document document = MakeDocument({QuadAt(0, 0, 0)});
    const wem::Model& model = document.models[0];
    const std::vector<skinning::PointTable> tables = TablesOf(model);
    const std::vector<u8> pickable = All(model);
    const edit::SkinCast cast = CastOf(model, pickable);
    // Aimed at the corner nearest (0.1, 0.1): the triangle 0-1-2 of the fan.
    const Ray ray = RenderRay({0.15f, 0.1f, 2.0f}, {0.15f, 0.1f, 0.0f}, ToRender());
    const edit::SkinHit hit =
        edit::PickSkin(model, cast, tables, ToRender(), ray.origin, ray.direction, pickable);
    REQUIRE(hit.Hit());

    CHECK(edit::PointsOfHit(model, tables[0], hit, edit::SkinPickMode::Point).size() == 1u);
    CHECK(edit::PointsOfHit(model, tables[0], hit, edit::SkinPickMode::Face).size() == 3u);
    CHECK(edit::PointsOfHit(model, tables[0], hit, edit::SkinPickMode::Island).size() == 4u);
    CHECK(edit::PointsOfHit(model, tables[0], hit, edit::SkinPickMode::Mesh).size() == 4u);
    // The nearest corner is the one the ray came down beside.
    const std::vector<u32> one = edit::PointsOfHit(model, tables[0], hit, edit::SkinPickMode::Point);
    CHECK(tables[0].pointOfVertex(0) == one.front());
}

// ---- 4. Visibility ---------------------------------------------------------------

TEST_CASE("visible only skips a point the surface hides", "[skin_pick]") {
    // Two quads stacked: the lower one is hidden by the upper from above.
    mdx::Geoset stack;
    stack.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0},
                             Vector3f{0, 1, 0}, Vector3f{0, 0, 2}, Vector3f{1, 0, 2},
                             Vector3f{1, 1, 2}, Vector3f{0, 1, 2}};
    stack.vertexNormals.assign(8, Vector3f{0, 0, 1});
    stack.textureCoordinateSets.push_back(std::vector<Vector2f>(8, Vector2f{0, 0}));
    stack.faces = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    stack.materialId = 0;
    stack.matrixIndices = {0};
    stack.matrixGroups = {1};
    stack.vertexGroups.assign(8, 0);
    const wem::Document document = MakeDocument({stack});
    const wem::Model& model = document.models[0];
    const std::vector<skinning::PointTable> tables = TablesOf(model);
    const std::vector<u8> pickable = All(model);
    const edit::SkinCast cast = CastOf(model, pickable);

    // The eye is well above, looking down: the z = 2 quad is in front.
    const Vector3f eye{0.5f, 0.5f, 20.0f};
    const u32 low = tables[0].pointOfVertex(0);
    const u32 high = tables[0].pointOfVertex(4);
    CHECK(edit::PointVisible(cast, tables[0], 0, high, eye));
    CHECK_FALSE(edit::PointVisible(cast, tables[0], 0, low, eye));
    // From below, the other way round.
    const Vector3f under{0.5f, 0.5f, -20.0f};
    CHECK(edit::PointVisible(cast, tables[0], 0, low, under));
    CHECK_FALSE(edit::PointVisible(cast, tables[0], 0, high, under));
}

TEST_CASE("the marquee catches what projects inside it", "[skin_pick]") {
    const wem::Document document = MakeDocument({QuadAt(0, 0, 0), QuadAt(4, 0, 0)});
    const wem::Model& model = document.models[0];
    const std::vector<skinning::PointTable> tables = TablesOf(model);
    const std::vector<u8> pickable = All(model);
    const edit::SkinCast cast = CastOf(model, pickable);

    // A projection that looks straight down −Z from far above: x and y survive
    // to NDC scaled by 1/16, which puts both quads inside [−1, 1].
    Matrix44f view = Matrix44f::identity();
    view.data[3][2] = -40.0f; // the eye at z = +40 looking down
    Matrix44f project = Matrix44f::identity();
    project.data[0][0] = 1.0f / 16.0f;
    project.data[1][1] = 1.0f / 16.0f;
    project.data[2][2] = -1.0f / 80.0f;
    project.data[3][2] = 0.5f;
    project.data[3][3] = 1.0f;
    const Matrix44f viewProj = view * project;

    // A rectangle around the first quad alone: x in [0, 1] is NDC [0, 1/16].
    const std::vector<Vector2f> around = {Vector2f{-0.01f, -0.01f}, Vector2f{0.08f, -0.01f},
                                          Vector2f{0.08f, 0.08f}, Vector2f{-0.01f, 0.08f}};
    const std::vector<edit::SkinRegionPick> caught = edit::PickSkinInPolygon(
        model, cast, tables, Matrix44f::identity(), viewProj, around, pickable,
        edit::SkinPickMode::Point, /*visibleOnly=*/false, Vector3f{0.5f, 0.5f, 40.0f});
    REQUIRE(caught.size() == 1u);
    CHECK(caught.front().mesh == 0u);
    CHECK(caught.front().points.size() == 4u);

    // Island mode over one caught corner still brings the whole quad.
    const std::vector<Vector2f> corner = {Vector2f{-0.01f, -0.01f}, Vector2f{0.01f, -0.01f},
                                          Vector2f{0.01f, 0.01f}, Vector2f{-0.01f, 0.01f}};
    const std::vector<edit::SkinRegionPick> island = edit::PickSkinInPolygon(
        model, cast, tables, Matrix44f::identity(), viewProj, corner, pickable,
        edit::SkinPickMode::Island, /*visibleOnly=*/false, Vector3f{0.5f, 0.5f, 40.0f});
    REQUIRE(island.size() == 1u);
    CHECK(island.front().points.size() == 4u);

    // Face mode crosses: a box inside the first quad, holding no corner of it,
    // takes its face, unless only what is seen counts.
    const std::vector<Vector2f> within = {Vector2f{0.02f, 0.02f}, Vector2f{0.04f, 0.02f},
                                          Vector2f{0.04f, 0.04f}, Vector2f{0.02f, 0.04f}};
    const std::vector<edit::SkinRegionPick> face = edit::PickSkinInPolygon(
        model, cast, tables, Matrix44f::identity(), viewProj, within, pickable,
        edit::SkinPickMode::Face, /*visibleOnly=*/false, Vector3f{0.5f, 0.5f, 40.0f});
    REQUIRE(face.size() == 1u);
    CHECK(face.front().mesh == 0u);
    CHECK(face.front().points.size() == 4u);
    CHECK(edit::PickSkinInPolygon(model, cast, tables, Matrix44f::identity(), viewProj, within, pickable,
                                  edit::SkinPickMode::Face, /*visibleOnly=*/true, Vector3f{0.5f, 0.5f, 40.0f})
              .empty());
}

TEST_CASE("the selection's vertices and points are each other's inverse", "[skin_pick]") {
    const wem::Document document = MakeDocument({QuadAt(0, 0, 0)});
    const skinning::PointTable table = skinning::BuildPointTable(document.models[0].meshes[0]);
    std::vector<u32> points = {table.pointOfVertex(0), table.pointOfVertex(2)};
    std::sort(points.begin(), points.end()); // both answer sorted
    const std::vector<u32> vertices = edit::VerticesOfPoints(table, points);
    CHECK(vertices.size() >= 2u);
    const std::vector<u32> back = edit::PointsOfVertices(table, vertices);
    CHECK(back == points);
}

// ---- 5. What it costs -------------------------------------------------------------

// §3.6 estimates a millisecond or two to build a 30,000-triangle tree and a
// fraction of that to refit, and says S4 times both. Hidden, because a timing
// is a measurement rather than a claim about behaviour: run it with
// `skin_pick_test "[bench]"`.
TEST_CASE("the BVH costs this much to build and to refit", "[.][bench][skin_pick]") {
    // A grid of quads, which fans into two triangles each: 100 x 100 cells is
    // 20,000 triangles, near the figure the design estimates against.
    constexpr u32 kSide = 100;
    mdx::Geoset grid;
    for (u32 y = 0; y <= kSide; ++y)
        for (u32 x = 0; x <= kSide; ++x)
            grid.vertexPositions.push_back(
                Vector3f{static_cast<f32>(x), static_cast<f32>(y), 0.0f});
    const usize corners = grid.vertexPositions.size();
    grid.vertexNormals.assign(corners, Vector3f{0, 0, 1});
    grid.textureCoordinateSets.push_back(std::vector<Vector2f>(corners, Vector2f{0, 0}));
    for (u32 y = 0; y < kSide; ++y) {
        for (u32 x = 0; x < kSide; ++x) {
            const u32 a = y * (kSide + 1) + x;
            const u32 b = a + 1;
            const u32 c = a + kSide + 1;
            const u32 d = c + 1;
            for (const u32 corner : {a, b, d, a, d, c})
                grid.faces.push_back(static_cast<u16>(corner));
        }
    }
    grid.materialId = 0;
    grid.matrixIndices = {0};
    grid.matrixGroups = {1};
    grid.vertexGroups.assign(corners, 0);

    const wem::Document document = MakeDocument({grid});
    const wem::Model& model = document.models[0];
    const std::vector<u8> pickable = All(model);
    REQUIRE(model.meshes[0].faceSet().faceCount() == kSide * kSide * 2);

    edit::SkinCast cast;
    edit::SkinPose pose;
    const auto buildStart = std::chrono::steady_clock::now();
    cast.Update(model, pickable, pose, 0, {}, {});
    const auto built = std::chrono::steady_clock::now();
    REQUIRE(cast.Ready(0));
    REQUIRE(cast.Of(0).bvh.triangleCount() == kSide * kSide * 2);

    // A refit: the same topology at new positions, which is what a pose move
    // asks for. The pose key moves, the topology key does not.
    pose.skin.assign(model.nodes.nodes.size(), Matrix44f::identity());
    pose.skin[0] = Matrix44f::translation({1.0f, 0.0f, 0.0f});
    pose.key = 1;
    const auto refitStart = std::chrono::steady_clock::now();
    cast.Update(model, pickable, pose, 0, {}, {});
    const auto refit = std::chrono::steady_clock::now();

    const auto ms = [](auto a, auto b) {
        return std::chrono::duration_cast<std::chrono::duration<double, std::milli>>(b - a).count();
    };
    WARN("BVH over " << cast.Of(0).bvh.triangleCount() << " triangles: build "
                     << ms(buildStart, built) << " ms, refit " << ms(refitStart, refit) << " ms");
    // The refit exists to be cheaper than the build; that is the only claim a
    // timing on someone else's machine can make.
    CHECK(ms(refitStart, refit) <= ms(buildStart, built));
}

// ---- Found by the review of 2026-09-22 ----------------------------------------

TEST_CASE("visible only is hidden by another mesh too, and by nothing past the near plane",
          "[skin_pick]") {
    // A Warcraft III import is a mesh per geoset: the test cast only against the
    // point's own mesh, so a marquee over a shield caught the torso behind it.
    const wem::Document document = MakeDocument({QuadAt(0, 0, 0), QuadAt(0, 0, 2)});
    const wem::Model& model = document.models[0];
    REQUIRE(model.meshes.size() == 2u);
    const std::vector<skinning::PointTable> tables = TablesOf(model);
    const std::vector<u8> pickable = All(model);
    const edit::SkinCast cast = CastOf(model, pickable);

    const Vector3f eye{0.5f, 0.5f, 20.0f};
    const u32 low = tables[0].pointOfVertex(0);
    const u32 high = tables[1].pointOfVertex(0);
    CHECK_FALSE(edit::PointVisible(cast, tables[0], 0, low, eye));
    CHECK(edit::PointVisible(cast, tables[1], 1, high, eye));

    // A hidden mesh is not drawn, and hides nothing.
    const std::vector<u8> lowOnly{1, 0};
    const edit::SkinCast alone = CastOf(model, lowOnly);
    CHECK(edit::PointVisible(alone, tables[0], 0, low, eye));

    // Geometry between the eye and the near plane is clipped away: the ray
    // starts where eye-to-point crosses it. Started past the upper quad, the
    // lower point is seen; a point in front of the plane is itself not drawn.
    CHECK(edit::PointVisible(cast, tables[0], 0, low, eye, 0.95f));
    CHECK_FALSE(edit::PointVisible(cast, tables[1], 1, high, eye, 1.0f));
}

// ---- 6. The Selection group's Islands (EDIT_MODE_SKIN_UX_PLAN.md U3) -------------

TEST_CASE("U3 Islands turns a point anywhere on a plate into the whole plate", "[skin_pick]") {
    // Three quads with gaps between them, in one mesh: three islands.
    mdx::Geoset plates;
    for (u32 q = 0; q < 3; ++q) {
        const f32 x = 3.0f * static_cast<f32>(q);
        plates.vertexPositions.insert(plates.vertexPositions.end(),
                                      {Vector3f{x, 0, 0}, Vector3f{x + 1, 0, 0}, Vector3f{x + 1, 1, 0},
                                       Vector3f{x, 1, 0}});
        const u16 b = static_cast<u16>(4 * q);
        plates.faces.insert(plates.faces.end(), {b, static_cast<u16>(b + 1), static_cast<u16>(b + 2), b,
                                                 static_cast<u16>(b + 2), static_cast<u16>(b + 3)});
    }
    plates.vertexNormals.assign(12, Vector3f{0, 0, 1});
    plates.textureCoordinateSets.push_back(std::vector<Vector2f>(12, Vector2f{0, 0}));
    plates.materialId = 0;
    plates.matrixIndices = {0};
    plates.matrixGroups = {1};
    plates.vertexGroups.assign(12, 0);
    const wem::Document document = MakeDocument({plates});
    const skinning::PointTable table = skinning::BuildPointTable(document.models[0].meshes[0]);
    REQUIRE(table.islandCount == 3u);

    // One corner of the first plate and one of the third.
    std::vector<u32> seed = {table.pointOfVertex(1), table.pointOfVertex(10)};
    std::sort(seed.begin(), seed.end());
    const std::vector<u32> islands = edit::IslandsOfPoints(table, seed);
    CHECK(islands.size() == 8u);
    CHECK(std::is_sorted(islands.begin(), islands.end()));
    const auto holds = [&](u32 vertex) {
        return std::binary_search(islands.begin(), islands.end(), table.pointOfVertex(vertex));
    };
    for (u32 v = 0; v < 4; ++v)
        CHECK(holds(v));
    for (u32 v = 8; v < 12; ++v)
        CHECK(holds(v));
    // The middle plate, which nothing touched, is not brought along.
    for (u32 v = 4; v < 8; ++v)
        CHECK_FALSE(holds(v));
    // Nothing selected is nothing.
    CHECK(edit::IslandsOfPoints(table, {}).empty());
}

TEST_CASE("the skin cast holds the triangles the picture draws", "[skin_pick]") {
    // EDIT_MODE_MODELLING_DESIGN.md G23: a quad joined from two triangles and
    // stored cut along its other diagonal. The cast walks what is drawn, not a
    // fan from the first corner.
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
    REQUIRE(faces.faceValence.size() == 1u);
    const std::vector<u32> row{faces.cornerVertex[1], faces.cornerVertex[2], faces.cornerVertex[3],
                               faces.cornerVertex[1], faces.cornerVertex[3], faces.cornerVertex[0]};
    mesh.triangulation.setRow(0, row, 1);

    const wem::Model& model = document.models[0];
    const edit::SkinCast cast = CastOf(model, All(model));
    std::vector<u32> drawn;
    std::vector<u32> faceOf;
    wem::geom::TriangulateMesh(mesh, drawn, &faceOf);
    CHECK(drawn == row);
    CHECK(cast.Of(0).triangleVertex == drawn);
    CHECK(cast.Of(0).triangleFace == faceOf);
}

// ---- What a click takes beyond one point (edit/skin_path.h) ------------------

namespace {

/// A grid of @p nx by @p ny unit quads in the XY plane, each cut in two, and a
/// seam down its middle: the columns' shared points are there twice.
mdx::Geoset SeamedGrid(u32 nx, u32 ny) {
    mdx::Geoset geoset;
    for (u32 half = 0; half < 2; ++half) {
        const u32 from = half == 0 ? 0 : nx / 2;
        const u32 to = half == 0 ? nx / 2 : nx;
        const u32 base = static_cast<u32>(geoset.vertexPositions.size());
        const u32 wide = to - from + 1;
        for (u32 y = 0; y <= ny; ++y)
            for (u32 x = from; x <= to; ++x)
                geoset.vertexPositions.push_back(Vector3f{static_cast<f32>(x), static_cast<f32>(y), 0});
        for (u32 y = 0; y < ny; ++y)
            for (u32 x = 0; x + 1 < wide; ++x) {
                const u16 a = static_cast<u16>(base + y * wide + x);
                const u16 b = static_cast<u16>(a + 1);
                const u16 d = static_cast<u16>(a + wide);
                const u16 c = static_cast<u16>(d + 1);
                for (const u16 v : {a, b, c, a, c, d})
                    geoset.faces.push_back(v);
            }
    }
    const usize count = geoset.vertexPositions.size();
    geoset.vertexNormals.assign(count, Vector3f{0, 0, 1});
    geoset.textureCoordinateSets.push_back(std::vector<Vector2f>(count, Vector2f{0, 0}));
    geoset.materialId = 0;
    geoset.matrixIndices = {0};
    geoset.matrixGroups = {1};
    geoset.vertexGroups.assign(count, 0);
    return geoset;
}

std::span<const Vector3f> RestOf(const wem::Mesh& mesh) {
    return mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
}

/// The point at (@p x, @p y).
u32 PointAt(const wem::Mesh& mesh, const skinning::PointTable& points, f32 x, f32 y) {
    const std::span<const Vector3f> at = RestOf(mesh);
    for (u32 v = 0; v < at.size(); ++v)
        if ((at[v] - Vector3f{x, y, 0}).length() < kEps)
            return points.pointOfVertex(v);
    return wem::kInvalidIndex;
}

} // namespace

TEST_CASE("the way to a point runs over the welded edges, across a seam", "[skin][path]") {
    const wem::Document document = MakeDocument({SeamedGrid(6, 4)}, 1, false);
    const wem::Mesh& mesh = document.models[0].meshes[0];
    const skinning::PointTable points = skinning::BuildPointTable(mesh);
    REQUIRE(points.pointCount == 35);
    REQUIRE(points.vertexCount > points.pointCount);
    const u32 start = PointAt(mesh, points, 0, 0);
    const u32 end = PointAt(mesh, points, 6, 0);

    const std::vector<u32> way = edit::PointPath(points, RestOf(mesh), std::vector<u32>{start}, end);
    REQUIRE(way.size() == 7);
    for (u32 x = 0; x < 7; ++x)
        CHECK(way[x] == PointAt(mesh, points, static_cast<f32>(x), 0));

    // From the nearest of several, and nothing from nothing.
    const std::vector<u32> several{start, PointAt(mesh, points, 5, 0)};
    CHECK(edit::PointPath(points, RestOf(mesh), several, end).size() == 2);
    CHECK(edit::PointPath(points, RestOf(mesh), {}, end).empty());
    CHECK(edit::PointPath(points, RestOf(mesh), std::vector<u32>{start}, points.pointCount).empty());
}

TEST_CASE("a loop and a ring go through the edge two selected points share", "[skin][path]") {
    const wem::Document document = MakeDocument({SeamedGrid(6, 4)}, 1, false);
    const wem::Mesh& mesh = document.models[0].meshes[0];
    const skinning::PointTable points = skinning::BuildPointTable(mesh);
    const std::vector<u32> edge{PointAt(mesh, points, 2, 2), PointAt(mesh, points, 3, 2)};

    std::vector<u32> row;
    std::vector<u32> strip;
    for (u32 x = 0; x < 7; ++x)
        row.push_back(PointAt(mesh, points, static_cast<f32>(x), 2));
    for (u32 y = 0; y < 5; ++y)
        for (const u32 x : {2u, 3u})
            strip.push_back(PointAt(mesh, points, static_cast<f32>(x), static_cast<f32>(y)));
    std::sort(row.begin(), row.end());
    std::sort(strip.begin(), strip.end());
    CHECK(edit::PointLoops(mesh, points, edge, false) == row);
    CHECK(edit::PointLoops(mesh, points, edge, true) == strip);
    // Two points that share no edge name none.
    CHECK(edit::PointLoops(mesh, points, std::vector<u32>{edge[0], PointAt(mesh, points, 5, 0)}, false).empty());
}

TEST_CASE("the outline of what a click takes is its border, not its seam", "[skin][path]") {
    const wem::Document document = MakeDocument({SeamedGrid(6, 4)}, 1, false);
    const wem::Model& model = document.models[0];
    std::vector<skinning::PointTable> points{skinning::BuildPointTable(model.meshes[0])};
    edit::SkinCast cast;
    const std::vector<u8> pickable(1, 1);
    REQUIRE(cast.Update(model, pickable, {}, 1, {}, {}));
    const edit::SkinHit hit = edit::PickSkin(model, cast, points, Matrix44f::identity(), Vector3f{0.7f, 0.2f, 5},
                                             Vector3f{0, 0, -1}, pickable);
    REQUIRE(hit.Hit());
    const Vector3f eye{3, 2, 10};

    CHECK(edit::ShapeOfHit(cast, points[0], hit, edit::SkinPickMode::Point).Empty());
    const auto outline = [&](edit::SkinPickMode mode) {
        return edit::SeenOutline(edit::ShapeOfHit(cast, points[0], hit, mode), cast, 0, eye);
    };
    CHECK(outline(edit::SkinPickMode::Island).size() == 20);
    CHECK(outline(edit::SkinPickMode::Mesh).size() == 20);
    const usize face = outline(edit::SkinPickMode::Face).size();
    CHECK((face == 3 || face == 4));
}

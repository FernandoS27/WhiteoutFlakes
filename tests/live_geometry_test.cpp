// Live geometry's tiers and re-shade, device-free (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md
// §4.3, §4.5, §6).
//
// A geometry step whose meshes the file would cut into the same vertices and
// triangles keeps the actor: positions counters alone, a write owed, no
// rebuild. Anything that changes what is drawn rebuilds. A move that keeps
// every shape turns the frames it carries whole, and shades its rim as the
// whole-mesh rule would.

#include "documents/workspace_traits.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/edit_step.h"
#include "edit/element_edits.h"
#include "edit/element_view.h"
#include "edit/element_refresh.h"
#include "edit/geometry_edits.h"
#include "io/mdx_model_adapter.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/ops.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/seams.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <memory>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using edit::MeshLevel;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace mdx = ::whiteout::mdx;

namespace {

constexpr wem::ProfileId kProfile = wem::ProfileId::Wc3Classic;

/// @p columns x @p rows unit quads at @p x0, two triangles each, facing +Z.
mdx::Geoset Grid(f32 x0, u32 columns, u32 rows) {
    mdx::Geoset g;
    std::vector<Vector2f> uvs;
    for (u32 y = 0; y <= rows; ++y)
        for (u32 x = 0; x <= columns; ++x) {
            g.vertexPositions.push_back(Vector3f{x0 + static_cast<f32>(x), static_cast<f32>(y), 0});
            g.vertexNormals.push_back(Vector3f{0, 0, 1});
            g.vertexGroups.push_back(0);
            uvs.push_back({static_cast<f32>(x) / static_cast<f32>(columns), static_cast<f32>(y) / static_cast<f32>(rows)});
        }
    const auto at = [&](u32 x, u32 y) { return static_cast<u16>(y * (columns + 1) + x); };
    for (u32 y = 0; y < rows; ++y)
        for (u32 x = 0; x < columns; ++x)
            for (const u16 v : {at(x, y), at(x + 1, y), at(x + 1, y + 1), at(x, y), at(x + 1, y + 1), at(x, y + 1)})
                g.faces.push_back(v);
    g.textureCoordinateSets.push_back(uvs);
    g.materialId = 0;
    g.matrixIndices = {0};
    g.matrixGroups = {1};
    return g;
}

/// A 4 x 3 grid of quads, and a second mesh of one quad.
wem::Document Import() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "live";
    mdx::Texture texture;
    texture.fileName = "textures/t.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    mdx::Layer::SubTexture sub;
    sub.textureId = 0;
    layer.subTextures.push_back(sub);
    material.layers.push_back(layer);
    model.materials.push_back(material);
    mdx::Bone bone;
    bone.node.name = "root";
    bone.node.objectId = 0;
    bone.node.parentId = mdx::Node::NO_PARENT;
    model.bones.push_back(bone);
    model.pivotPoints.push_back(Vector3f{0, 0, 0});
    model.geosets.push_back(Grid(0.0f, 4, 3));
    model.geosets.push_back(Grid(6.0f, 1, 1));
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

/// The session, its views refreshed as the overlay does, and the host's
/// answer to `DrawnStands` as Edit Mode gives it: no while a redraw is owed.
struct Bench {
    edit::EditSession session;
    edit::ElementViews views;
    std::vector<u8> offered;
    u32 built = 0;

    Bench() : session(Import(), kProfile) {
        built = session.RebuildSerial();
        session.SetDrawnStands([this](u32 mesh, const wem::Mesh& from, const wem::Mesh& to) {
            return session.RebuildSerial() == built &&
                   edit::DrawnElementsStand(session.Document().models[0], mesh, kProfile, std::nullopt, from, to);
        });
        Refresh();
    }
    edit::ElementScope Scope() {
        return {session, views, offered};
    }
    wem::Mesh& Mesh(u32 m) {
        return session.Document().models[0].meshes[m];
    }
    void Refresh() {
        wem::Model& model = session.Document().models[0];
        views.views.resize(model.meshes.size());
        offered.assign(model.meshes.size(), 1);
        for (u32 m = 0; m < model.meshes.size(); ++m) {
            const edit::ViewKey key{session.MeshNumbering(), session.TopologyNumbering(m),
                                    session.PositionNumbering(m), 0};
            std::unique_ptr<edit::PreparedMesh>& have = views.views[m];
            if (have && have->key == key)
                continue;
            wem::Mesh& document = model.meshes[m];
            have = std::make_unique<edit::PreparedMesh>(geom::IsModelled(document) ? edit::ModelledView(document, key)
                                                                                    : edit::PrepareView(document, key));
        }
    }
    /// The host's rebuild, as far as the session sees it.
    void Rebuilt() {
        session.MarkBuilt();
        session.TakeKeptWrites();
        built = session.RebuildSerial();
    }
    /// Select, at the Vertex level, every vertex of @p m standing at one of
    /// @p where (each `{x, y}` on the grid's plane).
    void SelectAt(u32 m, std::initializer_list<std::pair<f32, f32>> where) {
        const wem::Mesh& mesh = Mesh(m);
        const auto positions = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        std::vector<u32> picked;
        for (u32 v = 0; v < positions.size(); ++v)
            for (const auto& [x, y] : where)
                if (positions[v].x == x && positions[v].y == y)
                    picked.push_back(v);
        REQUIRE_FALSE(picked.empty());
        session.ElementPicksToChange().ClearAt(MeshLevel::Vertex);
        session.ElementPicksToChange().Of(m).vertices.SetAll(picked);
    }
    void SelectEvery(u32 m) {
        std::vector<u32> picked(Mesh(m).vertexCount());
        for (u32 v = 0; v < picked.size(); ++v)
            picked[v] = v;
        session.ElementPicksToChange().ClearAt(MeshLevel::Vertex);
        session.ElementPicksToChange().Of(m).vertices.SetAll(picked);
    }
    /// A Move of the selection by @p delta, from `began` to `ended`.
    void Move(const Matrix44f& delta) {
        edit::MoveDrag drag;
        REQUIRE_FALSE(edit::BeginMove(Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                          .Refused());
        edit::MoveTo(session, drag, delta, std::nullopt, true);
        REQUIRE_FALSE(edit::EndMove(Scope(), drag, false).Refused());
        Refresh();
    }
    /// The welding first edit, rebuilt, so the next step finds the actor
    /// built at it.
    void FirstEdit() {
        SelectAt(0, {{1, 1}});
        Move(Matrix44f::translation({0, 0, 0.25f}));
        CHECK(geom::IsModelled(Mesh(0)));
        Rebuilt();
    }
};

/// That a step kept the actor: nothing rebuilt, built at the step, the write
/// owed for @p mesh alone.
void CheckKept(Bench& bench, u32 rebuilds, u32 mesh) {
    const std::vector<u32> owed = bench.session.TakeKeptWrites();
    CHECK(bench.session.RebuildSerial() == rebuilds);
    CHECK_FALSE(bench.session.Stale());
    CHECK(owed == std::vector<u32>{mesh});
}

Matrix44f TurnAbout(const Vector3f& centre, const Matrix44f& rotation) {
    return Matrix44f::translation(centre * -1.0f) * rotation * Matrix44f::translation(centre);
}

/// Every corner's normal (and tangent, where the mesh has them) of @p a
/// within @p tolerance of @p b's.
bool FramesNear(const wem::Mesh& a, const wem::Mesh& b, f32 tolerance) {
    const auto na = a.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
    const auto nb = b.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
    if (na.size() != nb.size())
        return false;
    for (usize h = 0; h < na.size(); ++h)
        if ((na[h] - nb[h]).length() > tolerance)
            return false;
    const auto ta = a.attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
    const auto tb = b.attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
    if (ta.size() != tb.size())
        return false;
    for (usize h = 0; h < ta.size(); ++h)
        if (std::fabs(ta[h].x - tb[h].x) + std::fabs(ta[h].y - tb[h].y) + std::fabs(ta[h].z - tb[h].z) > tolerance * 3 ||
            ta[h].w != tb[h].w)
            return false;
    return true;
}

/// @p mesh shaded again whole, by the rule a re-shade of a face set follows.
wem::Mesh ShadedWhole(wem::Mesh mesh) {
    std::vector<geom::FaceId> faces;
    for (u32 f = 0; f < mesh.topology().faceCount(); ++f)
        if (!mesh.topology().isDeleted(geom::FaceId(f)))
            faces.push_back(geom::FaceId(f));
    geom::RecomputeNormals(mesh, faces, geom::ShadingAngle(mesh));
    if (mesh.attributes.has(geom::names::kTangent, geom::Domain::Halfedge))
        geom::RecomputeTangents(mesh, faces, 0);
    return mesh;
}

} // namespace

TEST_CASE("A move keeps the actor, and so do its undo and redo", "[live-geometry]") {
    Bench bench;
    const u32 first = bench.session.RebuildSerial();
    bench.FirstEdit();
    // The first edit's weld renumbered the mesh: the actor was rebuilt.
    CHECK(bench.session.RebuildSerial() != first);

    const u32 rebuilds = bench.session.RebuildSerial();
    const u32 topology = bench.session.TopologyNumbering(0);
    const u32 positions = bench.session.PositionNumbering(0);
    bench.SelectAt(0, {{2, 1}, {2, 2}});
    bench.Move(Matrix44f::translation({0, 0, 0.5f}));
    CheckKept(bench, rebuilds, 0);
    CHECK(bench.session.TopologyNumbering(0) == topology);
    CHECK(bench.session.PositionNumbering(0) != positions);

    REQUIRE(bench.session.Undo());
    CheckKept(bench, rebuilds, 0);
    REQUIRE(bench.session.Redo());
    CheckKept(bench, rebuilds, 0);
    CHECK(bench.session.TopologyNumbering(0) == topology);
}

TEST_CASE("A first edit's release keeps the actor its weld was drawn again for", "[live-geometry]") {
    Bench bench;
    bench.SelectAt(0, {{1, 1}});
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    // The weld renumbered the mesh: the host draws it again, mid-drag.
    CHECK(bench.session.ReshapedSinceBuild() == std::vector<u32>{0});
    bench.Rebuilt();
    const u32 rebuilds = bench.session.RebuildSerial();
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0, 0, 0.5f}), std::nullopt, true);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    CheckKept(bench, rebuilds, 0);
    // Its undo takes the weld back: the file's mesh is drawn again.
    REQUIRE(bench.session.Undo());
    CHECK(bench.session.RebuildSerial() != rebuilds);
    CHECK(bench.session.ReshapedSinceBuild() == std::vector<u32>{0});
}

TEST_CASE("A UV move keeps the actor and a seam it opens does not", "[live-geometry]") {
    Bench bench;
    bench.FirstEdit();
    const u32 rebuilds = bench.session.RebuildSerial();

    // Every corner over by the same amount: the same corners share a vertex.
    const std::shared_ptr<const wem::Mesh> before = bench.session.CaptureMesh(0);
    wem::Mesh shifted = *before;
    for (Vector2f& uv : shifted.attributes.edit<Vector2f>(geom::names::uv(0), geom::Domain::Halfedge))
        uv.x += 0.25f;
    bench.Mesh(0) = shifted;
    edit::MeshGeometryEdit uv;
    uv.renumbers = false; // corner values, as a UV edit writes
    uv.changes.push_back({0, before, std::make_shared<const wem::Mesh>(shifted)});
    REQUIRE(bench.session.Commit(edit::EditStep(std::move(uv))));
    CheckKept(bench, rebuilds, 0);

    // With what a UV edit notes beside the UVs, from a mesh that had none of it
    // and from one that says otherwise: no file holds it.
    for (const u8 touched : {u8{1}, u8{0}}) {
        const std::shared_ptr<const wem::Mesh> was = bench.session.CaptureMesh(0);
        wem::Mesh noted = *was;
        geom::uv::EnsureUvSet(noted, 0);
        for (u8& free : noted.attributes.edit<u8>(geom::names::uvFree(0), geom::Domain::Face))
            free = touched;
        noted.attributes.edit<u8>(geom::names::uvSeam(0), geom::Domain::Edge)[1] = touched;
        geom::uv::MarkDelimitSeams(noted);
        for (Vector2f& uv : noted.attributes.edit<Vector2f>(geom::names::uv(0), geom::Domain::Halfedge))
            uv.y += 0.25f;
        bench.Mesh(0) = noted;
        edit::UvEdit edit;
        edit.changes.push_back({0, was, std::make_shared<const wem::Mesh>(noted)});
        REQUIRE(bench.session.Commit(edit::EditStep(std::move(edit))));
        CheckKept(bench, rebuilds, 0);
        REQUIRE(bench.session.Undo());
        CheckKept(bench, rebuilds, 0);
        REQUIRE(bench.session.Redo());
        CheckKept(bench, rebuilds, 0);
    }

    // One corner alone: a vertex that was one drawn vertex is two.
    const std::shared_ptr<const wem::Mesh> again = bench.session.CaptureMesh(0);
    wem::Mesh seam = *again;
    seam.attributes.edit<Vector2f>(geom::names::uv(0), geom::Domain::Halfedge)[0].x += 0.5f;
    bench.Mesh(0) = seam;
    edit::MeshGeometryEdit split;
    split.renumbers = false;
    split.changes.push_back({0, again, std::make_shared<const wem::Mesh>(seam)});
    REQUIRE(bench.session.Commit(edit::EditStep(std::move(split))));
    CHECK(bench.session.RebuildSerial() != rebuilds);
}

TEST_CASE("An extrude and a turned diagonal rebuild", "[live-geometry]") {
    Bench bench;
    bench.FirstEdit();
    u32 rebuilds = bench.session.RebuildSerial();
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    REQUIRE_FALSE(edit::BeginExtrude(bench.Scope(), MeshLevel::Polygon, geom::ExtrudeType::Group).Refused());
    edit::SetLiveAmount(bench.session, 0.5f);
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    CHECK(bench.session.RebuildSerial() != rebuilds);
    CHECK(bench.session.TakeKeptWrites().empty());
    REQUIRE(bench.session.Undo());
    bench.Refresh();
    bench.Rebuilt();

    // Quads, whose stored cut a Turn swaps: the same vertices, other triangles.
    std::vector<u32> faces(bench.Mesh(0).faceCount());
    for (u32 f = 0; f < faces.size(); ++f)
        faces[f] = f;
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll(faces);
    REQUIRE_FALSE(edit::BeginToQuads(bench.Scope(), MeshLevel::Polygon, edit::JoinParamsOf(bench.session.ElementToolState()))
                      .Refused());
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    bench.Rebuilt();
    REQUIRE_FALSE(bench.views.views[0]->cast.diagonalFace.empty());
    rebuilds = bench.session.RebuildSerial();
    REQUIRE_FALSE(edit::RunTurn(bench.Scope(), 0, 0).Refused());
    CHECK(bench.session.RebuildSerial() != rebuilds);
}

TEST_CASE("A mesh a cloth or a soft body took its rest from at the spawn rebuilds", "[live-geometry]") {
    Bench bench;
    bench.FirstEdit();
    const wem::Mesh& from = bench.Mesh(0);
    wem::Mesh to = from;
    to.attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex)[0].z += 1.0f;
    const wem::Model& model = bench.session.Document().models[0];
    CHECK(edit::DrawnElementsStand(model, 0, kProfile, std::nullopt, from, to));
    CHECK(edit::DrawnElementsStand(model, 0, wem::ProfileId::Sc2, std::nullopt, from, to));

    wem::Model cloth = model;
    cloth.meshes[0].sections[0].flags = cloth.meshes[0].sections[0].flags | wem::SectionFlags::ClothSimulated;
    CHECK_FALSE(edit::DrawnElementsStand(cloth, 0, kProfile, std::nullopt, cloth.meshes[0], to));
}

TEST_CASE("A shape-keeping move turns what it carries whole and shades its rim", "[live-geometry]") {
    Bench bench;
    bench.FirstEdit();
    // A patch of four quads in the grid's corner, turned 30 degrees about X:
    // the faces it carries whole stand as they stood, turned, and the ones it
    // bends shade as the whole-mesh rule shades them.
    bench.SelectAt(0, {{0, 0}, {1, 0}, {2, 0}, {0, 1}, {1, 1}, {2, 1}, {0, 2}, {1, 2}, {2, 2}});
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    REQUIRE(drag.parts.size() == 1u);
    CHECK_FALSE(drag.parts[0].turned.empty());
    CHECK_FALSE(drag.parts[0].rim.empty());
    const Matrix44f turn = TurnAbout({1, 1, 0}, Matrix44f::rotation_x(0.5235988f));
    edit::MoveTo(bench.session, drag, turn, std::nullopt, true);
    CHECK(FramesNear(bench.Mesh(0), ShadedWhole(bench.Mesh(0)), 1e-4f));
    // Half way there and back, as a drag goes: each frame turns from `began`.
    edit::MoveTo(bench.session, drag, TurnAbout({1, 1, 0}, Matrix44f::rotation_x(0.2f)), std::nullopt, true);
    edit::MoveTo(bench.session, drag, turn, std::nullopt, true);
    CHECK(FramesNear(bench.Mesh(0), ShadedWhole(bench.Mesh(0)), 1e-4f));
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());

    // A uniform scale keeps shapes too.
    bench.Refresh();
    bench.Rebuilt();
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    const Matrix44f grow = Matrix44f::translation({-1, -1, 0}) * Matrix44f::scaling({1.5f, 1.5f, 1.5f}) *
                           Matrix44f::translation({1, 1, 0});
    edit::MoveTo(bench.session, drag, grow, std::nullopt, true);
    CHECK(FramesNear(bench.Mesh(0), ShadedWhole(bench.Mesh(0)), 1e-4f));
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
}

TEST_CASE("A whole mesh's translation shades nothing again", "[live-geometry]") {
    Bench bench;
    bench.SelectEvery(1);
    bench.Move(Matrix44f::translation({0, 0, 0.1f})); // the weld
    bench.Rebuilt();
    const wem::Mesh before = bench.Mesh(1);
    bench.SelectEvery(1);
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    REQUIRE(drag.parts.size() == 1u);
    CHECK(drag.parts[0].rim.empty());
    edit::MoveTo(bench.session, drag, Matrix44f::translation({3, -2, 1}), std::nullopt, true);
    const auto now = bench.Mesh(1).attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
    const auto was = before.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
    REQUIRE(now.size() == was.size());
    for (usize h = 0; h < now.size(); ++h)
        CHECK(now[h] == was[h]);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
}

TEST_CASE("Where a value moved is all the stand check reads, and it agrees with the whole views",
          "[live-geometry]") {
    Bench bench;
    bench.FirstEdit();
    const wem::Model& model = bench.session.Document().models[0];
    const wem::Mesh& from = bench.Mesh(0);
    const geom::RenderMeshDesc desc = wem::MdxGeosetRenderDesc(from, kProfile);
    const geom::RenderMesh base = geom::BuildRenderMesh(from, desc);
    const auto whole = [&](const wem::Mesh& to) {
        const geom::RenderMesh view = geom::BuildRenderMesh(to, desc);
        bool same = view.vertexToWemVertex == base.vertexToWemVertex && view.indices == base.indices &&
                    view.vertexToWemHalfedge.size() == base.vertexToWemHalfedge.size();
        for (usize i = 0; same && i < view.vertexToWemHalfedge.size(); ++i)
            same = view.vertexToWemHalfedge[i] == base.vertexToWemHalfedge[i];
        return same;
    };
    // A fixed walk of edits, some that keep the drawn vertices and some that
    // join or part them: a point moved, a corner's UV moved onto or off its
    // neighbours', a normal set to its neighbour's.
    u32 seed = 12345;
    const auto next = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return seed >> 8;
    };
    u32 kept = 0;
    u32 parted = 0;
    for (u32 trial = 0; trial < 200; ++trial) {
        wem::Mesh to = from;
        // The check reads corners by the topology's numbering, which a copy
        // builds again as the document holds it.
        REQUIRE(to.ensureConnectivity().ok());
        const auto positions = to.attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const auto uvs = to.attributes.edit<Vector2f>(geom::names::uv(0), geom::Domain::Halfedge);
        const auto normals = to.attributes.edit<Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
        switch (next() % 4) {
        case 0:
            positions[next() % positions.size()].z += 0.5f;
            break;
        case 1:
            uvs[next() % uvs.size()].x += 0.125f;
            break;
        case 2:
            uvs[next() % uvs.size()] = uvs[next() % uvs.size()];
            break;
        default:
            normals[next() % normals.size()] = normals[next() % normals.size()];
            break;
        }
        const bool stands = edit::DrawnElementsStand(model, 0, kProfile, std::nullopt, from, to);
        INFO("trial " << trial);
        CHECK(stands == whole(to));
        (stands ? kept : parted) += 1;
    }
    // Both answers came up, or the walk proved nothing.
    CHECK(kept > 0);
    CHECK(parted > 0);
}

TEST_CASE("A copy of a mesh stays as it was, whenever an edit under way took it", "[geometry][live][shared]") {
    // A copy shares every array with the mesh it was taken from until one of
    // them is written, so a write that forgets to part them shows up here.
    struct Copy {
        std::string when;
        wem::Mesh mesh;
        std::vector<u8> bytes;
        std::vector<u32> walk;
    };
    const auto walkOf = [](const wem::Mesh& mesh) {
        std::vector<u32> walk;
        if (!mesh.hasConnectivity())
            return walk;
        const geom::Topology& topology = mesh.topology();
        for (u32 i = 0; i < topology.halfedgeCount(); ++i) {
            const geom::HalfedgeId h(i);
            walk.insert(walk.end(), {topology.to(h).value(), topology.next(h).value(), topology.prev(h).value(),
                                     topology.face(h).value()});
        }
        return walk;
    };
    Bench bench;
    std::vector<Copy> copies;
    const auto look = [&](const char* when) {
        for (u32 m = 0; m < 2; ++m) {
            const wem::Mesh& mesh = bench.Mesh(m);
            copies.push_back({when, mesh, wem::ReflectBytes(mesh), walkOf(mesh)});
        }
    };
    const auto drag = [&](edit::MoveDrag& move, const char* when) {
        for (u32 step = 1; step <= 6; ++step) {
            const f32 by = static_cast<f32>(step) * 0.11f;
            edit::MoveTo(bench.session, move, Matrix44f::translation({by, 0, by}), std::nullopt, step % 2 == 0);
            look(when);
        }
    };
    look("as opened");
    {
        bench.SelectAt(0, {{1, 1}, {2, 1}});
        edit::MoveDrag move;
        REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, move, wem::kInvalidIndex, wem::kInvalidIndex)
                          .Refused());
        look("a move begun");
        drag(move, "a move");
        REQUIRE_FALSE(edit::EndMove(bench.Scope(), move, false).Refused());
        look("a move ended");
        bench.Refresh();
    }
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0, 1});
    REQUIRE_FALSE(edit::BeginExtrude(bench.Scope(), MeshLevel::Polygon, geom::ExtrudeType::Group).Refused());
    look("an extrude begun");
    for (u32 step = 1; step <= 6; ++step) {
        edit::SetLiveAmount(bench.session, static_cast<f32>(step) * 0.2f);
        look("an extrude");
    }
    REQUIRE(bench.session.ApplyLive());
    look("an extrude applied");
    bench.Refresh();
    {
        edit::MoveDrag clone;
        REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Polygon, clone, wem::kInvalidIndex,
                                             wem::kInvalidIndex)
                          .Refused());
        drag(clone, "a cloning drag");
        REQUIRE(bench.session.CancelLive());
        look("a cloning drag cancelled");
        bench.Refresh();
    }
    while (bench.session.Undo())
        look("undo");
    while (bench.session.Redo())
        look("redo");

    CHECK(copies.size() > 50);
    for (const Copy& copy : copies) {
        INFO(copy.when);
        CHECK(wem::ReflectBytes(copy.mesh) == copy.bytes);
        CHECK(walkOf(copy.mesh) == copy.walk);
    }
}

// ---- The first edit of a file's mesh ------------------------------------------------

namespace {

/// Two grids that touch: their shared points are two vertices each, of one
/// normal and two UVs, which preparing joins.
wem::Document Split() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "split";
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
    mdx::Bone bone;
    bone.node.name = "root";
    bone.node.objectId = 0;
    bone.node.parentId = mdx::Node::NO_PARENT;
    model.bones.push_back(bone);
    model.pivotPoints.push_back(Vector3f{0, 0, 0});
    mdx::Geoset both = Grid(0.0f, 2, 2);
    const mdx::Geoset right = Grid(2.0f, 2, 2);
    const u16 offset = static_cast<u16>(both.vertexPositions.size());
    for (usize v = 0; v < right.vertexPositions.size(); ++v) {
        both.vertexPositions.push_back(right.vertexPositions[v]);
        both.vertexNormals.push_back(right.vertexNormals[v]);
        both.vertexGroups.push_back(0);
        both.textureCoordinateSets[0].push_back(right.textureCoordinateSets[0][v]);
    }
    for (const u16 at : right.faces)
        both.faces.push_back(static_cast<u16>(at + offset));
    model.geosets.push_back(std::move(both));
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

/// The session with an actor's drawn file and the host's answers over it.
struct Host {
    edit::EditSession session;
    edit::ElementViews views;
    std::vector<u8> offered{1};
    edit::DrawnFile drawn;
    DrawnAs wants = DrawnAs::Either;
    u32 built = 0;

    Host() : session(Split(), kProfile) {
        session.SetDrawnStands([this](u32 mesh, const wem::Mesh& from, const wem::Mesh& to) {
            return session.RebuildSerial() == built &&
                   edit::ActorStands(drawn, views.Of(mesh), wants, session.Document().models[0], mesh, kProfile,
                                     std::nullopt, from, to);
        });
        Build();
        Refresh();
    }
    wem::Mesh& Mesh() {
        return session.Document().models[0].meshes[0];
    }
    edit::ElementScope Scope() {
        return {session, views, offered};
    }
    edit::RefreshOutcome Refresh() {
        return edit::RefreshElementViews(session, views, offered, {true});
    }
    /// The actor built from the document, and what the converter wrote of it.
    void Build() {
        auto map = std::make_shared<wem::MdxExportMap>();
        wem::Result<mdx::Model> made =
            wem::MdxConverter().toMdx(session.Document(), kProfile, 800, std::nullopt, std::nullopt, map.get());
        REQUIRE(made.ok());
        io::MdxModelAdapter adapter(std::move(*made.value));
        adapter.SetDrawnMap(std::move(map));
        drawn.MapSource(session.Document(), 0, kProfile, &adapter);
        session.MarkBuilt();
        session.TakeKeptWrites();
        built = session.RebuildSerial();
    }
    /// What a write of the document onto the actor leaves in it, a position a
    /// drawn vertex; none where it cannot be written.
    std::vector<Vector3f> Written() {
        const wem::Mesh* as = edit::AsDrawn(drawn, views.Of(0), wants, 0, Mesh());
        if (!as || !drawn.Writes(0, *as))
            return {};
        const auto elements = drawn.Elements(0, 0, *as);
        REQUIRE(elements);
        const auto positions = as->attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const auto corners = as->attributes.get<const Vector2f>(geom::names::uv(0), geom::Domain::Halfedge);
        std::vector<Vector3f> out;
        for (usize v = 0; v < elements->vertices.size(); ++v) {
            out.push_back(positions[elements->vertices[v]]);
            // Its corner is of that vertex, and holds the UV the file drew it with.
            REQUIRE(elements->halfedges[v].valid());
            CHECK(as->topology().from(elements->halfedges[v]).value() == elements->vertices[v]);
            uvs.resize(elements->vertices.size());
            uvs[v] = corners[elements->halfedges[v].value()];
        }
        return out;
    }
    std::vector<Vector2f> uvs; ///< The last `Written`'s.
    void Lift(f32 by) {
        const wem::Mesh& view = views.Of(0)->View(session.Document().models[0], 0);
        const auto at = view.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        std::vector<u32> picked;
        for (u32 v = 0; v < at.size(); ++v)
            if (at[v].x == 2.0f && at[v].y == 1.0f)
                picked.push_back(v);
        REQUIRE(picked.size() == 1);
        session.ElementPicksToChange().ClearAt(MeshLevel::Vertex);
        session.ElementPicksToChange().Of(0).vertices.SetAll(picked);
        REQUIRE_FALSE(
            edit::BeginMove(Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex).Refused());
        edit::MoveTo(session, drag, Matrix44f::translation({0, 0, by}), std::nullopt, false);
    }
    edit::MoveDrag drag;
};

} // namespace

TEST_CASE("A first edit and its undo keep the actor the file's mesh drew", "[live-geometry][first]") {
    Host host;
    const wem::Mesh file = host.Mesh();
    const std::vector<Vector3f> before = host.Written();
    const std::vector<Vector2f> uvs = host.uvs;
    REQUIRE(before.size() == 18);
    REQUIRE(host.views.Of(0)->copy->vertexCount() == 15);
    const u32 rebuilds = host.session.RebuildSerial();

    host.Lift(0.5f);
    CHECK(geom::IsModelled(host.Mesh()));
    CHECK(host.session.RebuildSerial() == rebuilds);
    // Written at once, on the frame the drag began: both drawn vertices of the
    // joined point.
    std::vector<Vector3f> lifted = host.Written();
    REQUIRE(lifted.size() == before.size());
    usize moved = 0;
    for (usize v = 0; v < lifted.size(); ++v)
        moved += lifted[v].z == 0.5f ? 1 : 0;
    CHECK(moved == 2);
    CHECK(host.uvs == uvs);
    host.Refresh();
    REQUIRE_FALSE(edit::EndMove(host.Scope(), host.drag, false).Refused());
    CHECK(host.session.RebuildSerial() == rebuilds);
    CHECK_FALSE(host.session.Stale());
    CHECK(host.session.TakeKeptWrites() == std::vector<u32>{0});
    host.Refresh();

    REQUIRE(host.session.Undo());
    CHECK(wem::SameReflected(host.Mesh(), file));
    CHECK(host.session.RebuildSerial() == rebuilds);
    CHECK(host.session.TakeKeptWrites() == std::vector<u32>{0});
    CHECK(host.Refresh().prepared == 0);
    CHECK(host.Written() == before);
    CHECK(host.uvs == uvs);

    REQUIRE(host.session.Redo());
    host.Refresh();
    CHECK(host.session.RebuildSerial() == rebuilds);
    CHECK(host.Written() == lifted);
}

TEST_CASE("A first edit cancelled gives the file's mesh back without a redraw", "[live-geometry][first]") {
    Host host;
    const wem::Mesh file = host.Mesh();
    const std::vector<Vector3f> before = host.Written();
    const u32 rebuilds = host.session.RebuildSerial();
    host.Lift(0.5f);
    host.Refresh();
    REQUIRE(host.session.CancelLive());
    CHECK(wem::SameReflected(host.Mesh(), file));
    CHECK(host.session.RebuildSerial() == rebuilds);
    CHECK(host.session.TakeKeptWrites() == std::vector<u32>{0});
    host.Refresh();
    CHECK(host.Written() == before);
    // And one that ends where it began.
    host.Lift(0.0f);
    REQUIRE_FALSE(edit::EndMove(host.Scope(), host.drag, false).Refused());
    CHECK(wem::SameReflected(host.Mesh(), file));
    CHECK(host.session.RebuildSerial() == rebuilds);
    CHECK_FALSE(host.session.Stale());
}

TEST_CASE("An actor drawn from the edited mesh is read for the file's through its copy", "[live-geometry][first]") {
    Host host;
    host.Lift(0.5f);
    host.Refresh();
    REQUIRE_FALSE(edit::EndMove(host.Scope(), host.drag, false).Refused());
    host.Refresh();
    // Drawn again, from the document as it is now.
    host.Build();
    CHECK(host.drawn.IsOf(0, host.Mesh()));
    const u32 rebuilds = host.session.RebuildSerial();

    // Where the levels edit the copy, its undo is written as the copy.
    REQUIRE(host.session.Undo());
    CHECK(host.session.RebuildSerial() == rebuilds);
    host.Refresh();
    CHECK_FALSE(host.drawn.Reads(0, host.Mesh()));
    const std::vector<Vector3f> flat = host.Written();
    REQUIRE_FALSE(flat.empty());
    for (const Vector3f& p : flat)
        CHECK(p.z == 0.0f);
    REQUIRE(host.session.Redo());
    host.Refresh();
    CHECK(host.session.RebuildSerial() == rebuilds);

    // Where the document's own vertices are read, the mesh is drawn again.
    host.session.TakeKeptWrites();
    host.wants = DrawnAs::Document;
    REQUIRE(host.session.Undo());
    CHECK(host.session.RebuildSerial() != rebuilds);
    CHECK(host.session.ReshapedSinceBuild() == std::vector<u32>{0});
}

TEST_CASE("Skin takes no picture of another numbering", "[live-geometry][first]") {
    Host host;
    host.wants = DrawnAs::Exactly;
    const u32 rebuilds = host.session.RebuildSerial();
    host.Lift(0.5f);
    CHECK(host.session.RebuildSerial() != rebuilds);
}

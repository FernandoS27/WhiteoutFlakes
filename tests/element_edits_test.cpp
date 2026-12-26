// G26, the element levels' journal, settling and commands
// (EDIT_MODE_MODELLING_DESIGN.md §5.3, §5.4, §7; EDIT_MODE_MODELLING_PLAN.md
// MV2).
//
// Two meshes imported from an `.mdx`, so both are unmodelled and a first edit
// welds: A, a grid of quads split at a UV seam; B, two quads with a crack
// between them. The bench refreshes the prepared views as the overlay does,
// synchronously.

#include "edit/edit_session.h"
#include "edit/edit_step.h"
#include "edit/element_edits.h"
#include "edit/element_refresh.h"
#include "edit/element_view.h"
#include "edit/extent_edits.h"
#include "edit/geometry_edits.h"
#include "edit/hidden_faces.h"
#include "edit/mesh_edits.h"
#include "edit/live_symmetry.h"
#include "edit/mesh_pose.h"
#include "edit/node_edits.h"
#include "edit/shape_tools.h"
#include "edit/soft_selection.h"
#include "edit/transform_pivot.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/physics/soft.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/deform.h>
#include <whiteout/models/wem/validate.h>
#include <whiteout/models/wem/writer.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using edit::MeshLevel;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace mdx = ::whiteout::mdx;

namespace {

/// @p columns x @p rows unit quads at @p x0, two triangles each; the column at
/// @p seam doubled for the quads to its right with a shifted UV.
mdx::Geoset Grid(f32 x0, u32 columns, u32 rows, i32 seam = -1) {
    mdx::Geoset g;
    std::vector<Vector2f> uvs;
    const auto add = [&](u32 x, u32 y, f32 u) {
        g.vertexPositions.push_back(Vector3f{x0 + static_cast<f32>(x), static_cast<f32>(y), 0});
        g.vertexNormals.push_back(Vector3f{0, 0, 1});
        g.vertexGroups.push_back(0);
        uvs.push_back({u, static_cast<f32>(y) / static_cast<f32>(rows)});
        return static_cast<u16>(g.vertexPositions.size() - 1);
    };
    std::vector<std::vector<u16>> left(rows + 1), right(rows + 1);
    for (u32 y = 0; y <= rows; ++y) {
        for (u32 x = 0; x <= columns; ++x) {
            const f32 u = static_cast<f32>(x) / static_cast<f32>(columns);
            right[y].push_back(add(x, y, u));
            left[y].push_back(right[y].back());
            if (static_cast<i32>(x) == seam)
                left[y].back() = add(x, y, u + 0.5f);
        }
    }
    for (u32 y = 0; y < rows; ++y)
        for (u32 x = 0; x < columns; ++x) {
            const u16 a = left[y][x], b = right[y][x + 1], c = right[y + 1][x + 1], d = left[y + 1][x];
            for (const u16 v : {a, b, c, a, c, d})
                g.faces.push_back(v);
        }
    g.textureCoordinateSets.push_back(uvs);
    g.materialId = 0;
    g.matrixIndices = {0};
    g.matrixGroups = {1};
    return g;
}

/// Two geosets: A, 3 x 2 quads with a seam at x = 2; B, a quad at x 0..1 and
/// one at x 1.1..2.1, a crack of 0.1 between them.
wem::Document Import(bool splitTip = false) {
    mdx::Model model;
    model.version = 800;
    model.modelName = "edits";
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
        bone.node.name = b == 0 ? "root" : "spare";
        bone.node.objectId = b;
        bone.node.parentId = b == 0 ? mdx::Node::NO_PARENT : 0;
        model.bones.push_back(bone);
        model.pivotPoints.push_back(Vector3f{0, 0, 0});
    }
    model.geosets.push_back(Grid(0.0f, 3, 2, /*seam=*/2));
    mdx::Geoset crack = Grid(0.0f, 1, 1);
    const mdx::Geoset right = Grid(1.1f, 1, 1);
    const u16 offset = static_cast<u16>(crack.vertexPositions.size());
    for (usize v = 0; v < right.vertexPositions.size(); ++v) {
        crack.vertexPositions.push_back(right.vertexPositions[v]);
        crack.vertexNormals.push_back(right.vertexNormals[v]);
        crack.vertexGroups.push_back(0);
        crack.textureCoordinateSets[0].push_back(right.textureCoordinateSets[0][v]);
    }
    for (const u16 f : right.faces)
        crack.faces.push_back(static_cast<u16>(f + offset));
    if (splitTip) {
        // Split the top middle vertex of a 2x2 grid, leaving a V above vertex 4.
        crack = Grid(0, 2, 2);
        crack.vertexPositions[7].x = 0.75f;
        crack.vertexPositions.push_back({1.25f, 2, 0});
        crack.vertexNormals.push_back({0, 0, 1});
        crack.vertexGroups.push_back(0);
        crack.textureCoordinateSets[0].push_back({0.5f, 1});
        crack.faces.back() = 9;
    }
    model.geosets.push_back(std::move(crack));
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

/// The session and its views, refreshed as `ElementOverlay::UpdateViews` does.
struct Bench {
    edit::EditSession session;
    edit::ElementViews views;
    std::vector<u8> offered;

    explicit Bench(bool splitTip = false) : Bench(Import(splitTip)) {}
    explicit Bench(wem::Document document) : session(std::move(document), wem::ProfileId::Wc3Classic) {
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
    const edit::PreparedMesh& View(u32 m) const {
        return *views.views[m];
    }
    /// The point of @p m's view at (@p x, @p y).
    u32 PointAt(u32 m, f32 x, f32 y, f32 z = 0) const {
        const edit::PreparedMesh& view = View(m);
        for (u32 v = 0; v < view.cast.positions.size(); ++v)
            if (view.cast.positions[v] == Vector3f{x, y, z})
                return view.points.pointOfVertex(v);
        return wem::kInvalidIndex;
    }
    /// The edge of @p m's view between the points at @p a and @p b.
    u32 EdgeAt(u32 m, Vector3f a, Vector3f b) const {
        const edit::PreparedMesh& view = View(m);
        for (u32 e = 0; e < view.cast.edgeBorder.size(); ++e) {
            const Vector3f p = view.cast.positions[view.cast.edgeVertex[e * 2]];
            const Vector3f q = view.cast.positions[view.cast.edgeVertex[e * 2 + 1]];
            if ((p == a && q == b) || (p == b && q == a))
                return e;
        }
        return wem::kInvalidIndex;
    }
    /// Select, at the Vertex level, the points of @p m at @p where, and nothing
    /// else at that level.
    void SelectPoints(u32 m, std::initializer_list<std::pair<f32, f32>> where) {
        std::vector<u32> vertices;
        for (const auto& [x, y] : where) {
            const u32 p = PointAt(m, x, y);
            REQUIRE(p != wem::kInvalidIndex);
            for (const u32 member : View(m).points.membersOf(p))
                vertices.push_back(member);
        }
        std::sort(vertices.begin(), vertices.end());
        session.ElementPicksToChange().ClearAt(MeshLevel::Vertex);
        session.ElementPicksToChange().Of(m).vertices.SetAll(vertices);
    }
    void SelectAll(u32 m, MeshLevel level) {
        edit::ElementSelection& selection = session.ElementPicksToChange().Of(m);
        edit::RunElementCommand(selection, level, edit::ElementCommand::All,
                                View(m).View(session.Document().models[0], m), View(m).points);
    }
    void SelectAllPolygons(u32 m) {
        std::vector<u32> faces(View(m).View(session.Document().models[0], m).faceCount());
        for (u32 f = 0; f < faces.size(); ++f)
            faces[f] = f;
        session.ElementPicksToChange().Of(m).polygons.SetAll(faces);
    }
    /// A Move of the selection by @p by, from `began` to `ended`.
    edit::ToolRefusal Move(MeshLevel level, Vector3f by) {
        edit::MoveDrag drag;
        const edit::ToolRefusal refusal = edit::BeginMove(Scope(), level, drag, wem::kInvalidIndex, wem::kInvalidIndex);
        if (refusal.Refused())
            return refusal;
        edit::MoveTo(session, drag, Matrix44f::translation(by), std::nullopt, true);
        const edit::ToolRefusal ended = edit::EndMove(Scope(), drag, false);
        Refresh();
        return ended;
    }
};

bool Same(const wem::Mesh& a, const wem::Mesh& b) {
    return wem::SameReflected(a, b);
}

Vector3f PositionOf(const wem::Mesh& mesh, u32 vertex) {
    return mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex)[vertex];
}

/// Pairs of vertices one point holds that do NOT sit at the same place: a
/// `mergeGroup` a tool copied onto a vertex it then moved off its source.
u32 WeldedApart(const Bench& bench, u32 m) {
    const edit::PreparedMesh& view = bench.View(m);
    u32 pairs = 0;
    for (u32 p = 0; p < view.points.pointCount; ++p) {
        const std::span<const u32> members = view.points.membersOf(p);
        for (const u32 a : members)
            for (const u32 b : members)
                pairs += a < b && (view.cast.positions[a] - view.cast.positions[b]).length() > 1e-4f;
    }
    return pairs;
}

} // namespace

TEST_CASE("A move is one entry and undoes to the file's mesh byte for byte", "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    REQUIRE_FALSE(geom::IsModelled(file));
    bench.SelectPoints(0, {{0, 0}, {1, 0}});

    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    // The first edit wrote the view: welded, modelled, the view's numbering.
    CHECK(geom::IsModelled(bench.Mesh(0)));
    CHECK(bench.Mesh(0).vertexCount() == bench.View(0).copy->vertexCount());
    CHECK(bench.session.HasLive());
    CHECK(bench.session.Unsaved()); // a preview is an edit the file lacks
    CHECK(bench.session.CanUndo()); // and Undo can cancel it
    CHECK(bench.session.JournalSize() == 0);
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0, 0, 1}), std::nullopt, true);
    edit::EndMove(bench.Scope(), drag, false);
    CHECK_FALSE(bench.session.HasLive());
    REQUIRE(bench.session.JournalSize() == 1);
    const wem::Mesh moved = bench.Mesh(0);
    CHECK_FALSE(Same(moved, file));

    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file)); // the file's mesh, unwelded (U2)
    REQUIRE(bench.session.Redo());
    CHECK(Same(bench.Mesh(0), moved));
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));
}

TEST_CASE("A cancelled first edit and a first edit that moved nothing leave the file's mesh",
          "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    bench.SelectPoints(0, {{0, 0}});
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0, 0, 1}), std::nullopt, true);
    REQUIRE(bench.session.CancelLive());
    CHECK(Same(bench.Mesh(0), file));
    CHECK(bench.session.JournalSize() == 0);
    CHECK_FALSE(bench.session.Unsaved());

    // A gizmo click without a move: nothing changed but the weld, so nothing
    // is journalled and the mesh is not left welded.
    bench.Refresh();
    const u32 request = bench.session.RebuildSerial();
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    edit::EndMove(bench.Scope(), drag, false);
    CHECK(bench.session.JournalSize() == 0);
    CHECK(Same(bench.Mesh(0), file));
    CHECK_FALSE(geom::IsModelled(bench.Mesh(0)));
    CHECK(bench.session.RebuildSerial() != request); // the restore is a rebuild
}

TEST_CASE("Under a gesture Undo cancels it and the journal stays where it was", "[elements][edits]") {
    Bench bench;
    bench.SelectPoints(1, {{0, 0}});
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0, 1}).Refused());
    REQUIRE(bench.session.JournalSize() == 1);
    const wem::Mesh movedB = bench.Mesh(1);
    const wem::Mesh fileA = bench.Mesh(0);

    bench.SelectPoints(0, {{0, 0}});
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0, 1, 0}), std::nullopt, true);
    const usize cursor = bench.session.JournalCursor();
    REQUIRE(bench.session.Undo());
    CHECK_FALSE(bench.session.HasLive());
    CHECK(bench.session.JournalCursor() == cursor);
    CHECK(Same(bench.Mesh(0), fileA));
    CHECK(Same(bench.Mesh(1), movedB)); // the entry before it was not undone
    // Redo cancels one too, and steps nothing.
    bench.Refresh();
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    REQUIRE(bench.session.Redo());
    CHECK_FALSE(bench.session.HasLive());
    CHECK(bench.session.JournalCursor() == cursor);
}

TEST_CASE("A commit under a gesture journals the gesture first", "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    bench.SelectPoints(0, {{0, 0}});
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0, 0, 3}), std::nullopt, true);
    wem::Document& document = bench.session.Document();
    // An extent recompute: a commit of another kind, whose builder ran first.
    bench.session.Commit(edit::RecomputeExtents(document, 0));
    CHECK_FALSE(bench.session.HasLive());
    REQUIRE(bench.session.JournalSize() >= 1);
    const usize entries = bench.session.JournalSize();
    // Undoing everything puts the file's mesh back: the gesture was journalled
    // as its own entry, before the extents.
    for (usize i = 0; i < entries; ++i)
        REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));
}

TEST_CASE("Snapshots are shared only across geometry edits of other meshes", "[elements][edits]") {
    Bench bench;
    bench.SelectPoints(0, {{0, 0}});
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0, 1}).Refused());
    const std::shared_ptr<const wem::Mesh> afterA = bench.session.CaptureMesh(0);
    CHECK(Same(*afterA, bench.Mesh(0)));
    // Another mesh's geometry edit: A's snapshot still is the document's.
    bench.SelectPoints(1, {{0, 0}});
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0, 1}).Refused());
    CHECK(bench.session.CaptureMesh(0) == afterA);
    // And the undo of that one.
    REQUIRE(bench.session.Undo());
    CHECK(bench.session.CaptureMesh(0) == afterA);
    REQUIRE(bench.session.Redo());
    CHECK(bench.session.CaptureMesh(0) == afterA);

    SECTION("an extent recompute stops the sharing") {
        bench.session.Commit(edit::RecomputeExtents(bench.session.Document(), 0));
        CHECK(bench.session.CaptureMesh(0) != afterA);
    }
    SECTION("a node removal stops the sharing") {
        REQUIRE(bench.session.Commit(edit::RemoveNodes(bench.session.Document(), 0, {1})));
        CHECK(bench.session.CaptureMesh(0) != afterA);
    }
    SECTION("so does its undo") {
        bench.session.Commit(edit::RecomputeExtents(bench.session.Document(), 0));
        REQUIRE(bench.session.Undo());
        CHECK(bench.session.CaptureMesh(0) != afterA);
    }
}

TEST_CASE("Selections follow undo and redo and the serial never repeats", "[elements][edits]") {
    Bench bench;
    std::set<u32> seen;
    const auto fresh = [&] {
        const u32 serial = bench.session.SelectionSerial();
        const bool isNew = seen.insert(serial).second;
        return isNew;
    };
    fresh();
    // Every point of B, and a weld wide enough to close the crack.
    bench.SelectAll(1, MeshLevel::Vertex);
    CHECK(fresh());
    const edit::ElementSelections before = bench.session.ElementPicks();
    REQUIRE_FALSE(edit::RunWeld(bench.Scope(), MeshLevel::Vertex, 0.2f).Refused());
    CHECK(fresh());
    REQUIRE(bench.session.JournalSize() == 1);
    bench.Refresh();
    CHECK(bench.Mesh(1).vertexCount() == 6u); // the crack's two points closed
    const edit::ElementSelections after = bench.session.ElementPicks();
    REQUIRE(after.Find(1));
    CHECK_FALSE(after.Find(1)->vertices.Empty()); // the tool's output, renumbered

    REQUIRE(bench.session.Undo());
    CHECK(fresh());
    CHECK(bench.session.ElementPicks().Find(1)->vertices.Items() == before.Find(1)->vertices.Items());
    REQUIRE(bench.session.Redo());
    CHECK(fresh());
    CHECK(bench.session.ElementPicks().Find(1)->vertices.Items() == after.Find(1)->vertices.Items());
    REQUIRE(bench.session.Undo());
    CHECK(fresh());
}

TEST_CASE("Snap lands the primary exactly and Weld on Snap closes the crack in one entry",
          "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(1);
    // The right quad's left column, onto the left quad's right column.
    bench.SelectPoints(1, {{1.1f, 0}, {1.1f, 1}});
    edit::MoveDrag drag;
    const u32 primary = bench.View(1).points.membersOf(bench.PointAt(1, 1.1f, 0)).front();
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, 1, primary).Refused());
    REQUIRE(drag.primaryMesh == 1u);
    const Vector3f target{1.0f, 0.0f, 0.0f};
    edit::MoveTo(bench.session, drag, Matrix44f::translation(target - drag.primaryBase), target, true);
    const u32 landed = drag.primaryVertex;
    CHECK(PositionOf(bench.Mesh(1), landed) == target); // bit for bit
    edit::EndMove(bench.Scope(), drag, /*weld=*/true);
    REQUIRE(bench.session.JournalSize() == 1); // the move and the weld are one
    bench.Refresh();
    CHECK(bench.Mesh(1).vertexCount() == 6u);
    CHECK(bench.View(1).points.pointCount == 6u);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(1), file));
}

TEST_CASE("Target Weld collapses along an edge and closes a crack by its border edges",
          "[elements][edits]") {
    Bench bench;
    // One vertex across the crack: two border points join (the mesh audit's
    // Q14), but this one would leave a vertex with two fans, which Q6 refuses
    // with its own sentence; nothing is written. Welding the border edges works.
    const u32 from = bench.PointAt(1, 1.1f, 0), onto = bench.PointAt(1, 1.0f, 0);
    const edit::ToolRefusal refused = edit::RunTargetWeld(bench.Scope(), MeshLevel::Vertex, 1, from, onto);
    CHECK(refused.model == geom::ModelRefusal::WouldPinch);
    CHECK(std::string(edit::RefusalKey(refused)) == "edit.mesh.refused.would_pinch");
    CHECK(bench.session.JournalSize() == 0);
    CHECK_FALSE(geom::IsModelled(bench.Mesh(1))); // nothing written
    // So at the Border level: the right quad's left edge onto the left quad's
    // right edge, one entry.
    const u32 sourceEdge = bench.EdgeAt(1, {1.1f, 0, 0}, {1.1f, 1, 0});
    const u32 targetEdge = bench.EdgeAt(1, {1, 0, 0}, {1, 1, 0});
    REQUIRE(sourceEdge != wem::kInvalidIndex);
    REQUIRE(targetEdge != wem::kInvalidIndex);
    const wem::Mesh fileB = bench.Mesh(1);
    REQUIRE_FALSE(edit::RunTargetWeld(bench.Scope(), MeshLevel::Border, 1, sourceEdge, targetEdge).Refused());
    CHECK(bench.session.JournalSize() == 1);
    CHECK(bench.Mesh(1).vertexCount() == 6u);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(1), fileB));
    bench.Refresh();

    const u32 vertices = bench.View(0).copy->vertexCount();
    REQUIRE_FALSE(edit::RunTargetWeld(bench.Scope(), MeshLevel::Vertex, 0, bench.PointAt(0, 1, 1),
                                      bench.PointAt(0, 1, 0))
                      .Refused());
    CHECK(bench.session.JournalSize() == 1);
    CHECK(bench.Mesh(0).vertexCount() == vertices - 1);
}

TEST_CASE("To Quads counts on a copy then previews re-plans applies and cancels", "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    bench.SelectAllPolygons(0);
    const wem::geom::JoinTrianglesParams params = edit::JoinParamsOf(bench.session.ElementToolState());
    const edit::JoinCount count = edit::CountToQuads(bench.Scope(), MeshLevel::Polygon, params);
    CHECK(count.of == 12u);
    CHECK(count.joined == 12u);
    CHECK(Same(bench.Mesh(0), file)); // counted on a copy

    const u32 request = bench.session.RebuildSerial();
    REQUIRE_FALSE(edit::BeginToQuads(bench.Scope(), MeshLevel::Polygon, params).Refused());
    CHECK(bench.session.HasLive());
    CHECK(bench.session.JournalSize() == 0);
    CHECK(bench.Mesh(0).faceCount() == 6u);
    CHECK(bench.session.ElementPicks().Find(0)->polygons.Count() == 6u); // the joined faces
    CHECK(bench.session.RebuildSerial() != request);

    // A parameter moved: re-planned from the captured mesh, rebuilt once.
    const u32 replanned = bench.session.RebuildSerial();
    wem::geom::JoinTrianglesParams flat = params;
    flat.shapeAngle = -1.0f; // no corner is within it of a right angle
    REQUIRE_FALSE(edit::BeginToQuads(bench.Scope(), MeshLevel::Polygon, flat).Refused());
    CHECK(bench.session.RebuildSerial() != replanned);
    CHECK(bench.Mesh(0).faceCount() == 12u);
    REQUIRE_FALSE(edit::BeginToQuads(bench.Scope(), MeshLevel::Polygon, params).Refused());
    CHECK(bench.Mesh(0).faceCount() == 6u);

    SECTION("Apply journals one entry") {
        REQUIRE(bench.session.ApplyLive());
        CHECK(bench.session.JournalSize() == 1);
        CHECK(bench.Mesh(0).faceCount() == 6u);
        REQUIRE(bench.session.Undo());
        CHECK(Same(bench.Mesh(0), file));
    }
    SECTION("Cancel journals nothing and leaves the file's mesh") {
        REQUIRE(bench.session.CancelLive());
        CHECK(bench.session.JournalSize() == 0);
        CHECK(Same(bench.Mesh(0), file));
    }
}

TEST_CASE("Turn and Edit Triangulation change the rows and nothing else", "[elements][edits]") {
    // The quads To Quads makes have a stored cut; Turn swaps its diagonal and
    // Edit Triangulation names one. Neither renumbers (§7.2), and both are
    // drawn as other triangles.
    Bench bench;
    bench.SelectAllPolygons(0);
    const wem::geom::JoinTrianglesParams params = edit::JoinParamsOf(bench.session.ElementToolState());
    REQUIRE_FALSE(edit::BeginToQuads(bench.Scope(), MeshLevel::Polygon, params).Refused());
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    REQUIRE(bench.Mesh(0).faceCount() == 6u);
    const wem::Mesh quads = bench.Mesh(0);
    const std::vector<u32> before =
        wem::MdxGeosetElements(bench.session.Document(), 0, wem::ProfileId::Wc3Classic)[0].triangles;
    const u32 topology = bench.session.TopologyNumbering(0);
    REQUIRE_FALSE(bench.View(0).cast.diagonalFace.empty());
    const edit::ElementSelections selection = bench.session.ElementPicks();

    REQUIRE_FALSE(edit::RunTurn(bench.Scope(), 0, 0).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).vertexCount() == quads.vertexCount()); // nothing renumbered
    CHECK(bench.Mesh(0).faceCount() == quads.faceCount());
    CHECK(bench.session.TopologyNumbering(0) != topology); // other triangles are drawn
    CHECK(bench.session.ElementPicks().Find(0)->polygons.Items() == selection.Find(0)->polygons.Items());
    const std::vector<u32> turned =
        wem::MdxGeosetElements(bench.session.Document(), 0, wem::ProfileId::Wc3Classic)[0].triangles;
    CHECK(turned != before);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), quads));
    bench.Refresh();

    // Edit Triangulation: the two corners of a quad's other diagonal.
    const u32 face = bench.View(0).cast.diagonalFace.front();
    // A modelled mesh's view is the document's own (its copy is null).
    const wem::Mesh& view = bench.View(0).View(bench.session.Document().models[0], 0);
    std::vector<u32> corners;
    for (const geom::HalfedgeId h : view.topology().fh(geom::FaceId(face)))
        corners.push_back(bench.View(0).points.pointOfVertex(view.topology().to(h).value()));
    REQUIRE(corners.size() == 4u);
    const edit::ToolRefusal made = edit::RunEditTriangulation(bench.Scope(), 0, corners[0], corners[2]);
    INFO("refusal " << (edit::RefusalKey(made) != nullptr ? edit::RefusalKey(made) : "none"));
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == quads.faceCount());
    CHECK(bench.Mesh(0).vertexCount() == quads.vertexCount());
    // The quad's other diagonal, stored as its cut: other triangles are
    // drawn, and neither a vertex nor a face moved.
    CHECK_FALSE(made.Refused());
    CHECK(wem::MdxGeosetElements(bench.session.Document(), 0, wem::ProfileId::Wc3Classic)[0].triangles != before);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), quads));
}

TEST_CASE("To Polygons Retriangulate and Triangulate run over the level or the meshes",
          "[elements][edits]") {
    Bench bench;
    bench.SelectAllPolygons(0);
    const wem::Mesh file = bench.Mesh(0);
    // To Polygons over a flat grid dissolves every interior edge it may.
    const wem::geom::LimitedDissolveParams params = edit::DissolveParamsOf(bench.session.ElementToolState());
    const edit::JoinCount counts = edit::CountToPolygons(bench.Scope(), MeshLevel::Polygon, params);
    CHECK(counts.of > 0u);
    CHECK(Same(bench.Mesh(0), file)); // counted on a copy
    REQUIRE_FALSE(edit::RunToPolygons(bench.Scope(), MeshLevel::Polygon, params).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() < 12u);
    CHECK(bench.session.JournalSize() == 1);
    // And Triangulate takes them back to triangles.
    bench.SelectAllPolygons(0);
    REQUIRE_FALSE(edit::RunTriangulate(bench.Scope(), MeshLevel::Polygon).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == 12u);
    REQUIRE(bench.session.Undo());
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));

    // At the Mesh level the same commands run over every offered mesh, with
    // no selection at all.
    bench.Refresh();
    bench.session.ElementPicksToChange() = edit::ElementSelections{};
    REQUIRE_FALSE(edit::BeginToQuads(bench.Scope(), MeshLevel::Mesh,
                                     edit::JoinParamsOf(bench.session.ElementToolState()))
                      .Refused());
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == 6u); // both meshes joined
    CHECK(bench.Mesh(1).faceCount() == 2u);
}

TEST_CASE("Delete leaves a hole and Cap closes it in one entry each", "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    const u32 faces = bench.Mesh(0).faceCount();
    // One triangle deleted.
    std::vector<std::pair<Vector3f, Vector3f>> rim; // the mesh's border before it
    for (u32 e = 0; e < bench.View(0).cast.edgeBorder.size(); ++e)
        if (bench.View(0).cast.edgeBorder[e] != 0)
            rim.emplace_back(bench.View(0).cast.positions[bench.View(0).cast.edgeVertex[e * 2]],
                             bench.View(0).cast.positions[bench.View(0).cast.edgeVertex[e * 2 + 1]]);
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    REQUIRE_FALSE(edit::RunDelete(bench.Scope(), MeshLevel::Polygon).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == faces - 1);
    CHECK(bench.session.JournalSize() == 1);

    // The hole's border loop capped again: one polygon over it, from any one of
    // its edges. Cap is the Border level's alone.
    const wem::Mesh holed = bench.Mesh(0);
    // The hole's own border: the edge that borders now and did not before, so
    // the fixture's triangulation need not be known.
    u32 border = wem::kInvalidIndex;
    for (u32 e = 0; e < bench.View(0).cast.edgeBorder.size(); ++e) {
        if (bench.View(0).cast.edgeBorder[e] == 0)
            continue;
        const Vector3f p = bench.View(0).cast.positions[bench.View(0).cast.edgeVertex[e * 2]];
        const Vector3f q = bench.View(0).cast.positions[bench.View(0).cast.edgeVertex[e * 2 + 1]];
        if (std::find(rim.begin(), rim.end(), std::make_pair(p, q)) == rim.end() &&
            std::find(rim.begin(), rim.end(), std::make_pair(q, p)) == rim.end())
            border = e;
    }
    REQUIRE(border != wem::kInvalidIndex);
    CHECK(edit::RunCap(bench.Scope(), MeshLevel::Polygon).Refused());
    bench.session.ElementPicksToChange().ClearAt(MeshLevel::Polygon);
    bench.session.ElementPicksToChange().Of(0).borders.SetAll({border});
    REQUIRE_FALSE(edit::RunCap(bench.Scope(), MeshLevel::Border).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == faces);
    CHECK(bench.session.JournalSize() == 2);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), holed));
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));
}

TEST_CASE("Delete at a vertex or an edge takes the polygons it is in, as 3ds Max's does",
          "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    const u32 faces = bench.Mesh(0).faceCount();
    // The view's polygons with a corner among @p vertices.
    const auto using_ = [&](const std::vector<u32>& vertices) {
        const geom::Topology& topology = bench.View(0).View(bench.session.Document().models[0], 0).topology();
        u32 count = 0;
        for (u32 f = 0; f < topology.faceCount(); ++f) {
            bool uses = false;
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                uses = uses || std::find(vertices.begin(), vertices.end(), topology.from(h).value()) != vertices.end();
            count += uses ? 1u : 0u;
        }
        return count;
    };

    // A vertex: every polygon round it, and the corner only they used.
    bench.SelectPoints(0, {{1, 1}});
    const u32 around = using_(bench.session.ElementPicks().Find(0)->vertices.Items());
    REQUIRE(around > 0);
    REQUIRE_FALSE(edit::RunDelete(bench.Scope(), MeshLevel::Vertex).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == faces - around);
    CHECK(bench.PointAt(0, 1, 1) == wem::kInvalidIndex);
    CHECK(bench.PointAt(0, 0, 0) == wem::kInvalidIndex);
    CHECK(bench.PointAt(0, 2, 1) != wem::kInvalidIndex);
    CHECK(bench.session.JournalSize() == 1);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));

    // An inner edge: the polygon either side of it.
    bench.Refresh();
    bench.session.ElementPicksToChange().ClearAt(MeshLevel::Vertex);
    const u32 edge = bench.EdgeAt(0, {1, 1, 0}, {1, 2, 0});
    REQUIRE(edge != wem::kInvalidIndex);
    bench.session.ElementPicksToChange().Of(0).edges.SetAll({edge});
    REQUIRE_FALSE(edit::RunDelete(bench.Scope(), MeshLevel::Edge).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == faces - 2);
    CHECK(bench.EdgeAt(0, {1, 1, 0}, {1, 2, 0}) == wem::kInvalidIndex);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));

    // A border edge: its one polygon.
    bench.Refresh();
    bench.session.ElementPicksToChange().ClearAt(MeshLevel::Edge);
    const u32 border = bench.EdgeAt(0, {0, 0, 0}, {1, 0, 0});
    REQUIRE(border != wem::kInvalidIndex);
    bench.session.ElementPicksToChange().Of(0).borders.SetAll({border});
    REQUIRE_FALSE(edit::RunDelete(bench.Scope(), MeshLevel::Border).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == faces - 1);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));
    // Whole meshes are the Mesh panel's question, not this press.
    CHECK(edit::RunDelete(bench.Scope(), MeshLevel::Mesh).Refused());
}

TEST_CASE("Remove takes every selected vertex, each a ring of its own", "[elements][edits]") {
    Bench bench;
    const u32 faces = bench.Mesh(0).faceCount();
    // The grid's two interior points: each fan becomes one polygon. Each ring
    // renumbers the mesh, and the second must still be the point selected.
    bench.SelectPoints(0, {{1, 1}, {2, 1}});
    REQUIRE_FALSE(edit::RunRemove(bench.Scope(), MeshLevel::Vertex).Refused());
    bench.Refresh();
    CHECK(bench.PointAt(0, 1, 1) == wem::kInvalidIndex);
    CHECK(bench.PointAt(0, 2, 1) == wem::kInvalidIndex);
    CHECK(bench.Mesh(0).faceCount() < faces);
    CHECK(bench.session.JournalSize() == 1);
}

TEST_CASE("Collapse merges opposite corners of an interior quad", "[elements][edits]") {
    Bench bench;
    geom::PrimitiveParams params;
    params.size = {2.0f, 2.0f, 1.0f};
    params.segments = 4;
    REQUIRE_FALSE(edit::RunPrimitive(bench.Scope(), edit::PrimitiveKind::Plane, params, Vector3f{0, 0, 0}).Refused());
    bench.Refresh();
    const u32 plane = static_cast<u32>(bench.session.Document().models[0].meshes.size()) - 1;
    const wem::Mesh before = bench.Mesh(plane);
    bench.SelectPoints(plane, {{0, 0}, {1, 1}});
    REQUIRE_FALSE(edit::RunCollapse(bench.Scope(), MeshLevel::Vertex).Refused());
    bench.Refresh();
    CHECK(bench.PointAt(plane, 0.5f, 0.5f) != wem::kInvalidIndex);
    CHECK(bench.Mesh(plane).vertexCount() == before.vertexCount() - 1);
    CHECK(bench.Mesh(plane).faceCount() == before.faceCount() - 1);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(plane), before));
    bench.Refresh();
    REQUIRE_FALSE(edit::RunTargetWeld(bench.Scope(), MeshLevel::Vertex, plane,
                                      bench.PointAt(plane, 0, 0), bench.PointAt(plane, 1, 1))
                      .Refused());
    bench.Refresh();
    CHECK(bench.PointAt(plane, 0, 0) == wem::kInvalidIndex);
    CHECK(bench.PointAt(plane, 1, 1) != wem::kInvalidIndex);
    CHECK(bench.Mesh(plane).vertexCount() == before.vertexCount() - 1);
}

TEST_CASE("Collapse closes a V between disconnected vertices", "[elements][edits]") {
    Bench bench(true);
    const wem::Mesh before = bench.Mesh(1);
    bench.SelectPoints(1, {{0.75f, 2}, {1.25f, 2}});
    REQUIRE_FALSE(edit::RunCollapse(bench.Scope(), MeshLevel::Vertex).Refused());
    bench.Refresh();
    CHECK(bench.PointAt(1, 1, 2) != wem::kInvalidIndex);
    CHECK(bench.Mesh(1).vertexCount() == before.vertexCount() - 1);
    CHECK(bench.Mesh(1).faceCount() == before.faceCount());
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(1), before));
}

TEST_CASE("Remove closes a ring and Collapse pulls an edge to its centre", "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    const u32 vertices = bench.View(0).copy->vertexCount();
    // The grid's interior vertex removed: its fan becomes one ring polygon, so
    // the mesh keeps its surface with one vertex fewer.
    bench.SelectPoints(0, {{1, 1}});
    REQUIRE_FALSE(edit::RunRemove(bench.Scope(), MeshLevel::Vertex).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).vertexCount() == vertices - 1);
    CHECK(bench.session.JournalSize() == 1);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));

    // Collapse at the Edge level: the edge's two points become one, placed at
    // the centroid of what was selected.
    bench.Refresh();
    const u32 edge = bench.EdgeAt(0, {1, 1, 0}, {1, 2, 0});
    REQUIRE(edge != wem::kInvalidIndex);
    bench.session.ElementPicksToChange().ClearAt(MeshLevel::Vertex);
    bench.session.ElementPicksToChange().Of(0).edges.SetAll({edge});
    REQUIRE_FALSE(edit::RunCollapse(bench.Scope(), MeshLevel::Edge).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).vertexCount() == vertices - 1);
    CHECK(bench.PointAt(0, 1.0f, 1.5f) != wem::kInvalidIndex); // the midpoint
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));
}

TEST_CASE("Flip reverses the polygons and Hard changes flags and nothing else", "[elements][edits]") {
    Bench bench;
    // Mesh 1's two quads flipped whole: every corner normal turns round and no
    // vertex is added, since nothing is left to detach from.
    bench.SelectAllPolygons(1);
    const u32 before = bench.View(1).copy->vertexCount();
    REQUIRE_FALSE(edit::RunFlip(bench.Scope(), MeshLevel::Polygon).Refused());
    bench.Refresh();
    const wem::Mesh& flipped = bench.Mesh(1);
    CHECK(flipped.vertexCount() == before);
    const std::span<const Vector3f> normals =
        flipped.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
    REQUIRE_FALSE(normals.empty());
    // Its own corners, not halfedge 0: a boundary halfedge holds no corner.
    for (const geom::HalfedgeId h : flipped.topology().fh(geom::FaceId(0)))
        CHECK(normals[h.index()].z < 0.0f); // the quads looked +Z
    CHECK(bench.session.JournalSize() == 1);

    // Hard sets `sharp` on the selected edges and moves nothing: the row-only
    // tool keeps every position and the selection it ran on.
    const u32 edge = bench.EdgeAt(0, {1, 0, 0}, {1, 1, 0});
    REQUIRE(edge != wem::kInvalidIndex);
    bench.session.ElementPicksToChange().Of(0).edges.SetAll({edge});
    // At the Polygon level Hard is every edge of the selected polygons
    // (EDIT_MODE_NORMALS_DESIGN.md §7). Mesh 1's four triangles are still
    // selected: its two diagonals go hard, and so do the two border edges its
    // flipped first quad now shares with mesh 0's corner cell, on both meshes.
    // A border with nothing across it has nothing to break against.
    REQUIRE_FALSE(edit::RunSharpen(bench.Scope(), MeshLevel::Polygon, true).Refused());
    bench.Refresh();
    const auto hardIn = [&](u32 m) {
        u32 hard = 0;
        for (const u8 flag : bench.Mesh(m).attributes.get<const u8>(geom::names::kSharp, geom::Domain::Edge))
            hard += flag != 0 ? 1 : 0;
        return hard;
    };
    CHECK(hardIn(1) == 4);
    CHECK(hardIn(0) == 2);
    REQUIRE_FALSE(edit::RunSharpen(bench.Scope(), MeshLevel::Edge, true).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).attributes.get<const u8>(geom::names::kSharp, geom::Domain::Edge)[edge] == 1);
    REQUIRE(bench.session.ElementPicks().Find(0) != nullptr);
    CHECK(bench.session.ElementPicks().Find(0)->edges.Items() == std::vector<u32>{edge});
    CHECK(bench.PointAt(0, 1.0f, 1.0f) != wem::kInvalidIndex); // nothing moved
    REQUIRE_FALSE(edit::RunSharpen(bench.Scope(), MeshLevel::Edge, false).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).attributes.get<const u8>(geom::names::kSharp, geom::Domain::Edge)[edge] == 0);
    CHECK(bench.session.JournalSize() == 4);
}

TEST_CASE("An extrude previews on its amount and applies as one entry", "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    REQUIRE_FALSE(edit::BeginExtrude(bench.Scope(), MeshLevel::Polygon,
                                     wem::geom::ExtrudeType::Group)
                      .Refused());
    bench.Refresh();
    // The preview is open: the topology is already the tool's, and nothing is
    // journalled until Apply.
    CHECK(bench.session.HasLive());
    CHECK(bench.session.JournalSize() == 0);
    const u32 faces = bench.Mesh(0).faceCount();
    CHECK(faces > file.faceCount()); // the walls are there at once
    const u32 topology = bench.session.TopologyNumbering(0);
    const u32 positions = bench.session.PositionNumbering(0);

    // The amount only moves what the plan placed.
    const f32 landed = edit::SetLiveAmount(bench.session, 0.5f);
    CHECK(landed == 0.5f);
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == faces);
    CHECK(bench.session.TopologyNumbering(0) == topology);
    CHECK(bench.session.PositionNumbering(0) != positions);
    bool lifted = false;
    for (const Vector3f& at : bench.Mesh(0).attributes.get<const Vector3f>(
             geom::names::kPosition, wem::geom::Domain::Vertex))
        lifted = lifted || at.z == 0.5f;
    CHECK(lifted);

    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 1);
    CHECK_FALSE(bench.session.HasLive());
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file)); // the weld went with it
}

TEST_CASE("An extrude's copies are points of their own", "[elements][edits]") {
    // A copy carries its source's `mergeGroup` across the rebuild, and the
    // amount then lifts it off that vertex. Without a group of its own the two
    // are still ONE point, which breaks the tool at both ends: the render view
    // hands the GPU a single vertex for the pair, so the preview cannot show
    // the lift at all, and the point table joins them, so moving the face the
    // extrude made drags the ground it left with it.
    Bench bench;
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    REQUIRE_FALSE(edit::BeginExtrude(bench.Scope(), MeshLevel::Polygon,
                                     wem::geom::ExtrudeType::Group)
                      .Refused());
    bench.Refresh();
    // The preview, at amount 0: the actor is rebuilt where the tool opens, and
    // there the copies sit exactly on their sources. A wall's drawn triangle
    // must still name three different WEM vertices -- one drawn vertex for the
    // pair and the amount could never part them on screen, whatever it was
    // dragged to.
    REQUIRE(bench.session.Live() != nullptr);
    for (const wem::DrawnElements& geoset :
         wem::MdxGeosetElements(bench.session.Document(), 0, wem::ProfileId::Wc3Classic)) {
        u32 collapsed = 0;
        for (usize t = 0; t + 2 < geoset.triangles.size(); t += 3) {
            const u32 a = geoset.vertices[geoset.triangles[t]];
            const u32 b = geoset.vertices[geoset.triangles[t + 1]];
            const u32 c = geoset.vertices[geoset.triangles[t + 2]];
            collapsed += a == b || b == c || a == c;
        }
        CHECK(collapsed == 0);
    }

    edit::SetLiveAmount(bench.session, 1.0f);
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    CHECK(WeldedApart(bench, 0) == 0);

    // And the move: the output selection is the lifted face, so the ground it
    // left stays where it is.
    const wem::Mesh& lifted = bench.Mesh(0);
    std::vector<u32> ground;
    for (u32 v = 0; v < lifted.vertexCount(); ++v)
        if (PositionOf(lifted, v).z == 0.0f)
            ground.push_back(v);
    REQUIRE(ground.size() == 12u); // the grid, which nothing lifted
    REQUIRE_FALSE(bench.Move(MeshLevel::Polygon, {0, 0, 5}).Refused());
    for (const u32 v : ground)
        CHECK(PositionOf(bench.Mesh(0), v).z == 0.0f);
}

TEST_CASE("Every tool that copies a vertex and moves it apart gives it its own point",
          "[elements][edits]") {
    // Extrude's defect is the family's: Inset's ring, Border Extrude's strip,
    // Chamfer's placed points and Symmetrize's mirror are all copies their
    // tool then moves off the vertex they came from.
    const auto amountTool = [](const char* name, f32 amount, auto&& begin) {
        INFO(name);
        Bench bench;
        bench.SelectAllPolygons(0);
        bench.SelectAll(0, MeshLevel::Edge);
        bench.SelectAll(0, MeshLevel::Border);
        REQUIRE_FALSE(begin(bench).Refused());
        bench.Refresh();
        edit::SetLiveAmount(bench.session, amount);
        REQUIRE(bench.session.ApplyLive());
        bench.Refresh();
        CHECK(WeldedApart(bench, 0) == 0);
    };
    amountTool("extrude by polygon", 1.0f, [](Bench& b) {
        return edit::BeginExtrude(b.Scope(), MeshLevel::Polygon, wem::geom::ExtrudeType::ByPolygon);
    });
    amountTool("inset", 0.2f, [](Bench& b) {
        return edit::BeginInset(b.Scope(), MeshLevel::Polygon, wem::geom::InsetType::Group);
    });
    amountTool("border extrude", 0.5f,
               [](Bench& b) { return edit::BeginExtrudeBorder(b.Scope(), MeshLevel::Border); });

    // Chamfer takes one edge: every edge of the grid at once folds.
    {
        Bench bench;
        const u32 edge = bench.EdgeAt(0, {1, 1, 0}, {1, 2, 0});
        REQUIRE(edge != wem::kInvalidIndex);
        bench.session.ElementPicksToChange().Of(0).edges.SetAll({edge});
        REQUIRE_FALSE(edit::BeginChamfer(bench.Scope(), MeshLevel::Edge).Refused());
        bench.Refresh();
        edit::SetLiveAmount(bench.session, 0.2f);
        REQUIRE(bench.session.ApplyLive());
        bench.Refresh();
        CHECK(WeldedApart(bench, 0) == 0);
    }
    // Symmetrize is a press: its mirror lands across the plane, never on it.
    {
        Bench bench;
        bench.SelectAllPolygons(0);
        REQUIRE_FALSE(edit::RunSymmetrize(bench.Scope(), MeshLevel::Polygon, edit::SymmetryAbout(0, true)).Refused());
        bench.Refresh();
        CHECK(WeldedApart(bench, 0) == 0);
    }
}

TEST_CASE("A type change re-plans the open preview and keeps it one gesture", "[elements][edits]") {
    Bench bench;
    bench.SelectAllPolygons(0);
    REQUIRE_FALSE(edit::BeginExtrude(bench.Scope(), MeshLevel::Polygon,
                                     wem::geom::ExtrudeType::Group)
                      .Refused());
    bench.Refresh();
    const u32 grouped = bench.Mesh(0).faceCount();
    edit::SetLiveAmount(bench.session, 0.25f);
    // By Polygon walls every face on its own, so it makes more of them.
    REQUIRE_FALSE(edit::BeginExtrude(bench.Scope(), MeshLevel::Polygon,
                                     wem::geom::ExtrudeType::ByPolygon)
                      .Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() > grouped);
    CHECK(bench.session.HasLive());
    CHECK(bench.session.JournalSize() == 0); // still the one gesture
    CHECK(bench.session.Live()->amount == 0.25f); // which kept its amount
    REQUIRE(bench.session.ApplyLive());
    CHECK(bench.session.JournalSize() == 1);
}

TEST_CASE("An inset is clamped into the range its plans allow", "[elements][edits]") {
    Bench bench;
    bench.SelectAllPolygons(1); // two quads, each two triangles
    REQUIRE_FALSE(edit::BeginInset(bench.Scope(), MeshLevel::Polygon, wem::geom::InsetType::Group)
                      .Refused());
    bench.Refresh();
    const auto [low, high] = edit::LiveAmountRange(bench.session);
    CHECK(high > 0.0f);
    CHECK(high < 1.0f); // a unit quad's inset runs out well before that
    // Asking for more than the range gives the range's end, not the ask.
    CHECK(edit::SetLiveAmount(bench.session, 100.0f) == high);
    CHECK(bench.session.Live()->amount == high);
    REQUIRE(bench.session.CancelLive());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 0);
    CHECK_FALSE(bench.session.HasLive());
}

TEST_CASE("A border extrude grows a strip and is the Border level's own", "[elements][edits]") {
    Bench bench;
    bench.Refresh();
    // Mesh 1's two quads have a crack between them: every edge of both is a
    // border edge, and the strip grows from all of them.
    std::vector<u32> border;
    for (u32 e = 0; e < bench.View(1).cast.edgeBorder.size(); ++e)
        if (bench.View(1).cast.edgeBorder[e] != 0)
            border.push_back(e);
    REQUIRE_FALSE(border.empty());
    bench.session.ElementPicksToChange().Of(1).borders.SetAll(border);
    CHECK(edit::BeginExtrudeBorder(bench.Scope(), MeshLevel::Polygon).Refused());
    const u32 faces = bench.Mesh(1).faceCount();
    REQUIRE_FALSE(edit::BeginExtrudeBorder(bench.Scope(), MeshLevel::Border).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(1).faceCount() == faces + border.size());
    edit::SetLiveAmount(bench.session, 0.3f);
    REQUIRE(bench.session.ApplyLive());
    CHECK(bench.session.JournalSize() == 1);
}

TEST_CASE("An inset along a border lays a rim inside it and keeps the border selected", "[elements][edits]") {
    Bench bench;
    std::vector<u32> border;
    for (u32 e = 0; e < bench.View(1).cast.edgeBorder.size(); ++e)
        if (bench.View(1).cast.edgeBorder[e] != 0)
            border.push_back(e);
    REQUIRE(border.size() == 8); // two quads, a crack between them
    const wem::Mesh file = bench.Mesh(1);
    bench.session.SetLevel(MeshLevel::Border);
    bench.session.ElementPicksToChange().Of(1).borders.SetAll(border);
    CHECK(edit::BeginInsetEdges(bench.Scope(), MeshLevel::Polygon).Refused());
    const u32 faces = bench.View(1).View(bench.session.Document().models[0], 1).faceCount();
    REQUIRE_FALSE(edit::BeginInsetEdges(bench.Scope(), MeshLevel::Border).Refused());
    CHECK(bench.session.Live()->tool == edit::LiveTool::Inset);
    CHECK(bench.Mesh(1).faceCount() == faces + border.size());
    edit::SetLiveAmount(bench.session, 0.2f);
    REQUIRE(bench.session.ApplyLive());
    CHECK(bench.session.JournalSize() == 1);
    bench.Refresh();
    // In the surface, and the outline where it was: the rim is inside the quads.
    const wem::Mesh& rimmed = bench.Mesh(1);
    const auto where = rimmed.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    bool inner = false;
    for (u32 v = 0; v < rimmed.vertexCount(); ++v) {
        CHECK(where[v].z == Catch::Approx(0.0f).margin(1e-5));
        CHECK(where[v].y >= -1e-5f);
        CHECK(where[v].y <= 1.0f + 1e-5f);
        inner = inner || (where[v] - Vector3f{0.2f, 0.2f, 0}).length() < 1e-4f;
    }
    CHECK(inner);
    const edit::ElementSelection* after = bench.session.ElementPicks().Find(1);
    REQUIRE(after != nullptr);
    CHECK(after->borders.Count() == border.size());
    for (const u32 e : after->borders.Items())
        CHECK(bench.View(1).cast.edgeBorder[e] != 0);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(1), file));
}

TEST_CASE("An inset along edges leaves its new line selected, on the side asked for", "[elements][edits]") {
    // Mesh A's y = 1 line runs through the middle of its 3 x 2 grid.
    const auto inset = [](Bench& bench, wem::geom::InsetSide side) {
        std::vector<u32> line;
        for (u32 x = 0; x < 3; ++x) {
            const f32 at = static_cast<f32>(x);
            line.push_back(bench.EdgeAt(0, {at, 1, 0}, {at + 1, 1, 0}));
            REQUIRE(line.back() != wem::kInvalidIndex);
        }
        std::sort(line.begin(), line.end());
        bench.session.SetLevel(MeshLevel::Edge);
        bench.session.ElementPicksToChange().Of(0).edges.SetAll(line);
        wem::geom::EdgeInsetParams params;
        params.side = side;
        REQUIRE_FALSE(edit::BeginInsetEdges(bench.Scope(), MeshLevel::Edge, params).Refused());
        edit::SetLiveAmount(bench.session, 0.25f);
        REQUIRE(bench.session.ApplyLive());
        bench.Refresh();
        std::set<f32> rows;
        const edit::ElementSelection* picks = bench.session.ElementPicks().Find(0);
        REQUIRE(picks != nullptr);
        CHECK_FALSE(picks->edges.Empty());
        for (const u32 e : picks->edges.Items())
            for (u32 end = 0; end < 2; ++end) {
                const auto& cast = bench.View(0).cast;
                rows.insert(std::round(cast.positions[cast.edgeVertex[e * 2 + end]].y * 100.0f) / 100.0f);
            }
        return rows;
    };
    Bench one, other, both;
    const std::set<f32> inside = inset(one, wem::geom::InsetSide::Inside);
    const std::set<f32> outside = inset(other, wem::geom::InsetSide::Outside);
    REQUIRE(inside.size() == 1);
    REQUIRE(outside.size() == 1);
    CHECK(*inside.begin() + *outside.begin() == Catch::Approx(2.0f)); // 0.75 and 1.25, whichever is which
    CHECK(std::abs(*inside.begin() - 1.0f) == Catch::Approx(0.25f));
    CHECK(inset(both, wem::geom::InsetSide::Both) == std::set<f32>{0.75f, 1.25f});
}

TEST_CASE("An edge extrude grows one quad per selected border edge", "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    // Mesh A is a 3 x 2 grid: the run along y = 0 is its bottom border, and the
    // upright at x = 1 from y = 1 to y = 2 has a quad on either side.
    const u32 first = bench.EdgeAt(0, {0, 0, 0}, {1, 0, 0});
    const u32 second = bench.EdgeAt(0, {1, 0, 0}, {2, 0, 0});
    const u32 interior = bench.EdgeAt(0, {1, 1, 0}, {1, 2, 0});
    REQUIRE(first != wem::kInvalidIndex);
    REQUIRE(second != wem::kInvalidIndex);
    REQUIRE(interior != wem::kInvalidIndex);
    REQUIRE(bench.View(0).cast.edgeBorder[first] != 0);
    REQUIRE(bench.View(0).cast.edgeBorder[second] != 0);
    REQUIRE(bench.View(0).cast.edgeBorder[interior] == 0);

    // Mixed selections grow both strips in a single preview.
    bench.session.ElementPicksToChange().Of(0).edges.SetAll({first, second, interior});
    REQUIRE_FALSE(edit::BeginExtrudeBorder(bench.Scope(), MeshLevel::Edge).Refused());
    CHECK(bench.Mesh(0).faceCount() == file.faceCount() + 3);
    bench.session.CancelLive();
    bench.Refresh();
    CHECK(Same(bench.Mesh(0), file));
    CHECK(bench.session.JournalSize() == 0);

    // The border run alone: one quad for each of its edges. Counted from the
    // prepared view, since the first edit welds and a weld is not a face count.
    bench.session.ElementPicksToChange().Of(0).edges.SetAll({first, second});
    const u32 faces = bench.View(0).View(bench.session.Document().models[0], 0).faceCount();
    REQUIRE_FALSE(edit::BeginExtrudeBorder(bench.Scope(), MeshLevel::Edge).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == faces + 2);
    edit::SetLiveAmount(bench.session, 0.3f);
    REQUIRE(bench.session.ApplyLive());
    CHECK(bench.session.JournalSize() == 1);
    bench.Refresh();

    // OUTWARD IN THE SURFACE, not up off it. Mesh A is flat at z = 0 and the
    // run is its bottom border at y = 0, so the three copies sit at y = -0.3
    // and nothing leaves the plane. The mesh is TRIANGLES -- every Warcraft III
    // mesh is -- and each triangle's centre is off to one side of the edge, so
    // this is also what says the direction is squared to the edge rather than
    // leaning along it: a sawtooth would land these three at three different
    // y, and a strip grown up the normal would put them all at z = 0.3.
    const wem::Mesh& grown = bench.Mesh(0);
    const auto where = grown.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    u32 onTheNewBorder = 0;
    for (u32 v = 0; v < where.size(); ++v) {
        if (grown.topology().isDeleted(geom::VertexId(v)))
            continue;
        CHECK(where[v].z == 0.0f); // the surface it grew from is z = 0, and it stayed there
        CHECK(where[v].y >= -0.3f - 1e-5f);
        if (where[v].y < -1e-5f) {
            CHECK(where[v].y == Catch::Approx(-0.3f).margin(1e-5));
            ++onTheNewBorder;
        }
    }
    CHECK(onTheNewBorder == 3u); // the run's three vertices, copied and moved out

    // What it selected is the strip's far edges -- the copies of the two it was
    // given, both ends at y = -0.3 -- and NOT the two side edges at the run's
    // ends, border though they are: selected, a second extrude would grow
    // flaps off the strip instead of running it on, and a Shift-drag's clone
    // (§5.3) would not be what it moves. Every far edge IS a border, which is
    // what lets the tool be started again on its own output (the caddy's "+")
    // without refusing.
    const edit::ElementSelection* selected = bench.session.ElementPicks().Find(0);
    REQUIRE(selected != nullptr);
    const std::vector<u32>& after = selected->edges.Items();
    REQUIRE(after.size() == 2);
    for (const u32 e : after) {
        CHECK(bench.View(0).cast.edgeBorder[e] != 0);
        for (const u32 end : {bench.View(0).cast.edgeVertex[e * 2], bench.View(0).cast.edgeVertex[e * 2 + 1]})
            CHECK(bench.View(0).cast.positions[end].y == Catch::Approx(-0.3f).margin(1e-5));
    }
    CHECK_FALSE(edit::BeginExtrudeBorder(bench.Scope(), MeshLevel::Edge).Refused());
    REQUIRE(bench.session.CancelLive());

    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));
}

TEST_CASE("An edge extrude takes its shape from the tool and is planned again on a change", "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    // The bottom border of the 3 x 2 grid at z = 0, whose surface looks up.
    bench.session.ElementPicksToChange().Of(0).edges.SetAll(
        {bench.EdgeAt(0, {0, 0, 0}, {1, 0, 0}), bench.EdgeAt(0, {1, 0, 0}, {2, 0, 0})});
    edit::ElementTools& tools = bench.session.ElementToolState();
    // Nothing set is the plain strip, and the polygons' settings are not its.
    tools.extrudeSegments = 5;
    tools.extrudeAim = edit::ExtrudeAim::PlusZ;
    const wem::geom::EdgeExtrudeParams plain = edit::EdgeExtrudeParamsOf(tools);
    CHECK(plain.segments == 1);
    CHECK(plain.direction.length() == 0.0f);
    CHECK(plain.wallUv == wem::geom::WallUv::Automatic);

    const u32 faces = bench.View(0).View(bench.session.Document().models[0], 0).faceCount();
    const auto plan = [&] {
        const edit::ToolRefusal said =
            edit::BeginExtrudeBorder(bench.Scope(), MeshLevel::Edge, edit::EdgeExtrudeParamsOf(tools));
        REQUIRE_FALSE(said.Refused());
        bench.Refresh();
    };
    const auto reach = [&] {
        Vector3f low{1e9f, 1e9f, 1e9f};
        Vector3f high{-1e9f, -1e9f, -1e9f};
        const wem::Mesh& mesh = bench.Mesh(0);
        const auto where = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (u32 v = 0; v < where.size(); ++v)
            if (!mesh.topology().isDeleted(geom::VertexId(v))) {
                low = Vector3f{std::min(low.x, where[v].x), std::min(low.y, where[v].y), std::min(low.z, where[v].z)};
                high = Vector3f{std::max(high.x, where[v].x), std::max(high.y, where[v].y),
                                std::max(high.z, where[v].z)};
            }
        return std::pair{low, high};
    };
    tools.edgeSegments = 3;
    plan();
    edit::SetLiveAmount(bench.session, 0.6f);
    CHECK(bench.Mesh(0).faceCount() == faces + 6);
    CHECK(reach().first.y == Catch::Approx(-0.6f).margin(1e-5));
    // The far edges are the ones picked while it is open, in its own numbering.
    bench.Refresh();
    const std::vector<u32> far = {bench.EdgeAt(0, {0, -0.6f, 0}, {1, -0.6f, 0}),
                                  bench.EdgeAt(0, {1, -0.6f, 0}, {2, -0.6f, 0})};
    CHECK(bench.session.ElementPicks().Find(0)->edges.Items().size() == 2);
    for (const u32 e : far) {
        REQUIRE(e != wem::kInvalidIndex);
        CHECK(bench.session.ElementPicks().Find(0)->edges.Contains(e));
    }

    // The same preview stood up its normal: the amount stays, the way changes.
    tools.edgeAngle = 90.0f;
    plan();
    CHECK(bench.session.Live()->amount == 0.6f);
    CHECK(reach().first.y == Catch::Approx(0.0f).margin(1e-5));
    CHECK(reach().second.z == Catch::Approx(0.6f).margin(1e-5));

    // A direction is the whole way: the angle no longer turns it.
    tools.edgeAim = edit::ExtrudeAim::PlusX;
    CHECK(edit::EdgeExtrudeParamsOf(tools).angle == 0.0f);
    tools.edgeAim = edit::ExtrudeAim::PlusY;
    plan();
    CHECK(reach().second.y == Catch::Approx(2.0f).margin(1e-5));
    CHECK(reach().second.z == Catch::Approx(0.0f).margin(1e-5));

    // The other way along one is a direction of its own.
    tools.edgeAim = edit::ExtrudeAim::MinusZ;
    plan();
    CHECK(reach().first.z == Catch::Approx(-0.6f).margin(1e-5));
    CHECK(reach().second.z == Catch::Approx(0.0f).margin(1e-5));

    // Teeth: each edge to one tip, which leaves no far edge to select.
    tools.edgeAim = edit::ExtrudeAim::Normal;
    tools.edgeAngle = 0.0f;
    tools.edgeSegments = 1;
    tools.edgeType = 2;
    tools.edgeEnd = 2;
    plan();
    CHECK(bench.Mesh(0).faceCount() == faces + 2);
    // What is picked is what Apply leaves: the two edges up to each tip.
    CHECK(bench.session.ElementPicks().Find(0)->edges.Items().size() == 4);
    REQUIRE(bench.session.ApplyLive());
    CHECK(bench.session.ElementPicks().Find(0)->edges.Items().size() == 4);
    CHECK(bench.session.JournalSize() == 1);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));

    // Cancelled, the edges it began on are picked again.
    bench.Refresh();
    const std::vector<u32> began = bench.session.ElementPicks().Find(0)->edges.Items();
    plan();
    REQUIRE(bench.session.CancelLive());
    CHECK(bench.session.ElementPicks().Find(0)->edges.Items() == began);
    CHECK(Same(bench.Mesh(0), file));
}

TEST_CASE("A fast extrude is a move that clones first and journals once", "[elements][edits]") {
    // Shift held as a gizmo drag begins (§5.3): the selected polygon is cloned
    // out of its base, the drag moves the clone, the release journals ONE
    // entry, and the selection is the clone throughout -- so the next drag
    // extrudes again from where this one stopped.
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    const u32 faces = bench.View(0).View(bench.session.Document().models[0], 0).faceCount();

    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Polygon, drag, wem::kInvalidIndex,
                                         wem::kInvalidIndex)
                      .Refused());
    bench.Refresh();
    // A MOVE gesture, so nothing that draws a caddy sees a tool; but the walls
    // are already there -- a triangle's three -- and the drag holds the clone's
    // three points and none of the base's.
    REQUIRE(bench.session.HasLive());
    CHECK(bench.session.Live()->tool == edit::LiveTool::Move);
    CHECK(drag.kind == edit::DragKind::Clone);
    REQUIRE(drag.parts.size() == 1);
    CHECK(drag.parts[0].vertices.size() == 3);
    CHECK(bench.Mesh(0).faceCount() == faces + 3);
    CHECK(bench.session.JournalSize() == 0);
    // And the selection is the clone from the first frame (rule 6): still one
    // polygon, whose three corners are the drag's own three points.
    {
        const edit::ElementSelection* during = bench.session.ElementPicks().Find(0);
        REQUIRE(during != nullptr);
        REQUIRE(during->polygons.Count() == 1);
        const wem::Mesh& planned = bench.Mesh(0);
        for (const geom::HalfedgeId h : planned.topology().fh(geom::FaceId(during->polygons.Items().front())))
            CHECK(std::find(drag.parts[0].vertices.begin(), drag.parts[0].vertices.end(),
                            planned.topology().from(h).value()) != drag.parts[0].vertices.end());
    }

    const auto topOf = [&](u32 face) {
        // Every vertex of @p face at one height, and that height.
        const wem::Mesh& grown = bench.Mesh(0);
        const auto where = grown.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        std::optional<f32> z;
        for (const geom::HalfedgeId h : grown.topology().fh(geom::FaceId(face))) {
            const f32 at = where[grown.topology().from(h).value()].z;
            if (z && *z != at)
                return std::optional<f32>{};
            z = at;
        }
        return z;
    };
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0, 0, 0.5f}), std::nullopt, true);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 1);
    CHECK_FALSE(bench.session.HasLive());
    CHECK(bench.Mesh(0).faceCount() == faces + 3);
    // The selection is the clone: one polygon, the whole of it at z = 0.5, and
    // everything else -- the base it came from included -- still at 0.
    const edit::ElementSelection* selected = bench.session.ElementPicks().Find(0);
    REQUIRE(selected != nullptr);
    REQUIRE(selected->polygons.Count() == 1);
    CHECK(topOf(selected->polygons.Items().front()) == 0.5f);
    {
        const auto where = bench.Mesh(0).attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        u32 lifted = 0;
        for (const Vector3f& at : where)
            lifted += at.z != 0.0f ? 1 : 0;
        CHECK(lifted == 3);
    }

    // Again, from the clone: Shift still down, the next drag extrudes what the
    // last one made. Three more walls, a second entry, the top at 1.0.
    REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Polygon, drag, wem::kInvalidIndex,
                                         wem::kInvalidIndex)
                      .Refused());
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0, 0, 0.5f}), std::nullopt, true);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 2);
    CHECK(bench.Mesh(0).faceCount() == faces + 6);
    selected = bench.session.ElementPicks().Find(0);
    REQUIRE(selected != nullptr);
    REQUIRE(selected->polygons.Count() == 1);
    CHECK(topOf(selected->polygons.Items().front()) == 1.0f);

    // Two entries, two undos: the file's mesh byte for byte -- the first
    // edit's weld went with the first entry -- and polygon 0 selected again.
    REQUIRE(bench.session.Undo());
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));
    CHECK(bench.session.ElementPicks().Find(0)->polygons.Items() == std::vector<u32>{0});
}

TEST_CASE("A fast extrude that went nowhere leaves nothing behind", "[elements][edits]") {
    // Rule 7: the clone a drag never took anywhere is taken back. A plain
    // move's nowhere is `DropUnchanged`'s; a clone's cannot be, since its
    // topology DID change, so `EndMove` cancels it instead -- no entry, no
    // zero-area walls, and the first edit's weld gone with it.
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Polygon, drag, wem::kInvalidIndex,
                                         wem::kInvalidIndex)
                      .Refused());
    edit::MoveTo(bench.session, drag, Matrix44f::identity(), std::nullopt, true);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 0);
    CHECK_FALSE(bench.session.HasLive());
    CHECK(Same(bench.Mesh(0), file));
    CHECK(bench.session.ElementPicks().Find(0)->polygons.Items() == std::vector<u32>{0});
    // And the same at the other levels the clone runs at: a Vertex-level drag
    // has nothing to clone and is refused, which is the caller's cue to move.
    CHECK(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
              .Refused());
    CHECK_FALSE(bench.session.HasLive());
    CHECK(drag.kind == edit::DragKind::Move);
}

TEST_CASE("A fast extrude at the Edge level runs the strip on from its far edges", "[elements][edits]") {
    Bench bench;
    const u32 first = bench.EdgeAt(0, {0, 0, 0}, {1, 0, 0});
    const u32 second = bench.EdgeAt(0, {1, 0, 0}, {2, 0, 0});
    const u32 interior = bench.EdgeAt(0, {1, 1, 0}, {1, 2, 0});
    REQUIRE(first != wem::kInvalidIndex);
    REQUIRE(second != wem::kInvalidIndex);
    REQUIRE(interior != wem::kInvalidIndex);

    bench.session.ElementPicksToChange().Of(0).edges.SetAll({first, second, interior});
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Edge, drag, wem::kInvalidIndex,
                                         wem::kInvalidIndex).Refused());
    REQUIRE(drag.parts.size() == 1);
    CHECK(drag.parts[0].vertices.size() == 5);
    CHECK(bench.session.ElementPicks().Find(0)->edges.Items().size() == 3);
    bench.session.CancelLive();
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 0);

    // The border run: the drag holds the three copies, and the selection is the
    // clone from the FIRST frame (rule 6) -- two edges, every end of them one
    // of the drag's own points -- so the highlight moves with the hand.
    bench.session.ElementPicksToChange().Of(0).edges.SetAll({first, second});
    const u32 faces = bench.View(0).View(bench.session.Document().models[0], 0).faceCount();
    REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Edge, drag, wem::kInvalidIndex,
                                         wem::kInvalidIndex)
                      .Refused());
    REQUIRE(drag.parts.size() == 1);
    CHECK(drag.parts[0].vertices.size() == 3);
    {
        const std::vector<u32>& during = bench.session.ElementPicks().Find(0)->edges.Items();
        REQUIRE(during.size() == 2);
        const wem::Mesh& planned = bench.Mesh(0);
        const std::vector<u32>& movers = drag.parts[0].vertices;
        for (const u32 e : during) {
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            for (const u32 end : {planned.topology().from(h).value(), planned.topology().to(h).value()})
                CHECK(std::find(movers.begin(), movers.end(), end) != movers.end());
        }
    }
    const auto farEdgesAt = [&](f32 y) {
        // The selection: two border edges, both ends of each at @p y.
        bench.Refresh();
        const edit::ElementSelection* selected = bench.session.ElementPicks().Find(0);
        REQUIRE(selected != nullptr);
        const std::vector<u32>& edges = selected->edges.Items();
        REQUIRE(edges.size() == 2);
        for (const u32 e : edges) {
            CHECK(bench.View(0).cast.edgeBorder[e] != 0);
            for (const u32 end : {bench.View(0).cast.edgeVertex[e * 2], bench.View(0).cast.edgeVertex[e * 2 + 1]})
                CHECK(bench.View(0).cast.positions[end].y == Catch::Approx(y).margin(1e-5));
        }
    };
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0, -0.3f, 0}), std::nullopt, true);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 1);
    CHECK(bench.Mesh(0).faceCount() == faces + 2);
    farEdgesAt(-0.3f);

    // And on: the next drag grows the next two quads from those far edges,
    // and never from the strip's ends.
    REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Edge, drag, wem::kInvalidIndex,
                                         wem::kInvalidIndex)
                      .Refused());
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0, -0.3f, 0}), std::nullopt, true);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 2);
    CHECK(bench.Mesh(0).faceCount() == faces + 4);
    farEdgesAt(-0.6f);
}

TEST_CASE("A hinge swings the selection about its edge and keeps the hinge attached", "[elements][edits]") {
    // The caddy's Hinge (§3.8): polygon 0 of mesh A -- the triangle (0,0),
    // (1,0), (1,1) -- hinged on its bottom edge. The hinge's two vertices are
    // pinned, the hinge edge grows no wall, the other two edges grow triangles,
    // and a quarter turn stands the far corner up at (1, 0, 1).
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    const u32 bottom = bench.EdgeAt(0, {0, 0, 0}, {1, 0, 0});
    const u32 interior = bench.EdgeAt(0, {1, 1, 0}, {1, 2, 0});
    REQUIRE(bottom != wem::kInvalidIndex);
    REQUIRE(interior != wem::kInvalidIndex);

    // An edge that is not on the selection's boundary is no hinge, and the
    // refusal leaves the file's mesh unwritten.
    const edit::ToolRefusal off = edit::BeginHinge(bench.Scope(), MeshLevel::Polygon, 0, interior);
    CHECK(off.model == wem::geom::ModelRefusal::HingeNotOnBoundary);
    CHECK(std::string_view(edit::RefusalKey(off)) == "edit.mesh.refused.hinge_not_on_boundary");
    CHECK_FALSE(bench.session.HasLive());
    CHECK(Same(bench.Mesh(0), file));

    const u32 faces = bench.View(0).View(bench.session.Document().models[0], 0).faceCount();
    REQUIRE_FALSE(edit::BeginHinge(bench.Scope(), MeshLevel::Polygon, 0, bottom).Refused());
    bench.Refresh();
    REQUIRE(bench.session.HasLive());
    CHECK(bench.session.Live()->tool == edit::LiveTool::Hinge);
    CHECK(bench.Mesh(0).faceCount() == faces + 2);
    CHECK(edit::SetLiveAmount(bench.session, 90.0f) == 90.0f); // unbounded: nothing clamps a swing
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 1);
    {
        const auto where = bench.Mesh(0).attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        u32 standing = 0;
        for (const Vector3f& at : where) {
            if (at.z == 0.0f)
                continue;
            ++standing;
            CHECK(at.x == Catch::Approx(1.0f).margin(1e-5));
            CHECK(at.y == Catch::Approx(0.0f).margin(1e-5));
            CHECK(at.z == Catch::Approx(1.0f).margin(1e-5));
        }
        CHECK(standing == 1); // the far corner alone; the hinge's two never moved
        CHECK(bench.PointAt(0, 0.0f, 0.0f) != wem::kInvalidIndex);
        CHECK(bench.PointAt(0, 1.0f, 0.0f) != wem::kInvalidIndex);
    }
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));
}

TEST_CASE("Fast Hinge takes the edge the ring's turn pushes into the surface", "[elements][edits]") {
    // §5.3 rule 11: the clone swings out the way the ring turns, so the hinge
    // is the side the turn takes in. The bench grid lies at z = 0, x 0..3 and
    // y 0..2, facing +Z; a turn about +X through its middle, row vectors,
    // takes +Y to +Z for a positive angle.
    Bench bench;
    bench.SelectAllPolygons(0);
    const Vector3f middle{1.5f, 1.0f, 0.0f};
    const auto turned = [&](f32 radians, u32 axis) {
        const f32 c = std::cos(radians), s = std::sin(radians);
        const u32 a = (axis + 1) % 3, b = (axis + 2) % 3;
        Matrix44f r = Matrix44f::identity();
        r.data[a][a] = c;
        r.data[a][b] = s;
        r.data[b][a] = -s;
        r.data[b][b] = c;
        return Matrix44f::translation(middle * -1.0f) * r * Matrix44f::translation(middle);
    };
    // The y both ends of a view edge stand at, or -1 when they differ.
    const auto sideOf = [&](u32 e) {
        const edit::ElementCast& cast = bench.View(0).cast;
        const f32 a = cast.positions[cast.edgeVertex[e * 2]].y, b = cast.positions[cast.edgeVertex[e * 2 + 1]].y;
        return a == b ? a : -1.0f;
    };
    u32 mesh = wem::kInvalidIndex, edge = wem::kInvalidIndex;
    REQUIRE(edit::HingeByTurn(bench.Scope(), turned(0.3f, 0), &mesh, &edge));
    CHECK(mesh == 0);
    CHECK(sideOf(edge) == 0.0f); // +Y rises, so the near side holds
    const u32 near = edge;
    REQUIRE(edit::HingeByTurn(bench.Scope(), turned(-0.3f, 0), &mesh, &edge));
    CHECK(sideOf(edge) == 2.0f);
    // A spin in the grid's own plane takes no side in: no hinge, and nothing
    // written.
    edge = 12345u;
    CHECK_FALSE(edit::HingeByTurn(bench.Scope(), turned(0.3f, 2), &mesh, &edge));
    CHECK(edge == 12345u);

    // And swung positive about the near side, the far side rises, as the
    // turn that chose it lifts it.
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginHingeDrag(bench.Scope(), MeshLevel::Polygon, drag, 0, near, Vector3f{1, 0, 0},
                                       wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    edit::SetLiveAmount(bench.session, 30.0f);
    const auto where = bench.Mesh(0).attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    f32 highest = 0.0f;
    for (const edit::MoveDrag::Part& part : drag.parts)
        for (const u32 v : part.vertices) {
            CHECK(where[v].z >= -1e-5f);
            highest = std::max(highest, where[v].z);
        }
    CHECK(highest > 0.5f);
    bench.session.CancelLive();
}

TEST_CASE("A move made in an animation's pose lands back on the rest pose", "[elements][edits]") {
    // mesh_pose.h: the view is posed, the document is not. Node 0 -- which
    // skins every vertex of the bench -- turned a quarter about Z (row
    // vectors: +X goes to +Y), so a drag of +X in the posed view is -Y at rest.
    Bench bench;
    edit::ViewPose pose;
    pose.skin = {Matrix44f::identity(), Matrix44f::identity()};
    pose.skin[0].data[0][0] = 0.0f;
    pose.skin[0].data[0][1] = 1.0f;
    pose.skin[0].data[1][0] = -1.0f;
    pose.skin[0].data[1][1] = 0.0f;
    pose.key = 1;
    const edit::ElementScope scope{bench.session, bench.views, bench.offered, &pose};
    bench.SelectPoints(0, {{1.0f, 0.0f}});
    const wem::Mesh file = bench.Mesh(0);
    const u32 moved = bench.session.ElementPicks().Find(0)->vertices.Items().front();

    // A drag that went nowhere is nothing, posed or not: the trip out to the
    // pose and back is skipped rather than rounded (§5.3 rule 7).
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(scope, MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex).Refused());
    edit::MoveTo(bench.session, drag, Matrix44f::identity(), std::nullopt, false);
    REQUIRE_FALSE(edit::EndMove(scope, drag, false).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 0);
    CHECK(Same(bench.Mesh(0), file));

    REQUIRE_FALSE(edit::BeginMove(scope, MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex).Refused());
    // Snap's measure is the posed point the view shows.
    CHECK(drag.primarySeen.x == Catch::Approx(0.0f).margin(1e-5));
    CHECK(drag.primarySeen.y == Catch::Approx(1.0f).margin(1e-5));
    edit::MoveTo(bench.session, drag, Matrix44f::translation(Vector3f{1, 0, 0}), std::nullopt, false);
    REQUIRE_FALSE(edit::EndMove(scope, drag, false).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 1);
    const Vector3f rest = PositionOf(bench.Mesh(0), moved);
    CHECK(rest.x == Catch::Approx(1.0f).margin(1e-5));
    CHECK(rest.y == Catch::Approx(-1.0f).margin(1e-5));
    CHECK(rest.z == Catch::Approx(0.0f).margin(1e-5));
    // And posed, it stands where the drag left it: (1, 0) turned, then +X.
    const Vector3f seen = wem::skinning::DeformMesh(bench.Mesh(0), pose.skin)[moved];
    CHECK(seen.x == Catch::Approx(1.0f).margin(1e-5));
    CHECK(seen.y == Catch::Approx(1.0f).margin(1e-5));

    // The views' casts stand in the pose they are asked for, and back at rest
    // when none is: what every pick and frame reads.
    edit::RefreshElementViews(bench.session, bench.views, bench.offered, {true, ~0u, &pose});
    const Vector3f cast = bench.View(0).cast.positions[moved];
    CHECK(cast.x == Catch::Approx(seen.x).margin(1e-5));
    CHECK(cast.y == Catch::Approx(seen.y).margin(1e-5));
    edit::RefreshElementViews(bench.session, bench.views, bench.offered, {true, ~0u, nullptr});
    CHECK(bench.View(0).cast.positions[moved] == rest);
}

TEST_CASE("The Shift-transforms hinge by the ring's angle and inset by the scale's factor",
          "[elements][edits]") {
    // §5.3: Rotate with Shift is a hinge driven by amount, Scale with Shift an
    // inset driven by amount, both move gestures like the clone's -- one entry
    // on release, nothing when the amount stayed at zero.
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    const u32 bottom = bench.EdgeAt(0, {0, 0, 0}, {1, 0, 0});
    REQUIRE(bottom != wem::kInvalidIndex);
    const u32 faces = bench.View(0).View(bench.session.Document().models[0], 0).faceCount();
    edit::MoveDrag drag;

    // A hinge that never swung is nothing (rule 7).
    REQUIRE_FALSE(edit::BeginHingeDrag(bench.Scope(), MeshLevel::Polygon, drag, 0, bottom, Vector3f{1, 0, 0},
                                       wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    CHECK(drag.kind == edit::DragKind::Hinge);
    CHECK(bench.session.Live()->tool == edit::LiveTool::Move);
    edit::SetLiveAmount(bench.session, 0.0f);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 0);
    CHECK(Same(bench.Mesh(0), file));

    // Swung: one entry, the far corner standing at (1, 0, 1), as the caddy's.
    REQUIRE_FALSE(edit::BeginHingeDrag(bench.Scope(), MeshLevel::Polygon, drag, 0, bottom, Vector3f{1, 0, 0},
                                       wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    edit::SetLiveAmount(bench.session, 90.0f);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 1);
    CHECK(bench.Mesh(0).faceCount() == faces + 2);
    {
        const auto where = bench.Mesh(0).attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        u32 standing = 0;
        for (const Vector3f& at : where)
            if (at.z != 0.0f) {
                ++standing;
                CHECK(at.z == Catch::Approx(1.0f).margin(1e-5));
            }
        CHECK(standing == 1);
    }
    REQUIRE(bench.session.Undo());
    bench.Refresh();
    CHECK(Same(bench.Mesh(0), file));

    // Scale: an inset. A ring of three quads around the triangle, the inner
    // one a tenth in and flat, its corners off every old corner.
    REQUIRE_FALSE(edit::BeginInsetDrag(bench.Scope(), MeshLevel::Polygon, drag, wem::kInvalidIndex,
                                       wem::kInvalidIndex)
                      .Refused());
    CHECK(drag.kind == edit::DragKind::Inset);
    CHECK(bench.Mesh(0).faceCount() == faces + 3);
    CHECK(edit::SetLiveAmount(bench.session, 0.1f) == 0.1f);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 1);
    CHECK(bench.Mesh(0).faceCount() == faces + 3);
    {
        const edit::ElementSelection* selected = bench.session.ElementPicks().Find(0);
        REQUIRE(selected != nullptr);
        REQUIRE(selected->polygons.Count() == 1);
        const wem::Mesh& inset = bench.Mesh(0);
        const auto where = inset.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (const geom::HalfedgeId h : inset.topology().fh(geom::FaceId(selected->polygons.Items().front()))) {
            const Vector3f at = where[inset.topology().from(h).value()];
            CHECK(at.z == 0.0f);
            CHECK(at.x > 0.05f);
            CHECK(at.x < 0.95f);
            CHECK(at.y > 0.05f);
            CHECK(at.y < 0.95f);
        }
    }
    REQUIRE(bench.session.Undo());
    bench.Refresh();
    CHECK(Same(bench.Mesh(0), file));
    // Edge and Border have no inset (rule 13).
    CHECK(edit::BeginInsetDrag(bench.Scope(), MeshLevel::Edge, drag, wem::kInvalidIndex, wem::kInvalidIndex)
              .Refused());

    // At the Edge level Rotate hinges the run about one of its vertices along
    // the ring's axis: the bottom run swung a quarter turn about its left end
    // and the normal lays it down the y axis, and the selection is the swung
    // run -- the hinge's own end included, two edges.
    const u32 first = bottom;
    const u32 second = bench.EdgeAt(0, {1, 0, 0}, {2, 0, 0});
    REQUIRE(second != wem::kInvalidIndex);
    bench.session.ElementPicksToChange().Of(0).edges.SetAll({first, second});
    const u32 endA = bench.View(0).cast.edgeVertex[first * 2];
    const u32 endB = bench.View(0).cast.edgeVertex[first * 2 + 1];
    const u32 corner = bench.View(0).cast.positions[endA].x == 0.0f ? endA : endB;
    REQUIRE_FALSE(edit::BeginHingeDrag(bench.Scope(), MeshLevel::Edge, drag, 0, corner, Vector3f{0, 0, 1},
                                       wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    REQUIRE(drag.parts.size() == 1);
    CHECK(drag.parts[0].vertices.size() == 2); // the run's other two, copied; the hinge is pinned
    edit::SetLiveAmount(bench.session, -90.0f);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 1);
    CHECK(bench.Mesh(0).faceCount() == faces + 2);
    {
        const edit::ElementSelection* selected = bench.session.ElementPicks().Find(0);
        REQUIRE(selected != nullptr);
        CHECK(selected->edges.Count() == 2);
        const auto where = bench.Mesh(0).attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        u32 down = 0;
        for (const Vector3f& at : where)
            if (at.y < -1e-5f) {
                ++down;
                CHECK(at.x == Catch::Approx(0.0f).margin(1e-5));
            }
        CHECK(down == 2);
    }
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));
}

TEST_CASE("Shift-drag pulls an interior edge off the surface in the drag direction", "[elements][edits]") {
    Bench bench;
    const wem::Mesh before = bench.Mesh(0);
    const u32 edge = bench.EdgeAt(0, {1, 1, 0}, {1, 2, 0});
    REQUIRE(edge != wem::kInvalidIndex);
    bench.session.ElementPicksToChange().Of(0).edges.SetAll({edge});
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Edge, drag, wem::kInvalidIndex,
                                         wem::kInvalidIndex).Refused());
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0.25f, 0, -1}), std::nullopt, true);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == before.faceCount() + 1);
    CHECK(bench.EdgeAt(0, {1, 1, 0}, {1, 2, 0}) != wem::kInvalidIndex);
    const u32 far = bench.EdgeAt(0, {1.25f, 1, -1}, {1.25f, 2, -1});
    REQUIRE(far != wem::kInvalidIndex);
    CHECK(bench.session.ElementPicks().Find(0)->edges.Contains(far));
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), before));
}

TEST_CASE("Interior edge extrusion keeps both faces and joins the strip at the source points", "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    const u32 lower = bench.EdgeAt(0, {1, 0, 0}, {1, 1, 0});
    const u32 upper = bench.EdgeAt(0, {1, 1, 0}, {1, 2, 0});
    REQUIRE(lower != wem::kInvalidIndex);
    REQUIRE(upper != wem::kInvalidIndex);
    bench.session.ElementPicksToChange().Of(0).edges.SetAll({lower, upper});
    REQUIRE_FALSE(edit::BeginExtrudeBorder(bench.Scope(), MeshLevel::Edge).Refused());
    edit::SetLiveAmount(bench.session, 0.5f);
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == file.faceCount() + 2);
    CHECK(bench.session.ElementPicks().Find(0)->edges.Items().size() == 2);
    const auto& view = bench.View(0);
    for (int y = 0; y <= 2; ++y) {
        const u32 base = bench.PointAt(0, 1, static_cast<f32>(y));
        REQUIRE(base != wem::kInvalidIndex);
        CHECK(view.points.membersOf(base).size() == 2);
        CHECK(bench.PointAt(0, 1, static_cast<f32>(y), 0.5f) != wem::kInvalidIndex);
    }
    REQUIRE(bench.session.Undo());
    // And the Polygon level still has no border to grow from at all.
    CHECK(edit::BeginExtrudeBorder(bench.Scope(), MeshLevel::Polygon).Refused());
    CHECK(Same(bench.Mesh(0), file));
}

TEST_CASE("A chamfer previews at the Edge level and nowhere else", "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    const u32 edge = bench.EdgeAt(0, {1, 1, 0}, {1, 2, 0});
    REQUIRE(edge != wem::kInvalidIndex);
    bench.session.ElementPicksToChange().Of(0).edges.SetAll({edge});
    CHECK(edit::BeginChamfer(bench.Scope(), MeshLevel::Polygon).Refused());
    REQUIRE_FALSE(edit::BeginChamfer(bench.Scope(), MeshLevel::Edge).Refused());
    bench.Refresh();
    // The strip is there at once, and the amount only moves it.
    const u32 faces = bench.Mesh(0).faceCount();
    CHECK(faces > file.faceCount());
    const auto [low, high] = edit::LiveAmountRange(bench.session);
    CHECK(high > 0.0f);
    const u32 topology = bench.session.TopologyNumbering(0);
    CHECK(edit::SetLiveAmount(bench.session, high * 0.5f) == high * 0.5f);
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == faces);
    CHECK(bench.session.TopologyNumbering(0) == topology);
    REQUIRE(bench.session.ApplyLive());
    CHECK(bench.session.JournalSize() == 1);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));
}

TEST_CASE("Insert Vertex and Divide are one entry each", "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    const u32 edge = bench.EdgeAt(0, {1, 1, 0}, {1, 2, 0});
    REQUIRE(edge != wem::kInvalidIndex);
    REQUIRE_FALSE(edit::RunInsertVertex(bench.Scope(), 0, edge, 0.25f).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 1);
    CHECK(bench.PointAt(0, 1.0f, 1.25f) != wem::kInvalidIndex);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));

    // Divide takes the selected edges into equal parts.
    bench.Refresh();
    const u32 again = bench.EdgeAt(0, {1, 1, 0}, {1, 2, 0});
    bench.session.ElementPicksToChange().Of(0).edges.SetAll({again});
    REQUIRE_FALSE(edit::RunDivide(bench.Scope(), MeshLevel::Edge, 3).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 1);
    CHECK(bench.PointAt(0, 1.0f, 1.0f + 1.0f / 3.0f) != wem::kInvalidIndex);
    CHECK(edit::RunDivide(bench.Scope(), MeshLevel::Polygon, 3).Refused());
}

TEST_CASE("Connect at the Edge level previews its slide", "[elements][edits]") {
    Bench bench;
    // Two edges of one triangle of the grid (the import keeps each cell as two
    // triangles): Connect joins edges a face holds two of, and refuses when
    // none does, as Max adds nothing then (audit CON-5).
    const u32 first = bench.EdgeAt(0, {0, 1, 0}, {1, 1, 0});
    const u32 second = bench.EdgeAt(0, {1, 1, 0}, {1, 2, 0});
    REQUIRE(first != wem::kInvalidIndex);
    REQUIRE(second != wem::kInvalidIndex);
    bench.session.ElementPicksToChange().Of(0).edges.SetAll({std::min(first, second), std::max(first, second)});
    wem::geom::ConnectParams params;
    const auto connected = edit::RunConnect(bench.Scope(), MeshLevel::Edge, params);
    INFO(wem::geom::ToString(connected.model));
    REQUIRE_FALSE(connected.Refused());
    bench.Refresh();
    CHECK(bench.session.HasLive());
    CHECK(bench.session.JournalSize() == 0);
    const auto [low, high] = edit::LiveAmountRange(bench.session);
    // A step either way, a hundredth short of the neighbour (audit CON-2, X4).
    CHECK(low == Catch::Approx(-0.99f).margin(1e-4));
    CHECK(high == Catch::Approx(0.99f).margin(1e-4));
    CHECK(edit::SetLiveAmount(bench.session, 0.5f) == 0.5f);
    REQUIRE(bench.session.ApplyLive());
    CHECK(bench.session.JournalSize() == 1);
}

TEST_CASE("Slice cuts the offered meshes and can drop a side", "[elements][edits]") {
    Bench bench;
    bench.SelectAllPolygons(0);
    const u32 faces = bench.Mesh(0).faceCount();
    wem::geom::SliceParams params;
    params.origin = {1.5f, 0.0f, 0.0f};
    params.normal = {1.0f, 0.0f, 0.0f};
    REQUIRE_FALSE(edit::RunSlice(bench.Scope(), MeshLevel::Polygon, params).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() > faces);
    CHECK(bench.session.JournalSize() == 1);
    // A plane that misses refuses and journals nothing more.
    params.origin = {50.0f, 0.0f, 0.0f};
    bench.SelectAllPolygons(0);
    CHECK(edit::RunSlice(bench.Scope(), MeshLevel::Polygon, params).Refused());
    CHECK(bench.session.JournalSize() == 1);
}

TEST_CASE("A cut is one entry for the whole chain", "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    REQUIRE_FALSE(edit::BeginCut(bench.Scope(), 0).Refused());
    bench.Refresh();
    CHECK(bench.session.HasLive());
    // One segment across the grid, from a corner to a vertex two cells away:
    // the walk crosses the edges between them, so the mesh really changes.
    wem::geom::CutPoint from;
    from.vertex = bench.View(0).points.membersOf(bench.PointAt(0, 0, 0)).front();
    wem::geom::CutPoint middle;
    middle.vertex = bench.View(0).points.membersOf(bench.PointAt(0, 1, 2)).front();
    const u32 before = bench.Mesh(0).vertexCount();
    REQUIRE_FALSE(
        edit::RunCutSegment(bench.Scope(), 0, from, middle, Vector3f{0.8944272f, -0.4472136f, 0.0f}).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).vertexCount() > before);
    CHECK(bench.session.JournalSize() == 0); // still the one gesture
    REQUIRE(bench.session.ApplyLive());
    CHECK(bench.session.JournalSize() == 1);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));
}

TEST_CASE("Detach adds a mesh and its undo takes it away", "[elements][edits]") {
    Bench bench;
    const usize meshes = bench.session.Document().models[0].meshes.size();
    const u32 numbering = bench.session.MeshNumbering();
    const wem::Mesh file = bench.Mesh(0);
    // Half of the grid's polygons.
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0, 1, 2});
    REQUIRE_FALSE(edit::RunDetach(bench.Scope(), MeshLevel::Polygon, edit::DetachTo::NewMesh).Refused());
    bench.Refresh();
    CHECK(bench.session.Document().models[0].meshes.size() == meshes + 1);
    CHECK(bench.session.MeshNumbering() != numbering); // the model's list is another shape
    CHECK(bench.session.JournalSize() == 1);
    CHECK(bench.Mesh(static_cast<u32>(meshes)).faceCount() == 3u);
    // Undo takes the mesh away again, and the source is the file's once more.
    REQUIRE(bench.session.Undo());
    bench.Refresh();
    CHECK(bench.session.Document().models[0].meshes.size() == meshes);
    CHECK(Same(bench.Mesh(0), file));
    // And redo puts it back.
    REQUIRE(bench.session.Redo());
    bench.Refresh();
    CHECK(bench.session.Document().models[0].meshes.size() == meshes + 1);
}

TEST_CASE("Duplicate and Detach to element stay in their own mesh", "[elements][edits]") {
    Bench bench;
    const usize meshes = bench.session.Document().models[0].meshes.size();
    const u32 faces = bench.Mesh(0).faceCount();
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    REQUIRE_FALSE(edit::RunDuplicate(bench.Scope(), MeshLevel::Polygon).Refused());
    bench.Refresh();
    CHECK(bench.session.Document().models[0].meshes.size() == meshes);
    CHECK(bench.Mesh(0).faceCount() == faces + 1);
    CHECK(bench.session.JournalSize() == 1);

    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    REQUIRE_FALSE(edit::RunDetach(bench.Scope(), MeshLevel::Polygon, edit::DetachTo::Element).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == faces + 1); // the same faces, parted
    CHECK(bench.session.JournalSize() == 2);
}

TEST_CASE("After an edge extrude a plane's other edges still move alone", "[elements][edits]") {
    // A primitive has no `mergeGroup` layer, which is every vertex its own
    // point. The extrude's copies are the first to need one, and a layer made
    // at zero put the plane's four corners in one group: every edge of it then
    // moved the whole plane.
    Bench bench;
    const u32 plane = static_cast<u32>(bench.session.Document().models[0].meshes.size());
    wem::geom::PrimitiveParams params;
    params.size = {2.0f, 2.0f, 1.0f};
    REQUIRE_FALSE(edit::RunPrimitive(bench.Scope(), edit::PrimitiveKind::Plane, params, Vector3f{0, 0, 0}).Refused());
    bench.Refresh();
    const auto edgeOf = [&](Vector3f a, Vector3f b) {
        const u32 e = bench.EdgeAt(plane, a, b);
        REQUIRE(e != wem::kInvalidIndex);
        return e;
    };
    bench.session.ElementPicksToChange().ClearAt(MeshLevel::Edge);
    bench.session.ElementPicksToChange().Of(plane).edges.SetAll({edgeOf({-2, -2, 0}, {2, -2, 0})});
    REQUIRE_FALSE(edit::BeginExtrudeBorder(bench.Scope(), MeshLevel::Edge).Refused());
    edit::SetLiveAmount(bench.session, 1.0f);
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    CHECK(bench.View(plane).points.pointCount == bench.View(plane).cast.positions.size());

    for (const auto& [a, b] : {std::pair{Vector3f{-2, 2, 0}, Vector3f{2, 2, 0}},
                               std::pair{Vector3f{2, -2, 0}, Vector3f{2, 2, 0}},
                               std::pair{Vector3f{-2, -2, 0}, Vector3f{2, -2, 0}}}) {
        bench.session.ElementPicksToChange().ClearAt(MeshLevel::Edge);
        bench.session.ElementPicksToChange().Of(plane).edges.SetAll({edgeOf(a, b)});
        edit::MoveDrag drag;
        REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Edge, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                          .Refused());
        REQUIRE(drag.parts.size() == 1);
        CHECK(drag.parts[0].vertices.size() == 2);
        for (const Vector3f& base : drag.parts[0].base)
            CHECK((base == a || base == b));
        REQUIRE(bench.session.CancelLive());
        bench.Refresh();
    }
}

TEST_CASE("Soft selection follows connected edges and respects the radius", "[elements][soft]") {
    Bench bench;
    bench.SelectPoints(1, {{1, 0}});
    const auto before = bench.Mesh(1);
    auto& soft = bench.session.State<edit::SoftSelection>();
    soft.on = true;
    soft.radius = 2;
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0, 2}).Refused());
    CHECK(bench.PointAt(1, 1, 0, 2) != wem::kInvalidIndex);
    CHECK(bench.PointAt(1, 0, 0, 1) != wem::kInvalidIndex);
    CHECK(bench.PointAt(1, 1.1f, 0, 0) != wem::kInvalidIndex);
    REQUIRE(bench.session.Undo());
    CHECK(Same(before, bench.Mesh(1)));
}

TEST_CASE("Changing the influence radius mid-drag restores the old rim", "[elements][soft]") {
    Bench bench;
    bench.SelectPoints(1, {{1, 0}});
    const auto before = bench.Mesh(1);
    auto& soft = bench.session.State<edit::SoftSelection>();
    soft.on = true;
    soft.radius = 2;
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, ~0u, ~0u).Refused());
    const auto delta = Matrix44f::translation({0, 0, 2});
    edit::MoveTo(bench.session, drag, delta, std::nullopt, true);
    bench.Refresh();
    CHECK(bench.PointAt(1, 0, 0, 1) != wem::kInvalidIndex);
    soft.radius = 0.5f;
    edit::ResizeInfluence(bench.Scope(), drag, {1, 0, 0});
    edit::MoveTo(bench.session, drag, delta, std::nullopt, true);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    CHECK(bench.PointAt(1, 0, 0, 0) != wem::kInvalidIndex);
    CHECK(bench.PointAt(1, 1, 0, 2) != wem::kInvalidIndex);
    REQUIRE(bench.session.Undo());
    CHECK(Same(before, bench.Mesh(1)));
}

TEST_CASE("Every soft falloff runs from the whole move to none of it", "[elements][soft]") {
    edit::SoftSelection soft;
    for (u8 f = 0; f < static_cast<u8>(edit::SoftFalloff::Count); ++f) {
        soft.falloff = static_cast<edit::SoftFalloff>(f);
        INFO("falloff " << static_cast<int>(f));
        CHECK(edit::SoftWeight(soft, 0.0f) == 1.0f);
        CHECK(edit::SoftWeight(soft, 1.0f) == 0.0f);
        CHECK(edit::SoftWeight(soft, 2.0f) == 0.0f);
        f32 last = 1.0f;
        for (i32 i = 1; i < 32; ++i) {
            const f32 w = edit::SoftWeight(soft, static_cast<f32>(i) / 32.0f, 7u);
            CHECK(w >= 0.0f);
            CHECK(w <= last + 1e-6f);
            last = w;
        }
    }
    // Custom at rest is Smooth; a pinch thins it and a bubble swells it.
    soft.falloff = edit::SoftFalloff::Smooth;
    const f32 smooth = edit::SoftWeight(soft, 0.3f);
    soft.falloff = edit::SoftFalloff::Custom;
    CHECK(edit::SoftWeight(soft, 0.3f) == Catch::Approx(smooth));
    soft.pinch = 1.0f;
    CHECK(edit::SoftWeight(soft, 0.3f) < smooth);
    soft.pinch = 0.0f;
    soft.bubble = 1.0f;
    CHECK(edit::SoftWeight(soft, 0.3f) > smooth);
    // Random is a point's own, and not every point's.
    soft.falloff = edit::SoftFalloff::Random;
    CHECK(edit::SoftWeight(soft, 0.5f, 3u) == edit::SoftWeight(soft, 0.5f, 3u));
    CHECK(edit::SoftWeight(soft, 0.5f, 3u) != edit::SoftWeight(soft, 0.5f, 4u));
}

namespace {

/// What @p soft gives the point of @p m at (@p x, @p y).
f32 WeightAt(Bench& bench, const edit::SoftSelection& soft, u32 m, f32 x, f32 y) {
    const edit::SoftField field = edit::SoftFieldOf(bench.Scope(), MeshLevel::Vertex, soft.acrossMeshes);
    const edit::SoftWeights weights = edit::WeighSoft(field, soft);
    const u32 point = bench.PointAt(m, x, y);
    REQUIRE(point != wem::kInvalidIndex);
    for (const edit::SoftField::Mesh& mesh : field.meshes)
        if (mesh.mesh == m)
            return weights.weight[mesh.first + point];
    return 0.0f;
}

} // namespace

TEST_CASE("A soft reach is measured four ways", "[elements][soft]") {
    Bench bench;
    edit::SoftSelection soft;
    soft.on = true;
    soft.falloff = edit::SoftFalloff::Linear;
    soft.radius = 2;

    SECTION("Through the air crosses the crack the surface stops at") {
        bench.SelectPoints(1, {{1, 0}});
        CHECK(WeightAt(bench, soft, 1, 1.1f, 0) == 0.0f);
        soft.distance = edit::SoftDistance::Straight;
        CHECK(WeightAt(bench, soft, 1, 1.1f, 0) == Catch::Approx(0.95f));
        CHECK(WeightAt(bench, soft, 1, 0, 0) == Catch::Approx(0.5f));
        soft.connected = true;
        CHECK(WeightAt(bench, soft, 1, 1.1f, 0) == 0.0f);
        CHECK(WeightAt(bench, soft, 1, 0, 0) == Catch::Approx(0.5f));
    }
    SECTION("Across the view a distance away from the eye is none") {
        bench.SelectPoints(0, {{0, 0}});
        soft.distance = edit::SoftDistance::View;
        soft.sight = {1, 0, 0};
        CHECK(WeightAt(bench, soft, 0, 1, 0) == Catch::Approx(1.0f));
        CHECK(WeightAt(bench, soft, 0, 0, 1) == Catch::Approx(0.5f));
        CHECK(WeightAt(bench, soft, 0, 1, 1) == Catch::Approx(0.5f));
    }
    SECTION("In edges the last one counted still takes a share") {
        bench.SelectPoints(0, {{0, 0}});
        soft.distance = edit::SoftDistance::Edges;
        soft.edges = 1;
        CHECK(WeightAt(bench, soft, 0, 1, 0) == Catch::Approx(0.5f));
        CHECK(WeightAt(bench, soft, 0, 2, 0) == 0.0f);
        soft.edges = 2;
        CHECK(WeightAt(bench, soft, 0, 2, 0) == Catch::Approx(1.0f / 3.0f));
    }
    SECTION("Off, only the selection has any") {
        bench.SelectPoints(1, {{1, 0}});
        soft.on = false;
        CHECK(WeightAt(bench, soft, 1, 1, 0) == 1.0f);
        CHECK(WeightAt(bench, soft, 1, 0, 0) == 0.0f);
    }
}

TEST_CASE("A soft reach over the meshes is one move and one undo", "[elements][soft]") {
    Bench bench;
    bench.SelectPoints(1, {{1, 0}});
    const wem::Mesh grid = bench.Mesh(0), pair = bench.Mesh(1);
    auto& soft = bench.session.State<edit::SoftSelection>();
    soft.on = true;
    soft.distance = edit::SoftDistance::Straight;
    soft.falloff = edit::SoftFalloff::Constant;
    soft.radius = 1000;

    SECTION("Only the selected mesh, until it is asked to go further") {
        REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0, 2}).Refused());
        CHECK(Same(grid, bench.Mesh(0)));
        CHECK_FALSE(Same(pair, bench.Mesh(1)));
    }
    SECTION("Every offered mesh in reach") {
        soft.acrossMeshes = true;
        REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0, 2}).Refused());
        for (const u32 m : {0u, 1u})
            for (const Vector3f& p : bench.View(m).cast.positions)
                CHECK(p.z == Catch::Approx(2.0f));
        REQUIRE(bench.session.Undo());
        CHECK(Same(grid, bench.Mesh(0)));
        CHECK(Same(pair, bench.Mesh(1)));
    }
    SECTION("A mesh reached mid-drag joins the move, and one let go of is left alone") {
        // A tenth from the grid's nearest: (1, 0) stands on one of its points.
        bench.SelectPoints(1, {{1.1f, 0}});
        soft.acrossMeshes = true;
        soft.radius = 0.01f;
        edit::MoveDrag drag;
        REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, ~0u, ~0u).Refused());
        CHECK(drag.parts.size() == 1);
        const auto delta = Matrix44f::translation({0, 0, 2});
        edit::MoveTo(bench.session, drag, delta, std::nullopt, true);
        soft.radius = 1000;
        edit::ResizeInfluence(bench.Scope(), drag, {1.1f, 0, 0});
        edit::MoveTo(bench.session, drag, delta, std::nullopt, true);
        CHECK(drag.parts.size() == 2);
        CHECK(drag.primaryMesh == 1);
        bench.Refresh();
        for (const Vector3f& p : bench.View(0).cast.positions)
            CHECK(p.z == Catch::Approx(2.0f));
        const bool shrunk = GENERATE(false, true);
        if (shrunk) {
            soft.radius = 0.01f;
            edit::ResizeInfluence(bench.Scope(), drag, {1.1f, 0, 0});
            edit::MoveTo(bench.session, drag, delta, std::nullopt, true);
        }
        REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
        bench.Refresh();
        for (const Vector3f& p : bench.View(0).cast.positions)
            CHECK(p.z == Catch::Approx(shrunk ? 0.0f : 2.0f));
        REQUIRE(bench.session.Undo());
        CHECK(Same(grid, bench.Mesh(0)));
        CHECK(Same(pair, bench.Mesh(1)));
    }
}

TEST_CASE("What a soft selection shows is what a move takes", "[elements][soft]") {
    Bench bench;
    bench.SelectPoints(0, {{1, 1}});
    auto& soft = bench.session.State<edit::SoftSelection>();
    soft.on = true;
    soft.radius = 1.7f;
    soft.falloff = GENERATE(edit::SoftFalloff::Smooth, edit::SoftFalloff::Random, edit::SoftFalloff::Custom);
    soft.bubble = 0.7f;
    soft.distance = GENERATE(edit::SoftDistance::Surface, edit::SoftDistance::Straight, edit::SoftDistance::Edges);
    const edit::SoftField field = edit::SoftFieldOf(bench.Scope(), MeshLevel::Vertex, false);
    const edit::SoftWeights weights = edit::WeighSoft(field, soft);
    CHECK(weights.reached > 0);
    const std::vector<f32> shown = edit::VertexWeights(field.meshes.front(), weights);
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0, 1}).Refused());
    const std::vector<Vector3f>& at = bench.View(0).cast.positions;
    REQUIRE(at.size() == shown.size());
    for (usize v = 0; v < at.size(); ++v)
        CHECK(at[v].z == Catch::Approx(shown[v]).margin(1e-5));
}

TEST_CASE("A soft reach leaves out what is hidden and, asked to, what faces away", "[elements][soft]") {
    Bench bench;
    bench.SelectPoints(0, {{0, 0}});
    edit::SoftSelection soft;
    soft.on = true;
    soft.falloff = edit::SoftFalloff::Constant;
    soft.radius = 100;
    const u32 far = bench.PointAt(0, 1, 1);
    REQUIRE(far != wem::kInvalidIndex);

    std::vector<std::vector<u8>> shown(1, std::vector<u8>(bench.View(0).points.pointCount, 1));
    shown[0][far] = 0;
    edit::ElementScope scope = bench.Scope();
    scope.shownPoints = shown;
    const edit::SoftWeights partly = edit::WeighSoft(edit::SoftFieldOf(scope, MeshLevel::Vertex, false), soft);
    CHECK(partly.weight[far] == 0.0f);
    CHECK(partly.reached == bench.View(0).points.pointCount - 2);

    edit::SoftField field = edit::SoftFieldOf(bench.Scope(), MeshLevel::Vertex, false);
    CHECK(field.normal[far].length() == Catch::Approx(1.0f));
    field.normal[far] = field.normal[far] * -1.0f;
    CHECK(edit::WeighSoft(field, soft).weight[far] == 1.0f);
    soft.backfacing = false;
    CHECK(edit::WeighSoft(field, soft).weight[far] == 0.0f);
}

TEST_CASE("Soft selection opens at a radius of the model's size", "[elements][soft]") {
    Bench bench;
    auto& soft = bench.session.State<edit::SoftSelection>();
    edit::SwitchSoftSelection(bench.session, true);
    CHECK(soft.on);
    const f32 opened = soft.radius;
    CHECK(opened > 0.0f);
    edit::StepSoftReach(soft, 1);
    CHECK(soft.radius > opened);
    edit::StepSoftReach(soft, -1);
    CHECK(soft.radius == Catch::Approx(opened));
    // The one it has stays through off and on.
    soft.radius = 3.0f;
    edit::SwitchSoftSelection(bench.session, false);
    CHECK_FALSE(soft.on);
    edit::SwitchSoftSelection(bench.session, true);
    CHECK(soft.radius == 3.0f);
    soft.distance = edit::SoftDistance::Edges;
    soft.edges = 1;
    edit::StepSoftReach(soft, -1);
    CHECK(soft.edges == 1);
    CHECK(soft.radius == 3.0f);
}

TEST_CASE("Each part turns and scales about its own centre", "[elements][pivot]") {
    Bench bench;
    bench.SelectAll(1, MeshLevel::Vertex);
    bench.session.State<edit::TransformPivot>().mode = edit::PivotMode::EachPart;
    const auto center = edit::FrameOfSelection(bench.Scope(), MeshLevel::Vertex, false).origin;
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, ~0u, ~0u).Refused());
    auto delta = Matrix44f::translation({-center.x, 0, 0});
    delta.data[0][0] = 2;
    edit::MoveTo(bench.session, drag, delta, std::nullopt, true);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    for (const auto& v : bench.View(1).cast.positions)
        CHECK(std::min(std::abs(std::abs(v.x - 0.5f) - 1.f), std::abs(std::abs(v.x - 1.6f) - 1.f)) < 1e-5f);
}

TEST_CASE("The gizmo's kept frame is the one worked out anew", "[elements][pivot]") {
    // One session asked after every step, beside one asked only at the end.
    constexpr u32 kSteps = 9;
    const auto step = [](Bench& bench, u32 at) {
        const wem::Model& model = bench.session.Document().models[0];
        switch (at) {
        case 0:
            return bench.SelectPoints(0, {{0, 0}, {1, 0}, {3, 2}});
        case 1: // as many, elsewhere
            return bench.SelectPoints(0, {{0, 1}, {1, 1}, {2, 2}});
        case 2: // the other mesh as well
            return bench.SelectAll(1, MeshLevel::Vertex);
        case 3:
            REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0.5f, 0.25f, 2}).Refused());
            return;
        case 4:
            REQUIRE(bench.session.Undo());
            return bench.Refresh();
        case 5:
            REQUIRE(bench.session.Redo());
            return bench.Refresh();
        case 6:
            bench.SelectAllPolygons(0);
            return bench.session.ElementPicksToChange().Of(0).edges.SetAll({0, 2, 5});
        case 7: // a pick changed in place, its count kept
            return bench.session.ElementPicksToChange().Of(0).polygons.SetAll(
                {bench.View(0).View(model, 0).faceCount() - 1});
        default:
            return bench.session.ElementPicksToChange().ClearAt(MeshLevel::Vertex);
        }
    };
    const auto ask = [](Bench& bench) {
        std::vector<edit::SelectionFrame> frames;
        for (const MeshLevel level : {MeshLevel::Vertex, MeshLevel::Edge, MeshLevel::Border, MeshLevel::Polygon})
            for (const bool local : {false, true})
                frames.push_back(edit::FrameOfSelection(bench.Scope(), level, local));
        return frames;
    };
    Bench kept;
    for (u32 last = 0; last < kSteps; ++last) {
        step(kept, last);
        const std::vector<edit::SelectionFrame> shown = ask(kept);
        Bench anew;
        for (u32 s = 0; s <= last; ++s)
            step(anew, s);
        const std::vector<edit::SelectionFrame> expected = ask(anew);
        for (usize i = 0; i < shown.size(); ++i) {
            CAPTURE(last, i);
            CHECK(shown[i].any == expected[i].any);
            CHECK(shown[i].origin == expected[i].origin);
            for (u32 a = 0; a < 3; ++a)
                CHECK(shown[i].axis[a] == expected[i].axis[a]);
            CHECK(shown[i].radius == expected[i].radius);
        }
    }
}

TEST_CASE("The pivot stands where its mode says", "[elements][pivot]") {
    Bench bench;
    bench.SelectPoints(0, {{0, 0}, {1, 0}, {3, 2}});
    const edit::ElementScope scope = bench.Scope();
    const edit::SelectionFrame frame = edit::FrameOfSelection(scope, MeshLevel::Vertex, false);
    edit::TransformPivot pivot;
    const auto at = [&](edit::PivotMode mode) {
        pivot.mode = mode;
        return edit::PivotPoint(scope, MeshLevel::Vertex, frame, pivot);
    };
    CHECK(at(edit::PivotMode::Selection) == frame.origin);
    CHECK(at(edit::PivotMode::EachPart) == frame.origin);
    CHECK(at(edit::PivotMode::Bounds) == Vector3f{1.5f, 1, 0});
    CHECK(at(edit::PivotMode::Origin) == Vector3f{0, 0, 0});
    pivot.placed = {4, 5, 6};
    CHECK(at(edit::PivotMode::Placed) == Vector3f{4, 5, 6});
    // Nothing was clicked last: the selection's own centre stands in.
    CHECK(at(edit::PivotMode::LastSelected) == frame.origin);
    edit::ElementSelections& picks = bench.session.ElementPicksToChange();
    picks.primaryMesh = 0;
    picks.primaryElement = bench.View(0).points.membersOf(bench.PointAt(0, 3, 2)).front();
    CHECK(at(edit::PivotMode::LastSelected) == Vector3f{3, 2, 0});

    // Round once, every mode has a turn.
    edit::PivotMode mode = edit::PivotMode::Selection;
    for (u32 i = 0; i < static_cast<u32>(edit::PivotMode::Count); ++i)
        mode = edit::NextPivot(mode);
    CHECK(mode == edit::PivotMode::Selection);
}

TEST_CASE("Snapping welds what lands on a vertex alone", "[elements][pivot]") {
    edit::ElementSnap snap{.on = true, .to = edit::SnapFeature::Vertex, .weld = true};
    CHECK(snap.Welds());
    snap.to = edit::NextSnap(snap.to);
    CHECK_FALSE(snap.Welds());
    snap = {.on = false, .to = edit::SnapFeature::Vertex, .weld = true};
    CHECK_FALSE(snap.Welds());
}

TEST_CASE("Relax smooths, keeps the volume or stays on the surface", "[elements][shape]") {
    Bench bench;
    edit::ShapeTools settings;
    settings.relaxPasses = 4;
    const auto height = [&](edit::RelaxKind kind) {
        settings.relaxKind = kind;
        bench.SelectAll(0, MeshLevel::Vertex);
        REQUIRE_FALSE(
            edit::RunShape(bench.Scope(), MeshLevel::Vertex, edit::LiveTool::Relax, settings, 100.0f).Refused());
        bench.Refresh();
        f32 top = 0.0f;
        for (const Vector3f& p : bench.View(0).cast.positions)
            top = std::max(top, p.z);
        REQUIRE(bench.session.Undo());
        bench.Refresh();
        return top;
    };
    SECTION("Open borders are held until told otherwise") {
        const wem::Mesh before = bench.Mesh(0);
        bench.SelectPoints(0, {{0, 0}});
        CHECK(edit::RunShape(bench.Scope(), MeshLevel::Vertex, edit::LiveTool::Relax, settings, 100.0f).Refused());
        CHECK(Same(before, bench.Mesh(0)));
        settings.relaxHoldBorders = false;
        REQUIRE_FALSE(
            edit::RunShape(bench.Scope(), MeshLevel::Vertex, edit::LiveTool::Relax, settings, 100.0f).Refused());
        bench.Refresh();
        CHECK(bench.PointAt(0, 0, 0) == wem::kInvalidIndex);
        REQUIRE(bench.session.Undo());
        CHECK(Same(before, bench.Mesh(0)));
    }
    SECTION("A bump settles, less where the volume is kept") {
        bench.SelectPoints(0, {{1, 1}, {2, 1}});
        REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0, 1}).Refused());
        const f32 smooth = height(edit::RelaxKind::Smooth), kept = height(edit::RelaxKind::KeepVolume);
        CHECK(smooth > 0.0f);
        CHECK(smooth < kept);
        CHECK(kept < 1.0f);
    }
    SECTION("Along the surface, a flat sheet stays flat and its points spread") {
        bench.SelectPoints(0, {{1, 1}});
        REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0.4f, 0, 0}).Refused());
        CHECK(height(edit::RelaxKind::AlongSurface) < 1e-5f);
    }
}

TEST_CASE("A shaping tool opens as a preview of how far it goes", "[elements][shape]") {
    Bench bench;
    const wem::Mesh before = bench.Mesh(0);
    bench.session.SetLevel(MeshLevel::Edge);
    bench.session.ElementPicksToChange().Of(0).edges.SetAll(
        {bench.EdgeAt(0, {0, 0, 0}, {1, 0, 0}), bench.EdgeAt(0, {1, 0, 0}, {1, 1, 0})});
    edit::ShapeTools settings;
    const auto begin = [&] {
        return edit::BeginShape(bench.Scope(), MeshLevel::Edge, edit::LiveTool::Straighten, settings);
    };
    REQUIRE_FALSE(begin().Refused());
    REQUIRE(bench.session.Live());
    CHECK(bench.session.Live()->amount == 100.0f);
    CHECK(edit::LiveAmountRange(bench.session) == std::pair{0.0f, 100.0f});
    edit::SetLiveAmount(bench.session, 50.0f);
    SECTION("Cancelled, nothing has happened") {
        bench.session.CancelLive();
        CHECK(Same(before, bench.Mesh(0)));
    }
    SECTION("Applied, the ends are held and one undo takes it back") {
        REQUIRE(bench.session.ApplyLive());
        bench.Refresh();
        CHECK(bench.PointAt(0, 0.75f, 0.25f) != wem::kInvalidIndex);
        CHECK(bench.PointAt(0, 0, 0) != wem::kInvalidIndex);
        CHECK(bench.PointAt(0, 1, 1) != wem::kInvalidIndex);
        REQUIRE(bench.session.Undo());
        CHECK(Same(before, bench.Mesh(0)));
    }
    SECTION("A setting changed keeps the amount, and the next one opens at it") {
        settings.straightenEven = true;
        bench.Refresh();
        REQUIRE_FALSE(begin().Refused());
        CHECK(bench.session.Live()->amount == 50.0f);
        edit::KeepShapeAmount(settings, edit::LiveTool::Straighten, 50.0f);
        bench.session.CancelLive();
        bench.Refresh();
        REQUIRE_FALSE(begin().Refused());
        CHECK(bench.session.Live()->amount == 50.0f);
        bench.session.CancelLive();
    }
}

TEST_CASE("Conform lays points on another mesh, off it and along a direction", "[elements][shape]") {
    Bench bench;
    edit::ShapeTools settings;
    const auto run = [&] {
        const edit::ToolRefusal refusal =
            edit::RunShape(bench.Scope(), MeshLevel::Vertex, edit::LiveTool::Conform, settings, 100.0f);
        bench.Refresh();
        return refusal;
    };
    bench.SelectPoints(0, {{0, 0}});
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0, 1}).Refused());
    const wem::Mesh raised = bench.Mesh(0);
    // Nothing to lay it on yet, and a mesh is no surface for itself.
    CHECK(run().viewer == edit::ViewerRefusal::NeedsSurface);
    settings.conformTarget = 0;
    CHECK(run().viewer == edit::ViewerRefusal::NeedsSurface);
    settings.conformTarget = 1;
    settings.conformOffset = 0.25f;
    settings.conformWay = GENERATE(edit::ConformWay::Nearest, edit::ConformWay::Z);
    REQUIRE_FALSE(run().Refused());
    CHECK(bench.PointAt(0, 0, 0, 0.25f) != wem::kInvalidIndex);
    REQUIRE(bench.session.Undo());
    bench.Refresh();
    // Sideways it passes over the sheet.
    settings.conformWay = edit::ConformWay::X;
    CHECK(run().viewer == edit::ViewerRefusal::MissedSurface);
    CHECK(Same(raised, bench.Mesh(0)));
}

TEST_CASE("Set Flow brings a raised middle point back onto a flat grid", "[elements][shape]") {
    Bench bench;
    bench.SelectPoints(0, {{1, 1}});
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0, 0.2f}).Refused());
    const wem::Mesh raised = bench.Mesh(0);
    REQUIRE_FALSE(
        edit::RunShape(bench.Scope(), MeshLevel::Vertex, edit::LiveTool::SetFlow, {}, 100.0f).Refused());
    bench.Refresh();
    CHECK(bench.PointAt(0, 1, 1, 0) != wem::kInvalidIndex);
    REQUIRE(bench.session.Undo());
    CHECK(Same(raised, bench.Mesh(0)));
}

TEST_CASE("Space Evenly steps along an unequal run", "[elements][shape]") {
    Bench bench;
    const wem::Mesh before = bench.Mesh(0);
    bench.session.SetLevel(MeshLevel::Edge);
    const u32 diagonal = bench.EdgeAt(0, {0, 0, 0}, {1, 1, 0});
    REQUIRE(diagonal != wem::kInvalidIndex);
    bench.session.ElementPicksToChange().Of(0).edges.SetAll({diagonal, bench.EdgeAt(0, {1, 0, 0}, {1, 1, 0})});
    REQUIRE_FALSE(
        edit::RunShape(bench.Scope(), MeshLevel::Edge, edit::LiveTool::SpaceEvenly, {}, 100.0f).Refused());
    bench.Refresh();
    const f32 mid = (1.f + std::sqrt(0.5f)) * 0.5f;
    bool found = false;
    for (const Vector3f& v : bench.View(0).cast.positions)
        found |= (v - Vector3f{mid, mid, 0}).length() < 1e-5f;
    CHECK(found);
    REQUIRE(bench.session.Undo());
    CHECK(Same(before, bench.Mesh(0)));
}

namespace {

/// A bench holding @p lathe alone, @p bent first.
template <class Bend>
Bench Turned(const geom::LatheParams& lathe, Bend&& bent) {
    wem::Document document = Import();
    std::vector<wem::Mesh>& meshes = document.models[0].meshes;
    meshes.erase(meshes.begin() + 1, meshes.end());
    meshes[0] = geom::MakeLathe(lathe);
    for (Vector3f& p : meshes[0].attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
        bent(p);
    return Bench(std::move(document));
}

/// The polygons of @p m whose middle @p where holds for, selected.
template <class Where>
u32 SelectPolygonsWhere(Bench& bench, u32 m, Where&& where) {
    const wem::Mesh& mesh = bench.View(m).View(bench.session.Document().models[0], m);
    const auto at = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    std::vector<u32> faces;
    for (u32 f = 0; f < mesh.faceCount(); ++f) {
        Vector3f middle{0, 0, 0};
        f32 count = 0.0f;
        for (const geom::VertexId v : mesh.topology().fv(geom::FaceId(f))) {
            middle = middle + at[v.value()];
            count += 1.0f;
        }
        if (where(middle * (1.0f / count)))
            faces.push_back(f);
    }
    bench.session.SetLevel(MeshLevel::Polygon);
    bench.session.ElementPicksToChange().Of(m).polygons.SetAll(faces);
    return static_cast<u32>(faces.size());
}

/// The polygons of the selection opened in Circularize.
edit::ToolRefusal Circle(Bench& bench, const edit::ShapeTools& settings, MeshLevel level = MeshLevel::Polygon) {
    const edit::ToolRefusal refusal =
        edit::BeginShape(bench.Scope(), level, edit::LiveTool::Circularize, settings);
    bench.Refresh();
    return refusal;
}

f32 Out(const Vector3f& p) {
    return std::hypot(p.x, p.y);
}

/// A tube about Z of three bands, dented on one side.
Bench DentedTube(f32 taper = 0.0f) {
    return Turned({.profile = {{2, 0}, {2 - taper, 1}, {2 - 2 * taper, 2}, {2 - 3 * taper, 3}},
                   .sides = 16,
                   .caps = false},
                  [](Vector3f& p) {
                      if (p.x < -1.5f)
                          p.x *= 0.8f;
                  });
}

} // namespace

TEST_CASE("Circularize bends a band of polygons about its own axis", "[elements][shape][circle]") {
    // Half of the middle band, so its outline is one loop, there and back.
    Bench bench = DentedTube(GENERATE(0.0f, 0.2f));
    const wem::Mesh before = bench.Mesh(0);
    REQUIRE(SelectPolygonsWhere(bench, 0, [](const Vector3f& p) { return p.x < 0 && p.z > 1 && p.z < 2; }) == 8);
    REQUIRE_FALSE(Circle(bench, {}).Refused());
    const edit::ShapedCircle circle = bench.session.State<edit::ShapedCircle>();
    CHECK(circle.normal.z == Catch::Approx(1.0f).margin(1e-3));
    CHECK(circle.count == 2);
    CHECK(circle.high - circle.low == Catch::Approx(1.0f).margin(1e-3));
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    // Each row is an arc: its points as far from one middle, and as far apart.
    for (const f32 z : {1.0f, 2.0f}) {
        std::vector<Vector3f> row;
        for (const Vector3f& p : bench.View(0).cast.positions)
            if (p.x < 0.05f && std::abs(p.z - z) < 1e-3f)
                row.push_back(p);
        REQUIRE(row.size() >= 9);
        std::sort(row.begin(), row.end(), [](const Vector3f& a, const Vector3f& b) { return a.y < b.y; });
        row.erase(std::unique(row.begin(), row.end(),
                              [](const Vector3f& a, const Vector3f& b) { return (a - b).length() < 1e-4f; }),
                  row.end());
        REQUIRE(row.size() == 9);
        for (usize i = 1; i < 8; ++i)
            CHECK((row[i + 1] - row[i]).length() == Catch::Approx((row[1] - row[0]).length()).epsilon(1e-3));
        CHECK(row.back().y - row.front().y > 2.0f);
    }
    REQUIRE(bench.session.Undo());
    CHECK(Same(before, bench.Mesh(0)));
}

TEST_CASE("Circularize under Live Symmetry rounds the whole ring", "[elements][shape][circle][symmetry]") {
    // Its middle is in the mirror's plane, which no point of it but two is on.
    Bench bench = DentedTube(0.1f);
    SelectPolygonsWhere(bench, 0, [](const Vector3f&) { return true; });
    REQUIRE_FALSE(
        edit::BeginSymmetry(bench.Scope(), MeshLevel::Polygon, edit::SymmetryAbout(1, true), true).Refused());
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    SelectPolygonsWhere(bench, 0, [](const Vector3f& p) { return p.y > 0 && p.z > 1 && p.z < 2; });
    edit::ShapeTools settings;
    settings.circleAxis = GENERATE(edit::CircleAxis::Fit, edit::CircleAxis::Z);
    settings.circleOneAxis = GENERATE(false, true);
    REQUIRE_FALSE(Circle(bench, settings).Refused());
    const edit::ShapedCircle circle = bench.session.State<edit::ShapedCircle>();
    CHECK(circle.count == 2);
    CHECK(std::abs(circle.center.y) < 1e-4f);
    const auto round = [&] {
        u32 on = 0;
        for (const Vector3f& p : bench.View(0).cast.positions) {
            if (std::abs(p.z - 1.0f) > 0.02f)
                continue;
            CHECK(Out(p - circle.center) == Catch::Approx(circle.fitted).epsilon(2e-3));
            on += p.y > 0.1f;
        }
        CHECK(on == 7);
    };
    round(); // the preview
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    round();
    CHECK(edit::SymmetryLayoutOf(bench.session, 0));
}

TEST_CASE("Circularize sees the selection along the axis it is given", "[elements][shape][circle]") {
    Bench bench = DentedTube();
    // A loop at a slant, whose own circle is not round from above.
    for (Vector3f& p : bench.Mesh(0).attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
        p.z += 0.5f * p.x;
    bench = Bench(bench.session.Document());
    REQUIRE(SelectPolygonsWhere(bench, 0, [](const Vector3f& p) {
                const f32 z = p.z - 0.5f * p.x;
                return z > 1 && z < 2;
            }) == 16);
    edit::ShapeTools settings;
    REQUIRE_FALSE(Circle(bench, settings).Refused());
    CHECK(bench.session.State<edit::ShapedCircle>().normal.z < 0.95f);
    settings.circleAxis = edit::CircleAxis::Z;
    settings.circleFlatten = false;
    const f32 fitted = bench.session.State<edit::ShapedCircle>().fitted;
    REQUIRE_FALSE(Circle(bench, settings).Refused());
    const edit::ShapedCircle circle = bench.session.State<edit::ShapedCircle>();
    CHECK(circle.normal == Vector3f{0, 0, 1});
    // The radius went with the fit, nobody having set it.
    CHECK(circle.fitted != fitted);
    CHECK(bench.session.Live()->amount == Catch::Approx(circle.fitted));
    f32 low = 100.0f, high = -100.0f;
    for (const Vector3f& p : bench.View(0).cast.positions) {
        const f32 z = p.z - 0.5f * p.x;
        if (z < 0.6f || z > 1.4f)
            continue;
        CHECK(Out(p - circle.center) == Catch::Approx(circle.fitted).epsilon(1e-3));
        low = std::min(low, p.z);
        high = std::max(high, p.z);
    }
    CHECK(high - low > 1.0f); // not flattened, it keeps its rise and fall
    // One set by hand stays.
    edit::SetLiveAmount(bench.session, 1.25f);
    settings.circleAxis = edit::CircleAxis::Fit;
    REQUIRE_FALSE(Circle(bench, settings).Refused());
    CHECK(bench.session.Live()->amount == 1.25f);
    // Moved, the circles go with the cylinder.
    settings.circleMove = {3, 0, 0};
    const Vector3f center = bench.session.State<edit::ShapedCircle>().center;
    REQUIRE_FALSE(Circle(bench, settings).Refused());
    CHECK((bench.session.State<edit::ShapedCircle>().center - center - settings.circleMove).length() < 1e-4f);
    bench.session.CancelLive();
}

TEST_CASE("Circularize's cylinder turns about where it stands", "[elements][shape][circle]") {
    // Two arcs well short of a half: a fit along each new way would run off.
    Bench bench = DentedTube();
    REQUIRE(SelectPolygonsWhere(bench, 0, [](const Vector3f& p) {
                return p.x > 0.8f && p.z > 1 && p.z < 2;
            }) == 6);
    edit::ShapeTools settings;
    settings.circleOneAxis = GENERATE(false, true);
    settings.circleMove = GENERATE(Vector3f{0, 0, 0}, Vector3f{0.25f, 0, 0.5f});
    REQUIRE_FALSE(Circle(bench, settings).Refused());
    const edit::ShapedCircle first = bench.session.State<edit::ShapedCircle>();
    REQUIRE(first.count == 2);
    REQUIRE(first.middles.size() == 2);
    edit::HoldCircle(settings, first);
    for (const f32 degrees : {5.0f, 20.0f, 35.0f, 50.0f, 65.0f}) {
        const f32 a = degrees * std::numbers::pi_v<f32> / 180.0f;
        const Vector3f way{std::sin(a), 0, std::cos(a)};
        edit::AimCircle(settings, way);
        REQUIRE_FALSE(Circle(bench, settings).Refused());
        const edit::ShapedCircle turned = bench.session.State<edit::ShapedCircle>();
        CHECK(turned.count == 2);
        CHECK((turned.stand - first.stand).length() < 1e-4f);
        CHECK(turned.normal.dot(way) == Catch::Approx(1.0f));
        // The circle is on the axis through there, and near the size it had.
        const Vector3f off = turned.center - turned.stand;
        CHECK((off - way * off.dot(way)).length() < 1e-3f);
        CHECK(turned.fitted == Catch::Approx(first.fitted).epsilon(0.6));
    }
    // A line from there: refused, with the last one up.
    edit::ShapeTools across = settings;
    edit::AimCircle(across, {1, 0, 0});
    CHECK(Circle(bench, across).viewer == edit::ViewerRefusal::AxisAcross);
    CHECK(bench.session.State<edit::ShapedCircle>().count == 2);
    // Back again, nothing has slid; held over again, nothing moves.
    edit::HoldCircle(settings, bench.session.State<edit::ShapedCircle>());
    edit::AimCircle(settings, {0, 0, 1});
    REQUIRE_FALSE(Circle(bench, settings).Refused());
    CHECK((bench.session.State<edit::ShapedCircle>().center - first.center).length() < 1e-3f);
    CHECK(bench.session.State<edit::ShapedCircle>().fitted == Catch::Approx(first.fitted).epsilon(1e-3));
    // An axis chosen fits where it fits.
    edit::ChooseCircleAxis(settings, edit::CircleAxis::Z);
    CHECK(settings.circleHeld.empty());
    bench.session.CancelLive();
}

TEST_CASE("Circularize refuses an axis it is a line from, and keeps the preview", "[elements][shape][circle]") {
    Bench bench;
    bench.session.SetLevel(MeshLevel::Polygon);
    bench.SelectAllPolygons(1);
    edit::ShapeTools settings;
    settings.circleAxis = edit::CircleAxis::X;
    CHECK(Circle(bench, settings).viewer == edit::ViewerRefusal::AxisAcross);
    CHECK_FALSE(bench.session.Live());
    settings.circleAxis = edit::CircleAxis::Fit;
    REQUIRE_FALSE(Circle(bench, settings).Refused());
    settings.circleAxis = edit::CircleAxis::Y;
    CHECK(Circle(bench, settings).viewer == edit::ViewerRefusal::AxisAcross);
    REQUIRE(bench.session.Live());
    CHECK(bench.session.State<edit::ShapedCircle>().settings.circleAxis == edit::CircleAxis::Fit);
    bench.session.CancelLive();
}

TEST_CASE("Circularize takes what is inside the polygons along", "[elements][shape][circle]") {
    // A square of 4 x 4 polygons: its outline, the loop within, and a middle.
    Bench bench;
    geom::PrimitiveParams params;
    params.size = {2, 2, 1};
    params.segments = 4;
    const u32 plane = static_cast<u32>(bench.session.Document().models[0].meshes.size());
    REQUIRE_FALSE(edit::RunPrimitive(bench.Scope(), edit::PrimitiveKind::Plane, params, Vector3f{0, 0, 0}).Refused());
    bench.Refresh();
    bench.session.ElementPicksToChange().ClearAt(MeshLevel::Polygon);
    REQUIRE(SelectPolygonsWhere(bench, plane, [](const Vector3f&) { return true; }) == 16);
    REQUIRE_FALSE(Circle(bench, {}).Refused());
    CHECK(bench.session.State<edit::ShapedCircle>().count == 2);
    edit::SetLiveAmount(bench.session, 4.0f);
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    std::multiset<i32> rings;
    for (const Vector3f& p : bench.View(plane).cast.positions)
        rings.insert(static_cast<i32>(std::lround(Out(p) * 100.0f)));
    CHECK(rings.count(400) == 16);
    CHECK(rings.count(0) == 1);
    // The loop within is a circle too, as far in as it was.
    const i32 within = *rings.upper_bound(0);
    CHECK(rings.count(within) == 8);
    CHECK(std::abs(within - 200) < 15);
}

TEST_CASE("Circularize makes an arc of a bent run, and a ring of loose points", "[elements][shape][circle]") {
    Bench bench;
    edit::ShapeTools settings;
    SECTION("Two edges at a corner are three points of a circle") {
        bench.session.SetLevel(MeshLevel::Edge);
        bench.session.ElementPicksToChange().Of(0).edges.SetAll(
            {bench.EdgeAt(0, {0, 0, 0}, {1, 0, 0}), bench.EdgeAt(0, {1, 0, 0}, {1, 1, 0})});
        REQUIRE_FALSE(Circle(bench, settings, MeshLevel::Edge).Refused());
        const edit::ShapedCircle circle = bench.session.State<edit::ShapedCircle>();
        CHECK((circle.center - Vector3f{0.5f, 0.5f, 0}).length() < 1e-4f);
        CHECK(circle.fitted == Catch::Approx(std::sqrt(0.5f)));
        bench.session.CancelLive();
    }
    SECTION("Points nothing joins") {
        bench.session.SetLevel(MeshLevel::Vertex);
        bench.SelectPoints(0, {{0, 0}, {2, 0}, {2, 2}, {0, 2}});
        REQUIRE_FALSE(Circle(bench, settings, MeshLevel::Vertex).Refused());
        CHECK(bench.session.State<edit::ShapedCircle>().fitted == Catch::Approx(std::sqrt(2.0f)));
        edit::SetLiveAmount(bench.session, 1.0f);
        REQUIRE(bench.session.ApplyLive());
        bench.Refresh();
        const f32 near = 1.0f - std::sqrt(0.5f);
        CHECK(std::any_of(bench.View(0).cast.positions.begin(), bench.View(0).cast.positions.end(),
                          [&](const Vector3f& p) { return (p - Vector3f{near, near, 0}).length() < 1e-4f; }));
    }
    SECTION("Two rings of a tube, joined every way, are its two rings") {
        bench = DentedTube();
        bench.session.SetLevel(MeshLevel::Vertex);
        std::vector<u32> vertices;
        const auto at = bench.View(0).cast.positions;
        for (u32 v = 0; v < at.size(); ++v)
            if (at[v].z > 0.5f && at[v].z < 2.5f)
                vertices.push_back(v);
        bench.session.ElementPicksToChange().Of(0).vertices.SetAll(vertices);
        REQUIRE_FALSE(Circle(bench, settings, MeshLevel::Vertex).Refused());
        CHECK(bench.session.State<edit::ShapedCircle>().count == 2);
        bench.session.CancelLive();
    }
}

TEST_CASE("Circularize's circles share an axis or a size, and fit within or without", "[elements][shape][circle]") {
    Bench bench = DentedTube(0.3f);
    REQUIRE(SelectPolygonsWhere(bench, 0, [](const Vector3f& p) { return p.z > 1 && p.z < 2; }) == 16);
    edit::ShapeTools settings;
    const auto outs = [&] {
        const edit::ShapedCircle circle = bench.session.State<edit::ShapedCircle>();
        std::set<i32> found;
        for (const Vector3f& p : bench.View(0).cast.positions)
            if (p.z > 0.9f && p.z < 2.1f)
                found.insert(static_cast<i32>(std::lround(Out(p - circle.center) * 100.0f)));
        return found;
    };
    settings.circleOneAxis = true;
    REQUIRE_FALSE(Circle(bench, settings).Refused());
    CHECK(outs().size() == 2);
    settings.circleOneRadius = true;
    REQUIRE_FALSE(Circle(bench, settings).Refused());
    CHECK(outs().size() == 1);
    const f32 average = bench.session.State<edit::ShapedCircle>().fitted;
    settings.circleFit = edit::CircleFit::Inside;
    REQUIRE_FALSE(Circle(bench, settings).Refused());
    CHECK(bench.session.State<edit::ShapedCircle>().fitted < average);
    settings.circleFit = edit::CircleFit::Outside;
    REQUIRE_FALSE(Circle(bench, settings).Refused());
    CHECK(bench.session.State<edit::ShapedCircle>().fitted > average);
    bench.session.CancelLive();
}

TEST_CASE("A cylinder aimed by hand settles on the model's axes", "[elements][shape][circle]") {
    edit::ShapeTools settings;
    edit::AimCircle(settings, edit::SettledAxis({0.99f, 0.03f, 0.0f}, 0.0f));
    CHECK(settings.circleAxis == edit::CircleAxis::X);
    edit::AimCircle(settings, edit::SettledAxis({0.0f, 0.02f, -3.0f}, 0.0f));
    CHECK(settings.circleAxis == edit::CircleAxis::Z);
    edit::AimCircle(settings, edit::SettledAxis({1.0f, 0.5f, 0.0f}, 0.0f));
    CHECK(settings.circleAxis == edit::CircleAxis::Placed);
    CHECK(settings.circleWay.y == Catch::Approx(1.0f / std::sqrt(5.0f)));
    // In whole steps of 15 degrees.
    const Vector3f stepped = edit::SettledAxis({1.0f, 0.5f, 0.0f}, 15.0f);
    CHECK(std::atan2(stepped.y, stepped.x) == Catch::Approx(30.0f * 3.14159265f / 180.0f));
}

TEST_CASE("Circularize opens at the radius that fits, one circle a loop", "[elements][shape][circle]") {
    Bench bench;
    const edit::ShapeTools settings;
    SECTION("A straight run is no circle, nor a loop a line") {
        bench.session.SetLevel(MeshLevel::Edge);
        std::vector<u32> edges = {bench.EdgeAt(0, {0, 0, 0}, {1, 0, 0}), bench.EdgeAt(0, {1, 0, 0}, {2, 0, 0})};
        bench.session.ElementPicksToChange().Of(0).edges.SetAll(edges);
        CHECK(edit::BeginShape(bench.Scope(), MeshLevel::Edge, edit::LiveTool::Circularize, settings).viewer ==
              edit::ViewerRefusal::NeedsLoop);
        edges = {edges[0], bench.EdgeAt(0, {1, 0, 0}, {1, 1, 0})};
        edges.push_back(bench.EdgeAt(0, {1, 1, 0}, {0, 1, 0}));
        edges.push_back(bench.EdgeAt(0, {0, 1, 0}, {0, 0, 0}));
        bench.session.ElementPicksToChange().Of(0).edges.SetAll(edges);
        CHECK(edit::BeginShape(bench.Scope(), MeshLevel::Edge, edit::LiveTool::Straighten, settings).viewer ==
              edit::ViewerRefusal::NeedsChain);
    }
    SECTION("The outlines of two quads, each about its own middle") {
        const wem::Mesh before = bench.Mesh(1);
        bench.session.SetLevel(MeshLevel::Polygon);
        bench.SelectAllPolygons(1);
        REQUIRE_FALSE(
            edit::BeginShape(bench.Scope(), MeshLevel::Polygon, edit::LiveTool::Circularize, settings).Refused());
        CHECK(bench.session.Live()->amount == Catch::Approx(std::sqrt(0.5f)));
        const edit::ShapedCircle circle = bench.session.State<edit::ShapedCircle>();
        CHECK(circle.center.y == Catch::Approx(0.5f));
        CHECK(std::abs(circle.normal.z) == Catch::Approx(1.0f));
        edit::SetLiveAmount(bench.session, 0.3f);
        REQUIRE(bench.session.ApplyLive());
        bench.Refresh();
        for (const Vector3f& v : bench.View(1).cast.positions) {
            const f32 left = (v - Vector3f{0.5f, 0.5f, 0}).length(), right = (v - Vector3f{1.6f, 0.5f, 0}).length();
            CHECK(std::min(std::abs(left - 0.3f), std::abs(right - 0.3f)) < 1e-5f);
        }
        REQUIRE(bench.session.Undo());
        CHECK(Same(before, bench.Mesh(1)));
    }
}

TEST_CASE("Solidify thickens the open part a polygon is on", "[elements][shape]") {
    Bench bench;
    const wem::Mesh before = bench.Mesh(1);
    bench.session.SetLevel(MeshLevel::Polygon);
    bench.session.ElementPicksToChange().Of(1).polygons.SetAll({0});
    edit::ShapeTools settings;
    settings.solidifySide = GENERATE(edit::SolidifySide::Inward, edit::SolidifySide::Both, edit::SolidifySide::Outward);
    const auto begin = [&] {
        return edit::BeginShape(bench.Scope(), MeshLevel::Polygon, edit::LiveTool::Solidify, settings);
    };
    REQUIRE_FALSE(begin().Refused());
    // A thickness for its size to begin with, in two figures.
    CHECK(bench.session.Live()->amount == Catch::Approx(0.035f));
    edit::SetLiveAmount(bench.session, 0.5f);
    const edit::ThicknessArrow arrow = edit::ThicknessArrowOf(*bench.session.Live(), {0, 0, 0});
    CHECK(arrow.origin == Vector3f{0, 0, 0});
    CHECK(std::abs(arrow.direction.z) == Catch::Approx(1.0f));
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    // One of the two quads: the other keeps its four open edges.
    CHECK(std::count(bench.View(1).cast.edgeBorder.begin(), bench.View(1).cast.edgeBorder.end(), 1) == 4);
    f32 low = 0, high = 0;
    for (const Vector3f& v : bench.View(1).cast.positions) {
        low = std::min(low, v.z);
        high = std::max(high, v.z);
    }
    const f32 outward = settings.solidifySide == edit::SolidifySide::Inward ? 0.0f
                        : settings.solidifySide == edit::SolidifySide::Both ? 0.25f
                                                                            : 0.5f;
    CHECK(high == Catch::Approx(outward));
    CHECK(low == Catch::Approx(outward - 0.5f));
    // Closed now, it has nothing left to thicken.
    REQUIRE_FALSE(bench.session.ElementPicks().Find(1)->polygons.Empty());
    CHECK(begin().viewer == edit::ViewerRefusal::NeedsSheet);
    REQUIRE(bench.session.Undo());
    CHECK(Same(before, bench.Mesh(1)));
}

TEST_CASE("A border chamfer adds strips inside a quad", "[elements][edits][phase2]") {
    Bench bench;
    const u32 plane = static_cast<u32>(bench.session.Document().models[0].meshes.size());
    geom::PrimitiveParams params;
    params.size = {2, 2, 1};
    REQUIRE_FALSE(edit::RunPrimitive(bench.Scope(), edit::PrimitiveKind::Plane, params, Vector3f{0, 0, 0}).Refused());
    bench.Refresh();
    const auto before = bench.Mesh(plane);
    bench.session.SetLevel(MeshLevel::Edge);
    const auto edge = bench.EdgeAt(plane, {-2, -2, 0}, {2, -2, 0});
    REQUIRE(edge != wem::kInvalidIndex);
    bench.session.ElementPicksToChange().Of(plane).edges.SetAll({edge});
    REQUIRE_FALSE(edit::BeginChamfer(bench.Scope(), MeshLevel::Edge, {.segments = 2}).Refused());
    CHECK(edit::SetLiveAmount(bench.session, 100) < 4);
    edit::SetLiveAmount(bench.session, 1);
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    CHECK(bench.Mesh(plane).faceCount() == 3);
    CHECK(bench.EdgeAt(plane, {-2, -2, 0}, {2, -2, 0}) != wem::kInvalidIndex);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(plane), before));
}

TEST_CASE("Curvature follows the continuation of a cylinder rim", "[elements][edits][phase2]") {
    Bench bench;
    const u32 cylinder = static_cast<u32>(bench.session.Document().models[0].meshes.size());
    geom::PrimitiveParams params;
    params.sides = 12;
    REQUIRE_FALSE(edit::RunPrimitive(bench.Scope(), edit::PrimitiveKind::Cylinder, params, Vector3f{0, 0, 0}).Refused());
    bench.Refresh();
    const auto& cast = bench.View(cylinder).cast;
    u32 edge = 0;
    while (edge < cast.edgeBorder.size() &&
           cast.positions[cast.edgeVertex[2 * edge]].z != cast.positions[cast.edgeVertex[2 * edge + 1]].z)
        ++edge;
    REQUIRE(edge < cast.edgeBorder.size());
    bench.session.SetLevel(MeshLevel::Edge);
    bench.session.ElementToolState().loopCurve = 1;
    REQUIRE_FALSE(edit::BeginLoopCut(bench.Scope(), cylinder, edge, {}).Refused());
    const auto& plan = bench.session.Live()->plans.front();
    REQUIRE(plan.motions.size() >= 2);
    for (const auto& motion : plan.motions) {
        const auto p = motion.base;
        CHECK(std::hypot(p.x, p.y) > 0.98f);
        CHECK(std::hypot(p.x, p.y) <= 1.001f);
    }
    bench.session.CancelLive();
}

TEST_CASE("Loop distribution and dissolve on a closed belt", "[elements][edits][phase2]") {
    Bench bench;
    const u32 box = static_cast<u32>(bench.session.Document().models[0].meshes.size());
    geom::PrimitiveParams params;
    params.size = {2, 2, 2};
    REQUIRE_FALSE(edit::RunPrimitive(bench.Scope(), edit::PrimitiveKind::Box, params, Vector3f{0, 0, 0}).Refused());
    bench.Refresh();
    bench.session.SetLevel(MeshLevel::Edge);
    const u32 edge = bench.EdgeAt(box, {-2, -2, -2}, {-2, -2, 2});
    REQUIRE(edge != wem::kInvalidIndex);
    SECTION("Pinch tightens both rows") {
        bench.session.ElementToolState().loopPinch = 1;
        REQUIRE_FALSE(edit::BeginLoopCut(bench.Scope(), box, edge, {.segments = 2}).Refused());
        const auto& plan = bench.session.Live()->plans.front();
        REQUIRE(plan.motions.size() == 8);
        for (const auto& m : plan.motions)
            CHECK(std::abs(m.base.z) == Catch::Approx(0.133333f).margin(1e-5));
        bench.session.CancelLive();
    }
    SECTION("Progressive distribution reverses direction") {
        auto& tools = bench.session.ElementToolState();
        tools.loopBias = 0.7f;
        REQUIRE_FALSE(edit::BeginLoopCut(bench.Scope(), box, edge, {.segments = 3}).Refused());
        auto mean = [&] {
            f32 sum = 0;
            for (const auto& m : bench.session.Live()->plans.front().motions)
                sum += m.base.z;
            return sum;
        };
        const f32 forward = mean();
        CHECK(std::abs(forward) > 1.f);
        tools.loopBias *= -1.f;
        bench.Refresh();
        REQUIRE_FALSE(edit::BeginLoopCut(bench.Scope(), box, edge, {.segments = 3}).Refused());
        CHECK(mean() == Catch::Approx(-forward));
        bench.session.CancelLive();
    }
    SECTION("Strip width uses the first edge angle") {
        auto& tools = bench.session.ElementToolState();
        tools.chamferWidth = true;
        tools.chamferSegments = 3;
        tools.chamferProfile = 0.75f;
        bench.session.ElementPicksToChange().Of(box).edges.SetAll({edge});
        REQUIRE_FALSE(edit::BeginChamfer(bench.Scope(), MeshLevel::Edge,
                                         edit::ChamferParamsOf(tools, MeshLevel::Edge)).Refused());
        edit::SetLiveAmount(bench.session, 1.f);
        REQUIRE(bench.session.ApplyLive());
        bench.Refresh();
        const f32 inset = -2.f + std::sqrt(0.5f);
        bool found = false;
        for (auto v : bench.View(box).cast.positions)
            found |= (v - Vector3f{inset, -2, -2}).length() < 1e-5f;
        CHECK(found);
    }
    SECTION("Dissolve the new loop and remove its redundant vertices") {
        REQUIRE_FALSE(edit::BeginLoopCut(bench.Scope(), box, edge, {}).Refused());
        REQUIRE(bench.session.ApplyLive());
        bench.Refresh();
        REQUIRE_FALSE(edit::RunDissolveLoop(bench.Scope()).Refused());
        CHECK(bench.Mesh(box).faceCount() == 6);
        CHECK(bench.Mesh(box).vertexCount() == 8);
    }
}

TEST_CASE("Loop Segment follows the selected belt of a box", "[elements][edits]") {
    Bench bench;
    geom::PrimitiveParams params;
    params.size = {2, 2, 2};
    REQUIRE_FALSE(edit::RunPrimitive(bench.Scope(), edit::PrimitiveKind::Box, params, Vector3f{0, 0, 0}).Refused());
    bench.Refresh();
    bench.session.SetLevel(MeshLevel::Polygon);
    const u32 box = static_cast<u32>(bench.session.Document().models[0].meshes.size()) - 1;
    const wem::Mesh before = bench.Mesh(box);
    const auto& view = bench.View(box);
    const auto& topology = view.View(bench.session.Document().models[0], box).topology();
    std::vector<u32> belt;
    for (u32 f = 0; f < topology.faceCount(); ++f) {
        bool top = false, bottom = false;
        for (const auto v : topology.fv(geom::FaceId(f))) {
            top |= view.cast.positions[v.value()].z > 0;
            bottom |= view.cast.positions[v.value()].z < 0;
        }
        if (top && bottom)
            belt.push_back(f);
    }
    REQUIRE(belt.size() == 4);
    const auto h = *topology.fh(geom::FaceId(belt.front())).begin();
    const u32 neighbour = topology.face(geom::Topology::opposite(h)).value();
    bench.SelectAllPolygons(box);
    CHECK(edit::RunConnect(bench.Scope(), MeshLevel::Polygon, {}).Refused());
    CHECK_FALSE(bench.session.HasLive());
    CHECK(Same(bench.Mesh(box), before));
    // An open pair cuts just the two neighbouring faces.
    bench.session.ElementPicksToChange().Of(box).polygons.SetAll({belt.front(), neighbour});
    REQUIRE_FALSE(edit::RunConnect(bench.Scope(), MeshLevel::Polygon, {}).Refused());
    CHECK(bench.Mesh(box).faceCount() == 8);
    bench.session.CancelLive();
    CHECK(Same(bench.Mesh(box), before));
    bench.Refresh();
    bench.session.ElementPicksToChange().Of(box).polygons.SetAll(belt);
    REQUIRE_FALSE(edit::RunConnect(bench.Scope(), MeshLevel::Polygon, {}).Refused());
    CHECK(bench.Mesh(box).faceCount() == 10);
    bench.Refresh();
    REQUIRE_FALSE(edit::RunConnect(bench.Scope(), MeshLevel::Polygon, {.segments = 2}).Refused());
    CHECK(bench.Mesh(box).faceCount() == 14);
    CHECK(bench.Mesh(box).vertexCount() == 16);
    REQUIRE(bench.session.ApplyLive());
    CHECK(bench.session.ElementPicks().Find(box)->polygons.Items().size() == 12);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(box), before));
}

TEST_CASE("A loop cut runs every face of its ring whichever way its edges run", "[elements][edits]") {
    // An edge's own direction is whichever halfedge came first, and round a
    // box's ring they disagree: a second loop used to be joined across the
    // first, and the slide moved some edges of the loop one way and the rest
    // the other.
    wem::geom::PrimitiveParams params;
    params.size = {2.0f, 2.0f, 2.0f};
    const auto boxed = [&](Bench& bench) {
        REQUIRE_FALSE(edit::RunPrimitive(bench.Scope(), edit::PrimitiveKind::Box, params, Vector3f{0, 0, 0}).Refused());
        bench.Refresh();
        return static_cast<u32>(bench.session.Document().models[0].meshes.size()) - 1;
    };
    for (u32 e = 0; e < 12; ++e) {
        CAPTURE(e);
        // Two loops at once, and two loops re-planned from one: every face of
        // the ring of four is cut in three.
        for (const bool replanned : {false, true}) {
            Bench bench;
            const u32 box = boxed(bench);
            wem::geom::ConnectParams loops;
            loops.segments = replanned ? 1 : 2;
            REQUIRE_FALSE(edit::BeginLoopCut(bench.Scope(), box, e, loops).Refused());
            if (replanned) {
                bench.Refresh();
                loops.segments = 2;
                REQUIRE_FALSE(edit::BeginLoopCut(bench.Scope(), box, e, loops).Refused());
            }
            REQUIRE(bench.session.ApplyLive());
            CHECK(bench.Mesh(box).faceCount() == 14u);
        }
    }
    // One loop round the uprights, slid: it stays level.
    Bench bench;
    const u32 box = boxed(bench);
    const u32 upright = bench.EdgeAt(box, {-2, -2, -2}, {-2, -2, 2});
    REQUIRE(upright != wem::kInvalidIndex);
    REQUIRE_FALSE(edit::BeginLoopCut(bench.Scope(), box, upright, wem::geom::ConnectParams{}).Refused());
    edit::SetLiveAmount(bench.session, 0.5f);
    REQUIRE(bench.session.ApplyLive());
    const auto at =
        bench.Mesh(box).attributes.get<const Vector3f>(geom::names::kPosition, wem::geom::Domain::Vertex);
    std::vector<f32> heights;
    for (const Vector3f& place : at)
        if (std::abs(place.z) < 1.9f)
            heights.push_back(place.z);
    REQUIRE(heights.size() == 4);
    for (const f32 z : heights)
        CHECK(z == Catch::Approx(heights.front()));
    CHECK(std::abs(heights.front()) > 0.1f); // it did slide
}

TEST_CASE("A cut carries on from where its last segment ended", "[elements][edits]") {
    // A click on an edge is split into a vertex, and the cut renumbers the
    // mesh: the next segment starts from the vertex the last one reports, not
    // from an edge that no longer exists.
    Bench bench;
    wem::geom::PrimitiveParams params;
    params.size = {2.0f, 2.0f, 1.0f};
    params.segments = 2;
    REQUIRE_FALSE(edit::RunPrimitive(bench.Scope(), edit::PrimitiveKind::Plane, params, Vector3f{0, 0, 0}).Refused());
    bench.Refresh();
    const u32 plane = static_cast<u32>(bench.session.Document().models[0].meshes.size()) - 1;
    const u32 faces = bench.Mesh(plane).faceCount();
    REQUIRE_FALSE(edit::BeginCut(bench.Scope(), plane).Refused());
    bench.Refresh();
    // Along y = -1 seen from above: the plane holding the view ray and the line.
    const Vector3f normal{0.0f, -1.0f, 0.0f};
    const auto onEdge = [&](Vector3f a, Vector3f b) {
        wem::geom::CutPoint point;
        point.edge = bench.EdgeAt(plane, a, b);
        REQUIRE(point.edge != wem::kInvalidIndex);
        return point;
    };
    const auto positionOf = [&](u32 v) {
        return bench.Mesh(plane).attributes.get<const Vector3f>(geom::names::kPosition, wem::geom::Domain::Vertex)[v];
    };
    u32 end = wem::kInvalidIndex;

    const edit::CutStep first{
        onEdge({-2, -2, 0}, {-2, 0, 0}), onEdge({0, -2, 0}, {0, 0, 0}), {-2, -1, 0}, normal};
    REQUIRE_FALSE(
        edit::RunCutSegment(bench.Scope(), plane, first.from, first.to, normal, &end).Refused());
    bench.Refresh();
    REQUIRE(end != wem::kInvalidIndex);
    CHECK(positionOf(end) == Vector3f{0, -1, 0});
    wem::geom::CutPoint from;
    from.vertex = end;
    REQUIRE_FALSE(
        edit::RunCutSegment(bench.Scope(), plane, from, onEdge({2, -2, 0}, {2, 0, 0}), normal, &end).Refused());
    bench.Refresh();
    CHECK(positionOf(end) == Vector3f{2, -1, 0});
    REQUIRE_FALSE(edit::ReplayCut(bench.session, plane, {&first, 1}).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(plane).faceCount() == faces + 1);
    CHECK(positionOf(from.vertex) == Vector3f{0, -1, 0});
    REQUIRE_FALSE(edit::ReplayCut(bench.session, plane, {}).Refused());
    CHECK(bench.Mesh(plane).faceCount() == faces);
    REQUIRE_FALSE(edit::ReplayCut(bench.session, plane, {&first, 1}).Refused());
    bench.Refresh();
    REQUIRE_FALSE(
        edit::RunCutSegment(bench.Scope(), plane, from, onEdge({2, -2, 0}, {2, 0, 0}), normal, &end)
            .Refused());
    REQUIRE(bench.session.ApplyLive());
    CHECK(bench.Mesh(plane).faceCount() == faces + 2); // both lower cells cut in two
}

TEST_CASE("A primitive is a mesh of its own, born finished", "[elements][edits]") {
    Bench bench;
    const usize meshes = bench.session.Document().models[0].meshes.size();
    wem::geom::PrimitiveParams params;
    params.size = {2.0f, 2.0f, 2.0f};
    REQUIRE_FALSE(
        edit::RunPrimitive(bench.Scope(), edit::PrimitiveKind::Box, params, Vector3f{5, 0, 0}).Refused());
    bench.Refresh();
    REQUIRE(bench.session.Document().models[0].meshes.size() == meshes + 1);
    const wem::Mesh& made = bench.Mesh(static_cast<u32>(meshes));
    CHECK(made.faceCount() == 6u);
    CHECK(geom::IsModelled(made));
    CHECK(bench.session.JournalSize() == 1);
    // It stands where it was put, not at the origin.
    const auto at = made.attributes.get<const Vector3f>(geom::names::kPosition, wem::geom::Domain::Vertex);
    for (const Vector3f& place : at)
        CHECK(place.x >= 3.0f);
    REQUIRE(bench.session.Undo());
    CHECK(bench.session.Document().models[0].meshes.size() == meshes);
}

TEST_CASE("Every primitive kind builds, and sides and segments are what cut it",
          "[elements][edits]") {
    // The panel's Create tab writes exactly these three fields and presses one
    // of five buttons (§3.16), so this is what those controls reach.
    const auto build = [](edit::PrimitiveKind kind, f32 size, u32 sides, u32 segments) {
        Bench bench;
        wem::geom::PrimitiveParams params;
        params.size = {size, size, size};
        params.sides = sides;
        params.segments = segments;
        const usize meshes = bench.session.Document().models[0].meshes.size();
        REQUIRE_FALSE(edit::RunPrimitive(bench.Scope(), kind, params, Vector3f{0, 0, 0}).Refused());
        bench.Refresh();
        REQUIRE(bench.session.Document().models[0].meshes.size() == meshes + 1);
        const wem::Mesh& made = bench.Mesh(static_cast<u32>(meshes));
        CHECK(made.faceCount() > 0u);
        CHECK(geom::IsModelled(made));
        return std::pair<u32, u32>{made.faceCount(), made.vertexCount()};
    };

    // All five, at the panel's own defaults.
    for (const edit::PrimitiveKind kind :
         {edit::PrimitiveKind::Box, edit::PrimitiveKind::Plane, edit::PrimitiveKind::Cylinder,
          edit::PrimitiveKind::Cone, edit::PrimitiveKind::Sphere})
        build(kind, 10.0f, 12, 1);

    // Sides round a cylinder, a cone and a sphere; the tip says a box and a
    // plane ignore it, so check that the tip is telling the truth.
    CHECK(build(edit::PrimitiveKind::Cylinder, 10.0f, 16, 1).first >
          build(edit::PrimitiveKind::Cylinder, 10.0f, 6, 1).first);
    CHECK(build(edit::PrimitiveKind::Cone, 10.0f, 16, 1).first >
          build(edit::PrimitiveKind::Cone, 10.0f, 6, 1).first);
    CHECK(build(edit::PrimitiveKind::Sphere, 10.0f, 16, 2).first >
          build(edit::PrimitiveKind::Sphere, 10.0f, 6, 2).first);
    CHECK(build(edit::PrimitiveKind::Box, 10.0f, 16, 1) == build(edit::PrimitiveKind::Box, 10.0f, 6, 1));
    CHECK(build(edit::PrimitiveKind::Plane, 10.0f, 16, 1) == build(edit::PrimitiveKind::Plane, 10.0f, 6, 1));

    // Segments cut a plane's grid and a sphere's bands, and nothing else. A
    // sphere has at least half its sides in bands, so 12 sides start at 6.
    CHECK(build(edit::PrimitiveKind::Plane, 10.0f, 12, 4).first ==
          16u * build(edit::PrimitiveKind::Plane, 10.0f, 12, 1).first);
    CHECK(build(edit::PrimitiveKind::Sphere, 10.0f, 12, 8).first >
          build(edit::PrimitiveKind::Sphere, 10.0f, 12, 1).first);
    CHECK(build(edit::PrimitiveKind::Sphere, 10.0f, 12, 4).first >=
          build(edit::PrimitiveKind::Sphere, 10.0f, 12, 1).first);
    CHECK(build(edit::PrimitiveKind::Box, 10.0f, 12, 4) == build(edit::PrimitiveKind::Box, 10.0f, 12, 1));
    CHECK(build(edit::PrimitiveKind::Cylinder, 10.0f, 12, 4) ==
          build(edit::PrimitiveKind::Cylinder, 10.0f, 12, 1));
    CHECK(build(edit::PrimitiveKind::Cone, 10.0f, 12, 4) == build(edit::PrimitiveKind::Cone, 10.0f, 12, 1));

    // Size moves points; it does not cut. Doubling it changes no count.
    CHECK(build(edit::PrimitiveKind::Box, 20.0f, 12, 1) == build(edit::PrimitiveKind::Box, 10.0f, 12, 1));
}

TEST_CASE("Symmetrize and Make Planar run as one entry each", "[elements][edits]") {
    Bench bench;
    // The fixture's grid sits at y 0..2, so symmetrising across Y from the +
    // side keeps all of it and mirrors it below.
    bench.session.SetLevel(MeshLevel::Polygon);
    bench.SelectAllPolygons(0);
    const u32 faces = bench.Mesh(0).faceCount();
    REQUIRE_FALSE(edit::RunSymmetrize(bench.Scope(), MeshLevel::Polygon, edit::SymmetryAbout(1, true)).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == faces * 2);
    CHECK(bench.session.JournalSize() == 1);
    const auto at = bench.Mesh(0).attributes.get<const Vector3f>(geom::names::kPosition,
                                                                 wem::geom::Domain::Vertex);
    f32 lowest = 1e9f;
    for (const Vector3f& place : at)
        lowest = std::min(lowest, place.y);
    CHECK(lowest < 0.0f); // the mirrored half is below the plane
    REQUIRE(bench.session.Undo());

    // A flat grid is already on its own plane, so the tool says there is
    // nothing to do rather than journalling an empty entry.
    bench.Refresh();
    bench.SelectPoints(0, {{0, 0}, {1, 0}, {1, 1}, {0, 1}});
    CHECK(edit::RunMakePlanar(bench.Scope(), MeshLevel::Vertex, {.rule = {.facing = 2}}).viewer ==
          edit::ViewerRefusal::AlreadyFlat);
    // Dent it, and Make Planar takes the four back onto one plane.
    bench.SelectPoints(0, {{1, 1}});
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, Vector3f{0, 0, 0.5f}).Refused());
    bench.Refresh();
    bench.SelectAll(0, MeshLevel::Vertex);
    REQUIRE_FALSE(edit::RunMakePlanar(bench.Scope(), MeshLevel::Vertex, {.rule = {.facing = 2}}).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 2);
    // The dent is gone: every point is back on the grid s own plane.
    for (const Vector3f& place : bench.Mesh(0).attributes.get<const Vector3f>(
             geom::names::kPosition, wem::geom::Domain::Vertex))
        CHECK(std::abs(place.z) < 0.06f);
}

TEST_CASE("Make Planar's plane faces and stands where the caddy says", "[elements][edits]") {
    // The grid with (1, 1) lifted half a unit: twelve points, one off the rest.
    Bench bench;
    bench.SelectPoints(0, {{1, 1}});
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, Vector3f{0, 0, 0.5f}).Refused());
    bench.SelectAll(0, MeshLevel::Vertex);
    const auto heights = [&] {
        bench.Refresh();
        std::vector<f32> z;
        for (const Vector3f& place : bench.View(0).cast.positions)
            z.push_back(place.z);
        std::sort(z.begin(), z.end());
        return z;
    };
    const auto flatten = [&](edit::PlanarRun run) {
        REQUIRE_FALSE(edit::RunMakePlanar(bench.Scope(), MeshLevel::Vertex, run).Refused());
        const std::vector<f32> z = heights();
        REQUIRE(bench.session.Undo());
        bench.Refresh();
        bench.SelectAll(0, MeshLevel::Vertex);
        return z;
    };
    // Square to Z through the lowest point, the highest, and the origin.
    std::vector<f32> z = flatten({.rule = {.facing = 2, .through = 1}});
    CHECK(z.front() == Catch::Approx(0.0f).margin(1e-5));
    CHECK(z.back() == Catch::Approx(0.0f).margin(1e-5));
    z = flatten({.rule = {.facing = 2, .through = 2}});
    CHECK(z.front() == Catch::Approx(0.5f).margin(1e-5));
    CHECK(z.back() == Catch::Approx(0.5f).margin(1e-5));
    z = flatten({.rule = {.facing = 2, .through = 3}});
    CHECK(z.back() == Catch::Approx(0.0f).margin(1e-5));
    // Half the strength goes half the way: the lifted point halfway down to
    // the centre's height, the rest halfway up to it.
    const f32 centre = 0.5f / 12.0f;
    z = flatten({.rule = {.facing = 2}, .strength = 0.5f});
    CHECK(z.back() == Catch::Approx((0.5f + centre) * 0.5f).margin(1e-5));
    CHECK(z.front() == Catch::Approx(centre * 0.5f).margin(1e-5));
    // The rule's plane is the one drawn: the faces' mean normal is the grid's
    // up, and through the highest point it stands above the centre.
    const edit::SelectionFrame normal =
        edit::PlanarStart(bench.Scope(), MeshLevel::Vertex, {.facing = 4, .through = 2});
    REQUIRE(normal.any);
    CHECK(normal.axis[2].z > 0.9f);
    CHECK(normal.origin.z > centre);
    // Facing the view: square to where the eye looks, toward it.
    const edit::SelectionFrame view =
        edit::PlanarStart(bench.Scope(), MeshLevel::Vertex, {.facing = 5, .view = Vector3f{0, -2, 0}});
    REQUIRE(view.any);
    CHECK(view.axis[2].y == Catch::Approx(1.0f));
    // Two points make no fitted plane, and say so with nothing written.
    bench.SelectPoints(0, {{0, 0}, {1, 0}});
    const usize entries = bench.session.JournalSize();
    CHECK(edit::RunMakePlanar(bench.Scope(), MeshLevel::Vertex, {.rule = {.facing = 3}}).viewer ==
          edit::ViewerRefusal::NoPlane);
    CHECK(bench.session.JournalSize() == entries);
}

TEST_CASE("Make Planar's Each part puts every part on its own plane", "[elements][edits]") {
    // Mesh B's two quads, the right one a unit higher; the left one with a
    // corner lifted a fifth.
    Bench bench;
    const f32 far = 1.1f + 1.0f;
    bench.SelectPoints(1, {{1.1f, 0}, {far, 0}, {far, 1}, {1.1f, 1}});
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, Vector3f{0, 0, 1}).Refused());
    bench.SelectPoints(1, {{1, 1}});
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, Vector3f{0, 0, 0.2f}).Refused());
    bench.SelectAll(1, MeshLevel::Vertex);
    const auto at = [&](f32 x, f32 y) {
        for (const Vector3f& place : bench.View(1).cast.positions)
            if (place.x == x && place.y == y)
                return place.z;
        return -1e9f;
    };
    // One plane: both quads meet it, a little over half a unit up.
    REQUIRE_FALSE(edit::RunMakePlanar(bench.Scope(), MeshLevel::Vertex, {.rule = {.facing = 2}}).Refused());
    bench.Refresh();
    CHECK(at(0, 0) == Catch::Approx(0.525f).margin(1e-5));
    CHECK(at(far, 1) == Catch::Approx(0.525f).margin(1e-5));
    REQUIRE(bench.session.Undo());
    bench.Refresh();
    bench.SelectAll(1, MeshLevel::Vertex);
    // Each part: the left quad onto its own centre's height, and the right
    // one, flat already, where it was.
    REQUIRE_FALSE(
        edit::RunMakePlanar(bench.Scope(), MeshLevel::Vertex, {.rule = {.facing = 2}, .eachPart = true}).Refused());
    bench.Refresh();
    CHECK(at(0, 0) == Catch::Approx(0.05f).margin(1e-5));
    CHECK(at(1, 1) == Catch::Approx(0.05f).margin(1e-5));
    CHECK(at(far, 1) == Catch::Approx(1.0f).margin(1e-5));
    CHECK(bench.session.JournalSize() == 3);
}

TEST_CASE("Chamfer at the Vertex level cuts each vertex off, or leaves a hole", "[elements][edits]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    bench.SelectPoints(0, {{1, 1}});
    CHECK(edit::BeginChamfer(bench.Scope(), MeshLevel::Polygon).Refused());
    REQUIRE_FALSE(edit::BeginChamfer(bench.Scope(), MeshLevel::Vertex).Refused());
    bench.Refresh();
    // (1, 1) has six edges in the file's triangles: six points, and a hexagon
    // where the vertex was.
    CHECK(bench.Mesh(0).faceCount() == file.faceCount() + 1);
    const auto [low, high] = edit::LiveAmountRange(bench.session);
    CHECK(high > 0.0f);
    edit::SetLiveAmount(bench.session, 0.2f);
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 1);
    CHECK(bench.PointAt(0, 1, 1) == wem::kInvalidIndex);
    CHECK(bench.PointAt(0, 1.2f, 1) != wem::kInvalidIndex);
    // The new points are what is selected now.
    CHECK(bench.session.ElementPicks().CountAt(MeshLevel::Vertex).first == 6u);
    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));

    // Open: the same six points round a hole.
    bench.Refresh();
    bench.SelectPoints(0, {{1, 1}});
    wem::geom::ChamferParams open;
    open.open = true;
    REQUIRE_FALSE(edit::BeginChamfer(bench.Scope(), MeshLevel::Vertex, open).Refused());
    edit::SetLiveAmount(bench.session, 0.2f);
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == file.faceCount());
    u32 border = 0;
    for (const u8 edge : bench.View(0).cast.edgeBorder)
        border += edge != 0;
    CHECK(border == 10u + 6u); // the grid's rim and the hole
}

TEST_CASE("The rebuild request moves with every command that rebuilds", "[elements][edits]") {
    Bench bench;
    bench.SelectPoints(0, {{0, 0}});
    u32 request = bench.session.RebuildSerial();
    const auto moved = [&] {
        const bool changed = bench.session.RebuildSerial() != request;
        request = bench.session.RebuildSerial();
        return changed;
    };
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    CHECK(moved()); // a first edit's prepare
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0, 0, 1}), std::nullopt, true);
    CHECK_FALSE(moved()); // a live write
    edit::EndMove(bench.Scope(), drag, false);
    CHECK(moved()); // the move's `ended`
    bench.Refresh();
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    CHECK_FALSE(moved()); // a modelled mesh's `began` rebuilds nothing
    REQUIRE(bench.session.CancelLive());
    CHECK(moved()); // a cancel
    REQUIRE(bench.session.Undo());
    CHECK(moved()); // an undo of a geometry edit
    CHECK(bench.session.SteppedReshapes() == std::vector<u32>{0});
    REQUIRE(bench.session.Redo());
    CHECK(moved());
    // A geometry entry sends no live skin: the rebuild carries it (plan C51).
    edit::MeshGeometryEdit entry;
    entry.changes.push_back({0, bench.session.CaptureMesh(0), bench.session.CaptureMesh(0)});
    CHECK(edit::SkinMeshesOf(edit::EditStep(entry)).empty());
    CHECK(edit::ReshapesMeshes(edit::EditStep(entry)) == std::vector<u32>{0});
}

TEST_CASE("A view the document no longer prepares to is refused and nothing is written",
          "[elements][edits]") {
    Bench bench;
    bench.SelectPoints(0, {{0, 0}});
    // A write no counter saw: the view's key stands, the document moved.
    wem::Mesh& mesh = bench.Mesh(0);
    mesh.attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex)[0].z = 5.0f;
    const wem::Mesh written = mesh;
    edit::MoveDrag drag;
    const edit::ToolRefusal refusal =
        edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex);
    CHECK(refusal.viewer == edit::ViewerRefusal::MeshChanged);
    CHECK(std::string(edit::RefusalKey(refusal)) == "edit.mesh.refused.mesh_changed");
    CHECK_FALSE(bench.session.HasLive());
    CHECK(Same(bench.Mesh(0), written));
}

TEST_CASE("The live spans are what the export writes vertex for vertex", "[elements][edits]") {
    Bench bench;
    bench.SelectPoints(0, {{1, 1}});
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0, 0.5f}).Refused());
    const wem::Document& document = bench.session.Document();
    const std::vector<wem::DrawnElements> drawn =
        wem::MdxGeosetElements(document, 0, wem::ProfileId::Wc3Classic);
    const wem::MdxConverter converter;
    wem::Result<mdx::Model> exported = converter.toMdx(document, wem::ProfileId::Wc3Classic, 800);
    REQUIRE(exported.ok());
    REQUIRE(drawn.size() == exported.value->geosets.size());
    const edit::LiveSpans spans = edit::FillLiveSpans(document.models[0].meshes[0], drawn[0]);
    const mdx::Geoset& geoset = exported.value->geosets[0];
    REQUIRE(spans.positions.size() == geoset.vertexPositions.size());
    for (usize v = 0; v < spans.positions.size(); ++v) {
        CHECK(spans.positions[v] == geoset.vertexPositions[v]);
        CHECK(spans.normals[v] == geoset.vertexNormals[v]);
        CHECK(spans.uvs[v] == geoset.textureCoordinateSets[0][v]);
    }
}

TEST_CASE("The live spans carry the tangents the export writes on the HD footman", "[elements][edits][corpus]") {
    // v800 writes no tangents, so they are held against a Reforged file: the
    // HD footman, its body prepared as a first edit prepares it.
    std::ifstream file("C:/Projects/WhiteoutLib/Corpus/MDL/war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx",
                       std::ios::binary);
    if (!file) {
        WARN("no HD footman");
        return;
    }
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    REQUIRE(imported.ok());
    wem::Document& document = *imported.value;
    wem::Mesh& body = document.models[0].meshes[0];
    geom::PrepareForModelling(body);
    wem::Result<mdx::Model> exported = converter.toMdx(document, wem::ProfileId::Wc3Reforged, 1800);
    REQUIRE(exported.ok());
    const std::vector<wem::DrawnElements> drawn = wem::MdxGeosetElements(document, 0, wem::ProfileId::Wc3Reforged);
    REQUIRE_FALSE(drawn.empty());
    const edit::LiveSpans spans = edit::FillLiveSpans(body, drawn[0]);
    const mdx::Geoset& geoset = exported.value->geosets[0];
    REQUIRE(spans.positions.size() == geoset.vertexPositions.size());
    REQUIRE(geoset.tangents.size() == spans.tangents.size());
    usize differ = 0;
    for (usize v = 0; v < spans.positions.size(); ++v) {
        differ += spans.positions[v] == geoset.vertexPositions[v] ? 0 : 1;
        differ += spans.normals[v] == geoset.vertexNormals[v] ? 0 : 1;
        differ += spans.tangents[v] == geoset.tangents[v] ? 0 : 1;
        differ += spans.uvs[v] == geoset.textureCoordinateSets[0][v] ? 0 : 1;
    }
    CHECK(differ == 0);
}

// ---- The Mesh level's own pointer (EDIT_MODE_MODELLING_UX_DESIGN.md §7.5) ----
//
// Up there the selection is MESHES, not elements, and the two things the
// pointer does act on whole ones: the gizmo moves every vertex, and Duplicate
// copies the mesh. Every other command at that level is the panel's.

TEST_CASE("the Mesh level moves whole meshes, and undoes to the byte", "[elements][edits][meshlevel]") {
    Bench bench;
    const wem::Mesh before = bench.Mesh(0);
    const wem::Mesh untouched = bench.Mesh(1);
    // No element is selected anywhere: the Mesh level's selection is its own.
    bench.session.MeshPicks().SetAll({0});

    const edit::SelectionFrame frame = edit::FrameOfSelection(bench.Scope(), MeshLevel::Mesh, false);
    REQUIRE(frame.any);

    edit::MoveDrag drag;
    REQUIRE_FALSE(
        edit::BeginMove(bench.Scope(), MeshLevel::Mesh, drag, wem::kInvalidIndex, wem::kInvalidIndex).Refused());
    // The first edit writes the view, as it does at any level: welded, modelled
    // and in the view's numbering. What the move did is measured from there.
    const wem::Mesh started = bench.Mesh(0);
    REQUIRE(drag.parts.size() == 1);
    CHECK(drag.parts.front().vertices.size() == started.vertexCount()); // every one of them
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0, 0, 4}), std::nullopt, true);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    REQUIRE(bench.session.JournalSize() == 1);
    // EVERY vertex went, and only that mesh's.
    const wem::Mesh& moved = bench.Mesh(0);
    REQUIRE(moved.vertexCount() == started.vertexCount());
    for (u32 v = 0; v < moved.vertexCount(); ++v)
        CHECK(PositionOf(moved, v) == PositionOf(started, v) + Vector3f{0, 0, 4});
    CHECK(Same(bench.Mesh(1), untouched));

    REQUIRE(bench.session.Undo());
    bench.Refresh();
    CHECK(Same(bench.Mesh(0), before));
}

TEST_CASE("the Mesh level moves only the meshes selected THERE", "[elements][edits][meshlevel]") {
    Bench bench;
    const wem::Mesh was = bench.Mesh(0);
    // An element selection left over from a level does not decide this: the
    // mesh selection does, and it names the other mesh.
    bench.SelectPoints(0, {{0, 0}, {1, 0}});
    bench.session.MeshPicks().SetAll({1});
    REQUIRE_FALSE(bench.Move(MeshLevel::Mesh, {1, 0, 0}).Refused());
    CHECK(Same(bench.Mesh(0), was));

    // And with nothing selected up there, there is nothing to move.
    bench.session.MeshPicks().Clear();
    edit::MoveDrag drag;
    CHECK(edit::BeginMove(bench.Scope(), MeshLevel::Mesh, drag, wem::kInvalidIndex, wem::kInvalidIndex)
              .Refused());
    CHECK_FALSE(edit::FrameOfSelection(bench.Scope(), MeshLevel::Mesh, false).any);
}

TEST_CASE("Duplicate at the Mesh level copies the mesh whole", "[elements][edits][meshlevel]") {
    Bench bench;
    const u32 count = static_cast<u32>(bench.session.Document().models[0].meshes.size());
    const wem::Mesh source = bench.Mesh(0);
    bench.session.MeshPicks().SetAll({0});

    REQUIRE_FALSE(edit::RunDuplicate(bench.Scope(), MeshLevel::Mesh).Refused());
    bench.Refresh();
    REQUIRE(bench.session.Document().models[0].meshes.size() == count + 1);
    // A copy is a copy, down to its material and its skin.
    CHECK(Same(bench.Mesh(count), source));
    CHECK(Same(bench.Mesh(0), source));
    // And what is selected is what was just made, not what it was made from.
    CHECK(bench.session.MeshPicks().Items() == std::vector<u32>{count});

    REQUIRE(bench.session.Undo());
    bench.Refresh();
    CHECK(bench.session.Document().models[0].meshes.size() == count);

    // With nothing selected there is nothing to copy.
    bench.session.MeshPicks().Clear();
    CHECK(edit::RunDuplicate(bench.Scope(), MeshLevel::Mesh).Refused());
}

TEST_CASE("a new mesh wears no material and binds to a bone", "[elements][edits][meshlevel]") {
    Bench bench;
    wem::Model& model = bench.session.Document().models[0];
    const u32 count = static_cast<u32>(model.meshes.size());
    // The first bone of the fixture, which is the one the Skin workspace opens
    // on and the one a new mesh is bound to.
    u32 root = wem::kInvalidIndex;
    for (u32 n = 0; n < model.nodes.nodes.size() && root == wem::kInvalidIndex; ++n)
        if (model.nodes.nodes[n].kind == wem::NodeKind::Bone)
            root = n;
    REQUIRE(root != wem::kInvalidIndex);

    wem::geom::PrimitiveParams params;
    params.size = {2.0f, 2.0f, 2.0f};
    REQUIRE_FALSE(
        edit::RunPrimitive(bench.Scope(), edit::PrimitiveKind::Box, params, Vector3f{0, 0, 0}).Refused());
    bench.Refresh();
    REQUIRE(model.meshes.size() == count + 1);
    const wem::Mesh& made = model.meshes[count];

    // No material: `kInvalidIndex`, which is a state and not a hole, and which
    // `toMdx` draws as a blank SD material.
    REQUIRE(made.sections.size() == 1);
    CHECK(made.sections.front().materialSlot == wem::kInvalidIndex);
    CHECK_FALSE(wem::Validate(bench.session.Document(), wem::ValidateLevel::Profile).hasErrors());

    // And every vertex names a bone: a geoset bound to nothing has no palette
    // to write and would stand still while the model moved.
    REQUIRE(made.vertexCount() != 0);
    for (u32 v = 0; v < made.vertexCount(); ++v) {
        const std::span<const geom::Influence> on = made.skin.forVertex(v);
        REQUIRE(on.size() == 1);
        CHECK(on.front().bone == root);
        CHECK(on.front().weight == 1.0f);
    }

    REQUIRE(bench.session.Undo());
    bench.Refresh();
    CHECK(model.meshes.size() == count);
}

// ---- The Control Gizmo, Mirror and the Parent space ----------------------------

namespace {

/// The bone @p v of @p mesh hangs from: its heaviest influence, or its rigid
/// section's node.
u32 BoneOf(const wem::Mesh& mesh, u32 v) {
    if (!mesh.skin.empty() && v < mesh.skin.vertexCount() && !mesh.skin.forVertex(v).empty())
        return mesh.skin.forVertex(v).front().bone;
    for (const wem::MeshSection& section : mesh.sections)
        if (section.rigidNode)
            return *section.rigidNode;
    return wem::kInvalidIndex;
}

/// Every face's Newell normal, unit.
std::vector<Vector3f> FaceNormals(const wem::Mesh& mesh) {
    std::vector<Vector3f> out;
    const geom::FaceSet& faces = mesh.faceSet();
    const std::span<const Vector3f> at =
        mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    u32 corner = 0;
    for (const u32 valence : faces.faceValence) {
        Vector3f n{0, 0, 0};
        for (u32 i = 0; i < valence; ++i) {
            const Vector3f& a = at[faces.cornerVertex[corner + i]];
            const Vector3f& b = at[faces.cornerVertex[corner + (i + 1) % valence]];
            n = n + Vector3f{(a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y)};
        }
        out.push_back(n.length() > 0.0f ? n.normalized() : n);
        corner += valence;
    }
    return out;
}

constexpr Vector3f kWorld[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
constexpr u32 kFour[3] = {3, 3, 3};

} // namespace

TEST_CASE("A lattice at rest is its points, and moving all of it moves all of them", "[elements][lattice]") {
    const std::vector<Vector3f> points = {{0, 0, 0}, {2, 1, 0.5f}, {-1, 3, 1}, {0.25f, 0.5f, -2}, {1, 1, 1}};
    const u32 counts[3] = {4, 3, 5};
    geom::Lattice lattice = geom::FitLattice(points, kWorld, counts);
    REQUIRE(lattice.count() == 60);
    std::vector<Vector3f> stu;
    for (const Vector3f& p : points) {
        stu.push_back(geom::LatticeCoordinates(lattice, p));
        for (u32 a = 0; a < 3; ++a) {
            CHECK(stu.back().data[a] >= -1e-6f);
            CHECK(stu.back().data[a] <= 1.0f + 1e-6f);
        }
    }
    // At rest the points come back bit for bit: the displacement form adds
    // nothing at all, which is what lets a cancelled drag leave no trace.
    std::vector<Vector3f> out(points.size());
    geom::DeformByLattice(lattice, points, stu, out);
    for (usize i = 0; i < points.size(); ++i)
        CHECK(out[i] == points[i]);
    // The Bernstein weights sum to one, so every point follows a lattice moved
    // whole; and one corner pulled pulls the point at that corner all the way.
    for (Vector3f& control : lattice.controls)
        control = control + Vector3f{1, -2, 3};
    geom::DeformByLattice(lattice, points, stu, out);
    for (usize i = 0; i < points.size(); ++i) {
        CHECK(out[i].x == Catch::Approx(points[i].x + 1).margin(1e-4));
        CHECK(out[i].y == Catch::Approx(points[i].y - 2).margin(1e-4));
        CHECK(out[i].z == Catch::Approx(points[i].z + 3).margin(1e-4));
    }
    // A flat set still gets a box with an inside.
    const std::vector<Vector3f> flat = {{0, 0, 0}, {4, 0, 0}, {4, 2, 0}};
    const geom::Lattice thin = geom::FitLattice(flat, kWorld, counts);
    CHECK(thin.size.z > 0.0f);
    CHECK(geom::LatticeCoordinates(thin, flat[1]).z == Catch::Approx(0.5f));
}

TEST_CASE("The Control Gizmo bends the selected polygons and applies as one entry", "[elements][edits][lattice]") {
    Bench bench;
    const wem::Mesh before = bench.Mesh(0);
    const wem::Mesh other = bench.Mesh(1);
    bench.session.SetLevel(MeshLevel::Polygon);
    bench.SelectAllPolygons(0);
    edit::LatticeDrag drag;
    REQUIRE_FALSE(edit::BeginLattice(bench.Scope(), MeshLevel::Polygon, drag, kWorld, kFour).Refused());
    REQUIRE(bench.session.Live() != nullptr);
    CHECK(bench.session.Live()->tool == edit::LiveTool::Lattice);
    REQUIRE(drag.parts.size() == 1);
    CHECK(drag.lattice.points[0] == 4);
    CHECK(drag.lattice.count() == 64);
    // The first edit wrote the view; nothing has moved from it yet.
    const wem::Mesh started = bench.Mesh(0);
    edit::DeformLattice(bench.session, drag, false);
    for (u32 v = 0; v < started.vertexCount(); ++v)
        CHECK(PositionOf(bench.Mesh(0), v) == PositionOf(started, v));

    // The top far corner of the box pulled up: the grid's own far corner, at
    // (3, 2), rises with it and its near corner, at (0, 0), stays put.
    wem::geom::Lattice& lattice = drag.lattice;
    const u32 corner = lattice.index(3, 3, 3);
    lattice.controls[corner] = lattice.controls[corner] + Vector3f{0, 0, 2};
    edit::DeformLattice(bench.session, drag, true);
    const wem::Mesh& bent = bench.Mesh(0);
    f32 far = 0.0f;
    f32 near = 1.0f;
    for (u32 v = 0; v < bent.vertexCount(); ++v) {
        const Vector3f was = PositionOf(started, v);
        const Vector3f now = PositionOf(bent, v);
        CHECK(now.x == was.x);
        CHECK(now.y == was.y);
        if (was.x == 3.0f && was.y == 2.0f)
            far = now.z;
        if (was.x == 0.0f && was.y == 0.0f)
            near = now.z;
    }
    CHECK(far > 0.1f);
    CHECK(near == Catch::Approx(0.0f).margin(1e-6));

    bench.session.ApplyLive();
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 1);
    CHECK(Same(bench.Mesh(1), other));
    REQUIRE(bench.session.Undo());
    bench.Refresh();
    CHECK(Same(bench.Mesh(0), before));
}

TEST_CASE("The Control Gizmo cancels to the file's mesh and refits at rest", "[elements][edits][lattice]") {
    Bench bench;
    const wem::Mesh before = bench.Mesh(0);
    bench.session.SetLevel(MeshLevel::Polygon);
    bench.SelectAllPolygons(0);
    edit::LatticeDrag drag;
    REQUIRE_FALSE(edit::BeginLattice(bench.Scope(), MeshLevel::Polygon, drag, kWorld, kFour).Refused());
    const wem::Mesh started = bench.Mesh(0);
    drag.lattice.controls[0] = drag.lattice.controls[0] + Vector3f{-1, 0, 1};
    edit::DeformLattice(bench.session, drag, false);
    // A new count is a new lattice, at rest, and the mesh back at its start.
    const u32 two[3] = {1, 2, 1};
    edit::RefitLattice(bench.session, drag, two, false);
    CHECK(drag.lattice.count() == 2 * 3 * 2);
    for (u32 v = 0; v < started.vertexCount(); ++v)
        CHECK(PositionOf(bench.Mesh(0), v) == PositionOf(started, v));
    // Cancel is the file's mesh, and nothing is journalled.
    REQUIRE(bench.session.CancelLive());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 0);
    CHECK(Same(bench.Mesh(0), before));
}

TEST_CASE("The Control Gizmo bends what vertices, edges and borders select", "[elements][edits][lattice]") {
    for (const MeshLevel level : {MeshLevel::Vertex, MeshLevel::Edge, MeshLevel::Border}) {
        CAPTURE(static_cast<u32>(level));
        Bench bench;
        const wem::Mesh file = bench.Mesh(0);
        bench.session.SetLevel(level);
        edit::LatticeDrag drag;
        // Nothing selected is nothing to bend.
        CHECK(edit::BeginLattice(bench.Scope(), level, drag, kWorld, kFour).Refused());
        // The bottom row, y = 0, whichever way it is named; at the Border level
        // the whole outline, which every vertex but the middle row's two is on.
        const u32 a = bench.EdgeAt(0, {0, 0, 0}, {1, 0, 0}), b = bench.EdgeAt(0, {1, 0, 0}, {2, 0, 0});
        if (level == MeshLevel::Vertex) {
            bench.SelectPoints(0, {{0, 0}, {1, 0}, {2, 0}});
        } else if (level == MeshLevel::Edge) {
            bench.session.ElementPicksToChange().Of(0).edges.SetAll({std::min(a, b), std::max(a, b)});
        } else {
            std::vector<u32> border;
            for (u32 e = 0; e < bench.View(0).cast.edgeBorder.size(); ++e)
                if (bench.View(0).cast.edgeBorder[e] != 0)
                    border.push_back(e);
            bench.session.ElementPicksToChange().Of(0).borders.SetAll(border);
        }
        REQUIRE_FALSE(edit::BeginLattice(bench.Scope(), level, drag, kWorld, kFour).Refused());
        REQUIRE(drag.parts.size() == 1);
        for (Vector3f& control : drag.lattice.controls)
            control = control + Vector3f{0, 0, 1};
        edit::DeformLattice(bench.session, drag, false);
        REQUIRE(bench.session.ApplyLive());
        CHECK(bench.session.JournalSize() == 1);
        bench.Refresh();
        for (u32 v = 0; v < bench.Mesh(0).vertexCount(); ++v) {
            const Vector3f at = PositionOf(bench.Mesh(0), v);
            const bool chosen = level == MeshLevel::Border ? at.x == 0 || at.x == 3 || at.y == 0 || at.y == 2
                                                           : at.y == 0 && at.x < 2.5f;
            CAPTURE(at.x, at.y);
            CHECK(at.z == Catch::Approx(chosen ? 1.0f : 0.0f).margin(1e-5));
        }
        REQUIRE(bench.session.Undo());
        CHECK(Same(bench.Mesh(0), file));
    }
}

TEST_CASE("The Control Gizmo at the Mesh level bends the selected meshes whole", "[elements][edits][lattice]") {
    Bench bench;
    const wem::Mesh untouched = bench.Mesh(0);
    bench.session.MeshPicks().SetAll({1});
    edit::LatticeDrag drag;
    REQUIRE_FALSE(edit::BeginLattice(bench.Scope(), MeshLevel::Mesh, drag, kWorld, kFour).Refused());
    REQUIRE(drag.parts.size() == 1);
    CHECK(drag.parts.front().mesh == 1);
    CHECK(drag.parts.front().vertices.size() == bench.Mesh(1).vertexCount());
    for (Vector3f& control : drag.lattice.controls)
        control = control + Vector3f{0, 0, 1};
    edit::DeformLattice(bench.session, drag, false);
    bench.session.ApplyLive();
    bench.Refresh();
    for (u32 v = 0; v < bench.Mesh(1).vertexCount(); ++v)
        CHECK(PositionOf(bench.Mesh(1), v).z == Catch::Approx(1.0f).margin(1e-5));
    CHECK(Same(bench.Mesh(0), untouched));
    // Nothing selected up there is nothing to bend.
    bench.session.MeshPicks().Clear();
    CHECK(edit::BeginLattice(bench.Scope(), MeshLevel::Mesh, drag, kWorld, kFour).Refused());
}

TEST_CASE("Mirror reflects the selected meshes in place, facing the way they faced", "[elements][edits][mirror]") {
    Bench bench;
    const wem::Mesh before = bench.Mesh(0);
    const wem::Mesh other = bench.Mesh(1);
    const std::vector<Vector3f> facing = FaceNormals(bench.View(0).View(bench.session.Document().models[0], 0));
    bench.session.MeshPicks().SetAll({0});
    REQUIRE_FALSE(
        edit::RunMirror(bench.Scope(), Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, 0, false, false).Refused());
    bench.Refresh();
    CHECK(bench.session.JournalSize() == 1);
    const wem::Mesh& mirrored = bench.Mesh(0);
    // Every place across the plane: the grid ran x 0..3 and now runs -3..0.
    f32 lowest = 1e9f;
    f32 highest = -1e9f;
    for (u32 v = 0; v < mirrored.vertexCount(); ++v) {
        lowest = std::min(lowest, PositionOf(mirrored, v).x);
        highest = std::max(highest, PositionOf(mirrored, v).x);
    }
    CHECK(lowest == Catch::Approx(-3.0f));
    CHECK(highest == Catch::Approx(0.0f));
    // The winding turned with the reflection, so every face still faces +Z,
    // and so does every corner's normal: a reflection across X leaves Z alone.
    const std::vector<Vector3f> after = FaceNormals(mirrored);
    REQUIRE(after.size() == facing.size());
    for (const Vector3f& n : after)
        CHECK(n.z == Catch::Approx(1.0f));
    // (A border halfedge has no face, and no normal to turn.)
    for (const Vector3f& n :
         mirrored.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge))
        if (n.length() > 0.0f)
            CHECK(n.z == Catch::Approx(1.0f));
    CHECK(Same(bench.Mesh(1), other));
    REQUIRE(bench.session.Undo());
    bench.Refresh();
    CHECK(Same(bench.Mesh(0), before));
    // Nothing selected, nothing mirrored.
    bench.session.MeshPicks().Clear();
    CHECK(edit::RunMirror(bench.Scope(), Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, 0, false, false).Refused());
}

TEST_CASE("Mirror as a copy adds the reflection, selects it, and can cross to the other side's bones",
          "[elements][edits][mirror]") {
    Bench bench;
    wem::Model& model = bench.session.Document().models[0];
    // The fixture's two bones, named as a rig's two sides are.
    model.nodes.nodes[0].name = "Hand_Left";
    model.nodes.nodes[1].name = "Hand_Right";
    const u32 count = static_cast<u32>(model.meshes.size());
    const wem::Mesh source = bench.Mesh(0);
    REQUIRE(BoneOf(source, 0) == 0);
    bench.session.MeshPicks().SetAll({0});
    REQUIRE_FALSE(
        edit::RunMirror(bench.Scope(), Vector3f{0, 0, 0}, Vector3f{0, 1, 0}, 1, true, true).Refused());
    bench.Refresh();
    REQUIRE(model.meshes.size() == count + 1);
    CHECK(Same(bench.Mesh(0), source)); // the source stays where it was
    CHECK(bench.session.MeshPicks().Items() == std::vector<u32>{count});
    const wem::Mesh& copy = bench.Mesh(count);
    for (u32 v = 0; v < copy.vertexCount(); ++v) {
        CHECK(PositionOf(copy, v).y <= 0.0f); // the grid ran y 0..2
        CHECK(BoneOf(copy, v) == 1);          // and is bound to the right hand now
    }
    REQUIRE(bench.session.Undo());
    bench.Refresh();
    CHECK(model.meshes.size() == count);
}

TEST_CASE("Parent space is the bind frame of the bone the selection hangs from", "[elements][edits][space]") {
    Bench bench;
    wem::Model& model = bench.session.Document().models[0];
    wem::Transform turned = model.nodes.nodes[0].local;
    turned.rotation = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 3.14159265f * 0.5f);
    edit::SetNodeLocal(model.nodes, 0, turned);
    bench.session.SetLevel(MeshLevel::Polygon);
    bench.SelectAllPolygons(0);
    edit::SelectionFrame frame = edit::FrameOfSelection(bench.Scope(), MeshLevel::Polygon, false);
    REQUIRE(edit::AlignToBone(bench.Scope(), MeshLevel::Polygon, frame));
    // The bone turned a quarter about Z: its X runs along the world's Y.
    CHECK(std::abs(frame.axis[0].y) == Catch::Approx(1.0f).margin(1e-5));
    CHECK(std::abs(frame.axis[2].z) == Catch::Approx(1.0f).margin(1e-5));
    // A mesh nothing binds keeps the frame it had.
    for (wem::MeshSection& section : bench.Mesh(1).sections)
        section.rigidNode.reset();
    bench.Mesh(1).skin = {};
    bench.session.ElementPicksToChange().ClearAt(MeshLevel::Polygon);
    bench.views.views[1].reset(); // its key does not see a binding written by hand
    bench.Refresh();
    bench.SelectAllPolygons(1);
    edit::SelectionFrame loose = edit::FrameOfSelection(bench.Scope(), MeshLevel::Polygon, false);
    CHECK_FALSE(edit::AlignToBone(bench.Scope(), MeshLevel::Polygon, loose));
    CHECK(loose.axis[0] == Vector3f{1, 0, 0});
}

TEST_CASE("A soft body's place follows its spot through a delete, and the undo puts it back",
          "[elements][edits][soft]") {
    Bench bench;
    wem::Model& model = bench.session.Document().models[0];
    REQUIRE(bench.Mesh(0).faceCount() > 4u);
    // A place is a face's number and weights on its first triangle: here on
    // the mesh's last face, which a delete of its first numbers again.
    wem::SoftBody body;
    body.id = model.physics.allocateId();
    body.name = "Soft";
    body.meshes = {0};
    wem::SoftEffect bulge = wem::DefaultSoftEffect(wem::SoftEffectKind::Bulge);
    bulge.id = body.nextEffect++;
    bulge.place.mesh = 0;
    bulge.place.face = bench.Mesh(0).faceCount() - 1;
    bulge.place.weights = Vector3f{0.2f, 0.3f, 0.5f};
    body.effects.push_back(bulge);
    model.physics.soft.push_back(body);
    const auto place = [&]() -> const wem::SoftPlace& { return model.physics.soft[0].effects[0].place; };
    const auto stands = [&]() {
        const wem::Mesh& mesh = bench.Mesh(0);
        const geom::FaceSet& faces = mesh.faceSet();
        REQUIRE(place().face < faces.faceCount());
        usize corner = 0;
        for (u32 f = 0; f < place().face; ++f)
            corner += faces.faceValence[f];
        const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        return positions[faces.cornerVertex[corner]] * place().weights.x +
               positions[faces.cornerVertex[corner + 1]] * place().weights.y +
               positions[faces.cornerVertex[corner + 2]] * place().weights.z;
    };
    const Vector3f stood = stands();
    const std::vector<u8> before = wem::ReflectBytes(bench.session.Document());

    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    REQUIRE_FALSE(edit::RunDelete(bench.Scope(), MeshLevel::Polygon).Refused());
    bench.Refresh();
    REQUIRE(bench.session.JournalSize() == 1);
    // One face fewer, and the place where it stood, under whatever number its face has now.
    REQUIRE(place().mesh == 0u);
    CHECK((stands() - stood).length() < 1e-4f);
    const std::vector<u8> after = wem::ReflectBytes(bench.session.Document());
    REQUIRE(bench.session.Undo());
    CHECK(wem::ReflectBytes(bench.session.Document()) == before);
    REQUIRE(bench.session.Redo());
    CHECK(wem::ReflectBytes(bench.session.Document()) == after);
    CHECK((stands() - stood).length() < 1e-4f);
}

namespace {

/// Live Symmetry on for A, the 3 x 2 grid, over y = 1 with y > 1 its source.
edit::ToolRefusal MirrorA(Bench& bench, const edit::SymmetrySetting& setting = edit::SymmetryAbout(1, true, {0, 1, 0})) {
    bench.session.ElementPicksToChange().ClearAt(MeshLevel::Polygon);
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    const edit::ToolRefusal began = edit::BeginSymmetry(bench.Scope(), MeshLevel::Polygon, setting, true);
    if (!began.Refused())
        bench.session.ApplyLive();
    bench.Refresh();
    return began;
}

/// The vertices of A with none at their place across y = 1.
u32 Unmirrored(Bench& bench) {
    const auto at = bench.Mesh(0).attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    return static_cast<u32>(std::count_if(at.begin(), at.end(), [&](const Vector3f& p) {
        return std::none_of(at.begin(), at.end(), [&](const Vector3f& q) {
            return (q - Vector3f{p.x, 2.0f - p.y, p.z}).length() < 1e-4f;
        });
    }));
}

/// The places of A above the grid.
std::set<std::pair<f32, f32>> Raised(Bench& bench) {
    std::set<std::pair<f32, f32>> out;
    for (const Vector3f& p : bench.Mesh(0).attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
        if (p.z > 0.5f)
            out.insert({p.x, p.y});
    return out;
}

} // namespace

TEST_CASE("Live Symmetry goes on, off and back as entries", "[elements][edits][symmetry]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    // B ends on the plane, so nothing of it is mirrored; A alone is selected,
    // which says nothing of which meshes the mode is on for.
    REQUIRE_FALSE(MirrorA(bench).Refused());
    CHECK(bench.session.JournalSize() == 1);
    REQUIRE(edit::SymmetryOf(bench.session, 0));
    CHECK_FALSE(edit::SymmetryOf(bench.session, 1));
    REQUIRE(edit::SymmetryLayoutOf(bench.session, 0));
    CHECK(edit::SymmetryLayoutOf(bench.session, 0)->faces * 2 == bench.Mesh(0).faceCount());
    CHECK(Unmirrored(bench) == 0);
    const wem::Mesh whole = bench.Mesh(0);

    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), file));
    CHECK_FALSE(edit::SymmetryOf(bench.session, 0));
    REQUIRE(bench.session.Redo());
    CHECK(Same(bench.Mesh(0), whole));
    CHECK(edit::SymmetryOf(bench.session, 0));

    bench.Refresh();
    REQUIRE_FALSE(edit::EndSymmetry(bench.Scope(), MeshLevel::Polygon).Refused());
    CHECK_FALSE(edit::SymmetryOf(bench.session, 0));
    CHECK_FALSE(bench.Mesh(0).symmetry);
    wem::Mesh plain = whole;
    plain.symmetry.reset();
    CHECK(Same(bench.Mesh(0), plain)); // the copies stay, as geometry like any other
    REQUIRE(bench.session.Undo());
    CHECK(edit::SymmetryOf(bench.session, 0));
}

namespace {

/// @p document written as a `.wem` and read back.
wem::Document Reopened(const wem::Document& document) {
    wem::Writer writer;
    const std::vector<u8> bytes = writer.write(document);
    wem::Parser parser;
    std::optional<wem::Document> read = parser.parse(bytes);
    REQUIRE(read);
    return std::move(*read);
}

} // namespace

TEST_CASE("Live Symmetry is on again when the file is opened again", "[elements][edits][symmetry]") {
    edit::SymmetrySetting planes = edit::SymmetryAbout(1, true, {0, 1, 0});
    planes.form.uvs = geom::CopyUvs::FlipU;
    planes.weld = 0.01f;
    edit::SymmetrySetting two;
    two.form.planes = {{{1.5f, 1, 0}, {1, 0, 0}}, {{1.5f, 1, 0}, {0, 1, 0}}};
    two.axes = {0, 1};
    edit::SymmetrySetting radial;
    radial.form.turns = geom::SymmetryTurns{{1.5f, 1, 0}, {0, 0, 1}, {1, 0, 0}, 4, true};
    for (const edit::SymmetrySetting& setting : {planes, two, radial}) {
        Bench first;
        REQUIRE_FALSE(MirrorA(first, setting).Refused());
        const u32 faces = first.Mesh(0).faceCount();

        Bench bench(Reopened(first.session.Document()));
        REQUIRE(edit::SymmetryOf(bench.session, 0));
        CHECK(edit::SameSymmetry(*edit::SymmetryOf(bench.session, 0), setting));
        CHECK_FALSE(edit::SymmetryOf(bench.session, 1));
        CHECK_FALSE(bench.session.CanUndo());
        REQUIRE(edit::SymmetryLayoutOf(bench.session, 0));
        const u32 source = edit::SymmetryLayoutOf(bench.session, 0)->faces;
        CHECK(source * (setting.form.copies() + 1) == faces);

        // The first edit is mirrored, and the mode stands after it and its undo.
        bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
        REQUIRE_FALSE(edit::RunDelete(bench.Scope(), MeshLevel::Polygon).Refused());
        CHECK(bench.Mesh(0).faceCount() == faces - (setting.form.copies() + 1));
        CHECK(edit::SymmetryOf(bench.session, 0));
        CHECK_FALSE(bench.session.State<edit::LiveSymmetry>().lost);
        REQUIRE(bench.session.Undo());
        CHECK(bench.Mesh(0).faceCount() == faces);
        CHECK(bench.Mesh(0).symmetry);
    }
}

TEST_CASE("The file says Live Symmetry is on for the meshes it is on for, at every step",
          "[elements][edits][symmetry]") {
    Bench bench;
    const auto recorded = [&] {
        for (u32 m = 0; m < bench.session.Document().models[0].meshes.size(); ++m) {
            INFO(m);
            const std::shared_ptr<const edit::SymmetrySetting> on = edit::SymmetryOf(bench.session, m);
            CHECK(bench.Mesh(m).symmetry.has_value() == (on != nullptr));
            if (on && bench.Mesh(m).symmetry)
                CHECK(edit::SameSymmetry(*bench.Mesh(m).symmetry, *on));
        }
    };
    REQUIRE_FALSE(MirrorA(bench).Refused());
    CHECK(bench.Mesh(0).symmetry);
    recorded();
    bench.SelectPoints(0, {{0, 2}});
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0, 1}).Refused());
    recorded();
    // A mesh made of a part of it starts with the mode off.
    bench.Refresh();
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    REQUIRE_FALSE(edit::RunDetach(bench.Scope(), MeshLevel::Polygon, edit::DetachTo::Clone).Refused());
    REQUIRE(bench.session.Document().models[0].meshes.size() == 3);
    CHECK_FALSE(bench.Mesh(2).symmetry);
    recorded();
    bench.Refresh();
    bench.session.ElementPicksToChange().ClearAt(MeshLevel::Polygon);
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    REQUIRE_FALSE(edit::EndSymmetry(bench.Scope(), MeshLevel::Polygon).Refused());
    CHECK_FALSE(bench.Mesh(0).symmetry);
    recorded();
    // An edit of nothing is still none, the mesh's snapshot being of the mode on.
    const usize steps = bench.session.JournalSize();
    bench.Refresh();
    bench.SelectPoints(0, {{1, 2}});
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0, 0}).Refused());
    CHECK(bench.session.JournalSize() == steps);
    while (bench.session.Undo())
        recorded();
    CHECK_FALSE(bench.Mesh(0).symmetry);
    while (bench.session.Redo())
        recorded();
    CHECK_FALSE(bench.Mesh(0).symmetry);
}

TEST_CASE("Live Symmetry stays off for a file whose copies are gone", "[elements][edits][symmetry]") {
    Bench first;
    REQUIRE_FALSE(MirrorA(first).Refused());
    wem::Document document = first.session.Document();
    SECTION("one side was moved") {
        // The last vertex is a copy's own: one on the seam moves in the plane and stays symmetric.
        const auto at = document.models[0].meshes[0].attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        at[at.size() - 1].z += 3.0f;
    }
    SECTION("a seam point moved in the plane leaves it symmetric, so it is on") {
        const auto at = document.models[0].meshes[0].attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const auto seam = std::find_if(at.begin(), at.end(), [](const Vector3f& p) { return p.y == 1.0f; });
        REQUIRE(seam != at.end());
        seam->z += 3.0f;
        Bench again(Reopened(document));
        CHECK(edit::AnySymmetry(again.session));
        return;
    }
    SECTION("its record says nothing that can be made") {
        document.models[0].meshes[0].symmetry->form.planes[0].normal = {0, 0, 0};
    }
    SECTION("its wedges are past counting") {
        document.models[0].meshes[0].symmetry->form.turns =
            geom::SymmetryTurns{{0, 1, 0}, {0, 0, 1}, {1, 0, 0}, 0x80000000u, true};
    }
    Bench bench(Reopened(document));
    CHECK_FALSE(edit::AnySymmetry(bench.session));
    CHECK_FALSE(bench.Mesh(0).symmetry);
    CHECK_FALSE(bench.session.CanUndo());
}

TEST_CASE("Live Symmetry is on for every mesh its plane reaches, whatever is selected",
          "[elements][edits][symmetry]") {
    Bench bench;
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    const edit::SymmetrySetting setting = edit::SymmetryAbout(1, true, {0, 0.5f, 0}); // through both
    REQUIRE_FALSE(edit::BeginSymmetry(bench.Scope(), MeshLevel::Polygon, setting, true).Refused());
    REQUIRE(bench.session.ApplyLive());
    CHECK(edit::SymmetryOf(bench.session, 0));
    CHECK(edit::SymmetryOf(bench.session, 1));
    bench.Refresh();
    REQUIRE_FALSE(edit::EndSymmetry(bench.Scope(), MeshLevel::Polygon).Refused());
    CHECK_FALSE(edit::AnySymmetry(bench.session));
}

TEST_CASE("Live Symmetry shown before it is applied leaves nothing behind when cancelled",
          "[elements][edits][symmetry]") {
    Bench bench;
    const wem::Mesh file = bench.Mesh(0);
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
    edit::SymmetrySetting setting = edit::SymmetryAbout(1, false, {0, 2, 0});
    REQUIRE_FALSE(edit::BeginSymmetry(bench.Scope(), MeshLevel::Polygon, setting, true).Refused());
    const u32 twice = bench.Mesh(0).faceCount();
    // The plane carried to the middle re-plans from the mesh as it was.
    setting.form.planes[0].origin = {0, 1, 0};
    REQUIRE_FALSE(edit::BeginSymmetry(bench.Scope(), MeshLevel::Polygon, setting, true).Refused());
    CHECK(bench.Mesh(0).faceCount() * 2 == twice);
    CHECK(bench.session.JournalSize() == 0);
    CHECK_FALSE(edit::SymmetryOf(bench.session, 0));
    REQUIRE(bench.session.CancelLive());
    CHECK(Same(bench.Mesh(0), file));
    CHECK_FALSE(edit::SymmetryOf(bench.session, 0));
}

TEST_CASE("A move under Live Symmetry moves the other side with it, and a seam point stays on the seam",
          "[elements][edits][symmetry]") {
    Bench bench;
    REQUIRE_FALSE(MirrorA(bench).Refused());
    const wem::Mesh whole = bench.Mesh(0);
    bench.SelectPoints(0, {{0, 2}});
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    edit::MoveTo(bench.session, drag, Matrix44f::translation({-0.5f, 0.5f, 1}), std::nullopt, true);
    CHECK(Unmirrored(bench) == 0); // while it is dragged, not only once let go
    CHECK(Raised(bench) == std::set<std::pair<f32, f32>>{{-0.5f, 2.5f}, {-0.5f, -0.5f}});
    edit::EndMove(bench.Scope(), drag, false);
    bench.Refresh();
    CHECK(Unmirrored(bench) == 0);
    CHECK(Raised(bench).size() == 2);
    CHECK(bench.session.JournalSize() == 2);
    REQUIRE(bench.session.Undo());
    bench.Refresh();
    CHECK(Same(bench.Mesh(0), whole));
    CHECK(edit::SymmetryOf(bench.session, 0));

    bench.SelectPoints(0, {{1, 1}});
    REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0.25f, 1}).Refused());
    CHECK(Unmirrored(bench) == 0);
    CHECK(Raised(bench) == std::set<std::pair<f32, f32>>{{1.0f, 1.0f}});
}

TEST_CASE("The tools under Live Symmetry work on both sides", "[elements][edits][symmetry]") {
    Bench bench;
    REQUIRE_FALSE(MirrorA(bench).Refused());
    const u32 faces = bench.Mesh(0).faceCount();
    // The source's triangle over x 0..1 and y 1..2 with a side on the seam.
    const auto triangle = [&] {
        const wem::Mesh& mesh = bench.Mesh(0);
        const geom::Topology& topology = mesh.topology();
        for (u32 f = 0; f < topology.faceCount(); ++f) {
            Vector3f low{9, 9, 9}, high{-9, -9, -9};
            for (const geom::VertexId v : topology.fv(geom::FaceId(f))) {
                const Vector3f p = PositionOf(mesh, v.value());
                low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
                high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
            }
            if (low == Vector3f{0, 1, 0} && high == Vector3f{1, 2, 0})
                return f;
        }
        return wem::kInvalidIndex;
    }();
    REQUIRE(triangle != wem::kInvalidIndex);
    const auto select = [&] { bench.session.ElementPicksToChange().Of(0).polygons.SetAll({triangle}); };

    select();
    REQUIRE_FALSE(
        edit::BeginExtrude(bench.Scope(), MeshLevel::Polygon, wem::geom::ExtrudeType::Group).Refused());
    bench.Refresh();
    edit::SetLiveAmount(bench.session, 1.0f);
    CHECK(Unmirrored(bench) == 0);
    REQUIRE(bench.session.ApplyLive());
    bench.Refresh();
    CHECK(Unmirrored(bench) == 0);
    CHECK(WeldedApart(bench, 0) == 0);
    // One block over the seam, with no wall on it.
    CHECK(Raised(bench) ==
          std::set<std::pair<f32, f32>>{{0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 2.0f}, {1.0f, 0.0f}});
    CHECK(bench.Mesh(0).faceCount() == faces + 4);
    // What stays selected is the source's side alone.
    REQUIRE(edit::SymmetryLayoutOf(bench.session, 0));
    for (const u32 f : bench.session.ElementPicks().Find(0)->polygons.Items())
        CHECK(f < edit::SymmetryLayoutOf(bench.session, 0)->faces);
    REQUIRE(bench.session.Undo());
    bench.Refresh();

    select();
    REQUIRE_FALSE(edit::RunDelete(bench.Scope(), MeshLevel::Polygon).Refused());
    bench.Refresh();
    CHECK(bench.Mesh(0).faceCount() == faces - 2);
    CHECK(Unmirrored(bench) == 0);
    CHECK(edit::SymmetryOf(bench.session, 0));
}

TEST_CASE("A command makes the view a task is still making", "[elements][edits][view]") {
    Bench bench;
    edit::ElementViews views;
    // A frame leaves a large one to a task, and the next frame waits for it.
    const edit::RefreshOutcome frame = edit::RefreshElementViews(bench.session, views, bench.offered, {false, 1});
    REQUIRE(frame.deferred.size() == bench.offered.size());
    CHECK(edit::RefreshElementViews(bench.session, views, bench.offered, {false, 1}).preparing);
    CHECK(views.Of(0) == nullptr);
    const edit::RefreshOutcome command = edit::RefreshElementViews(bench.session, views, bench.offered, {true, 1});
    CHECK(command.prepared == bench.offered.size());
    CHECK_FALSE(command.preparing);
    const edit::PreparedMesh* made = views.Of(0);
    REQUIRE(made);
    // The task's own is late.
    const auto& [mesh, key] = frame.deferred.front();
    CHECK_FALSE(edit::AdoptPreparedView(bench.session, views, mesh, key, edit::PrepareView(bench.Mesh(mesh), key)));
    CHECK(views.Of(0) == made);
}

TEST_CASE("A mesh renamed since its view was made is edited all the same", "[elements][edits][view]") {
    // The view's copy holds the name too, and the first edit writes the copy.
    Bench bench;
    edit::ElementViews views;
    const auto refresh = [&] { edit::RefreshElementViews(bench.session, views, bench.offered, {true}); };
    refresh();
    bench.SelectPoints(0, {{0, 0}});
    const std::vector<u32> picked = bench.session.ElementPicks().Find(0)->vertices.Items();
    wem::Model& model = bench.session.Document().models[0];
    std::vector<edit::MeshPropsEdit::Change> captured = edit::CaptureMeshPropsOf(model, {0});
    edit::WriteMeshProps(model, {0}, [](edit::MeshProps& props) { props.name = props.meshName = "renamed"; });
    REQUIRE(bench.session.Commit(edit::MakeMeshPropsEdit(model, std::move(captured))));
    SECTION("before the next view is there") {}
    SECTION("after it") {
        refresh();
        CHECK(views.Of(0)->copy->name == "renamed");
    }
    // No element moved, so what was picked stays picked.
    CHECK(bench.session.ElementPicks().Find(0)->vertices.Items() == picked);
    edit::MoveDrag drag;
    const edit::ElementScope scope{bench.session, views, bench.offered};
    REQUIRE_FALSE(
        edit::BeginMove(scope, MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex).Refused());
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0, 0, 1}), std::nullopt, true);
    REQUIRE_FALSE(edit::EndMove(scope, drag, false).Refused());
    CHECK(bench.Mesh(0).name == "renamed");
    CHECK(PositionOf(bench.Mesh(0), picked.front()).z == 1.0f);
}

TEST_CASE("A first edit takes its view over, and it is the one made fresh", "[elements][edits][view]") {
    Bench bench;
    edit::ElementViews views;
    const auto refresh = [&] {
        return edit::RefreshElementViews(bench.session, views, bench.offered, {true});
    };
    const auto fresh = [&] {
        const edit::PreparedMesh& have = *views.Of(0);
        const edit::PreparedMesh made = edit::ModelledView(bench.Mesh(0), have.key);
        CHECK_FALSE(have.copy);
        CHECK(have.points == made.points);
        CHECK(have.report.vertexOf == made.report.vertexOf);
        CHECK(have.report.faceOf == made.report.faceOf);
        CHECK(have.cast.positions == made.cast.positions);
        CHECK(have.cast.edgeVertex == made.cast.edgeVertex);
        CHECK(have.cast.edgeBorder == made.cast.edgeBorder);
        CHECK(have.cast.triangleFace == made.cast.triangleFace);
    };
    // The host's answer: the actor draws the copy as it draws the file's mesh.
    bench.session.SetDrawnStands([](u32, const wem::Mesh&, const wem::Mesh&) { return true; });
    bench.session.MarkBuilt();
    const u32 rebuilds = bench.session.RebuildSerial();
    refresh();
    REQUIRE(views.Of(0)->copy);
    const wem::Mesh untouched = bench.Mesh(0);
    bench.SelectPoints(0, {{0, 0}, {1, 1}});
    const edit::PreparedMesh* const prepared = views.Of(0);
    edit::MoveDrag drag;
    const edit::ElementScope scope{bench.session, views, bench.offered};
    REQUIRE_FALSE(
        edit::BeginMove(scope, MeshLevel::Vertex, drag, wem::kInvalidIndex, wem::kInvalidIndex).Refused());
    // The document's elements are the view's now.
    CHECK(refresh().changed);
    CHECK(views.Of(0) == prepared);
    fresh();
    for (u32 step = 1; step <= 4; ++step) {
        edit::MoveTo(bench.session, drag, Matrix44f::translation({0, 0, 0.25f * static_cast<f32>(step)}), std::nullopt,
                     step == 4);
        CHECK_FALSE(refresh().changed);
    }
    REQUIRE_FALSE(edit::EndMove(scope, drag, false).Refused());
    CHECK_FALSE(refresh().changed);
    CHECK(views.Of(0) == prepared);
    fresh();
    CHECK(bench.session.ElementPicks().Find(0)->vertices.Count() == bench.View(0).points.membersOf(0).size() * 2);

    // Undone, the mesh is as it was before any edit, and the view is the one it
    // had, without preparing the mesh again.
    REQUIRE(bench.session.Undo());
    CHECK(refresh().prepared == 0);
    CHECK(Same(bench.Mesh(0), untouched));
    CHECK(views.Of(0) == prepared);
    REQUIRE(prepared->copy);
    CHECK(Same(prepared->origin->source, untouched));
    const edit::PreparedMesh made = edit::PrepareView(untouched, prepared->key);
    CHECK(Same(*prepared->copy, *made.copy));
    CHECK(prepared->points == made.points);
    CHECK(prepared->report.vertexOf == made.report.vertexOf);
    CHECK(prepared->report.faceOf == made.report.faceOf);
    CHECK(prepared->cast.positions == made.cast.positions);
    REQUIRE(bench.session.Redo());
    refresh();
    CHECK(views.Of(0) == prepared);
    fresh();
    CHECK(bench.session.RebuildSerial() == rebuilds);
}

TEST_CASE("Mirror's picture is taken back however it ends", "[elements][edits][mirror]") {
    Bench bench;
    bench.session.MeshPicks().SetAll({0});
    const wem::Mesh file = bench.Mesh(0);
    REQUIRE_FALSE(edit::BeginMirror(bench.Scope(), {0, 0, 0}, {0, 1, 0}, 1, true, false).Refused());
    CHECK(bench.Mesh(0).faceCount() == 2 * file.faceCount()); // with its copy
    REQUIRE_FALSE(edit::BeginMirror(bench.Scope(), {0, 0, 0}, {0, 1, 0}, 1, false, false).Refused());
    CHECK(bench.Mesh(0).faceCount() == file.faceCount());
    CHECK(bench.Mesh(0).bounds.minimum.y == -2.0f); // from 0 to 2
    CHECK(bench.session.ApplyLive()); // as a level change settles it
    CHECK(Same(bench.Mesh(0), file));
    CHECK(bench.session.JournalSize() == 0);
}

TEST_CASE("Live Symmetry's planes go with a move of the whole mesh", "[elements][edits][symmetry]") {
    Bench bench;
    REQUIRE_FALSE(MirrorA(bench).Refused());
    bench.session.MeshPicks().SetAll({0});
    REQUIRE_FALSE(bench.Move(MeshLevel::Mesh, {0, 3, 0}).Refused());
    REQUIRE(edit::SymmetryOf(bench.session, 0));
    REQUIRE(edit::SymmetryFormOf(bench.session, 0));
    REQUIRE(edit::SymmetryFormOf(bench.session, 0)->planes.size() == 1);
    CHECK(std::abs(edit::SymmetryFormOf(bench.session, 0)->planes[0].origin.y - 4.0f) < 1e-3f);
    REQUIRE(bench.session.Undo());
    CHECK(std::abs(edit::SymmetryFormOf(bench.session, 0)->planes[0].origin.y - 1.0f) < 1e-3f);
}

TEST_CASE("Live Symmetry in two planes, and round a line, takes every copy along",
          "[elements][edits][symmetry]") {
    edit::SymmetrySetting planes;
    planes.form.planes = {{{1.5f, 1, 0}, {1, 0, 0}}, {{1.5f, 1, 0}, {0, 1, 0}}};
    planes.axes = {0, 1};
    const auto wedges = [](u32 count) {
        edit::SymmetrySetting setting;
        setting.form.turns = geom::SymmetryTurns{.origin = {1.5f, 1, 0}, .count = count};
        return setting;
    };
    for (const edit::SymmetrySetting& setting : {planes, wedges(2), wedges(3), wedges(6)}) {
        Bench bench;
        const u32 parts = setting.form.copies() + 1;
        INFO("parts " << parts);
        REQUIRE_FALSE(MirrorA(bench, setting).Refused());
        const geom::SymmetryLayout* layout = edit::SymmetryLayoutOf(bench.session, 0);
        REQUIRE(layout);
        CHECK(layout->faces * parts == bench.Mesh(0).faceCount());
        // A point of the source that is on no seam.
        u32 inner = wem::kInvalidIndex;
        for (u32 v = 0; v < layout->vertices && inner == wem::kInvalidIndex; ++v)
            if (!layout->onSeam(v, 0) && !layout->onSeam(v, 1))
                inner = v;
        if (inner == wem::kInvalidIndex)
            continue; // a wedge thinner than the grid holds none
        bench.session.ElementPicksToChange().ClearAt(MeshLevel::Vertex);
        bench.session.ElementPicksToChange().Of(0).vertices.SetAll({inner});
        REQUIRE_FALSE(bench.Move(MeshLevel::Vertex, {0, 0, 1}).Refused());
        CHECK(Raised(bench).size() == parts);
        CHECK(edit::SymmetryLayoutOf(bench.session, 0));
        bench.Refresh();
        // And so does a tool that changes the faces.
        bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0});
        const u32 before = bench.Mesh(0).faceCount();
        REQUIRE_FALSE(edit::RunDelete(bench.Scope(), MeshLevel::Polygon).Refused());
        CHECK(bench.Mesh(0).faceCount() == before - parts);
        CHECK(edit::SymmetryLayoutOf(bench.session, 0));
    }
}

namespace {

/// A's top border, y = 2, given a tooth on its middle cell by a Shift-drag, and
/// the whole stepped rim then selected at the Edge level.
void GrowTooth(Bench& bench) {
    const u32 middle = bench.EdgeAt(0, {1, 2, 0}, {2, 2, 0});
    REQUIRE(middle != wem::kInvalidIndex);
    bench.session.ElementPicksToChange().Of(0).edges.SetAll({middle});
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Edge, drag, wem::kInvalidIndex,
                                         wem::kInvalidIndex)
                      .Refused());
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0, 1, 0}), std::nullopt, true);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    std::vector<u32> rim;
    for (const auto& [a, b] : std::initializer_list<std::pair<Vector3f, Vector3f>>{{{0, 2, 0}, {1, 2, 0}},
                                                                                 {{1, 2, 0}, {1, 3, 0}},
                                                                                 {{1, 3, 0}, {2, 3, 0}},
                                                                                 {{2, 3, 0}, {2, 2, 0}},
                                                                                 {{2, 2, 0}, {3, 2, 0}}}) {
        rim.push_back(bench.EdgeAt(0, a, b));
        REQUIRE(rim.back() != wem::kInvalidIndex);
    }
    std::sort(rim.begin(), rim.end());
    bench.session.ElementPicksToChange().Of(0).edges.SetAll(rim);
}

/// Every drawn corner of mesh @p m, its place and normal, to a thousandth.
std::vector<std::array<i32, 6>> ShadedCorners(Bench& bench, u32 m) {
    const wem::Mesh& mesh = bench.Mesh(m);
    const auto at = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const auto normal = mesh.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
    std::vector<std::array<i32, 6>> out;
    const auto part = [](f32 v) { return static_cast<i32>(std::lround(v * 1000.0f)); };
    for (u32 f = 0; f < mesh.topology().faceCount(); ++f)
        for (const geom::HalfedgeId h : mesh.topology().fh(geom::FaceId(f))) {
            const Vector3f p = at[mesh.topology().from(h).value()];
            const Vector3f n = normal[h.index()];
            out.push_back({part(p.x), part(p.y), part(p.z), part(n.x), part(n.y), part(n.z)});
        }
    std::sort(out.begin(), out.end());
    return out;
}

/// The smallest z of mesh @p m's faces' area vectors: below 0, one is folded.
f32 LeastFacing(Bench& bench, u32 m) {
    const wem::Mesh& mesh = bench.Mesh(m);
    const auto at = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    f32 least = 1e30f;
    for (u32 f = 0; f < mesh.topology().faceCount(); ++f) {
        f32 z = 0;
        for (const geom::HalfedgeId h : mesh.topology().fh(geom::FaceId(f)))
            z += ::whiteout::cross(at[mesh.topology().from(h).value()], at[mesh.topology().to(h).value()]).z;
        least = std::min(least, z * 0.5f);
    }
    return least;
}

} // namespace

TEST_CASE("A Shift-dragged border slides along a tooth, and lands as it was shown", "[elements][edits][slide]") {
    Bench bench;
    GrowTooth(bench);
    const wem::Mesh before = bench.Mesh(0);
    const std::vector<u32> chosen = bench.session.ElementPicks().Find(0)->edges.Items();
    const usize entries = bench.session.JournalSize();
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Edge, drag, wem::kInvalidIndex,
                                         wem::kInvalidIndex)
                      .Refused());
    const auto to = [&](Vector3f by) {
        edit::MoveTo(bench.session, drag, Matrix44f::translation(by), std::nullopt, true);
        bench.Refresh(); // the view draws every shape the drag goes through
        return bench.Mesh(0).faceCount() - before.faceCount();
    };
    // Past the tooth, short of it, level with it, back over the faces and past
    // it again: each frame is the drag's own, whatever came before.
    CHECK(to({0, 3, 0}) == 2u + 2u); // two recesses, the tooth's top in two
    const auto past = ShadedCorners(bench, 0);
    CHECK(to({0, 0.5f, 0}) == 3u);
    CHECK(to({0, 1, 0}) == 3u);
    CHECK(to({0, -0.25f, 0}) == 5u); // the strip as the drag makes it
    CHECK(to({0, 3, 0}) == 4u);
    CHECK(ShadedCorners(bench, 0) == past);
    CHECK(LeastFacing(bench, 0) > 0.1f);
    CHECK(bench.session.ElementPicks().Find(0)->edges.Items().size() == 5);

    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    CHECK(ShadedCorners(bench, 0) == past);
    CHECK(bench.session.JournalSize() == entries + 1);
    const std::vector<u32>& after = bench.session.ElementPicks().Find(0)->edges.Items();
    CHECK(after.size() == 5);
    for (const u32 e : after)
        CHECK(bench.View(0).cast.edgeBorder[e] != 0);
    // The corners' copies went up the flanks and on, past the tooth's own.
    CHECK(bench.PointAt(0, 1, 5) != wem::kInvalidIndex);
    CHECK(bench.PointAt(0, 1, 6) != wem::kInvalidIndex);
    CHECK(bench.EdgeAt(0, {0, 5, 0}, {1, 5, 0}) != wem::kInvalidIndex);

    REQUIRE(bench.session.Undo());
    CHECK(Same(bench.Mesh(0), before));
    CHECK(bench.session.ElementPicks().Find(0)->edges.Items() == chosen);
    REQUIRE(bench.session.Redo());
    bench.Refresh();
    CHECK(ShadedCorners(bench, 0) == past);
}

TEST_CASE("A slide a drag takes back, or cancels, leaves nothing", "[elements][edits][slide]") {
    Bench bench;
    GrowTooth(bench);
    const wem::Mesh before = bench.Mesh(0);
    const usize entries = bench.session.JournalSize();
    for (const bool cancel : {false, true}) {
        edit::MoveDrag drag;
        REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Edge, drag, wem::kInvalidIndex,
                                             wem::kInvalidIndex)
                          .Refused());
        edit::MoveTo(bench.session, drag, Matrix44f::translation({0, 0.5f, 0}), std::nullopt, true);
        if (cancel)
            bench.session.CancelLive();
        else {
            edit::MoveTo(bench.session, drag, Matrix44f::identity(), std::nullopt, true);
            REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
        }
        bench.Refresh();
        CHECK(Same(bench.Mesh(0), before));
        CHECK(bench.session.JournalSize() == entries);
        CHECK(bench.session.ElementPicks().Find(0)->edges.Items().size() == 5);
    }
}

TEST_CASE("A snapped corner lands on its target and does not slide", "[elements][edits][slide]") {
    Bench bench;
    GrowTooth(bench);
    const u32 corner = bench.View(0).points.membersOf(bench.PointAt(0, 1, 2)).front();
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Edge, drag, 0, corner).Refused());
    REQUIRE(drag.primaryBase == Vector3f{1, 2, 0});
    const Vector3f target{1.1f, 5, 0};
    edit::MoveTo(bench.session, drag, Matrix44f::translation(target - drag.primarySeen), target, true);
    CHECK(PositionOf(bench.Mesh(0), drag.primaryVertex) == target);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    CHECK(bench.PointAt(0, 1.1f, 5) != wem::kInvalidIndex);
}

TEST_CASE("Auto texture gives a slid strip's every wall its own tile", "[elements][edits][slide]") {
    Bench bench;
    GrowTooth(bench);
    bench.session.ElementToolState().mapWalls = true;
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Edge, drag, wem::kInvalidIndex,
                                         wem::kInvalidIndex)
                      .Refused());
    const u32 old = bench.Mesh(0).faceCount() - 5; // the strip's five walls, at no height yet
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0, 3, 0}), std::nullopt, true);
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    const wem::Mesh& mesh = bench.Mesh(0);
    const auto uv = mesh.attributes.get<const Vector2f>(geom::names::uv(0), geom::Domain::Halfedge);
    REQUIRE(mesh.faceCount() == old + 4);
    std::set<std::pair<i32, i32>> tiles;
    u32 pentagons = 0;
    for (u32 f = old; f < mesh.faceCount(); ++f) {
        f32 twice = 0;
        Vector2f middle{0, 0};
        const u32 corners = mesh.topology().valence(geom::FaceId(f));
        pentagons += corners == 5;
        for (const geom::HalfedgeId h : mesh.topology().fh(geom::FaceId(f))) {
            const Vector2f a = uv[h.index()];
            const Vector2f b = uv[mesh.topology().next(h).index()];
            twice += a.x * b.y - a.y * b.x;
            middle = {middle.x + a.x / corners, middle.y + a.y / corners};
            CHECK(a.x >= -1e-5f);
            CHECK(a.x <= 1 + 1e-5f);
            CHECK(a.y >= -1e-5f);
            CHECK(a.y <= 1 + 1e-5f);
        }
        CHECK(twice > 0.01f);
        tiles.insert({static_cast<i32>(middle.x * 2), static_cast<i32>(middle.y * 2)});
    }
    CHECK(pentagons == 2);
    CHECK(tiles.size() == 4);
}

TEST_CASE("Live Symmetry's copies slide with the source", "[elements][edits][symmetry][slide]") {
    Bench bench;
    REQUIRE_FALSE(MirrorA(bench).Refused());
    GrowTooth(bench);
    REQUIRE(edit::SymmetryLayoutOf(bench.session, 0));
    REQUIRE(Unmirrored(bench) == 0);
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Edge, drag, wem::kInvalidIndex,
                                         wem::kInvalidIndex)
                      .Refused());
    const auto onSource = [&] {
        const wem::Mesh& mesh = bench.Mesh(0);
        const std::vector<u32>& edges = bench.session.ElementPicks().Find(0)->edges.Items();
        return std::all_of(edges.begin(), edges.end(), [&](u32 e) {
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            return PositionOf(mesh, mesh.topology().from(h).value()).y > 1.0f &&
                   PositionOf(mesh, mesh.topology().to(h).value()).y > 1.0f;
        });
    };
    for (const f32 by : {0.5f, 1.0f, 3.0f}) {
        INFO("by " << by);
        edit::MoveTo(bench.session, drag, Matrix44f::translation({0, by, 0}), std::nullopt, true);
        CHECK(LeastFacing(bench, 0) > 0.1f);
        CHECK(onSource());
        // Short of the tooth the flanks' upper halves are the far side too.
        CHECK(bench.session.ElementPicks().Find(0)->edges.Items().size() == (by == 0.5f ? 7u : 5u));
    }
    REQUIRE_FALSE(edit::EndMove(bench.Scope(), drag, false).Refused());
    bench.Refresh();
    CHECK(Unmirrored(bench) == 0);
    const geom::SymmetryLayout* layout = edit::SymmetryLayoutOf(bench.session, 0);
    REQUIRE(layout);
    CHECK(layout->faces * 2 == bench.Mesh(0).faceCount());
    CHECK(onSource());
    CHECK(bench.PointAt(0, 1, 5) != wem::kInvalidIndex);
    CHECK(bench.PointAt(0, 1, -3) != wem::kInvalidIndex);
}

TEST_CASE("A polygon Extrude goes along the axis or the direction it is given", "[elements][edits]") {
    Bench bench;
    bench.session.ElementPicksToChange().Of(0).polygons.SetAll({0, 1});
    edit::ElementTools& tools = bench.session.ElementToolState();
    const auto top = [&](edit::ExtrudeAim aim) {
        tools.extrudeAim = aim;
        const edit::ToolRefusal said =
            edit::BeginExtrude(bench.Scope(), MeshLevel::Polygon, edit::ExtrudeParamsOf(tools));
        REQUIRE_FALSE(said.Refused());
        bench.Refresh();
        edit::SetLiveAmount(bench.session, 0.5f);
        // The first quad's corner at the origin goes where the extrusion does.
        const wem::geom::ModelPlan& plan = bench.session.Live()->plans.front();
        for (const wem::geom::VertexMotion& motion : plan.motions)
            if (motion.base == Vector3f{0, 0, 0})
                return PositionOf(bench.Mesh(0), motion.vertex);
        return Vector3f{9, 9, 9};
    };
    const auto near = [](const Vector3f& a, const Vector3f& b) { return (a - b).length() < 1e-5f; };
    CHECK(near(top(edit::ExtrudeAim::Normal), {0, 0, 0.5f}));
    CHECK(near(top(edit::ExtrudeAim::PlusX), {0.5f, 0, 0}));
    CHECK(near(top(edit::ExtrudeAim::MinusX), {-0.5f, 0, 0}));
    CHECK(near(top(edit::ExtrudeAim::PlusY), {0, 0.5f, 0}));
    CHECK(near(top(edit::ExtrudeAim::MinusY), {0, -0.5f, 0}));
    CHECK(near(top(edit::ExtrudeAim::PlusZ), {0, 0, 0.5f}));
    CHECK(near(top(edit::ExtrudeAim::MinusZ), {0, 0, -0.5f}));
    tools.extrudePicked = Vector3f{0.6f, 0, 0.8f};
    CHECK(near(top(edit::ExtrudeAim::Custom), {0.3f, 0, 0.4f}));

    // What the rings or a pick give is the axis it is on, else its own.
    edit::ExtrudeAim aim = edit::ExtrudeAim::Normal;
    Vector3f custom{0, 0, 1};
    edit::AimExtrude(aim, custom, {0, -3, 0});
    CHECK(aim == edit::ExtrudeAim::MinusY);
    edit::AimExtrude(aim, custom, {0, 0, 2});
    CHECK(aim == edit::ExtrudeAim::PlusZ);
    edit::AimExtrude(aim, custom, {3, 0, 4});
    CHECK(aim == edit::ExtrudeAim::Custom);
    CHECK(near(edit::ExtrudeWay(aim, custom), {0.6f, 0, 0.8f}));
}

namespace {

/// The session on its own views, as the overlay has them, with faces hidden.
struct HidingBench {
    edit::EditSession session{Import(), wem::ProfileId::Wc3Classic};
    std::vector<u8> offered;

    HidingBench() {
        Follow();
    }
    /// A frame: the views, then what is hidden.
    void Follow() {
        offered.assign(session.Document().models[0].meshes.size(), 1);
        edit::RefreshElementViews(session, edit::SessionElementViews(session), offered, {.prepareNow = true});
        edit::FollowHiddenFaces(session);
    }
    edit::ElementScope Scope() {
        return {session, edit::SessionElementViews(session), offered};
    }
    const wem::Mesh& View(u32 m) {
        return edit::SessionElementViews(session).Of(m)->View(session.Document().models[0], m);
    }
    /// The middle of each face of @p m at the places @p in says yes to.
    std::vector<u32> FacesWhere(u32 m, bool (*in)(const Vector3f&)) {
        std::vector<u32> faces;
        const wem::Mesh& mesh = View(m);
        for (u32 f = 0; f < mesh.topology().faceCount(); ++f)
            if (!mesh.topology().isDeleted(geom::FaceId(f)) && in(MiddleOf(mesh, f)))
                faces.push_back(f);
        return faces;
    }
    static Vector3f MiddleOf(const wem::Mesh& mesh, u32 face) {
        Vector3f sum{0, 0, 0};
        f32 count = 0;
        for (const geom::HalfedgeId h : mesh.topology().fh(geom::FaceId(face))) {
            sum = sum + PositionOf(mesh, mesh.topology().from(h).value());
            count += 1.0f;
        }
        return sum * (1.0f / count);
    }
    void Hide(u32 m, const std::vector<u32>& faces) {
        std::vector<u8> hidden(View(m).topology().faceCount(), 0);
        for (const u32 f : faces)
            hidden[f] = 1;
        edit::SetHiddenFaces(session, m, *edit::SessionElementViews(session).Of(m), hidden);
    }
    std::vector<u32> Hidden(u32 m) {
        const std::span<const u8> faces = session.State<edit::HiddenFaces>().Of(m);
        std::vector<u32> out;
        for (u32 f = 0; f < faces.size(); ++f)
            if (faces[f])
                out.push_back(f);
        return out;
    }
    void Select(u32 m, const std::vector<u32>& faces) {
        session.ElementPicksToChange().ClearAt(MeshLevel::Polygon);
        session.ElementPicksToChange().Of(m).polygons.SetAll(faces);
    }
};

// Mesh 0 is 3 x 2 quads: its left column is hidden, its right one worked on.
bool Left(const Vector3f& p) {
    return p.x < 1.0f;
}
bool Middle(const Vector3f& p) {
    return p.x > 1.0f && p.x < 2.0f;
}
bool Right(const Vector3f& p) {
    return p.x > 2.0f;
}

} // namespace

TEST_CASE("Hidden faces stay hidden through an edit, its preview, undo and redo", "[elements][hidden]") {
    HidingBench bench;
    bench.Hide(0, bench.FacesWhere(0, Left));
    REQUIRE(bench.Hidden(0).size() == 4);
    const auto left = [&] { return bench.Hidden(0) == bench.FacesWhere(0, Left) && bench.Hidden(0).size() == 4; };

    // A first edit, which writes the welded copy over the file's mesh.
    bench.Select(0, bench.FacesWhere(0, Right));
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Polygon, drag, wem::kInvalidIndex, wem::kInvalidIndex)
                      .Refused());
    bench.Follow();
    CHECK(left());
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0.25f, 0, 0}), std::nullopt, true);
    edit::EndMove(bench.Scope(), drag, false);
    bench.Follow();
    CHECK(left());

    // A preview that makes faces, planned again, given up, and applied.
    const auto extrude = [&](u32 rows) {
        bench.session.ElementToolState().extrudeSegments = rows;
        REQUIRE_FALSE(edit::BeginExtrude(bench.Scope(), MeshLevel::Polygon,
                                         edit::ExtrudeParamsOf(bench.session.ElementToolState()))
                          .Refused());
        bench.Follow();
        CHECK(left());
        edit::SetLiveAmount(bench.session, 0.5f);
        bench.Follow();
        CHECK(left());
    };
    const u32 before = bench.View(0).faceCount();
    bench.Select(0, bench.FacesWhere(0, Right));
    extrude(1);
    extrude(3);
    CHECK(bench.View(0).faceCount() > before);
    REQUIRE(bench.session.CancelLive());
    bench.Follow();
    CHECK(bench.View(0).faceCount() == before);
    CHECK(left());
    bench.Select(0, bench.FacesWhere(0, Right));
    extrude(2);
    REQUIRE(bench.session.ApplyLive());
    bench.Follow();
    CHECK(left());

    // Faces taken out renumber the ones after them.
    bench.Select(0, bench.FacesWhere(0, Middle));
    REQUIRE_FALSE(edit::RunDelete(bench.Scope(), MeshLevel::Polygon).Refused());
    bench.Follow();
    CHECK(left());
    const usize steps = bench.session.JournalSize();
    for (usize i = 0; i < steps; ++i) {
        REQUIRE(bench.session.Undo());
        bench.Follow();
        CHECK(left());
    }
    for (usize i = 0; i < steps; ++i) {
        REQUIRE(bench.session.Redo());
        bench.Follow();
        CHECK(left());
    }
    // Several at once, with no frame between.
    while (bench.session.Undo()) {
    }
    bench.Follow();
    CHECK(left());

    CHECK(edit::ShowHiddenFaces(bench.session));
    CHECK(bench.Hidden(0).empty());
    CHECK_FALSE(edit::ShowHiddenFaces(bench.session));
}

TEST_CASE("An edit that remakes hidden faces leaves them hidden and what it adds shown", "[elements][hidden]") {
    HidingBench bench;
    bench.Hide(0, bench.FacesWhere(0, Left));
    const auto allOf = [&](bool (*in)(const Vector3f&)) {
        bench.Select(0, bench.FacesWhere(0, in));
    };

    SECTION("cut finer") {
        allOf([](const Vector3f&) { return true; });
        REQUIRE_FALSE(edit::RunSubdivide(bench.Scope(), MeshLevel::Polygon, {}).Refused());
        bench.Follow();
        CHECK(bench.Hidden(0).size() > 4);
        CHECK(bench.Hidden(0) == bench.FacesWhere(0, Left));
        REQUIRE(bench.session.Undo());
        bench.Follow();
        CHECK(bench.Hidden(0) == bench.FacesWhere(0, Left));
    }
    SECTION("the edge they share with a shown face cut in two") {
        // The faces beside it get a corner more, and are the faces they were.
        const wem::Mesh& mesh = bench.View(0);
        u32 shared = wem::kInvalidIndex;
        for (u32 e = 0; e < mesh.topology().edgeCount(); ++e) {
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            const Vector3f a = PositionOf(mesh, mesh.topology().from(h).value());
            const Vector3f b = PositionOf(mesh, mesh.topology().to(h).value());
            if (a.x == 1.0f && b.x == 1.0f && std::min(a.y, b.y) == 0.0f)
                shared = e;
        }
        REQUIRE(shared != wem::kInvalidIndex);
        REQUIRE_FALSE(edit::RunInsertVertex(bench.Scope(), 0, shared, 0.5f).Refused());
        bench.Follow();
        CHECK(bench.Hidden(0) == bench.FacesWhere(0, Left));
    }
    SECTION("deleted, and brought back") {
        allOf(Left);
        REQUIRE_FALSE(edit::RunDelete(bench.Scope(), MeshLevel::Polygon).Refused());
        bench.Follow();
        CHECK(bench.Hidden(0).empty());
        REQUIRE(bench.session.Undo());
        bench.Follow();
        CHECK(bench.Hidden(0).size() == 4);
        CHECK(bench.Hidden(0) == bench.FacesWhere(0, Left));
    }
}

TEST_CASE("Hidden faces follow a merge, a deleted mesh and their undo", "[elements][hidden]") {
    HidingBench bench;
    wem::Document& document = bench.session.Document();
    const auto low = [](const Vector3f& p) { return p.y < 0.5f; };
    bench.Hide(1, bench.FacesWhere(1, low));
    const usize hidden = bench.Hidden(1).size();
    REQUIRE(hidden == 2);

    SECTION("merged") {
        bench.Hide(0, bench.FacesWhere(0, Left));
        edit::IndexSelection both;
        both.SetAll({0, 1});
        REQUIRE(bench.session.Commit(edit::MergeMeshes(document, 0, both)));
        bench.Follow();
        CHECK(bench.Hidden(0).size() == 4 + hidden);
        REQUIRE(bench.session.Undo());
        bench.Follow();
        CHECK(bench.Hidden(0) == bench.FacesWhere(0, Left));
        CHECK(bench.Hidden(1) == bench.FacesWhere(1, low));
    }
    SECTION("deleted, and the other one numbered down") {
        REQUIRE(bench.session.Commit(edit::RemoveMeshes(document, 0, {0})));
        bench.Follow();
        CHECK(bench.Hidden(0) == bench.FacesWhere(0, low));
        REQUIRE(bench.session.Undo());
        bench.Follow();
        CHECK(bench.Hidden(0).empty());
        CHECK(bench.Hidden(1) == bench.FacesWhere(1, low));
    }
    SECTION("deleted itself") {
        REQUIRE(bench.session.Commit(edit::RemoveMeshes(document, 0, {1})));
        bench.Follow();
        CHECK(bench.Hidden(0).empty());
        REQUIRE(bench.session.Undo());
        bench.Follow();
        CHECK(bench.Hidden(1) == bench.FacesWhere(1, low));
    }
}

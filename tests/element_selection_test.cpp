// G26, the element levels' selections (EDIT_MODE_MODELLING_DESIGN.md §4.2,
// §4.3, §6.2; EDIT_MODE_MODELLING_PLAN.md MV1).
//
// The commands over a prepared view of an imported `.mdx` grid; a vertex
// selecting its whole point; a selection made in the view naming the same
// elements once an edit prepares the document itself; the retention rule a
// Skin weight edit trips; when the element flags are sent; and, on the HD
// footman once To Quads has joined its body, a loop running round the torso.

#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/select_combine.h"
#include "edit/skin_print.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/ops.h>
#include <whiteout/models/wem/geometry/topology.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <numbers>
#include <utility>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using edit::ElementCommand;
using edit::MeshLevel;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace mdx = ::whiteout::mdx;

namespace {

/// @p columns x @p rows unit quads, as two triangles each. @p seam: the
/// vertices at x = seam are doubled for the quads to their right, with a
/// shifted UV. @p splitBone: the doubles keep their UV and bind bone 1.
mdx::Geoset Grid(u32 columns, u32 rows, i32 seam = -1, bool splitBone = false) {
    mdx::Geoset g;
    std::vector<Vector2f> uvs;
    const auto add = [&](u32 x, u32 y, f32 u, u8 group) {
        g.vertexPositions.push_back(Vector3f{static_cast<f32>(x), static_cast<f32>(y), 0});
        g.vertexNormals.push_back(Vector3f{0, 0, 1});
        g.vertexGroups.push_back(group);
        uvs.push_back({u, static_cast<f32>(y) / static_cast<f32>(rows)});
        return static_cast<u16>(g.vertexPositions.size() - 1);
    };
    // left[y][x]: the copy a quad to the right of column x uses; right[y][x]:
    // the one a quad to its left uses.
    std::vector<std::vector<u16>> left(rows + 1), right(rows + 1);
    for (u32 y = 0; y <= rows; ++y) {
        for (u32 x = 0; x <= columns; ++x) {
            const f32 u = static_cast<f32>(x) / static_cast<f32>(columns);
            right[y].push_back(add(x, y, u, 0));
            left[y].push_back(right[y].back());
            if (static_cast<i32>(x) == seam)
                left[y].back() = add(x, y, splitBone ? u : u + 0.5f, splitBone ? 1 : 0);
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

/// Joins every quad's two triangles: dissolves each (x, y) - (x + 1, y + 1).
void JoinQuads(wem::Mesh& mesh, u32 columns, u32 rows) {
    for (u32 y = 0; y < rows; ++y)
        for (u32 x = 0; x < columns; ++x) {
            REQUIRE(mesh.ensureConnectivity().ok());
            const auto positions = std::as_const(mesh).attributes.get<const Vector3f>(geom::names::kPosition,
                                                                                      geom::Domain::Vertex);
            const geom::Topology& topology = std::as_const(mesh).topology();
            const Vector3f a{static_cast<f32>(x), static_cast<f32>(y), 0};
            const Vector3f b{static_cast<f32>(x + 1), static_cast<f32>(y + 1), 0};
            geom::HalfedgeId found;
            for (u32 va = 0; va < positions.size() && !found.valid(); ++va)
                for (u32 vb = 0; vb < positions.size() && !found.valid(); ++vb)
                    if (positions[va] == a && positions[vb] == b)
                        found = topology.findHalfedge(geom::VertexId(va), geom::VertexId(vb));
            REQUIRE(found.valid());
            REQUIRE(geom::DissolveEdge(mesh, geom::Topology::edge(found)));
            mesh.invalidateConnectivity();
        }
}

Vector3f At(const wem::Mesh& view, u32 vertex) {
    return view.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex)[vertex];
}

/// The edge of @p view between the points at @p a and @p b.
u32 EdgeAt(const wem::Mesh& view, Vector3f a, Vector3f b) {
    const geom::Topology& topology = view.topology();
    for (u32 e = 0; e < topology.edgeCount(); ++e) {
        const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
        const Vector3f p = At(view, topology.from(h).value()), q = At(view, topology.to(h).value());
        if ((p == a && q == b) || (p == b && q == a))
            return e;
    }
    return wem::kInvalidIndex;
}

/// The face of @p view whose corners' lowest is at @p corner.
u32 QuadAt(const wem::Mesh& view, u32 x, u32 y) {
    const geom::Topology& topology = view.topology();
    for (u32 f = 0; f < topology.faceCount(); ++f) {
        Vector3f lo{1e9f, 1e9f, 0};
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
            const Vector3f p = At(view, topology.to(h).value());
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), 0};
        }
        if (lo.x == static_cast<f32>(x) && lo.y == static_cast<f32>(y))
            return f;
    }
    return wem::kInvalidIndex;
}

Vector3f P(f32 x, f32 y) {
    return {x, y, 0};
}

std::vector<u8> ReadFile(const char* path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    return std::vector<u8>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

constexpr const char* kFootman =
    "C:/Projects/WhiteoutLib/Corpus/MDL/war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx";

/// @p loop's point pairs, each once (a crease the weld kept apart realises a
/// pair twice).
std::vector<std::pair<u32, u32>> PairsOf(const wem::Mesh& view, const wem::skinning::PointTable& points,
                                         const std::vector<u32>& loop) {
    std::vector<std::pair<u32, u32>> pairs;
    for (const u32 e : loop) {
        const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
        const u32 a = points.pointOfVertex(view.topology().from(h).value());
        const u32 b = points.pointOfVertex(view.topology().to(h).value());
        pairs.emplace_back(std::min(a, b), std::max(a, b));
    }
    std::sort(pairs.begin(), pairs.end());
    pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
    return pairs;
}

/// Whether @p pairs close into rings: every point on them has two.
bool Closed(const std::vector<std::pair<u32, u32>>& pairs) {
    std::vector<u32> ends;
    for (const auto& [a, b] : pairs) {
        ends.push_back(a);
        ends.push_back(b);
    }
    std::sort(ends.begin(), ends.end());
    for (usize i = 0; i < ends.size(); i += 2)
        if (ends[i] != ends[i + 1] || (i + 2 < ends.size() && ends[i + 2] == ends[i]))
            return false;
    return !ends.empty();
}

/// Whether @p pairs go all the way round the vertical line through @p axis:
/// seen from it, no gap between their points wider than a quarter turn.
bool Surrounds(const wem::Mesh& view, const wem::skinning::PointTable& points,
               const std::vector<std::pair<u32, u32>>& pairs, Vector3f axis) {
    std::vector<f32> angles;
    for (const auto& [a, b] : pairs)
        for (const u32 p : {a, b}) {
            const Vector3f at = At(view, points.membersOf(p).front()) - axis;
            angles.push_back(std::atan2(at.y, at.x));
        }
    std::sort(angles.begin(), angles.end());
    f32 gap = angles.front() + 2 * std::numbers::pi_v<f32> - angles.back();
    for (usize i = 1; i < angles.size(); ++i)
        gap = std::max(gap, angles[i] - angles[i - 1]);
    return gap < std::numbers::pi_v<f32> / 2;
}

} // namespace

TEST_CASE("Loop and Ring walk an imported mesh's triangles as the quads they cut", "[elements][selection]") {
    // As a game's file holds it: two triangles a quad, and nothing joined.
    wem::Document document = Import(Grid(5, 5));
    const edit::PreparedMesh prepared = edit::PrepareView(document.models[0].meshes[0], {});
    const wem::Mesh& view = *prepared.copy;
    REQUIRE(view.faceSet().faceCount() == 50u);
    edit::ElementSelection s;

    const u32 edge = EdgeAt(view, P(2, 2), P(3, 2));
    REQUIRE(edge != wem::kInvalidIndex);
    s.edges.Set(edge);
    CHECK(edit::RunElementCommand(s, MeshLevel::Edge, ElementCommand::Loop, view, prepared.points));
    CHECK(s.edges.Count() == 5);
    for (u32 x = 0; x < 5; ++x)
        CHECK(s.edges.Contains(EdgeAt(view, P(static_cast<f32>(x), 2), P(static_cast<f32>(x + 1), 2))));
    s.edges.Set(edge);
    CHECK(edit::RunElementCommand(s, MeshLevel::Edge, ElementCommand::Ring, view, prepared.points));
    CHECK(s.edges.Count() == 6);
    for (u32 y = 0; y <= 5; ++y)
        CHECK(s.edges.Contains(EdgeAt(view, P(2, static_cast<f32>(y)), P(3, static_cast<f32>(y)))));
    CHECK(edit::ElementsOfDoubleClick(MeshLevel::Edge, edge, view, prepared.points).size() == 5);

    // A face loop through the edge two triangles share: both triangles of
    // every quad in the column.
    const geom::Topology& topology = view.topology();
    const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(edge), 0);
    s.polygons.SetAll({std::min(topology.face(h).value(), topology.face(topology.opposite(h)).value()),
                       std::max(topology.face(h).value(), topology.face(topology.opposite(h)).value())});
    CHECK(edit::RunElementCommand(s, MeshLevel::Polygon, ElementCommand::Loop, view, prepared.points));
    CHECK(s.polygons.Count() == 10);

    // The cut across a quad has no ring, and its loop is the cuts that carry
    // it straight on: here every quad is cut the same way, corner to corner.
    const u32 cut = EdgeAt(view, P(2, 2), P(3, 3));
    REQUIRE(cut != wem::kInvalidIndex);
    s.edges.Set(cut);
    CHECK_FALSE(edit::RunElementCommand(s, MeshLevel::Edge, ElementCommand::Ring, view, prepared.points));
    CHECK(s.edges.Items() == std::vector<u32>{cut});
    CHECK(edit::RunElementCommand(s, MeshLevel::Edge, ElementCommand::Loop, view, prepared.points));
    CHECK(s.edges.Count() == 5);
    for (u32 i = 0; i < 5; ++i)
        CHECK(s.edges.Contains(EdgeAt(view, P(static_cast<f32>(i), static_cast<f32>(i)),
                                      P(static_cast<f32>(i + 1), static_cast<f32>(i + 1)))));
}

TEST_CASE("The level commands run over the prepared view", "[elements][selection]") {
    // Five by five, so a face in the middle has a full ring of faces round it
    // and one more: at the rim nothing unselected is beside a face, and a
    // Shrink keeps it.
    wem::Document document = Import(Grid(5, 5));
    wem::Mesh& mesh = document.models[0].meshes[0];
    JoinQuads(mesh, 5, 5);
    const edit::PreparedMesh prepared = edit::PrepareView(mesh, {});
    const wem::Mesh& view = *prepared.copy;
    REQUIRE(view.faceSet().faceCount() == 25u);
    edit::ElementSelection s;

    // Polygons: All, None, Invert, Grow and Shrink.
    CHECK(edit::RunElementCommand(s, MeshLevel::Polygon, ElementCommand::All, view, prepared.points));
    CHECK(s.polygons.Count() == 25);
    CHECK_FALSE(edit::RunElementCommand(s, MeshLevel::Polygon, ElementCommand::All, view, prepared.points));
    CHECK(edit::RunElementCommand(s, MeshLevel::Polygon, ElementCommand::None, view, prepared.points));
    CHECK(s.polygons.Empty());
    const u32 middle = QuadAt(view, 2, 2);
    REQUIRE(middle != wem::kInvalidIndex);
    s.polygons.Set(middle);
    CHECK(edit::RunElementCommand(s, MeshLevel::Polygon, ElementCommand::Grow, view, prepared.points));
    CHECK(s.polygons.Count() == 9); // every face touching its points
    CHECK(s.polygons.Primary() == middle);
    CHECK(edit::RunElementCommand(s, MeshLevel::Polygon, ElementCommand::Shrink, view, prepared.points));
    CHECK(s.polygons.Items() == std::vector<u32>{middle});
    CHECK(edit::RunElementCommand(s, MeshLevel::Polygon, ElementCommand::Invert, view, prepared.points));
    CHECK(s.polygons.Count() == 24);
    CHECK_FALSE(s.polygons.Contains(middle));

    // A face loop through two neighbours: their row.
    s.polygons.SetAll({QuadAt(view, 2, 2), QuadAt(view, 3, 2)});
    CHECK(edit::RunElementCommand(s, MeshLevel::Polygon, ElementCommand::Loop, view, prepared.points));
    CHECK(s.polygons.Count() == 5);
    for (u32 x = 0; x < 5; ++x)
        CHECK(s.polygons.Contains(QuadAt(view, x, 2)));

    // Edges: a loop runs along its line, a ring across its quads.
    const u32 edge = EdgeAt(view, P(2, 2), P(3, 2));
    REQUIRE(edge != wem::kInvalidIndex);
    s.edges.Set(edge);
    CHECK(edit::RunElementCommand(s, MeshLevel::Edge, ElementCommand::Loop, view, prepared.points));
    CHECK(s.edges.Count() == 5);
    for (const u32 e : s.edges.Items()) {
        const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
        CHECK(At(view, view.topology().from(h).value()).y == 2.0f);
        CHECK(At(view, view.topology().to(h).value()).y == 2.0f);
    }
    s.edges.Set(edge);
    CHECK(edit::RunElementCommand(s, MeshLevel::Edge, ElementCommand::Ring, view, prepared.points));
    CHECK(s.edges.Count() == 6);
    for (u32 y = 0; y <= 5; ++y)
        CHECK(s.edges.Contains(EdgeAt(view, P(2, static_cast<f32>(y)), P(3, static_cast<f32>(y)))));
    // A ring is the Edge level's alone.
    CHECK_FALSE(edit::RunElementCommand(s, MeshLevel::Polygon, ElementCommand::Ring, view, prepared.points));
    // A double-click at the Edge level is the loop.
    CHECK(edit::ElementsOfDoubleClick(MeshLevel::Edge, edge, view, prepared.points).size() == 5);

    // A border edge picks its whole loop: the grid's rim.
    const u32 rim = EdgeAt(view, P(0, 0), P(1, 0));
    REQUIRE(rim != wem::kInvalidIndex);
    CHECK(edit::ElementsOfPick(MeshLevel::Border, rim, view, prepared.points).size() == 20);
    CHECK(edit::ElementsOfPick(MeshLevel::Border, edge, view, prepared.points).empty());

    // Linked from one vertex: the whole grid.
    s.vertices.Set(0);
    CHECK(edit::RunElementCommand(s, MeshLevel::Vertex, ElementCommand::Linked, view, prepared.points));
    CHECK(s.vertices.Count() == 36);

    // Convert: a face's points, then the edges it encloses, never the rest.
    s.polygons.Set(middle);
    CHECK(edit::ConvertElementSelection(s, MeshLevel::Polygon, MeshLevel::Vertex, false, view, prepared.points));
    CHECK(s.vertices.Count() == 4);
    CHECK(edit::ConvertElementSelection(s, MeshLevel::Vertex, MeshLevel::Edge, true, view, prepared.points));
    CHECK(s.edges.Count() == 4);
    CHECK(edit::ConvertElementSelection(s, MeshLevel::Vertex, MeshLevel::Edge, false, view, prepared.points));
    CHECK(s.edges.Count() == 12); // every edge with a selected end
    // Nothing changes at a level that is the same, or the whole-mesh level.
    CHECK_FALSE(edit::ConvertElementSelection(s, MeshLevel::Edge, MeshLevel::Edge, false, view, prepared.points));
    CHECK_FALSE(edit::RunElementCommand(s, MeshLevel::Mesh, ElementCommand::All, view, prepared.points));
}

TEST_CASE("A vertex selects every member of its point", "[elements][selection]") {
    wem::Document document = Import(Grid(2, 1, /*seam=*/1, /*splitBone=*/true));
    wem::Mesh& mesh = document.models[0].meshes[0];
    JoinQuads(mesh, 2, 1);
    const edit::PreparedMesh prepared = edit::PrepareView(mesh, {});
    const wem::Mesh& view = *prepared.copy;
    // Bound apart, the seam's copies stay apart in the view: two points of two.
    REQUIRE(view.vertexCount() == 8u);
    REQUIRE(prepared.points.pointCount == 6u);
    edit::ElementSelection s;
    // A face on the left has only the column's left copies; its points bring
    // the twins.
    const u32 face = QuadAt(view, 0, 0);
    REQUIRE(face != wem::kInvalidIndex);
    s.polygons.Set(face);
    CHECK(edit::ConvertElementSelection(s, MeshLevel::Polygon, MeshLevel::Vertex, false, view, prepared.points));
    CHECK(s.vertices.Count() == 6);
    // And a combine takes a point's members as one thing: a toggle never
    // splits it.
    const u32 twin = prepared.points.pointOfVertex(s.vertices.Items().back());
    const std::vector<u32> members = edit::ElementsOfPick(MeshLevel::Vertex, twin, view, prepared.points);
    edit::ElementSelection t;
    CHECK(edit::CombineElements(t, MeshLevel::Vertex,
                                edit::CombineOf(false, false, edit::SelectGesture::Click), members));
    CHECK(t.vertices.Count() == members.size());
    CHECK_FALSE(edit::CombineElements(t, MeshLevel::Vertex,
                                      edit::CombineOf(true, false, edit::SelectGesture::Click), members));
    CHECK(t.vertices.Empty());
}

TEST_CASE("A selection names the same elements after the first edit prepares", "[elements][selection]") {
    // The first edit prepares the document itself (§4.2): its numbering must be
    // the view's, or a selection made before it lands on other elements.
    wem::Document document = Import(Grid(3, 2, /*seam=*/2));
    wem::Mesh& mesh = document.models[0].meshes[0];
    JoinQuads(mesh, 3, 2);
    const edit::PreparedMesh prepared = edit::PrepareView(mesh, {});
    const wem::Mesh& view = *prepared.copy;
    REQUIRE(prepared.report.verticesWelded > 0u);
    REQUIRE_FALSE(geom::IsModelled(mesh));

    geom::PrepareForModelling(mesh);
    REQUIRE(mesh.ensureConnectivity().ok());
    REQUIRE(mesh.vertexCount() == view.vertexCount());
    for (u32 v = 0; v < view.vertexCount(); ++v)
        CHECK(At(mesh, v) == At(view, v));
    const geom::Topology& a = view.topology();
    const geom::Topology& b = std::as_const(mesh).topology();
    REQUIRE(a.faceCount() == b.faceCount());
    for (u32 f = 0; f < a.faceCount(); ++f) {
        std::vector<u32> ca, cb;
        for (const geom::HalfedgeId h : a.fh(geom::FaceId(f)))
            ca.push_back(a.to(h).value());
        for (const geom::HalfedgeId h : b.fh(geom::FaceId(f)))
            cb.push_back(b.to(h).value());
        CHECK(ca == cb);
    }
    REQUIRE(a.edgeCount() == b.edgeCount());
    for (u32 e = 0; e < a.edgeCount(); ++e) {
        const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
        CHECK(a.from(h).value() == b.from(h).value());
        CHECK(a.to(h).value() == b.to(h).value());
    }
}

TEST_CASE("A Skin weight edit moves the key and clears an unmodelled selection", "[elements][selection]") {
    wem::Document document = Import(Grid(2, 1));
    wem::Mesh& mesh = document.models[0].meshes[0];
    const u64 skeleton = edit::SkeletonPrint(document.models[0].nodes);
    const u64 before = edit::SkinPrint(mesh, skeleton, 0);
    CHECK(edit::SkinPrint(mesh, skeleton, 0) == before);
    // A geometry edit moves the topology counter, which the print mixes in:
    // the faces decide which geoset a vertex lands in (§7.2).
    CHECK(edit::SkinPrint(mesh, skeleton, 1) != before);
    REQUIRE_FALSE(mesh.skin.influences.empty());
    mesh.skin.influences[0].bone = mesh.skin.influences[0].bone == 0 ? 1u : 0u;
    const u64 after = edit::SkinPrint(mesh, skeleton, 0);
    CHECK(after != before);

    const edit::ViewKey have{.meshNumbering = 1, .topology = 2, .positions = 3, .skinPrint = before};
    edit::ViewKey want = have;
    CHECK(edit::SelectionSurvives(have, want, false, false));
    want.skinPrint = after;
    // Unmodelled: the weld reads the bindings, so its numbering may move.
    CHECK_FALSE(edit::SelectionSurvives(have, want, false, false));
    // Modelled: its numbering is its own, and a weight moves none of it.
    CHECK(edit::SelectionSurvives(have, want, true, false));
    want = have;
    want.positions = 4;
    CHECK_FALSE(edit::SelectionSurvives(have, want, false, false));
    CHECK(edit::SelectionSurvives(have, want, true, false));
    // Only geometry steps move a modelled mesh's topology, and each carries
    // its selection: the view keeps it.
    want.topology = 5;
    CHECK(edit::SelectionSurvives(have, want, true, false));
    // A geometry step set it at these counters (an undo back to the file's
    // mesh re-prepares the view): it stands on an unmodelled mesh too.
    CHECK_FALSE(edit::SelectionSurvives(have, want, false, false));
    CHECK(edit::SelectionSurvives(have, want, false, true));
    want = have;
    want.meshNumbering = 6;
    CHECK_FALSE(edit::SelectionSurvives(have, want, true, true));
}

TEST_CASE("Element flags are sent on a move and until they land", "[elements][selection]") {
    constexpr MeshLevel kEdge = MeshLevel::Edge;
    edit::FlagPublisher publisher;
    CHECK(publisher.Needs(0, 0, kEdge));
    publisher.Sent(0, 0, kEdge, false); // a geoset not yet uploaded refused
    CHECK(publisher.Needs(0, 0, kEdge));
    publisher.Sent(0, 0, kEdge, true);
    // Landed: nothing is sent while nothing moves.
    CHECK_FALSE(publisher.Needs(0, 0, kEdge));
    CHECK_FALSE(publisher.Needs(0, 0, kEdge));
    CHECK(publisher.Needs(1, 0, kEdge));               // the selection moved
    CHECK(publisher.Needs(0, 1, kEdge));               // the maps did
    CHECK(publisher.Needs(0, 0, MeshLevel::Polygon)); // the level did
    publisher.Sent(1, 1, kEdge, true);
    CHECK_FALSE(publisher.Needs(1, 1, kEdge));
}

TEST_CASE("On the HD footman a loop stops at poles and lengthens once joined", "[elements][selection][corpus]") {
    // MV1's done-when, as it turned out. A loop walks straight on through
    // points of four edges (R3.1, as Blender's and Max's do), and a file's mesh
    // is triangles, whose points mostly have six: on the view entering a level
    // makes, a double-click on the chest gets a few edges. To Quads (ML2's
    // tool; the viewer's in MV4) lengthens them, on the prepared copy, but
    // leaves a quarter of the triangles and their poles: no loop closes round
    // the torso. The figures go to the plan's As built. The document is never
    // touched.
    const std::vector<u8> bytes = ReadFile(kFootman);
    if (bytes.empty()) {
        WARN("no footman at " << kFootman);
        return;
    }
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    REQUIRE(imported.ok());
    const wem::Model& model = imported->models[0];
    u32 body = wem::kInvalidIndex;
    for (u32 m = 0; m < model.meshes.size(); ++m)
        if (model.meshes[m].lodLevel == 0 &&
            (body == wem::kInvalidIndex || model.meshes[m].faceCount() > model.meshes[body].faceCount()))
            body = m;
    REQUIRE(body != wem::kInvalidIndex);
    const wem::Mesh& document = model.meshes[body];
    const u32 vertices = document.vertexCount();
    const u32 faces = document.faceCount();

    edit::PreparedMesh prepared = edit::PrepareView(document, {});
    wem::Mesh& view = *prepared.copy;
    // Over every level edge in the torso's band (the middle of the body's
    // height, z up), as a user aiming at the chest would double-click: the
    // longest loop, and how many close round the band's axis.
    struct Loops {
        usize longest = 0;
        u32 rings = 0;
    };
    const auto loopsOf = [&](const wem::skinning::PointTable& points) {
        Vector3f lo = At(view, 0), hi = lo;
        for (u32 v = 0; v < view.vertexCount(); ++v) {
            const Vector3f p = At(view, v);
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
        const f32 height = hi.z - lo.z;
        const f32 bandLo = lo.z + 0.5f * height, bandHi = lo.z + 0.7f * height;
        Vector3f axis{0, 0, 0};
        u32 inBand = 0;
        for (u32 v = 0; v < view.vertexCount(); ++v)
            if (At(view, v).z >= bandLo && At(view, v).z <= bandHi) {
                axis = axis + At(view, v);
                ++inBand;
            }
        axis = axis * (1.0f / static_cast<f32>(std::max(inBand, 1u)));
        Loops loops;
        const geom::Topology& topology = view.topology();
        for (u32 e = 0; e < topology.edgeCount(); ++e) {
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            const Vector3f a = At(view, topology.from(h).value()), b = At(view, topology.to(h).value());
            const Vector3f mid = (a + b) * 0.5f;
            // Interior ones: a border edge's double-click walks its border loop.
            if (topology.isBoundary(geom::EdgeId(e)) || mid.z < bandLo || mid.z > bandHi ||
                std::abs(b.z - a.z) > 0.3f * (b - a).length())
                continue;
            const std::vector<u32> loop = edit::ElementsOfDoubleClick(MeshLevel::Edge, e, view, points);
            const std::vector<std::pair<u32, u32>> pairs = PairsOf(view, points, loop);
            loops.longest = std::max(loops.longest, pairs.size());
            if (pairs.size() >= 8 && Closed(pairs) && Surrounds(view, points, pairs, axis))
                ++loops.rings;
        }
        return loops;
    };
    const Loops before = loopsOf(prepared.points);
    CHECK(before.rings == 0);

    geom::ElementSet all;
    for (u32 f = 0; f < view.topology().faceCount(); ++f)
        if (!view.topology().isDeleted(geom::FaceId(f)))
            all.faces.push_back(f);
    geom::ModelPlan plan = geom::PlanJoinTriangles(view, prepared.points, all);
    REQUIRE_FALSE(plan.refused());
    geom::FinishTool(view, plan);
    REQUIRE(view.ensureConnectivity().ok());
    const Loops after = loopsOf(wem::skinning::BuildPointTable(view));
    INFO(faces << " triangles, " << plan.changed << " joins; the longest chest loop " << before.longest
               << " edges before, " << after.longest << " after; " << after.rings << " close round it");
    CHECK(after.longest > before.longest);

    // Nothing of the document moved.
    CHECK(document.vertexCount() == vertices);
    CHECK(document.faceCount() == faces);
    CHECK_FALSE(geom::IsModelled(document));
}

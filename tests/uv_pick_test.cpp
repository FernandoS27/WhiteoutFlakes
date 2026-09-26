// U8 -- the UV window's pick (EDIT_MODE_UV_DESIGN.md §10.2; EDIT_MODE_UV_PLAN.md
// §13.3): the seam-vertex rule in UV space and through the 3D face, a stack
// picked whole, and the marquee at every level.

#include "edit/element_view.h"
#include "edit/uv_pick.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/seams.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

namespace {

/// Quads from @p positions, each corner's set-0 UV its position's xy scaled by
/// @p uvScale, with connectivity.
wem::Mesh Quads(const std::vector<Vector3f>& positions, const std::vector<std::vector<u32>>& faces,
                const std::vector<std::vector<Vector2f>>& uvs) {
    geom::FaceSet set;
    set.vertexCount = static_cast<u32>(positions.size());
    for (const std::vector<u32>& f : faces)
        set.addFace(f);
    wem::Mesh mesh;
    mesh.setFaceSet(set);
    const std::span<Vector3f> at =
        mesh.attributes.getOrCreate<Vector3f>(geom::names::kPosition, geom::Domain::Vertex, geom::AttrType::F32x3);
    std::copy(positions.begin(), positions.end(), at.begin());
    REQUIRE(mesh.ensureConnectivity().ok());
    mesh.sections.emplace_back();
    const std::span<Vector2f> uv0 =
        mesh.attributes.getOrCreate<Vector2f>(geom::names::uv(0), geom::Domain::Halfedge, geom::AttrType::F32x2);
    const geom::Topology& topology = std::as_const(mesh).topology();
    for (u32 f = 0; f < faces.size(); ++f) {
        u32 c = 0;
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
            uv0[h.index()] = uvs[f][c++];
    }
    return mesh;
}

/// Two quads side by side, one UV sheet over [0, 2] x [0, 1], the middle edge
/// marked: two islands that still meet, their wedges on top of each other.
wem::Mesh MarkedPair() {
    wem::Mesh mesh = Quads({{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {0, 1, 0}, {1, 1, 0}, {2, 1, 0}},
                           {{0, 1, 4, 3}, {1, 2, 5, 4}},
                           {{{0, 0}, {1, 0}, {1, 1}, {0, 1}}, {{1, 0}, {2, 0}, {2, 1}, {1, 1}}});
    uv::EnsureUvSet(mesh, 0);
    const geom::HalfedgeId h = mesh.topology().findHalfedge(geom::VertexId(1), geom::VertexId(4));
    REQUIRE(h.valid());
    const geom::EdgeId middle[] = {geom::Topology::edge(h)};
    uv::ApplyMarks(mesh, 0, middle, true);
    return mesh;
}

u32 FaceOfCorner(const wem::Mesh& mesh, u32 corner) {
    return mesh.topology().face(geom::HalfedgeId(corner)).value();
}

} // namespace

TEST_CASE("uv pick: a seam vertex is the wedge of the island under the pointer", "[edit][uv][pick]") {
    const wem::Mesh mesh = MarkedPair();
    const edit::UvPickTarget target = edit::MakeUvPickTarget(mesh, 0, 0);
    REQUIRE(target.islands.count == 2u);
    const edit::UvPickTarget targets[] = {target};
    // At (1, 1), a hair into the right quad: the right island's wedge.
    const edit::UvPickResult right = edit::PickUvAt(targets, Vector2f{1.01f, 0.99f}, 8.0f, 6.0f, 100.0f, edit::UvLevel::Vertex);
    REQUIRE_FALSE(right.empty());
    for (const u32 c : right.elements)
        CHECK(FaceOfCorner(mesh, c) == 1u);
    // And a hair into the left: the left one's.
    const edit::UvPickResult left = edit::PickUvAt(targets, Vector2f{0.99f, 0.99f}, 8.0f, 6.0f, 100.0f, edit::UvLevel::Vertex);
    REQUIRE_FALSE(left.empty());
    for (const u32 c : left.elements)
        CHECK(FaceOfCorner(mesh, c) == 0u);

    // The 3D view reaches the same rule through the face under the pointer.
    const u32 throughRight = edit::WedgeThroughFace(mesh, target.islands, 1, 4);
    const u32 throughLeft = edit::WedgeThroughFace(mesh, target.islands, 0, 4);
    CHECK(throughRight != throughLeft);
    CHECK(target.islands.wedgeIsland[throughRight] == target.islands.islandOf(1));
}

TEST_CASE("uv pick: a stack is picked whole at the Island level", "[edit][uv][pick]") {
    // Two quads apart in 3D with the same UVs: the corpus's mirror twins.
    const std::vector<Vector2f> tile = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const wem::Mesh mesh = Quads({{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {5, 0, 0}, {6, 0, 0}, {6, 1, 0}, {5, 1, 0}},
                                 {{0, 1, 2, 3}, {4, 5, 6, 7}}, {tile, tile});
    const edit::UvPickTarget targets[] = {edit::MakeUvPickTarget(mesh, 0, 0)};
    REQUIRE(targets[0].islands.count == 2u);
    const edit::UvPickResult island = edit::PickUvAt(targets, Vector2f{0.5f, 0.5f}, 8.0f, 6.0f, 100.0f, edit::UvLevel::Island);
    CHECK(island.elements == std::vector<u32>{0, 1});
    // The Face level takes the one face under the pointer.
    const edit::UvPickResult face = edit::PickUvAt(targets, Vector2f{0.5f, 0.5f}, 8.0f, 6.0f, 100.0f, edit::UvLevel::Face);
    CHECK(face.elements.size() == 1u);
}

TEST_CASE("uv pick: the marquee at every level", "[edit][uv][pick]") {
    const wem::Mesh mesh = MarkedPair();
    const edit::UvPickTarget targets[] = {edit::MakeUvPickTarget(mesh, 0, 0)};
    // Round the left quad and a little past its right edge.
    const Vector2f box[] = {{-0.1f, -0.1f}, {1.1f, -0.1f}, {1.1f, 1.1f}, {-0.1f, 1.1f}};

    const std::vector<edit::UvPickResult> vertices = edit::PickUvInPolygon(targets, box, edit::UvLevel::Vertex);
    REQUIRE(vertices.size() == 1u);
    // Every corner of the left quad, and the right quad's two on the middle
    // edge, whose wedges are inside too.
    CHECK(vertices[0].elements.size() == 6u);

    const std::vector<edit::UvPickResult> edges = edit::PickUvInPolygon(targets, box, edit::UvLevel::Edge);
    REQUIRE(edges.size() == 1u);
    // The left quad's four, and the right side of the marked middle edge.
    CHECK(edges[0].elements.size() == 5u);

    const std::vector<edit::UvPickResult> faces = edit::PickUvInPolygon(targets, box, edit::UvLevel::Face);
    REQUIRE(faces.size() == 1u);
    CHECK(faces[0].elements == std::vector<u32>{0});

    const std::vector<edit::UvPickResult> islands = edit::PickUvInPolygon(targets, box, edit::UvLevel::Island);
    REQUIRE(islands.size() == 1u);
    // Any face touching the box brings its island: both, here.
    CHECK(islands[0].elements == std::vector<u32>{0, 1});
}

// ---- The 3D view (EDIT_MODE_UV_REDESIGN.md §6.4, §14.4) --------------------------

namespace {

// An orthographic camera down -Z, 200 pixels to a unit, centred on the sheet.
constexpr f32 kScale = 0.4f;
constexpr f32 kCx = 1.5f;
constexpr f32 kCy = 1.5f;

edit::PickView ViewAt(f32 x, f32 y) {
    edit::PickView v;
    v.viewProjection = Matrix44f::identity();
    v.viewProjection.data[0][0] = kScale;
    v.viewProjection.data[3][0] = -kCx * kScale;
    v.viewProjection.data[1][1] = kScale;
    v.viewProjection.data[3][1] = -kCy * kScale;
    v.viewProjection.data[2][2] = 0.01f;
    v.viewport = {1000.0f, 1000.0f};
    const Vector2f n{(x - kCx) * kScale, (y - kCy) * kScale};
    v.pointer = {(n.x * 0.5f + 0.5f) * 1000.0f, (0.5f - n.y * 0.5f) * 1000.0f};
    v.origin = {x, y, 10.0f};
    v.direction = {0, 0, -1};
    v.eye = {kCx, kCy, 10.0f};
    return v;
}

/// A 3 x 3 sheet of quads over [0, 3]^2, set 0 the tile, prepared as a level
/// prepares it.
struct Sheet3 {
    edit::PreparedMesh prepared;
    edit::UvPickTarget target;
    std::vector<edit::PickTarget> targets;
    std::vector<edit::UvViewMesh> meshes;

    Sheet3() {
        std::vector<Vector3f> positions;
        for (u32 y = 0; y <= 3; ++y)
            for (u32 x = 0; x <= 3; ++x)
                positions.push_back({static_cast<f32>(x), static_cast<f32>(y), 0.0f});
        std::vector<std::vector<u32>> faces;
        std::vector<std::vector<Vector2f>> uvs;
        for (u32 y = 0; y < 3; ++y)
            for (u32 x = 0; x < 3; ++x) {
                faces.push_back({y * 4 + x, y * 4 + x + 1, (y + 1) * 4 + x + 1, (y + 1) * 4 + x});
                const auto at = [](u32 u, u32 v) { return Vector2f{u / 3.0f, v / 3.0f}; };
                uvs.push_back({at(x, y), at(x + 1, y), at(x + 1, y + 1), at(x, y + 1)});
            }
        prepared = edit::PrepareView(Quads(positions, faces, uvs), {});
        target = edit::MakeUvPickTarget(*prepared.copy, 0, 0);
        targets = {{0, &prepared.points, &prepared.cast}};
        meshes = {{prepared.copy.get(), &prepared.points, &target}};
    }
    /// What a click takes at Auto, with or without a modifier held.
    edit::UvLevel AutoLevel(f32 x, f32 y, edit::UvLevel current, bool modifier) const {
        const bool edge = edit::PickEdge(targets, ViewAt(x, y), false).Hit();
        return edit::ClickLevel(current, true, modifier, edge);
    }
};

} // namespace

TEST_CASE("uv pick: Auto takes an edge within reach and a face beyond it", "[edit][uv][pick]") {
    const Sheet3 sheet;
    // The edge at x = 1 is 5 pixels away at 1.025 and 7 at 1.035 (kPickEdgePixels
    // is 6).
    CHECK(sheet.AutoLevel(1.025f, 1.5f, edit::UvLevel::Face, false) == edit::UvLevel::Edge);
    CHECK(sheet.AutoLevel(1.035f, 1.5f, edit::UvLevel::Edge, false) == edit::UvLevel::Face);
    const edit::UvPickResult edge =
        edit::PickUvInView(sheet.targets, ViewAt(1.025f, 1.5f), sheet.meshes, edit::UvLevel::Edge, false);
    REQUIRE(edge.elements.size() == 1u);
    const edit::UvPickResult face =
        edit::PickUvInView(sheet.targets, ViewAt(1.035f, 1.5f), sheet.meshes, edit::UvLevel::Face, false);
    CHECK(face.elements == std::vector<u32>{4}); // the middle quad
}

TEST_CASE("uv pick: a modifier click never changes the level, nor does a held one", "[edit][uv][pick]") {
    const Sheet3 sheet;
    for (const edit::UvLevel current :
         {edit::UvLevel::Vertex, edit::UvLevel::Edge, edit::UvLevel::Face, edit::UvLevel::Island}) {
        CHECK(sheet.AutoLevel(1.025f, 1.5f, current, true) == current);
        CHECK(sheet.AutoLevel(1.5f, 1.5f, current, true) == current);
        CHECK(edit::ClickLevel(current, false, false, true) == current);
        CHECK(edit::ClickLevel(current, false, false, false) == current);
    }
}

TEST_CASE("uv pick: the 3D double-click is the Mesh levels' loop and part", "[edit][uv][pick]") {
    const Sheet3 sheet;
    const wem::Mesh& view = *sheet.prepared.copy;
    // On the edge at x = 1: the Mesh levels' loop there, up the whole column,
    // as the UV edges a selection names.
    const edit::ElementPick hit = edit::PickEdge(sheet.targets, ViewAt(1.0f, 1.5f), false);
    REQUIRE(hit.Hit());
    const std::vector<u32> loop =
        edit::ElementsOfDoubleClick(edit::MeshLevel::Edge, hit.element, view, sheet.prepared.points);
    CHECK(loop.size() == 3u);
    const edit::UvPickResult picked =
        edit::PickUvInView(sheet.targets, ViewAt(1.0f, 1.5f), sheet.meshes, edit::UvLevel::Edge, true);
    CHECK(picked.elements == edit::UvSidesOfEdges(view, sheet.target.islands, loop));
    // Inside a face: the connected part, every face of the sheet.
    const edit::UvPickResult part =
        edit::PickUvInView(sheet.targets, ViewAt(1.5f, 1.5f), sheet.meshes, edit::UvLevel::Face, true);
    CHECK(part.elements.size() == 9u);
}

TEST_CASE("uv pick: the 3D marquee takes faces, and whole islands at the Island level", "[edit][uv][pick]") {
    const Sheet3 sheet;
    // Round the middle quad: pixels to NDC by hand, the camera's.
    const auto ndc = [](f32 x, f32 y) { return Vector2f{(x - kCx) * kScale, (y - kCy) * kScale}; };
    const Vector2f box[] = {ndc(0.9f, 0.9f), ndc(2.1f, 0.9f), ndc(2.1f, 2.1f), ndc(0.9f, 2.1f)};
    const std::vector<edit::UvPickResult> faces =
        edit::PickUvInViewPolygon(sheet.targets, ViewAt(1.5f, 1.5f), sheet.meshes, edit::UvLevel::Face, box);
    REQUIRE(faces.size() == 1u);
    CHECK(faces[0].elements == std::vector<u32>{4});
    const std::vector<edit::UvPickResult> islands =
        edit::PickUvInViewPolygon(sheet.targets, ViewAt(1.5f, 1.5f), sheet.meshes, edit::UvLevel::Island, box);
    REQUIRE(islands.size() == 1u);
    CHECK(islands[0].elements.size() == 9u);
}

namespace {

/// A 3 by 3 grid of quads over [0, 3]^2, one island, UV its position over 3.
wem::Mesh Grid() {
    std::vector<Vector3f> positions;
    for (u32 y = 0; y <= 3; ++y)
        for (u32 x = 0; x <= 3; ++x)
            positions.push_back({static_cast<f32>(x), static_cast<f32>(y), 0.0f});
    std::vector<std::vector<u32>> faces;
    std::vector<std::vector<Vector2f>> uvs;
    for (u32 y = 0; y < 3; ++y)
        for (u32 x = 0; x < 3; ++x) {
            const u32 v[4] = {y * 4 + x, y * 4 + x + 1, (y + 1) * 4 + x + 1, (y + 1) * 4 + x};
            faces.push_back({v[0], v[1], v[2], v[3]});
            std::vector<Vector2f> corner;
            for (const u32 i : v)
                corner.push_back({positions[i].x / 3.0f, positions[i].y / 3.0f});
            uvs.push_back(corner);
        }
    wem::Mesh mesh = Quads(positions, faces, uvs);
    uv::EnsureUvSet(mesh, 0);
    return mesh;
}

/// The sides as vertex pairs, lower first.
std::vector<std::pair<u32, u32>> PairsOf(const wem::Mesh& mesh, const std::vector<u32>& sides) {
    const geom::Topology& topology = mesh.topology();
    std::vector<std::pair<u32, u32>> out;
    for (const u32 s : sides) {
        const geom::HalfedgeId h(s);
        const u32 a = topology.from(h).value();
        const u32 b = topology.from(topology.next(h)).value();
        out.emplace_back(std::min(a, b), std::max(a, b));
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

TEST_CASE("uv pick: the window's loop on a border is the border all round", "[edit][uv][pick]") {
    const wem::Mesh mesh = Grid();
    const uv::UvIslands islands = uv::BuildUvIslands(mesh, 0);
    REQUIRE(islands.count == 1u);
    const geom::HalfedgeId h = mesh.topology().findHalfedge(geom::VertexId(1), geom::VertexId(2));
    REQUIRE(h.valid());
    const std::vector<u32> loop = edit::UvLoopInWindow(mesh, islands, h.value());
    // Twelve sides round the grid, and none inside it.
    CHECK(loop.size() == 12u);
    for (const auto& [a, b] : PairsOf(mesh, loop)) {
        const auto onBorder = [](u32 v) { return v % 4 == 0 || v % 4 == 3 || v / 4 == 0 || v / 4 == 3; };
        CHECK((onBorder(a) && onBorder(b)));
    }
}

TEST_CASE("uv pick: the window's loop inside an island is the grid line", "[edit][uv][pick]") {
    const wem::Mesh mesh = Grid();
    const uv::UvIslands islands = uv::BuildUvIslands(mesh, 0);
    // The middle of the line y = 1: on to both borders, and no further.
    const geom::HalfedgeId h = mesh.topology().findHalfedge(geom::VertexId(5), geom::VertexId(6));
    REQUIRE(h.valid());
    const std::vector<u32> loop = edit::UvLoopInWindow(mesh, islands, h.value());
    const std::vector<std::pair<u32, u32>> expected = {{4, 5}, {5, 6}, {6, 7}};
    CHECK(PairsOf(mesh, loop) == expected);
    // From either side of the edge, the same line.
    CHECK(edit::UvLoopInWindow(mesh, islands, mesh.topology().opposite(h).value()) == loop);
}

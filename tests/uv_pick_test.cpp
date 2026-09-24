// U8 -- the UV window's pick (EDIT_MODE_UV_DESIGN.md §10.2; EDIT_MODE_UV_PLAN.md
// §13.3): the seam-vertex rule in UV space and through the 3D face, a stack
// picked whole, and the marquee at every level.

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

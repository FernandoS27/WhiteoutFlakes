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
#include <array>
#include <cmath>
#include <cstring>
#include <span>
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
    const auto at =
        mesh.attributes.getOrCreate<Vector3f>(geom::names::kPosition, geom::Domain::Vertex, geom::AttrType::F32x3);
    std::copy(positions.begin(), positions.end(), at.begin());
    REQUIRE(mesh.ensureConnectivity().ok());
    mesh.sections.emplace_back();
    const auto uv0 =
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
    // Crossing: the left quad's four, the right side of the marked middle
    // edge, and the right quad's top and bottom, which the box reaches into.
    CHECK(edges[0].elements.size() == 7u);

    const std::vector<edit::UvPickResult> faces = edit::PickUvInPolygon(targets, box, edit::UvLevel::Face);
    REQUIRE(faces.size() == 1u);
    CHECK(faces[0].elements == std::vector<u32>{0, 1});
    // A box inside the left quad, holding no corner of it, still takes it.
    const Vector2f within[] = {{0.2f, 0.2f}, {0.8f, 0.2f}, {0.8f, 0.8f}, {0.2f, 0.8f}};
    const std::vector<edit::UvPickResult> inner = edit::PickUvInPolygon(targets, within, edit::UvLevel::Face);
    REQUIRE(inner.size() == 1u);
    CHECK(inner[0].elements == std::vector<u32>{0});

    const std::vector<edit::UvPickResult> islands = edit::PickUvInPolygon(targets, box, edit::UvLevel::Island);
    REQUIRE(islands.size() == 1u);
    // Any face touching the box brings its island: both, here.
    CHECK(islands[0].elements == std::vector<u32>{0, 1});
}

TEST_CASE("uv pick: the grid picks what a walk over every face picks", "[edit][uv][pick]") {
    // EDIT_MODE_UV_AUDIT.md W2: 12 x 12 quads laid out as three islands of
    // unequal size, one sheared, so cells hold faces of different islands.
    std::vector<Vector3f> positions;
    for (u32 y = 0; y <= 12; ++y)
        for (u32 x = 0; x <= 12; ++x)
            positions.push_back(Vector3f{static_cast<f32>(x), static_cast<f32>(y), 0.0f});
    std::vector<std::vector<u32>> faces;
    std::vector<std::vector<Vector2f>> uvs;
    for (u32 y = 0; y < 12; ++y)
        for (u32 x = 0; x < 12; ++x) {
            faces.push_back({y * 13 + x, y * 13 + x + 1, (y + 1) * 13 + x + 1, (y + 1) * 13 + x});
            const Vector2f offset = x < 6 ? Vector2f{0.0f, 0.0f} : y < 6 ? Vector2f{0.3f, 0.1f} : Vector2f{0.1f, 0.5f};
            std::vector<Vector2f> quad;
            for (const auto& [cx, cy] : {std::pair{x, y}, std::pair{x + 1, y}, std::pair{x + 1, y + 1}, std::pair{x, y + 1}})
                quad.push_back(Vector2f{cx / 24.0f + offset.x + (x >= 6 && y < 6 ? cy / 40.0f : 0.0f), cy / 24.0f + offset.y});
            uvs.push_back(quad);
        }
    const wem::Mesh mesh = Quads(positions, faces, uvs);
    const edit::UvPickTarget gridded = edit::MakeUvPickTarget(mesh, 0, 0);
    REQUIRE(gridded.gridColumns > 1u);
    REQUIRE(gridded.islands.count >= 3u);
    edit::UvPickTarget walked = gridded;
    walked.gridColumns = 0;
    walked.gridRows = 0;
    const edit::UvPickTarget a[] = {gridded};
    const edit::UvPickTarget b[] = {walked};
    u32 hits = 0;
    for (const f32 zoom : {60.0f, 400.0f, 3000.0f})
        for (u32 i = 0; i <= 60; ++i)
            for (u32 j = 0; j <= 60; ++j) {
                const Vector2f p{-0.05f + i * 0.021f, -0.05f + j * 0.021f};
                for (const edit::UvLevel level :
                     {edit::UvLevel::Vertex, edit::UvLevel::Edge, edit::UvLevel::Face, edit::UvLevel::Island}) {
                    const edit::UvPickResult x = edit::PickUvAt(a, p, 8.0f, 6.0f, zoom, level);
                    const edit::UvPickResult y = edit::PickUvAt(b, p, 8.0f, 6.0f, zoom, level);
                    INFO("at " << p.x << ", " << p.y << " zoom " << zoom << " level " << static_cast<u32>(level));
                    CHECK(x.elements == y.elements);
                    CHECK(x.primary == y.primary);
                    hits += x.empty() ? 0u : 1u;
                }
            }
    CHECK(hits > 1000u);
}

namespace {

/// Sheets of 4 x 4 quads apart in 3D, each a map of its own: the first two the
/// same map, a stack, the third beside them with a block of its quads lifted
/// off. A mark no solve has opened runs half way through the first.
wem::Mesh Sheets() {
    std::vector<Vector3f> positions;
    std::vector<std::vector<u32>> faces;
    std::vector<std::vector<Vector2f>> uvs;
    for (u32 sheet = 0; sheet < 3; ++sheet) {
        const u32 first = static_cast<u32>(positions.size());
        for (u32 y = 0; y <= 4; ++y)
            for (u32 x = 0; x <= 4; ++x)
                positions.push_back({static_cast<f32>(sheet) * 10.0f + static_cast<f32>(x), static_cast<f32>(y), 0});
        for (u32 y = 0; y < 4; ++y)
            for (u32 x = 0; x < 4; ++x) {
                const u32 a = first + y * 5 + x;
                faces.push_back({a, a + 1, a + 6, a + 5});
                const f32 left = sheet == 2 ? 0.5f : 0.0f;
                const f32 lift = sheet == 2 && x >= 2 && y < 2 ? 0.125f : 0.0f;
                const auto at = [&](u32 cx, u32 cy) {
                    return Vector2f{left + static_cast<f32>(cx) * 0.1f, lift + static_cast<f32>(cy) * 0.1f};
                };
                uvs.push_back({at(x, y), at(x + 1, y), at(x + 1, y + 1), at(x, y + 1)});
            }
    }
    wem::Mesh mesh = Quads(positions, faces, uvs);
    uv::EnsureUvSet(mesh, 0);
    std::vector<geom::EdgeId> marks;
    for (u32 y = 0; y < 2; ++y)
        marks.push_back(geom::Topology::edge(
            mesh.topology().findHalfedge(geom::VertexId(y * 5 + 2), geom::VertexId(y * 5 + 7))));
    uv::ApplyMarks(mesh, 0, marks, true);
    return mesh;
}

template <class T>
bool SameBits(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0);
}

/// Everything a target holds but its serials.
bool SameTarget(const edit::UvPickTarget& a, const edit::UvPickTarget& b) {
    return a.mesh == b.mesh && SameBits(a.wedgeUv, b.wedgeUv) && a.edgeHalfedge == b.edgeHalfedge &&
           a.edgeWedges == b.edgeWedges && a.faceOffsets == b.faceOffsets && a.faceWedges == b.faceWedges &&
           a.islands.count == b.islands.count && a.islands.islandOfFace == b.islands.islandOfFace &&
           a.islands.boundary == b.islands.boundary && a.islands.wedgeOfCorner == b.islands.wedgeOfCorner &&
           a.islands.wedgeCorners == b.islands.wedgeCorners && a.islands.wedgeIsland == b.islands.wedgeIsland &&
           a.stackOf == b.stackOf && a.meshEdges == b.meshEdges && a.faceEdges == b.faceEdges &&
           a.gridLow.x == b.gridLow.x && a.gridLow.y == b.gridLow.y && a.gridCell == b.gridCell &&
           a.gridColumns == b.gridColumns && a.gridRows == b.gridRows && a.gridOffsets == b.gridOffsets &&
           a.gridFaces == b.gridFaces && a.faceTwin == b.faceTwin && a.edgeTwin == b.edgeTwin &&
           a.wedgeTwin == b.wedgeTwin;
}

} // namespace

TEST_CASE("uv pick: a target moved with a drag is the one made again", "[edit][uv][pick][move]") {
    wem::Mesh mesh = Sheets();
    edit::UvPickTarget target = edit::MakeUvPickTarget(mesh, 0, 0);
    REQUIRE(target.islands.count == 4u);
    REQUIRE(target.stackOf[0] == target.stackOf[1]);
    REQUIRE(std::any_of(target.meshEdges.begin(), target.meshEdges.end(),
                        [](u8 state) { return (state & edit::UvPickTarget::kEdgePending) != 0; }));

    const auto cornersOfIsland = [&](u32 island) {
        std::vector<u32> out;
        for (u32 c = 0; c < target.islands.wedgeOfCorner.size(); ++c)
            if (const u32 w = target.islands.wedgeOfCorner[c];
                w != wem::kInvalidIndex && target.islands.wedgeIsland[w] == island)
                out.push_back(c);
        return out;
    };
    // Moves @p corners by @p by and brings the target along; whether it could be.
    u32 kept = 0;
    u32 refused = 0;
    const auto move = [&](const std::vector<u32>& corners, Vector2f by) {
        const auto uvs =
            mesh.attributes.getOrCreate<Vector2f>(geom::names::uv(0), geom::Domain::Halfedge, geom::AttrType::F32x2);
        for (const u32 c : corners)
            uvs[c] = uvs[c] + by;
        const edit::UvPickTarget before = target;
        const edit::UvPickTarget again = edit::MakeUvPickTarget(mesh, 0, 0);
        const bool moved = edit::MoveUvPickTarget(target, mesh, corners);
        CHECK(SameTarget(target, moved ? again : before));
        ++(moved ? kept : refused);
        target = again;
        return moved;
    };

    // An island over, and back onto its twin: no edge is cut or joined, and the
    // stack parts and meets again.
    const std::vector<u32> twin = cornersOfIsland(1);
    CHECK(move(twin, {1.0f, 0.0f}));
    CHECK(target.stackOf[0] != target.stackOf[1]);
    CHECK(move(twin, {-1.0f, 0.0f}));
    CHECK(target.stackOf[0] == target.stackOf[1]);
    // One side of the unopened mark: it is open now, and dashed no more.
    const u32 side = geom::Topology::halfedge(
                         geom::Topology::edge(mesh.topology().findHalfedge(geom::VertexId(2), geom::VertexId(7))), 0)
                         .value();
    CHECK_FALSE(move(edit::UvElementsOf(target, edit::UvLevel::Vertex, side), {0.01f, 0.0f}));
    // One corner of a wedge alone tears it.
    u32 shared = 0;
    while (target.islands.cornersOf(shared).size() < 2)
        ++shared;
    CHECK_FALSE(move({target.islands.cornersOf(shared).front()}, {0.0f, 0.25f}));

    // And whatever a drag may do, at every size, over and over.
    u32 seed = 20261225;
    const auto next = [&](u32 below) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % below;
    };
    for (u32 round = 0; round < 400; ++round) {
        // Torn to pieces nothing is left to tear.
        if (round % 8 == 0) {
            mesh = Sheets();
            target = edit::MakeUvPickTarget(mesh, 0, 0);
        }
        std::vector<u32> corners;
        if (const u32 kind = next(4); kind == 0) {
            corners = cornersOfIsland(next(target.islands.count));
        } else if (kind == 1) {
            for (u32 n = 1 + next(6); n != 0; --n) {
                const std::span<const u32> of = target.islands.cornersOf(next(target.islands.wedgeCount));
                corners.insert(corners.end(), of.begin(), of.end());
            }
        } else if (kind == 2) {
            for (u32 i = 0; i < target.islands.count; ++i) {
                const std::vector<u32> of = cornersOfIsland(i);
                corners.insert(corners.end(), of.begin(), of.end());
            }
        } else {
            const std::vector<u32> of = cornersOfIsland(next(target.islands.count));
            corners = {of[next(static_cast<u32>(of.size()))]};
        }
        std::sort(corners.begin(), corners.end());
        corners.erase(std::unique(corners.begin(), corners.end()), corners.end());
        // Sixteenths, so sides that part can meet again to the bit.
        move(corners, {(static_cast<f32>(next(5)) - 2.0f) * 0.0625f, (static_cast<f32>(next(5)) - 2.0f) * 0.0625f});
    }
    CHECK(kept > 50u);
    CHECK(refused > 50u);
}

TEST_CASE("uv pick: a mark that separates is a cut, one that slits waits dashed", "[edit][uv][pick]") {
    // EDIT_MODE_UV_AUDIT.md U4. The pair's middle mark parts two islands.
    const wem::Mesh pair = MarkedPair();
    const edit::UvPickTarget target = edit::MakeUvPickTarget(pair, 0, 0);
    const geom::HalfedgeId middle = pair.topology().findHalfedge(geom::VertexId(1), geom::VertexId(4));
    const u8 state = target.EdgeStateOf(geom::Topology::edge(middle).value());
    CHECK((state & edit::UvPickTarget::kEdgeMarked) != 0);
    CHECK((state & edit::UvPickTarget::kEdgeCut) != 0);
    CHECK((state & edit::UvPickTarget::kEdgePending) == 0);

    // Three quads in a row with the lower half of one inner edge marked: a
    // slit into one island, still agreeing, so it waits for Unwrap.
    wem::Mesh strip = Quads({{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {0, 1, 0}, {1, 1, 0}, {2, 1, 0}, {0, 2, 0}, {1, 2, 0}, {2, 2, 0}},
                            {{0, 1, 4, 3}, {1, 2, 5, 4}, {3, 4, 7, 6}, {4, 5, 8, 7}},
                            {{{0, 0}, {0.5f, 0}, {0.5f, 0.5f}, {0, 0.5f}},
                             {{0.5f, 0}, {1, 0}, {1, 0.5f}, {0.5f, 0.5f}},
                             {{0, 0.5f}, {0.5f, 0.5f}, {0.5f, 1}, {0, 1}},
                             {{0.5f, 0.5f}, {1, 0.5f}, {1, 1}, {0.5f, 1}}});
    uv::EnsureUvSet(strip, 0);
    const geom::HalfedgeId lower = strip.topology().findHalfedge(geom::VertexId(1), geom::VertexId(4));
    const geom::EdgeId slit[] = {geom::Topology::edge(lower)};
    uv::ApplyMarks(strip, 0, slit, true);
    const edit::UvPickTarget slitTarget = edit::MakeUvPickTarget(strip, 0, 0);
    REQUIRE(slitTarget.islands.count == 1u);
    const u8 waiting = slitTarget.EdgeStateOf(slit[0].value());
    CHECK((waiting & edit::UvPickTarget::kEdgePending) != 0);
    CHECK(edit::UvMarkPending(strip, slitTarget.islands, 0, slit[0].value()));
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
    /// What a click takes at Auto, with or without a modifier held: the
    /// overlay's own question (`UvOverlay::EdgeInReach`).
    edit::UvLevel AutoLevel(f32 x, f32 y, edit::UvLevel current, bool modifier) const {
        const edit::ElementPick pick = edit::PickEdge(targets, ViewAt(x, y), false);
        const bool edge = pick.Hit() && pick.pixels <= edit::ViewAutoEdgeReach(targets, ViewAt(x, y), meshes,
                                                                               edit::kUvAutoEdgePixels);
        return edit::ClickLevel(current, true, modifier, edge);
    }
};

} // namespace

TEST_CASE("uv pick: Auto takes an edge within reach and a face beyond it", "[edit][uv][pick]") {
    const Sheet3 sheet;
    // The edge at x = 1 is 5 pixels away at 1.025 and 7 at 1.035 (Auto's reach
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

TEST_CASE("uv pick: Auto's reach is a third of the face's inradius when that is less", "[edit][uv][pick]") {
    // EDIT_MODE_UV_AUDIT.md S3. Close up, a quad 200 pixels across leaves the
    // full six pixels; far out, at 10 pixels across, a third of its 5-pixel
    // inradius -- so a click 4 pixels from an edge takes the face.
    const Sheet3 sheet;
    CHECK(edit::ViewAutoEdgeReach(sheet.targets, ViewAt(1.5f, 1.5f), sheet.meshes, 6.0f) == 6.0f);
    edit::PickView distant = ViewAt(1.4f, 1.5f);
    constexpr f32 kFar = 0.02f;
    distant.viewProjection.data[0][0] = kFar;
    distant.viewProjection.data[3][0] = -kCx * kFar;
    distant.viewProjection.data[1][1] = kFar;
    distant.viewProjection.data[3][1] = -kCy * kFar;
    const Vector2f n{(1.4f - kCx) * kFar, (1.5f - kCy) * kFar};
    distant.pointer = {(n.x * 0.5f + 0.5f) * 1000.0f, (0.5f - n.y * 0.5f) * 1000.0f};
    const f32 reach = edit::ViewAutoEdgeReach(sheet.targets, distant, sheet.meshes, 6.0f);
    CHECK(std::abs(reach - 5.0f / 3.0f) < 0.05f);
    const edit::ElementPick edge = edit::PickEdge(sheet.targets, distant, false);
    REQUIRE(edge.Hit());
    CHECK(edge.pixels > reach);
    // So Auto's click there is the face's: the level, then the face it takes.
    CHECK(edit::ClickLevel(edit::UvLevel::Edge, true, false, edge.pixels <= reach) == edit::UvLevel::Face);
    const edit::UvPickResult face =
        edit::PickUvInView(sheet.targets, distant, sheet.meshes, edit::UvLevel::Face, false);
    CHECK(face.elements == std::vector<u32>{4});

    // The window's, by the same rule in UV space.
    const wem::Mesh pair = MarkedPair();
    const edit::UvPickTarget target = edit::MakeUvPickTarget(pair, 0, 0);
    const edit::UvPickTarget* targets[] = {&target};
    CHECK(edit::UvAutoEdgeReach(targets, Vector2f{0.5f, 0.5f}, 100.0f, 6.0f) == 6.0f);
    CHECK(std::abs(edit::UvAutoEdgeReach(targets, Vector2f{0.5f, 0.5f}, 10.0f, 6.0f) - 5.0f / 3.0f) < 0.01f);
    CHECK(edit::UvAutoEdgeReach(targets, Vector2f{5.0f, 5.0f}, 10.0f, 6.0f) == 6.0f);
    // Four pixels from the middle edge at 10 pixels a quad: in the full six
    // pixels' reach, out of Auto's, so the click takes the face, as the window
    // asks it.
    const Vector2f near{0.6f, 0.5f};
    CHECK_FALSE(edit::PickUvAt(targets, near, 8.0f, 6.0f, 10.0f, edit::UvLevel::Edge).empty());
    const f32 windowReach = edit::UvAutoEdgeReach(targets, near, 10.0f, 6.0f);
    const bool inReach = !edit::PickUvAt(targets, near, 8.0f, windowReach, 10.0f, edit::UvLevel::Edge).empty();
    CHECK_FALSE(inReach);
    CHECK(edit::ClickLevel(edit::UvLevel::Face, true, false, inReach) == edit::UvLevel::Face);
    const edit::UvPickResult picked = edit::PickUvAt(targets, near, 8.0f, windowReach, 10.0f, edit::UvLevel::Face);
    CHECK(picked.elements == std::vector<u32>{0});
}

TEST_CASE("uv pick: an edge picked on the model takes both its UV sides", "[edit][uv][pick]") {
    // EDIT_MODE_UV_AUDIT.md S5: the pair's middle edge is marked, so it is two
    // UV edges, and a 3D click names the edge, not a side.
    edit::PreparedMesh prepared = edit::PrepareView(MarkedPair(), {});
    const edit::UvPickTarget target = edit::MakeUvPickTarget(*prepared.copy, 0, 0);
    const std::vector<edit::PickTarget> targets = {{0, &prepared.points, &prepared.cast}};
    const std::vector<edit::UvViewMesh> meshes = {{prepared.copy.get(), &prepared.points, &target}};
    const edit::UvPickResult picked = edit::PickUvInView(targets, ViewAt(1.0f, 0.5f), meshes, edit::UvLevel::Edge, false);
    CHECK(picked.elements.size() == 2u);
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
    // Inside the middle quad, which a crossing marquee takes alone: pixels to
    // NDC by hand, the camera's.
    const auto ndc = [](f32 x, f32 y) { return Vector2f{(x - kCx) * kScale, (y - kCy) * kScale}; };
    const Vector2f box[] = {ndc(1.1f, 1.1f), ndc(1.9f, 1.1f), ndc(1.9f, 1.9f), ndc(1.1f, 1.9f)};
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

/// `Grid`, every quad cut into two triangles from its lower left corner.
wem::Mesh TriangleGrid() {
    std::vector<Vector3f> positions;
    for (u32 y = 0; y <= 3; ++y)
        for (u32 x = 0; x <= 3; ++x)
            positions.push_back({static_cast<f32>(x), static_cast<f32>(y), 0.0f});
    std::vector<std::vector<u32>> faces;
    std::vector<std::vector<Vector2f>> uvs;
    for (u32 y = 0; y < 3; ++y)
        for (u32 x = 0; x < 3; ++x) {
            const u32 v[4] = {y * 4 + x, y * 4 + x + 1, (y + 1) * 4 + x + 1, (y + 1) * 4 + x};
            for (const auto& t : {std::array<u32, 3>{v[0], v[1], v[2]}, std::array<u32, 3>{v[0], v[2], v[3]}}) {
                faces.push_back({t[0], t[1], t[2]});
                std::vector<Vector2f> corner;
                for (const u32 i : t)
                    corner.push_back({positions[i].x / 3.0f, positions[i].y / 3.0f});
                uvs.push_back(corner);
            }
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

TEST_CASE("uv pick: the window's loop on triangles is the line of the quads they cut", "[edit][uv][pick]") {
    const wem::Mesh mesh = TriangleGrid();
    const uv::UvIslands islands = uv::BuildUvIslands(mesh, 0);
    REQUIRE(islands.count == 1u);
    const geom::HalfedgeId h = mesh.topology().findHalfedge(geom::VertexId(5), geom::VertexId(6));
    REQUIRE(h.valid());
    const std::vector<u32> loop = edit::UvLoopInWindow(mesh, islands, h.value());
    const std::vector<std::pair<u32, u32>> expected = {{4, 5}, {5, 6}, {6, 7}};
    CHECK(PairsOf(mesh, loop) == expected);
    // Up the grid too, where the cuts arrive at every vertex.
    const geom::HalfedgeId up = mesh.topology().findHalfedge(geom::VertexId(5), geom::VertexId(9));
    REQUIRE(up.valid());
    const std::vector<std::pair<u32, u32>> column = {{1, 5}, {5, 9}, {9, 13}};
    CHECK(PairsOf(mesh, edit::UvLoopInWindow(mesh, islands, up.value())) == column);
    // The cut across a quad follows the cuts that carry it straight on.
    const geom::HalfedgeId cut = mesh.topology().findHalfedge(geom::VertexId(5), geom::VertexId(10));
    REQUIRE(cut.valid());
    const std::vector<std::pair<u32, u32>> across = {{0, 5}, {5, 10}, {10, 15}};
    CHECK(PairsOf(mesh, edit::UvLoopInWindow(mesh, islands, cut.value())) == across);
}

// The UV workspace's tools, each held to what EDIT_MODE_UV_DESIGN.md §5-§8
// says it makes -- not to "one journal entry", which uv_edits_test holds them
// to, but to the layout that comes out: an unwrap with no flipped face, a
// projection that keeps proportions, a straightened run on one line, a
// rectangle's boundary on four sides, a stack corner for corner, a pack with
// nothing on anything, a mirror that copies only what was marked.
//
// Driven through the session and the element levels' views, as the
// workspace's buttons drive them.

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/uv_edits.h"
#include "edit/uv_pick.h"
#include "export/uv_charts.h"
#include "uv_bench.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/primitives.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

// ---- Unwrap (§6.1) --------------------------------------------------------------

TEST_CASE("uv tools: Unwrap opens a closed island with one seam, and flattens a cut cube with nothing turned over",
          "[edit][uv][tools]") {
    Bench bench(Cube());
    bench.SelectAllFaces();
    // Closed: one seam goes in down its hidden side, in the same step, and the
    // notice names it with a button that selects it (R§4.4).
    const edit::UvRefusal opened = edit::Unwrap(bench.Scope());
    REQUIRE(opened.key != nullptr);
    CHECK(std::string(opened.key) == "edit.uv.unwrap.closing_seam");
    CHECK(opened.name == "cube");
    REQUIRE(opened.next.kind == edit::UvNextKind::Select);
    REQUIRE(opened.next.parts.size() == 1u);
    const std::set<u32> added(opened.next.parts[0].edges.begin(), opened.next.parts[0].edges.end());
    CHECK_FALSE(added.empty());
    CHECK(bench.Marks() == added);
    {
        const uv::UvIslands islands = bench.Islands();
        REQUIRE(islands.count == 1u);
        CHECK(islands.closed[0] == 0u);
        CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    }
    // Its button selects the seam it added, at the Edge level.
    bench.SelectAllFaces();
    edit::SelectNext(bench.Scope(), opened.next);
    CHECK(bench.session.UvView().level == edit::UvLevel::Edge);
    std::set<u32> selected;
    for (const u32 h : bench.session.UvPicks().Find(0)->edges.Items())
        selected.insert(geom::Topology::edge(geom::HalfedgeId(h)).value());
    CHECK(selected == added);
    REQUIRE(bench.session.Undo());

    // The cross: the top's four edges but one, and the four vertical edges
    // but one, open the cube into a single disc.
    bench.Mark({bench.EdgeAt({0, 0, 1}, {1, 0, 1}), bench.EdgeAt({1, 0, 1}, {1, 1, 1}),
                bench.EdgeAt({1, 1, 1}, {0, 1, 1}), bench.EdgeAt({0, 0, 0}, {0, 0, 1}),
                bench.EdgeAt({1, 0, 0}, {1, 0, 1}), bench.EdgeAt({1, 1, 0}, {1, 1, 1}),
                bench.EdgeAt({0, 1, 0}, {0, 1, 1})});
    bench.SelectAllFaces();
    Ran(edit::Unwrap(bench.Scope()));
    const uv::UvIslands islands = bench.Islands();
    CHECK(islands.count == 1u);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    CHECK(MeanStretch(bench.View(), islands, 0) < 1.25f);
}

TEST_CASE("uv tools: Unwrap with nothing selected re-solves the marked islands where they were",
          "[edit][uv][tools]") {
    // A map true to scale: each half re-solves onto itself.
    Bench bench(Grid(4, 2, 0, 0, {}, true));
    const std::vector<Vector2f> before = bench.Uvs();
    bench.Mark({bench.EdgeAt({2, 0, 0}, {2, 1, 0}), bench.EdgeAt({2, 1, 0}, {2, 2, 0})});
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Face);
    bench.session.UvView().level = edit::UvLevel::Face;
    Ran(edit::Unwrap(bench.Scope()));
    const uv::UvIslands islands = bench.Islands();
    REQUIRE(islands.count == 2u);
    INFO(Describe(bench.View(), islands, bench.Uvs()));
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    CHECK(Overlap(bench.View(), islands, bench.Uvs()) == 0u);
    const std::vector<Vector2f> after = bench.Uvs();
    f32 moved = 0.0f;
    for (const u32 c : bench.Corners())
        moved = std::max(moved, (after[c] - before[c]).length());
    // A solve that lands on the bits it had writes nothing, and so touches
    // nothing: touched is a diff (R§4.1).
    CHECK(moved < 1e-3f);
}

TEST_CASE("uv tools: a re-unwrap of a squashed map stays upright, its size, on its place", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    const std::vector<Vector2f> before = bench.Uvs();
    bench.SelectAllFaces();
    Ran(edit::Unwrap(bench.Scope()));
    const uv::UvIslands islands = bench.Islands();
    REQUIRE(islands.count == 1u);
    INFO(Describe(bench.View(), islands, bench.Uvs()));
    const std::vector<Vector2f> uvs = bench.Uvs();
    CHECK(Flipped(bench.View(), islands, uvs) == 0u);
    // Upright: the sheet's bottom edge is still level in the map.
    const u32 a = bench.SideAt({0, 0, 0}, {1, 0, 0});
    const u32 b = bench.SideAt({3, 0, 0}, {4, 0, 0});
    CHECK(uvs[a].y == Catch::Approx(uvs[b].y).margin(1e-3));
    // Its old area (1), about its old centre (0.5, 0.5).
    Vector2f low{1e9f, 1e9f}, high{-1e9f, -1e9f};
    for (const Vector2f& p : bench.FaceUvs()) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    CHECK((high.x - low.x) * (high.y - low.y) == Catch::Approx(1.0f).epsilon(0.01));
    CHECK((high.x - low.x) / (high.y - low.y) == Catch::Approx(2.0f).epsilon(0.01));
    CHECK((low.x + high.x) * 0.5f == Catch::Approx(0.5f).margin(1e-3));
    CHECK((low.y + high.y) * 0.5f == Catch::Approx(0.5f).margin(1e-3));
    (void)before;
}

TEST_CASE("uv tools: a pin holds through Unwrap", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    bench.session.UvView().level = edit::UvLevel::Vertex;
    const u32 corner = bench.SideAt({2, 1, 0}, {3, 1, 0});
    const uv::UvIslands islands = bench.Islands();
    std::vector<u32> corners;
    for (const u32 c : islands.cornersOf(islands.wedgeOf(geom::HalfedgeId(corner))))
        corners.push_back(c);
    bench.session.UvPicksToChange().Of(0).corners.SetAll(corners);
    Ran(edit::Pin(bench.Scope()));
    // Moved off true by hand, then unwrapped: the pin stays where it was put.
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0.1f, 0.05f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    const Vector2f held = bench.Uvs()[corner];
    bench.SelectAllFaces();
    Ran(edit::Unwrap(bench.Scope()));
    const Vector2f after = bench.Uvs()[corner];
    CHECK(after.x == Catch::Approx(held.x).margin(1e-4));
    CHECK(after.y == Catch::Approx(held.y).margin(1e-4));
}

// ---- Relax, Straighten, Rectangle (§6.3, §6.4) ---------------------------------

TEST_CASE("uv tools: Relax takes the stretch out of a dragged vertex", "[edit][uv][tools]") {
    Bench bench(Grid(4, 4, 0, 0));
    bench.session.UvView().level = edit::UvLevel::Vertex;
    const u32 corner = bench.SideAt({2, 2, 0}, {3, 2, 0});
    bench.session.UvPicksToChange().Of(0).corners.SetAll({corner});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0.15f, 0.1f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    const f32 dragged = MeanStretch(bench.View(), bench.Islands(), 0);
    bench.session.UvView().level = edit::UvLevel::Vertex;
    bench.session.UvPicksToChange().Of(0).corners.SetAll({corner});
    Ran(edit::RelaxCmd(bench.Scope(), 20));
    const f32 relaxed = MeanStretch(bench.View(), bench.Islands(), 0);
    CHECK(relaxed < dragged);
    CHECK(Flipped(bench.View(), bench.Islands(), bench.Uvs()) == 0u);
}

TEST_CASE("uv tools: Straighten puts a run of edges on one line", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    // The bottom row's inner points pushed off their line.
    bench.session.UvView().level = edit::UvLevel::Vertex;
    bench.session.UvPicksToChange().Of(0).corners.SetAll({bench.SideAt({2, 0, 0}, {3, 0, 0})});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0.0f, 0.08f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    std::vector<u32> run;
    for (u32 x = 0; x < 4; ++x)
        run.push_back(bench.SideAt({static_cast<f32>(x), 0, 0}, {static_cast<f32>(x + 1), 0, 0}));
    bench.SelectEdges(run);
    Ran(edit::StraightenCmd(bench.Scope()));
    const std::vector<Vector2f> uvs = bench.Uvs();
    const f32 v = uvs[run.front()].y;
    for (const u32 h : run) {
        CHECK(uvs[h].y == Catch::Approx(v).margin(1e-4));
        CHECK(uvs[bench.View().topology().next(geom::HalfedgeId(h)).index()].y == Catch::Approx(v).margin(1e-4));
    }
    CHECK(Flipped(bench.View(), bench.Islands(), uvs) == 0u);
}

TEST_CASE("uv tools: Rectangle lays a bent island's boundary on four sides", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    bench.session.UvView().level = edit::UvLevel::Vertex;
    bench.session.UvPicksToChange().Of(0).corners.SetAll({bench.SideAt({4, 2, 0}, {3, 2, 0})});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0.1f, 0.1f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    bench.SelectFaces({0});
    Ran(edit::RectangleCmd(bench.Scope()));
    const std::vector<Vector2f> uvs = bench.Uvs();
    const uv::UvIslands islands = bench.Islands();
    Vector2f low{1e9f, 1e9f}, high{-1e9f, -1e9f};
    for (const u32 f : islands.facesOf(0))
        for (const geom::HalfedgeId h : bench.View().topology().fh(geom::FaceId(f))) {
            low = {std::min(low.x, uvs[h.index()].x), std::min(low.y, uvs[h.index()].y)};
            high = {std::max(high.x, uvs[h.index()].x), std::max(high.y, uvs[h.index()].y)};
        }
    // Every boundary corner on a side of the rectangle.
    const geom::Topology& topology = bench.View().topology();
    for (u32 h = 0; h < topology.halfedgeCount(); ++h) {
        if (!topology.face(geom::HalfedgeId(h)).valid() || topology.face(topology.opposite(geom::HalfedgeId(h))).valid())
            continue;
        const Vector2f p = uvs[h];
        const f32 off = std::min({std::abs(p.x - low.x), std::abs(p.x - high.x), std::abs(p.y - low.y),
                                  std::abs(p.y - high.y)});
        CHECK(off < 1e-4f);
    }
    // And the sides are the boundary's own lengths: twice as wide as high.
    CHECK((high.x - low.x) / (high.y - low.y) == Catch::Approx(2.0f).epsilon(0.02));
    CHECK(Flipped(bench.View(), islands, uvs) == 0u);
}

// ---- Project (§6.2) -------------------------------------------------------------

TEST_CASE("uv tools: a planar projection keeps proportions, and with no room waits in the strip, touched",
          "[edit][uv][tools]") {
    // A tilted plane: its fit normal is not an axis.
    Bench bench(Grid(4, 2, 0, 0, [](f32 x, f32) { return 0.5f * x; }));
    bench.SelectAllFaces();
    const edit::ElementScope scope = bench.Scope();
    Ran(edit::ProjectCmd(scope, uv::ProjectShape::Planar,
                         edit::ProjectFrameOf(scope, uv::ProjectShape::Planar, edit::UvProjectAxis::Fit)));
    const uv::UvIslands islands = bench.Islands();
    REQUIRE(islands.count == 1u);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    CHECK(MeanStretch(bench.View(), islands, 0) == Catch::Approx(1.0f).margin(0.02));
    CHECK(uv::IslandIsFree(bench.View(), islands, 0, 0));
    // At the model's density the unsquashed sheet is wider than the tile its
    // old map filled, so there is no room for it there (R§4.3's last row).
    for (const Vector2f& p : bench.FaceUvs())
        CHECK((p.x >= 1.0f - 1e-3f && p.x <= 3.001f));
}

TEST_CASE("uv tools: a cylinder projection opens a tube along one meridian", "[edit][uv][tools]") {
    Bench bench(Tube(8));
    bench.SelectAllFaces();
    const edit::ElementScope scope = bench.Scope();
    Ran(edit::ProjectCmd(scope, uv::ProjectShape::Cylinder,
                         edit::ProjectFrameOf(scope, uv::ProjectShape::Cylinder, edit::UvProjectAxis::Z)));
    const uv::UvIslands islands = bench.Islands();
    CHECK(islands.count == 1u);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    // Round in arc length against the height: an octagon's chords are within
    // a few percent of the circle's arc.
    CHECK(MeanStretch(bench.View(), islands, 0) < 1.05f);
    // The tube had no map at all, so there is no density to match: it lands
    // in the tile at half a tile's area, not at the model's scale.
    Vector2f low{1e9f, 1e9f}, high{-1e9f, -1e9f};
    for (const Vector2f& p : bench.FaceUvs()) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    INFO(Describe(bench.View(), islands, bench.Uvs()));
    CHECK((low.x >= -1e-3f && low.y >= -1e-3f && high.x <= 1.001f && high.y <= 1.001f));
    CHECK(std::max(high.x - low.x, high.y - low.y) < 2.0f);
    CHECK(std::max(high.x - low.x, high.y - low.y) > 0.1f);
    // Its wrap is a cut, and one ring of edges high.
    CHECK(bench.Marks().size() == 2u);
}

// ---- Arrange (§7) ---------------------------------------------------------------

TEST_CASE("uv tools: Flip, Rotate 90 and Align act on the selection's bounds", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    bench.SelectAllFaces();
    const std::vector<Vector2f> start = bench.Uvs();
    Ran(edit::Flip(bench.Scope(), edit::UvAxis::U));
    std::vector<Vector2f> uvs = bench.Uvs();
    for (const u32 c : bench.Corners()) {
        CHECK(uvs[c].x == Catch::Approx(1.0f - start[c].x).margin(1e-5));
        CHECK(uvs[c].y == Catch::Approx(start[c].y).margin(1e-5));
    }
    CHECK(Flipped(bench.View(), bench.Islands(), uvs) == 0u);

    bench.SelectAllFaces();
    Ran(edit::Rotate90(bench.Scope(), true));
    Vector2f low{1e9f, 1e9f}, high{-1e9f, -1e9f};
    for (const Vector2f& p : bench.FaceUvs()) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    CHECK(high.x - low.x == Catch::Approx(1.0f).margin(1e-5));
    CHECK(high.y - low.y == Catch::Approx(1.0f).margin(1e-5));

    // Two halves, the right one moved up; Align bottom brings both to one line.
    Bench two(Grid(4, 2, 0, 0));
    two.Mark({two.EdgeAt({2, 0, 0}, {2, 1, 0}), two.EdgeAt({2, 1, 0}, {2, 2, 0})});
    two.SelectFaces({2, 3, 6, 7});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(two.Scope(), gesture).Refused());
        edit::TrackTransform(two.Scope(), gesture, Vector2f{0.0f, -0.2f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(two.Scope(), gesture));
    }
    two.SelectAllFaces();
    Ran(edit::Align(two.Scope(), edit::UvAlign::Bottom));
    const uv::UvIslands islands = two.Islands();
    const std::vector<Vector2f> aligned = two.Uvs();
    REQUIRE(islands.count == 2u);
    f32 bottoms[2] = {-1e9f, -1e9f};
    for (u32 island = 0; island < 2; ++island)
        for (const u32 f : islands.facesOf(island))
            for (const geom::HalfedgeId h : two.View().topology().fh(geom::FaceId(f)))
                bottoms[island] = std::max(bottoms[island], aligned[h.index()].y);
    CHECK(bottoms[0] == Catch::Approx(bottoms[1]).margin(1e-5));
}

TEST_CASE("uv tools: Stack lays a twin corner for corner on the primary", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    bench.Mark({bench.EdgeAt({2, 0, 0}, {2, 1, 0}), bench.EdgeAt({2, 1, 0}, {2, 2, 0})});
    // Unwrapped, the halves are twins in different places.
    bench.SelectAllFaces();
    Ran(edit::Unwrap(bench.Scope()));
    REQUIRE(bench.Islands().count == 2u);
    REQUIRE(uv::FindStacks(bench.View(), bench.Islands(), 0).empty());
    bench.SelectAllFaces();
    bench.session.UvPicksToChange().primaryMesh = 0;
    bench.session.UvPicksToChange().primaryElement = 0;
    Ran(edit::StackCmd(bench.Scope()));
    const uv::UvIslands islands = bench.Islands();
    const std::vector<std::vector<u32>> stacks = uv::FindStacks(bench.View(), islands, 0);
    REQUIRE(stacks.size() == 1u);
    CHECK(stacks[0].size() == 2u);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
}

TEST_CASE("uv tools: Match density brings a scaled island to the untouched ones", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    // Separated, which touches neither half; then the right half scaled, which
    // touches it and leaves the left the file's (R§10).
    bench.Mark({bench.EdgeAt({2, 0, 0}, {2, 1, 0}), bench.EdgeAt({2, 1, 0}, {2, 2, 0})});
    bench.SelectFaces({2, 3, 6, 7});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0, 0}, 0.0f, Vector2f{0.5f, 0.5f});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    bench.SelectFaces({2, 3, 6, 7});
    Ran(edit::MatchDensityCmd(bench.Scope(), 1024));
    const uv::UvIslands islands = bench.Islands();
    const u32 left = islands.islandOf(0);
    const u32 right = islands.islandOf(2);
    CHECK(uv::TexelDensity(bench.View(), islands, right, 0, 1024) ==
          Catch::Approx(uv::TexelDensity(bench.View(), islands, left, 0, 1024)).epsilon(0.01));
}

// ---- Pack (§8) ------------------------------------------------------------------

TEST_CASE("uv tools: Pack lays the touched islands in the tile round a locked one", "[edit][uv][tools]") {
    // True to scale, so the column locked below stays inside the tile: a
    // locked island outside it is a tiling map, which Pack refuses.
    Bench bench(Grid(4, 2, 0, 0, {}, true));
    // Four islands, one per column pair of rows, all stacked at the origin.
    bench.Mark({bench.EdgeAt({1, 0, 0}, {1, 1, 0}), bench.EdgeAt({1, 1, 0}, {1, 2, 0}),
                bench.EdgeAt({2, 0, 0}, {2, 1, 0}), bench.EdgeAt({2, 1, 0}, {2, 2, 0}),
                bench.EdgeAt({3, 0, 0}, {3, 1, 0}), bench.EdgeAt({3, 1, 0}, {3, 2, 0})});
    bench.SelectAllFaces();
    Ran(edit::Unwrap(bench.Scope()));
    REQUIRE(bench.Islands().count == 4u);
    // The first column locked where it is: every corner pinned (R§4.2).
    bench.SelectFaces({0, 4});
    Ran(edit::LockCmd(bench.Scope()));
    const std::vector<Vector2f> before = bench.Uvs();
    uv::PackOptions pack;
    pack.resolution = 256;
    pack.padding = 2;
    Ran(edit::PackCmd(bench.Scope(), pack));
    const std::vector<Vector2f> uvs = bench.Uvs();
    const uv::UvIslands islands = bench.Islands();
    CHECK(islands.count == 4u);
    CHECK(Overlap(bench.View(), islands, uvs) == 0u);
    CHECK(Flipped(bench.View(), islands, uvs) == 0u);
    for (const Vector2f& p : bench.FaceUvs())
        CHECK((p.x >= -1e-4f && p.x <= 1.0001f && p.y >= -1e-4f && p.y <= 1.0001f));
    // The locked column did not move.
    for (const u32 f : {0u, 4u})
        for (const geom::HalfedgeId h : bench.View().topology().fh(geom::FaceId(f)))
            CHECK((uvs[h.index()].x == before[h.index()].x && uvs[h.index()].y == before[h.index()].y));
}

TEST_CASE("uv tools: an island with no area does not stop Pack placing the rest", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0, {}, true));
    bench.Mark({bench.EdgeAt({2, 0, 0}, {2, 1, 0}), bench.EdgeAt({2, 1, 0}, {2, 2, 0})});
    bench.SelectAllFaces();
    Ran(edit::Unwrap(bench.Scope()));
    REQUIRE(bench.Islands().count == 2u);
    // The right half squeezed to a point, the left moved off the tile; both
    // free (the unwrap freed them).
    bench.SelectFaces({2, 3, 6, 7});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0, 0}, 0.0f, Vector2f{0, 0});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    bench.SelectFaces({0, 1, 4, 5});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{3.0f, 0.0f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    uv::PackOptions pack;
    pack.resolution = 256;
    Ran(edit::PackCmd(bench.Scope(), pack));
    const std::vector<Vector2f> uvs = bench.Uvs();
    for (const u32 f : {0u, 1u, 4u, 5u})
        for (const geom::HalfedgeId h : bench.View().topology().fh(geom::FaceId(f)))
            CHECK((uvs[h.index()].x >= -1e-4f && uvs[h.index()].x <= 1.0001f));
}

TEST_CASE("uv tools: after Clear, Unwrap with nothing marked lays out what has no map", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0, {}, true));
    Ran(edit::ClearSetCmd(bench.Scope()));
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Face);
    bench.session.UvView().level = edit::UvLevel::Face;
    Ran(edit::Unwrap(bench.Scope()));
    const uv::UvIslands islands = bench.Islands();
    REQUIRE(islands.count == 1u);
    const uv::UvBounds bounds = uv::BoundsOf(bench.View(), islands, 0, 0);
    CHECK((bounds.high.x - bounds.low.x) * (bounds.high.y - bounds.low.y) > 1e-3f);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
}

// ---- Seams (§5) -----------------------------------------------------------------

TEST_CASE("uv tools: Seams from shape then Unwrap make a cube's map with nothing on anything",
          "[edit][uv][tools]") {
    if (!ShapeChartsAvailable())
        SKIP("built without xatlas");
    Bench bench(Cube());
    Ran(edit::SeamsFromShapeCmd(bench.Scope(), 2.0f));
    CHECK_FALSE(bench.Marks().empty());
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Face);
    Ran(edit::Unwrap(bench.Scope()));
    uv::PackOptions pack;
    pack.resolution = 256;
    Ran(edit::PackCmd(bench.Scope(), pack));
    const uv::UvIslands islands = bench.Islands();
    CHECK(islands.count >= 1u);
    for (u8 closed : islands.closed)
        CHECK(closed == 0);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    CHECK(Overlap(bench.View(), islands, bench.Uvs()) == 0u);
}

TEST_CASE("uv tools: Cut with Mirror copies what it marks, and a clear, and nothing else", "[edit][uv][tools]") {
    // Symmetric about y = 0, the rig's mirror plane.
    Bench bench(Grid(2, 4, 0, -2));
    const u32 old = bench.EdgeAt({1, 1, 0}, {1, 2, 0});
    bench.Mark({old}); // Mirror off: one side only
    REQUIRE(bench.Marks() == std::set<u32>{old});

    bench.session.UvView().mirror = true;
    const u32 cut = bench.EdgeAt({0, 1, 0}, {1, 1, 0});
    const u32 twin = bench.EdgeAt({0, -1, 0}, {1, -1, 0});
    bench.SelectEdges({bench.SideAt({0, 1, 0}, {1, 1, 0})});
    Ran(edit::MarkSelection(bench.Scope(), true));
    CHECK(bench.Marks() == std::set<u32>{old, cut, twin});

    bench.SelectEdges({bench.SideAt({0, 1, 0}, {1, 1, 0})});
    Ran(edit::MarkSelection(bench.Scope(), false));
    CHECK(bench.Marks() == std::set<u32>{old});
}

// ---- Selection (§10.2) ----------------------------------------------------------

TEST_CASE("uv tools: selection commands at the Edge level keep the sides the pick names", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0));
    for (const edit::ElementCommand command :
         {edit::ElementCommand::Linked, edit::ElementCommand::Grow, edit::ElementCommand::All}) {
        bench.SelectEdges({bench.SideAt({1, 1, 0}, {2, 1, 0})});
        Ran(edit::UvSelect(bench.Scope(), command));
        const uv::UvIslands islands = bench.Islands();
        const std::vector<u32> items = bench.session.UvPicks().Find(0)->edges.Items();
        CHECK(items.size() > 1u);
        u32 foreign = 0;
        for (const u32 h : items)
            foreign += edit::UvEdgeSide(bench.View(), islands, h) != h ? 1 : 0;
        INFO("command " << static_cast<int>(command));
        CHECK(foreign == 0u);
    }
}

// ---- The five rules (EDIT_MODE_UV_REDESIGN.md §4) --------------------------------

TEST_CASE("uv tools: every command leaves every untouched island byte-identical", "[edit][uv][tools]") {
    // Faces by column: x of face f is f % 6. The first island is x 0..1.
    const std::vector<u32> first = {0, 1, 6, 7};
    const std::vector<u32> rest = {2, 3, 4, 5, 8, 9, 10, 11};
    struct Case {
        const char* name;
        std::function<edit::UvRefusal(Bench&)> run;
        /// It writes a corner or a pin of the first island for certain; the
        /// others may land on the bits they had, which touches nothing.
        bool touches = false;
    };
    const auto faces = [&](Bench& bench) { bench.SelectFaces(first); };
    const std::vector<Case> cases = {
        {"slit", [&](Bench& bench) {
             bench.session.UvView().live = true;
             bench.SelectEdges({bench.SideAt({1, 0, 0}, {1, 1, 0})});
             return edit::MarkSelection(bench.Scope(), true);
         }},
        {"unwrap", [&](Bench& bench) { faces(bench); return edit::Unwrap(bench.Scope()); }},
        {"relax", [&](Bench& bench) { faces(bench); return edit::RelaxCmd(bench.Scope(), 10); }},
        {"project", [&](Bench& bench) {
             faces(bench);
             const edit::ElementScope scope = bench.Scope();
             return edit::ProjectCmd(scope, uv::ProjectShape::Planar,
                                     edit::ProjectFrameOf(scope, uv::ProjectShape::Planar, edit::UvProjectAxis::Fit));
         }, true},
        {"rectangle", [&](Bench& bench) { faces(bench); return edit::RectangleCmd(bench.Scope()); }},
        {"straighten", [&](Bench& bench) {
             bench.SelectEdges({bench.SideAt({0, 0, 0}, {1, 0, 0}), bench.SideAt({1, 0, 0}, {2, 0, 0})});
             return edit::StraightenCmd(bench.Scope());
         }},
        {"pin", [&](Bench& bench) { faces(bench); return edit::Pin(bench.Scope()); }, true},
        {"lock", [&](Bench& bench) { faces(bench); return edit::LockCmd(bench.Scope()); }, true},
        {"flip", [&](Bench& bench) { faces(bench); return edit::Flip(bench.Scope(), edit::UvAxis::U); }, true},
        {"rotate", [&](Bench& bench) { faces(bench); return edit::Rotate90(bench.Scope(), true); }, true},
        {"align", [&](Bench& bench) { faces(bench); return edit::Align(bench.Scope(), edit::UvAlign::Left); }},
        {"density", [&](Bench& bench) { faces(bench); return edit::MatchDensityCmd(bench.Scope(), 1024); }},
        {"pack", [&](Bench& bench) {
             uv::PackOptions options;
             options.resolution = 256;
             return edit::PackCmd(bench.Scope(), options);
         }},
    };
    for (const Case& c : cases) {
        INFO(c.name);
        Bench bench(Grid(6, 2, 0, 0, {}, true));
        CutInThree(bench);
        const std::vector<Vector2f> before = CornersOfFaces(bench, rest);
        Ran(c.run(bench));
        CHECK(SameBits(CornersOfFaces(bench, rest), before));
        const uv::UvIslands islands = bench.Islands();
        for (const u32 f : {2u, 4u})
            CHECK_FALSE(uv::IslandIsFree(bench.View(), islands, islands.islandOf(f), 0));
        if (c.touches)
            CHECK(uv::IslandIsFree(bench.View(), islands, islands.islandOf(first.front()), 0));
    }
}

TEST_CASE("uv tools: Face-level Unwrap takes exactly the selected faces as their own island", "[edit][uv][tools]") {
    // A 2 x 2 region out of the middle of an 8 x 6 sheet: its border is cut in
    // the same step, the region re-solves, and the ring round it keeps every
    // coordinate and stays untouched (R§4.4, §4.5).
    Bench bench(Grid(8, 6, 0, 0, {}, true));
    const std::vector<u32> region = {3 * 8 + 3, 3 * 8 + 4, 4 * 8 + 3, 4 * 8 + 4};
    std::vector<u32> others;
    for (u32 f = 0; f < 48; ++f)
        if (std::find(region.begin(), region.end(), f) == region.end())
            others.push_back(f);
    const std::vector<Vector2f> before = CornersOfFaces(bench, others);
    bench.SelectFaces(region);
    Ran(edit::Unwrap(bench.Scope()));
    const uv::UvIslands islands = bench.Islands();
    REQUIRE(islands.count == 2u);
    const u32 island = islands.islandOf(region.front());
    std::vector<u32> got(islands.facesOf(island).begin(), islands.facesOf(island).end());
    std::sort(got.begin(), got.end());
    CHECK(got == region);
    CHECK(uv::IslandIsFree(bench.View(), islands, island, 0));
    CHECK_FALSE(uv::IslandIsFree(bench.View(), islands, islands.islandOf(0), 0));
    CHECK(SameBits(CornersOfFaces(bench, others), before));
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
}

TEST_CASE("uv tools: a closed sphere unwraps with one added seam and nothing turned over", "[edit][uv][tools]") {
    geom::PrimitiveParams params;
    params.sides = 16;
    params.segments = 7;
    Bench bench(geom::MakeSphere(params));
    // Its shipped map cleared: one closed island with no map at all.
    Ran(edit::ClearSetCmd(bench.Scope()));
    REQUIRE(bench.Islands().closed[0] == 1u);
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Face);
    bench.session.UvView().level = edit::UvLevel::Face;
    const edit::UvRefusal said = edit::Unwrap(bench.Scope());
    REQUIRE(said.key != nullptr);
    CHECK(std::string(said.key) == "edit.uv.unwrap.closing_seam");
    REQUIRE(said.next.parts.size() == 1u);
    CHECK(said.next.parts[0].edges.size() == 8u); // pole to pole
    const uv::UvIslands islands = bench.Islands();
    REQUIRE(islands.count == 1u);
    CHECK(islands.closed[0] == 0u);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    // It had no map, so it lands in the tile's free space.
    for (const Vector2f& p : bench.FaceUvs())
        CHECK((p.x >= -1e-3f && p.x <= 1.001f && p.y >= -1e-3f && p.y <= 1.001f));
}

// ---- The new tools (EDIT_MODE_UV_REDESIGN.md §7-§10) ------------------------------

TEST_CASE("uv tools: Box maps a cube into six squares in the tile, nothing on anything", "[edit][uv][tools]") {
    Bench bench(Cube());
    bench.SelectAllFaces();
    const edit::ElementScope scope = bench.Scope();
    Ran(edit::ProjectCmd(scope, uv::ProjectShape::Box,
                         edit::ProjectFrameOf(scope, uv::ProjectShape::Box, edit::UvProjectAxis::X)));
    const uv::UvIslands islands = bench.Islands();
    INFO(Describe(bench.View(), islands, bench.Uvs()));
    REQUIRE(islands.count == 6u);
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
    CHECK(Overlap(bench.View(), islands, bench.Uvs()) == 0u);
    CHECK(MeanStretch(bench.View(), islands, 0) == Catch::Approx(1.0f).margin(1e-3));
    for (const Vector2f& p : bench.FaceUvs())
        CHECK((p.x >= -1e-3f && p.x <= 1.001f && p.y >= -1e-3f && p.y <= 1.001f));
}

TEST_CASE("uv tools: Stack mirrored lays the other half on the selected one", "[edit][uv][tools]") {
    // Symmetric about y = 0, cut there: two halves in different places, twins
    // through the point mirror.
    Bench bench(Grid(2, 4, 0, -2));
    bench.Mark({bench.EdgeAt({0, 0, 0}, {1, 0, 0}), bench.EdgeAt({1, 0, 0}, {2, 0, 0})});
    REQUIRE(bench.Islands().count == 2u);
    REQUIRE(uv::FindStacks(bench.View(), bench.Islands(), 0).empty());
    // Only the upper half selected: its twin is found, not asked for.
    std::vector<u32> upper;
    const std::span<const Vector3f> positions =
        bench.View().attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    for (u32 f = 0; f < 8; ++f) {
        f32 y = 0.0f;
        for (const geom::HalfedgeId h : bench.View().topology().fh(geom::FaceId(f)))
            y += positions[bench.View().topology().from(h).index()].y;
        if (y > 0.0f)
            upper.push_back(f);
    }
    REQUIRE(upper.size() == 4u);
    bench.SelectFaces(upper);
    const std::vector<Vector2f> kept = CornersOfFaces(bench, upper);
    Ran(edit::StackMirroredCmd(bench.Scope()));
    const std::vector<std::vector<u32>> stacks = uv::FindStacks(bench.View(), bench.Islands(), 0);
    REQUIRE(stacks.size() == 1u);
    CHECK(stacks[0].size() == 2u);
    CHECK(SameBits(CornersOfFaces(bench, upper), kept));
}

TEST_CASE("uv tools: Orient lays a turned island square to the axes", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0, {}, true));
    bench.SelectAllFaces();
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0, 0}, 1.9f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    bench.SelectAllFaces();
    Ran(edit::OrientCmd(bench.Scope()));
    const uv::UvBounds bounds = uv::BoundsOf(bench.View(), bench.Islands(), 0, 0);
    // Four by two, true to scale in a tile a side of four: lying along u.
    CHECK(bounds.width() == Catch::Approx(1.0f).margin(1e-3));
    CHECK(bounds.height() == Catch::Approx(0.5f).margin(1e-3));
}

TEST_CASE("uv tools: Set density scales the selection to the texels asked for", "[edit][uv][tools]") {
    Bench bench(Grid(4, 2, 0, 0, {}, true));
    bench.SelectAllFaces();
    Ran(edit::SetDensityCmd(bench.Scope(), 100.0f, 1024));
    bench.SelectAllFaces();
    CHECK(edit::SelectionDensity(bench.Scope(), 1024) == Catch::Approx(100.0f).epsilon(0.01));
}

TEST_CASE("uv tools: Pack with an edge selected moves only what was touched (W1)", "[edit][uv][tools]") {
    const std::vector<u32> rest = {2, 3, 4, 5, 8, 9, 10, 11};
    Bench bench(Grid(6, 2, 0, 0, {}, true));
    CutInThree(bench);
    // The first island moved off the tile: touched, and in need of a place.
    bench.SelectFaces({0, 1, 6, 7});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{3.0f, 0.0f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    const std::vector<Vector2f> before = CornersOfFaces(bench, rest);
    // An edge of the middle island selected: what a cut leaves behind, which
    // must not move the untouched islands.
    bench.SelectEdges({bench.SideAt({2, 0, 0}, {3, 0, 0})});
    uv::PackOptions pack;
    pack.resolution = 256;
    Ran(edit::PackCmd(bench.Scope(), pack));
    CHECK(SameBits(CornersOfFaces(bench, rest), before));
    for (const Vector2f& p : CornersOfFaces(bench, {0, 1, 6, 7}))
        CHECK((p.x >= -1e-3f && p.x <= 1.001f && p.y >= -1e-3f && p.y <= 1.001f));
    CHECK(Overlap(bench.View(), bench.Islands(), bench.Uvs()) == 0u);
}

TEST_CASE("uv tools: two meshes on one image pack on one map (W14)", "[edit][uv][tools]") {
    // The body's map is the file's, in the tile's lower-left quarter; the
    // cape was mapped onto the same place.
    const auto quarter = [](wem::Mesh mesh) {
        const std::span<Vector2f> uvs = mesh.attributes.get<Vector2f>(geom::names::uv(0), geom::Domain::Halfedge);
        for (Vector2f& p : uvs)
            p = p * 0.5f;
        return mesh;
    };
    std::vector<wem::Mesh> meshes;
    meshes.push_back(quarter(Grid(2, 2, 0, 0, {}, true)));
    meshes.push_back(quarter(Grid(2, 2, 10, 0, {}, true)));
    Bench bench(std::move(meshes));
    // The cape moved away, which touches it, then Pack with nothing selected.
    bench.session.UvView().level = edit::UvLevel::Face;
    bench.session.UvPicksToChange().Of(1).faces.SetAll({0, 1, 2, 3});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{3.0f, 0.0f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Face);
    uv::PackOptions pack;
    pack.resolution = 256;
    Ran(edit::PackCmd(bench.Scope(), pack));
    const wem::Mesh& body = bench.ViewOf(0);
    const uv::UvBounds held = uv::BoundsOf(body, uv::BuildUvIslands(body, 0), 0, 0);
    const wem::Mesh& cape = bench.ViewOf(1);
    const uv::UvBounds moved = uv::BoundsOf(cape, uv::BuildUvIslands(cape, 0), 0, 0);
    CHECK(held.high.x == Catch::Approx(0.5f));
    CHECK((moved.low.x >= -1e-3f && moved.high.x <= 1.001f && moved.low.y >= -1e-3f && moved.high.y <= 1.001f));
    const bool apart = moved.low.x >= held.high.x || moved.high.x <= held.low.x || moved.low.y >= held.high.y ||
                       moved.high.y <= held.low.y;
    CHECK(apart);
}

// ---- Check (EDIT_MODE_UV_REDESIGN.md §11, §14.5) ------------------------------------

TEST_CASE("uv tools: an island moved over others is said, and its Fix packs only it", "[edit][uv][tools]") {
    const std::vector<u32> rest = {2, 3, 4, 5, 8, 9, 10, 11};
    Bench bench(Grid(6, 2, 0, 0, {}, true));
    CutInThree(bench);
    REQUIRE(edit::CachedProblems(bench.Scope()).Row(edit::UvCheckRow::Overlapping).empty());
    const edit::UvProblems before = edit::CachedProblems(bench.Scope());
    // The first island dragged onto the second.
    bench.SelectFaces({0, 1, 6, 7});
    {
        edit::UvTransformGesture gesture;
        REQUIRE_FALSE(edit::BeginTransform(bench.Scope(), gesture).Refused());
        edit::TrackTransform(bench.Scope(), gesture, Vector2f{0.25f, 0.1f}, 0.0f, Vector2f{1, 1});
        REQUIRE(edit::EndTransform(bench.Scope(), gesture));
    }
    const edit::UvRefusal said = edit::CheckNotice(bench.Scope(), before);
    REQUIRE(said.key != nullptr);
    CHECK(std::string(said.key) == "edit.uv.overlap.new");
    CHECK(said.count == 1u);
    REQUIRE(said.next.kind == edit::UvNextKind::Pack);
    REQUIRE(said.next.parts.size() == 1u);
    CHECK(said.next.parts[0].faces == std::vector<u32>{0});
    const std::vector<Vector2f> kept = CornersOfFaces(bench, rest);
    Ran(edit::FixCmd(bench.Scope(), edit::UvCheckRow::Overlapping, false));
    CHECK(edit::CachedProblems(bench.Scope()).Row(edit::UvCheckRow::Overlapping).empty());
    CHECK(SameBits(CornersOfFaces(bench, rest), kept));
}

TEST_CASE("uv tools: an unwrap that makes a ring says so, and Cut it opens it", "[edit][uv][tools]") {
    Bench bench(Tube(8));
    bench.session.UvView().live = true;
    const edit::UvProblems before = edit::CachedProblems(bench.Scope());
    bench.session.UvView().level = edit::UvLevel::Face;
    bench.session.UvPicksToChange().ClearAt(edit::UvLevel::Face);
    Ran(edit::Unwrap(bench.Scope()));
    REQUIRE(edit::CachedProblems(bench.Scope()).Row(edit::UvCheckRow::Rings).size() == 1u);
    const edit::UvRefusal said = edit::CheckNotice(bench.Scope(), before);
    REQUIRE(said.key != nullptr);
    CHECK(std::string(said.key) == "edit.uv.ring.made");
    REQUIRE(said.next.kind == edit::UvNextKind::CutRing);
    edit::SelectNext(bench.Scope(), said.next);
    Ran(edit::CutRingCmd(bench.Scope()));
    const uv::UvIslands islands = bench.Islands();
    REQUIRE(islands.count == 1u);
    CHECK(islands.loops[0] == 1u);
    CHECK(edit::CachedProblems(bench.Scope()).Row(edit::UvCheckRow::Rings).empty());
    CHECK(Flipped(bench.View(), islands, bench.Uvs()) == 0u);
}

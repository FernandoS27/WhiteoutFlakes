// ============================================================================
// G3 — §7's picking rules (EDIT_MODE_DESIGN.md §15, G3).
//
// All of picking is screen-space arithmetic over projected node positions — no
// GPU picking pass, no readback, no renderer change — so all of it is testable
// against a synthetic set of points:
//
//   * the radius, and the nearest-wins rule inside it;
//   * the tie-breaks: a light or emitter riding a bone wins over the bone,
//     because the bone is reachable everywhere along its link and the emitter
//     is only reachable here; then the nearer of two of a kind;
//   * a link selects the node the segment is drawn for: the CHILD, or the
//     parent when the segment is the parent's body;
//   * a marker beats the link that reaches it, or the node itself would be
//     unreachable;
//   * a hidden family is not pickable, which is the point of hiding it;
//   * a body — a collider's wireframe, an emitter's plane — is picked by the
//     lines that are drawn for it, and a line nearer the pointer beats a link
//     farther from it;
//   * the marquee, and the box or lasso that crosses as the Mesh workspace's.
// ============================================================================

#include "edit/node_pick.h"

#include <catch2/catch_test_macros.hpp>

#include <cfloat>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;

namespace {

constexpr f32 kRadius = 9.0f;
constexpr f32 kLinkRadius = 5.0f;
constexpr f32 kBodyRadius = 7.0f;

edit::PickPoint At(u32 node, f32 x, f32 y, i32 priority = 0, f32 depth = 100.0f,
                   bool pickable = true, u32 parentSlot = edit::kNoPick) {
    edit::PickPoint point;
    point.node = node;
    point.screen = ImVec2(x, y);
    point.priority = priority;
    point.depth = depth;
    point.pickable = pickable;
    point.parentSlot = parentSlot;
    return point;
}

} // namespace

TEST_CASE("a marker is picked within its radius and not outside it", "[edit]") {
    const std::vector<edit::PickPoint> points = {At(0, 100.0f, 100.0f)};
    CHECK(edit::PickNearestMarker(points, ImVec2(100.0f, 100.0f), kRadius) == 0);
    CHECK(edit::PickNearestMarker(points, ImVec2(104.0f, 103.0f), kRadius) == 0);
    CHECK(edit::PickNearestMarker(points, ImVec2(112.0f, 100.0f), kRadius) == edit::kNoPick);
}

TEST_CASE("the nearest marker wins when they are not a tie", "[edit]") {
    const std::vector<edit::PickPoint> points = {
        At(0, 100.0f, 100.0f),
        At(1, 106.0f, 100.0f),
    };
    CHECK(edit::PickNearestMarker(points, ImVec2(101.0f, 100.0f), kRadius) == 0);
    CHECK(edit::PickNearestMarker(points, ImVec2(105.0f, 100.0f), kRadius) == 1);
}

TEST_CASE("an emitter riding a bone wins the tie", "[edit]") {
    // Same pixel, different kinds: the bone is reachable everywhere along its
    // link, the emitter only here.
    const std::vector<edit::PickPoint> bonesFirst = {
        At(0, 100.0f, 100.0f, /*priority=*/0),
        At(1, 100.0f, 100.0f, /*priority=*/2),
    };
    CHECK(edit::PickNearestMarker(bonesFirst, ImVec2(100.0f, 100.0f), kRadius) == 1);

    // And the order they were submitted in does not decide it.
    const std::vector<edit::PickPoint> emitterFirst = {
        At(1, 100.0f, 100.0f, /*priority=*/2),
        At(0, 100.0f, 100.0f, /*priority=*/0),
    };
    CHECK(edit::PickNearestMarker(emitterFirst, ImVec2(100.0f, 100.0f), kRadius) == 1);
}

TEST_CASE("depth breaks a tie between two of a kind", "[edit]") {
    const std::vector<edit::PickPoint> points = {
        At(0, 100.0f, 100.0f, /*priority=*/0, /*depth=*/250.0f),
        At(1, 100.0f, 100.0f, /*priority=*/0, /*depth=*/120.0f),
    };
    CHECK(edit::PickNearestMarker(points, ImVec2(100.0f, 100.0f), kRadius) == 1);
}

TEST_CASE("a hidden family is not pickable", "[edit]") {
    // Which is the whole point of hiding it: the Display group's kind filters
    // gate hover, marquee and drag alike.
    const std::vector<edit::PickPoint> points = {
        At(0, 100.0f, 100.0f, 0, 100.0f, /*pickable=*/false),
        At(1, 140.0f, 100.0f),
    };
    CHECK(edit::PickNearestMarker(points, ImVec2(100.0f, 100.0f), kRadius) == edit::kNoPick);
    CHECK(edit::PickInRect(points, ImVec2(0.0f, 0.0f), ImVec2(200.0f, 200.0f)) ==
          std::vector<u32>{1});
}

TEST_CASE("a link selects the child it is drawn for", "[edit]") {
    // Slot 0 is the parent, slot 1 the child; the segment runs between them.
    const std::vector<edit::PickPoint> points = {
        At(7, 100.0f, 100.0f),
        At(9, 100.0f, 200.0f, 0, 100.0f, true, /*parentSlot=*/0),
    };
    // Half way along, well clear of both markers.
    CHECK(edit::PickNearestLink(points, ImVec2(100.0f, 150.0f), kLinkRadius) == 9);
    CHECK(edit::PickNearestLink(points, ImVec2(103.0f, 150.0f), kLinkRadius) == 9);
    CHECK(edit::PickNearestLink(points, ImVec2(110.0f, 150.0f), kLinkRadius) == edit::kNoPick);

    // A link to a parent that is not pickable is not pickable either: the
    // segment is not drawn, so it must not be hit.
    std::vector<edit::PickPoint> hiddenParent = points;
    hiddenParent[0].pickable = false;
    CHECK(edit::PickNearestLink(hiddenParent, ImVec2(100.0f, 150.0f), kLinkRadius) ==
          edit::kNoPick);
}

TEST_CASE("a link that is the parent's body selects the parent", "[edit]") {
    // A bone with one limb child owns the body out to it (node_limbs.h), so
    // the segment is drawn in the PARENT's colour and a click on it has to
    // agree, or the forearm lights and the upper arm is what gets selected.
    std::vector<edit::PickPoint> points = {
        At(7, 100.0f, 100.0f),
        At(9, 100.0f, 200.0f, 0, 100.0f, true, /*parentSlot=*/0),
    };
    points[1].linkOwner = 7;
    CHECK(edit::PickNearestLink(points, ImVec2(100.0f, 150.0f), kLinkRadius) == 7);
    CHECK(edit::PickAt(points, ImVec2(100.0f, 150.0f), kRadius, kLinkRadius) == 7);
    // The child's own marker is still the child.
    CHECK(edit::PickAt(points, ImVec2(100.0f, 200.0f), kRadius, kLinkRadius) == 9);
}

TEST_CASE("a bone is clickable everywhere it is drawn", "[edit]") {
    // A bone's body is a fin as wide as the bone is long, so the hit area is
    // what the user can see rather than a constant chosen for a thin line. The
    // default radius still applies to a link that has no body.
    std::vector<edit::PickPoint> points = {
        At(7, 100.0f, 100.0f),
        At(9, 100.0f, 200.0f, 0, 100.0f, true, /*parentSlot=*/0),
    };
    REQUIRE(edit::PickNearestLink(points, ImVec2(118.0f, 150.0f), kLinkRadius) == edit::kNoPick);
    points[1].linkRadius = 20.0f;
    CHECK(edit::PickNearestLink(points, ImVec2(118.0f, 150.0f), kLinkRadius) == 9);
    // And not past it: a wide bone is not an invitation to pick from anywhere.
    CHECK(edit::PickNearestLink(points, ImVec2(125.0f, 150.0f), kLinkRadius) == edit::kNoPick);
    // A body NARROWER than the default does not shrink the hit area: the
    // default is a floor for the pointer, not a description of the drawing.
    points[1].linkRadius = 0.5f;
    CHECK(edit::PickNearestLink(points, ImVec2(103.0f, 150.0f), kLinkRadius) == 9);
}

TEST_CASE("a marker beats the link that reaches it", "[edit]") {
    // Otherwise the node itself would be unreachable — every pixel of it sits
    // on the segment that arrives there.
    const std::vector<edit::PickPoint> points = {
        At(7, 100.0f, 100.0f),
        At(9, 100.0f, 200.0f, 0, 100.0f, true, /*parentSlot=*/0),
    };
    CHECK(edit::PickAt(points, ImVec2(100.0f, 100.0f), kRadius, kLinkRadius) == 7);
    CHECK(edit::PickAt(points, ImVec2(100.0f, 150.0f), kRadius, kLinkRadius) == 9);
    CHECK(edit::PickAt(points, ImVec2(300.0f, 300.0f), kRadius, kLinkRadius) == edit::kNoPick);
}

edit::PickSegment Edge(u32 node, f32 ax, f32 ay, f32 bx, f32 by) {
    edit::PickSegment edge;
    edge.node = node;
    edge.a = ImVec2(ax, ay);
    edge.b = ImVec2(bx, by);
    return edge;
}

TEST_CASE("a collider is picked by its outline, not only by its pivot", "[edit]") {
    // A sphere drawn as a ring 100 px across. Its pivot is at the centre, far
    // from anything the user can see, so the ring has to be the hit area.
    const std::vector<edit::PickPoint> points = {At(4, 200.0f, 200.0f, 2)};
    const std::vector<edit::PickSegment> ring = {
        Edge(4, 150.0f, 200.0f, 200.0f, 150.0f),
        Edge(4, 200.0f, 150.0f, 250.0f, 200.0f),
    };
    // On the stroke, and a few pixels off it — the tolerance the user asked
    // the line to be widened by.
    CHECK(edit::PickNearestBody(ring, ImVec2(175.0f, 175.0f), kBodyRadius) == 4);
    CHECK(edit::PickNearestBody(ring, ImVec2(179.0f, 179.0f), kBodyRadius) == 4);
    CHECK(edit::PickNearestBody(ring, ImVec2(185.0f, 185.0f), kBodyRadius) == edit::kNoPick);
    CHECK(edit::PickAt(points, ring, ImVec2(225.0f, 176.0f), kRadius, kLinkRadius, kBodyRadius) ==
          4);
    // Without its body the same click finds nothing: the old behaviour.
    CHECK(edit::PickAt(points, ImVec2(225.0f, 176.0f), kRadius, kLinkRadius) == edit::kNoPick);
}

TEST_CASE("a marker still beats a body drawn across it", "[edit]") {
    // A bone joint sitting on a collider's wireframe: the joint is reachable
    // only here and the wireframe everywhere along it.
    const std::vector<edit::PickPoint> points = {At(1, 100.0f, 100.0f)};
    const std::vector<edit::PickSegment> ring = {Edge(4, 50.0f, 100.0f, 150.0f, 100.0f)};
    CHECK(edit::PickAt(points, ring, ImVec2(102.0f, 100.0f), kRadius, kLinkRadius, kBodyRadius) ==
          1);
    CHECK(edit::PickAt(points, ring, ImVec2(130.0f, 100.0f), kRadius, kLinkRadius, kBodyRadius) ==
          4);
}

TEST_CASE("between a link and a body, the nearer line wins", "[edit]") {
    // A bone link running down x = 100 and a collider edge down x = 110.
    std::vector<edit::PickPoint> points = {
        At(7, 100.0f, 0.0f),
        At(9, 100.0f, 200.0f, 0, 100.0f, true, /*parentSlot=*/0),
    };
    points[1].linkRadius = 20.0f; // a wide fin, so both are in reach below
    const std::vector<edit::PickSegment> body = {Edge(4, 110.0f, 0.0f, 110.0f, 200.0f)};
    CHECK(edit::PickAt(points, body, ImVec2(102.0f, 100.0f), kRadius, kLinkRadius, kBodyRadius) ==
          9);
    CHECK(edit::PickAt(points, body, ImVec2(108.0f, 100.0f), kRadius, kLinkRadius, kBodyRadius) ==
          4);
}

TEST_CASE("a body is as clickable as it is drawn wide", "[edit]") {
    // G-R7, EDIT_MODE_READABILITY_DESIGN.md §7. Draw width and pick width are
    // one number: a stroke drawn wider than the default body radius is
    // clickable across all of it, and one drawn narrower does not shrink the
    // default, which is a floor for the pointer and not a description of the
    // drawing — the rule a link's `linkRadius` already follows.
    std::vector<edit::PickSegment> body = {Edge(4, 100.0f, 100.0f, 300.0f, 100.0f)};
    REQUIRE(edit::PickNearestBody(body, ImVec2(200.0f, 106.0f), kBodyRadius) == 4);
    REQUIRE(edit::PickNearestBody(body, ImVec2(200.0f, 109.0f), kBodyRadius) == edit::kNoPick);

    body[0].radius = 12.0f;
    CHECK(edit::PickNearestBody(body, ImVec2(200.0f, 111.0f), kBodyRadius) == 4);
    CHECK(edit::PickNearestBody(body, ImVec2(200.0f, 113.0f), kBodyRadius) == edit::kNoPick);

    body[0].radius = 1.5f;
    CHECK(edit::PickNearestBody(body, ImVec2(200.0f, 106.0f), kBodyRadius) == 4);
}

TEST_CASE("a pointer that is nowhere picks nothing", "[edit]") {
    // ImGui parks an absent pointer at -FLT_MAX, which a frame with no mouse
    // over the window really has. Missing from there is not automatic: the
    // projection onto a segment is inf - inf = NaN, and `NaN > radius` is
    // FALSE, so before this guard the first link or body asked answered "hit"
    // and a headless capture selected an arbitrary node.
    const std::vector<edit::PickPoint> points = {
        At(7, 100.0f, 100.0f),
        At(9, 260.0f, 40.0f, 0, 100.0f, true, /*parentSlot=*/0),
    };
    // Both lines run right and UP on purpose: the projection is
    // dx*vx + dy*vy, and only a segment whose direction has mixed signs turns
    // -inf + +inf into the NaN that slips past every bound. A link measured
    // down and to the right would pass this test with the guard removed.
    const std::vector<edit::PickSegment> body = {Edge(4, 60.0f, 300.0f, 220.0f, 140.0f)};
    const ImVec2 nowhere(-FLT_MAX, -FLT_MAX);

    CHECK(edit::PickNearestMarker(points, nowhere, kRadius) == edit::kNoPick);
    CHECK(edit::PickNearestLink(points, nowhere, kLinkRadius) == edit::kNoPick);
    CHECK(edit::PickNearestBody(body, nowhere, kBodyRadius) == edit::kNoPick);
    CHECK(edit::PickAt(points, body, nowhere, kRadius, kLinkRadius, kBodyRadius) ==
          edit::kNoPick);
    CHECK(edit::PickAt(points, nowhere, kRadius, kLinkRadius) == edit::kNoPick);
}

TEST_CASE("the marquee takes what is inside it, ascending", "[edit]") {
    const std::vector<edit::PickPoint> points = {
        At(3, 10.0f, 10.0f), At(1, 50.0f, 50.0f), At(2, 500.0f, 50.0f),
        At(0, 50.0f, 500.0f),
    };
    CHECK(edit::PickInRect(points, ImVec2(0.0f, 0.0f), ImVec2(100.0f, 100.0f)) ==
          std::vector<u32>{1, 3});
    // Dragged up and to the left is the same rectangle.
    CHECK(edit::PickInRect(points, ImVec2(100.0f, 100.0f), ImVec2(0.0f, 0.0f)) ==
          std::vector<u32>{1, 3});
    // The edge is inside.
    CHECK(edit::PickInRect(points, ImVec2(50.0f, 50.0f), ImVec2(50.0f, 50.0f)) ==
          std::vector<u32>{1});
    CHECK(edit::PickInRect(points, ImVec2(200.0f, 200.0f), ImVec2(300.0f, 300.0f)).empty());
}

namespace {

std::vector<ImVec2> Box(f32 x0, f32 y0, f32 x1, f32 y1) {
    return {ImVec2(x0, y0), ImVec2(x1, y0), ImVec2(x1, y1), ImVec2(x0, y1)};
}

} // namespace

TEST_CASE("a box or a lasso takes a node it crosses: its marker, its link or its body", "[edit]") {
    std::vector<edit::PickPoint> points = {
        At(0, 0.0f, 0.0f),
        At(1, 200.0f, 0.0f, 0, 100.0f, true, 0),
        At(2, 500.0f, 500.0f),
    };
    const std::vector<edit::PickSegment> bodies = {Edge(2, 400.0f, 400.0f, 600.0f, 400.0f)};
    // Across the middle of the link: the child it is drawn for.
    CHECK(edit::PickInRegion(points, bodies, Box(90.0f, -10.0f, 110.0f, 10.0f)) == std::vector<u32>{1});
    // A link that is the parent's body gives the parent, as a click on it does.
    points[1].linkOwner = 0;
    CHECK(edit::PickInRegion(points, bodies, Box(90.0f, -10.0f, 110.0f, 10.0f)) == std::vector<u32>{0});
    // A link to a parent that cannot be picked is not one.
    points[1].linkOwner = edit::kNoPick;
    points[0].pickable = false;
    CHECK(edit::PickInRegion(points, bodies, Box(90.0f, -10.0f, 110.0f, 10.0f)).empty());
    points[0].pickable = true;
    // Across a drawn body, nowhere near its marker.
    CHECK(edit::PickInRegion(points, bodies, Box(490.0f, 390.0f, 510.0f, 410.0f)) == std::vector<u32>{2});
    // A lasso round the marker, and round the whole rig, each node once.
    const std::vector<ImVec2> lasso = {ImVec2(480.0f, 480.0f), ImVec2(520.0f, 480.0f), ImVec2(500.0f, 520.0f)};
    CHECK(edit::PickInRegion(points, bodies, lasso) == std::vector<u32>{2});
    CHECK(edit::PickInRegion(points, bodies, Box(-50.0f, -50.0f, 650.0f, 650.0f)) == std::vector<u32>{0, 1, 2});
    CHECK(edit::PickInRegion(points, bodies, Box(250.0f, 100.0f, 300.0f, 150.0f)).empty());
    // Fewer than three corners is no region.
    CHECK(edit::PickInRegion(points, bodies, std::vector<ImVec2>{ImVec2(0.0f, 0.0f), ImVec2(9.0f, 9.0f)}).empty());
}

// The UV window's gizmo without ImGui (EDIT_MODE_UV_DESIGN.md §7.1): which
// handle a point is on in each mode, and what a drag from each one means.

#include "ui/uv_gizmo.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace whiteout;
using namespace whiteout::flakes;
using Catch::Approx;
using uv_gizmo::Handle;
using uv_gizmo::Hit;
using uv_gizmo::Mode;

namespace {

constexpr f32 kPi = 3.14159265358979f;

/// A 200 x 100 box at (100, 100) on an 800 x 600 canvas, at 100 %.
uv_gizmo::Layout Box() {
    return uv_gizmo::LayoutOf(Vector2f{100, 100}, Vector2f{300, 200}, Vector2f{800, 600}, 1.0f);
}

} // namespace

TEST_CASE("UV gizmo: a box too small for its handles is drawn big enough", "[uv][gizmo]") {
    // A selected edge along U: no height at all.
    const uv_gizmo::Layout g = uv_gizmo::LayoutOf(Vector2f{100, 50}, Vector2f{200, 50}, Vector2f{800, 600}, 1.0f);
    CHECK(g.centre.x == Approx(150.0f));
    CHECK(g.centre.y == Approx(50.0f));
    CHECK(g.high.y - g.low.y >= 30.0f);
    CHECK(g.high.x - g.low.x == Approx(100.0f));
    // The four sides stand apart, so each is its own handle.
    CHECK(uv_gizmo::HandleAt(g, Mode::Scale, uv_gizmo::SideOf(g, 0)) == Hit{Handle::Side, 0});
    CHECK(uv_gizmo::HandleAt(g, Mode::Scale, uv_gizmo::SideOf(g, 2)) == Hit{Handle::Side, 2});
}

TEST_CASE("UV gizmo: the ring stays on a canvas smaller than the box", "[uv][gizmo]") {
    const uv_gizmo::Layout g =
        uv_gizmo::LayoutOf(Vector2f{-2000, -2000}, Vector2f{2000, 2000}, Vector2f{800, 600}, 1.0f);
    CHECK(g.ring <= 0.45f * 600.0f + 1e-3f);
    CHECK(uv_gizmo::HandleAt(g, Mode::Rotate, Vector2f{g.centre.x + g.ring, g.centre.y}).handle == Handle::Ring);
}

TEST_CASE("UV gizmo: Move takes the centre, then the arrows, then the box", "[uv][gizmo]") {
    const uv_gizmo::Layout g = Box();
    const Vector2f c = g.centre;
    CHECK(uv_gizmo::HandleAt(g, Mode::Move, c).handle == Handle::Centre);
    // U runs right, V down, the image's way.
    CHECK(uv_gizmo::HandleAt(g, Mode::Move, Vector2f{c.x + 40, c.y + 2}).handle == Handle::AxisU);
    CHECK(uv_gizmo::HandleAt(g, Mode::Move, Vector2f{c.x - 2, c.y + 40}).handle == Handle::AxisV);
    // The arrow's far end grabs, and its letter past it; behind the centre it
    // is the box.
    CHECK(uv_gizmo::HandleAt(g, Mode::Move, Vector2f{c.x + g.arrow, c.y}).handle == Handle::AxisU);
    CHECK(uv_gizmo::HandleAt(g, Mode::Move, Vector2f{c.x, c.y + g.arrow + 10}).handle == Handle::AxisV);
    CHECK(uv_gizmo::HandleAt(g, Mode::Move, Vector2f{c.x - 40, c.y}).handle == Handle::Inside);
    CHECK(uv_gizmo::HandleAt(g, Mode::Move, Vector2f{110, 110}).handle == Handle::Inside);
    CHECK(uv_gizmo::HandleAt(g, Mode::Move, Vector2f{90, 90}).handle == Handle::None);
    // Move has no ring and no corners.
    CHECK(uv_gizmo::HandleAt(g, Mode::Move, Vector2f{c.x, c.y - g.ring}).handle == Handle::None);
}

TEST_CASE("UV gizmo: Rotate is the ring alone", "[uv][gizmo]") {
    const uv_gizmo::Layout g = Box();
    const Vector2f c = g.centre;
    CHECK(g.ring > std::sqrt(100.0f * 100.0f + 50.0f * 50.0f));
    CHECK(uv_gizmo::HandleAt(g, Mode::Rotate, Vector2f{c.x, c.y - g.ring + 4}).handle == Handle::Ring);
    CHECK(uv_gizmo::HandleAt(g, Mode::Rotate, Vector2f{c.x + g.ring * 0.7071f, c.y + g.ring * 0.7071f}).handle ==
          Handle::Ring);
    CHECK(uv_gizmo::HandleAt(g, Mode::Rotate, c).handle == Handle::None);
    CHECK(uv_gizmo::HandleAt(g, Mode::Rotate, Vector2f{c.x + 40, c.y}).handle == Handle::None);
}

TEST_CASE("UV gizmo: Move and Scale carry Rotate's knob over the box, kept on the canvas", "[uv][gizmo]") {
    // A turn one drag away from either: the knob on its stem over the top
    // side's middle, clear of Scale's handle there.
    const uv_gizmo::Layout g = Box();
    CHECK(g.knob.x == Approx(g.centre.x));
    CHECK(g.knob.y + g.knobRadius < g.low.y - g.grip * 2.0f);
    CHECK(uv_gizmo::HandleAt(g, Mode::Move, g.knob).handle == Handle::Knob);
    CHECK(uv_gizmo::HandleAt(g, Mode::Scale, g.knob).handle == Handle::Knob);
    CHECK(uv_gizmo::HandleAt(g, Mode::Scale, uv_gizmo::SideOf(g, 0)) == Hit{Handle::Side, 0});
    // Rotate has its ring for that.
    CHECK(uv_gizmo::HandleAt(g, Mode::Rotate, g.knob).handle == Handle::None);

    // A box whose top runs off the canvas: the knob comes down onto it, over
    // the box, and is taken before a press inside the box.
    const uv_gizmo::Layout high =
        uv_gizmo::LayoutOf(Vector2f{100, -50}, Vector2f{300, 200}, Vector2f{800, 600}, 1.0f);
    CHECK(high.knob.y >= high.knobRadius);
    CHECK(uv_gizmo::HandleAt(high, Mode::Move, high.knob).handle == Handle::Knob);
    // The canvas's own top left counts, as the window passes it.
    const uv_gizmo::Layout placed =
        uv_gizmo::LayoutOf(Vector2f{100, 90}, Vector2f{300, 200}, Vector2f{800, 600}, 1.0f, Vector2f{50, 80});
    CHECK(placed.knob.y >= 80.0f + placed.knobRadius);
}

TEST_CASE("UV gizmo: All carries Move's handles, Scale's and the knob on one box", "[uv][gizmo]") {
    // 400 x 300: room for every handle.
    const uv_gizmo::Layout g = uv_gizmo::LayoutOf(Vector2f{100, 100}, Vector2f{500, 400}, Vector2f{800, 600}, 1.0f);
    const Vector2f c = g.centre;
    CHECK(uv_gizmo::HandleAt(g, Mode::All, c).handle == Handle::Centre);
    CHECK(uv_gizmo::HandleAt(g, Mode::All, Vector2f{c.x + 40, c.y}).handle == Handle::AxisU);
    CHECK(uv_gizmo::HandleAt(g, Mode::All, Vector2f{c.x, c.y + 40}).handle == Handle::AxisV);
    for (u8 i = 0; i < 4; ++i) {
        CHECK(uv_gizmo::HandleAt(g, Mode::All, uv_gizmo::CornerOf(g, i)) == Hit{Handle::Corner, i});
        CHECK(uv_gizmo::HandleAt(g, Mode::All, uv_gizmo::SideOf(g, i)) == Hit{Handle::Side, i});
    }
    CHECK(uv_gizmo::HandleAt(g, Mode::All, g.knob).handle == Handle::Knob);
    CHECK(uv_gizmo::HandleAt(g, Mode::All, Vector2f{c.x - 60, c.y - 40}).handle == Handle::Inside);
    // The knob turns it: no ring.
    CHECK(uv_gizmo::HandleAt(g, Mode::All, Vector2f{c.x + g.ring, c.y - 20}).handle == Handle::None);
    CHECK(uv_gizmo::ArrowOf(g, Mode::All, 0) == Approx(g.arrow));
    CHECK(uv_gizmo::ArrowOf(g, Mode::All, 1) == Approx(g.arrow));
}

TEST_CASE("UV gizmo: All's arrows end short of the sides, which stand only where there is room", "[uv][gizmo]") {
    // 200 across: the U arrow whole, its two sides beside it. 100 down: no
    // room past the V arrow, so the top and bottom handles are left out.
    const uv_gizmo::Layout g = Box();
    CHECK(uv_gizmo::SidesStand(g, Mode::All, 0));
    CHECK(uv_gizmo::ArrowOf(g, Mode::All, 0) == Approx(g.arrow));
    CHECK(uv_gizmo::HandleAt(g, Mode::All, uv_gizmo::SideOf(g, 1)) == Hit{Handle::Side, 1});
    CHECK(uv_gizmo::HandleAt(g, Mode::All, uv_gizmo::SideOf(g, 3)) == Hit{Handle::Side, 3});
    CHECK_FALSE(uv_gizmo::SidesStand(g, Mode::All, 1));
    CHECK(uv_gizmo::ArrowOf(g, Mode::All, 1) < g.arrow);
    CHECK(uv_gizmo::HandleAt(g, Mode::All, uv_gizmo::SideOf(g, 0)).handle == Handle::Inside);
    CHECK(uv_gizmo::HandleAt(g, Mode::All, uv_gizmo::SideOf(g, 2)).handle == Handle::Inside);
    // The corners scale whatever the box's size, and Scale alone keeps every side.
    for (u8 i = 0; i < 4; ++i)
        CHECK(uv_gizmo::HandleAt(g, Mode::All, uv_gizmo::CornerOf(g, i)) == Hit{Handle::Corner, i});
    CHECK(uv_gizmo::SidesStand(g, Mode::Scale, 1));
    CHECK_FALSE(uv_gizmo::SidesStand(g, Mode::Move, 0));

    // 140 across: the arrow shortens to end, letter and all, before the side.
    const uv_gizmo::Layout mid = uv_gizmo::LayoutOf(Vector2f{100, 100}, Vector2f{240, 240}, Vector2f{800, 600}, 1.0f);
    CHECK(uv_gizmo::SidesStand(mid, Mode::All, 0));
    const f32 arrow = uv_gizmo::ArrowOf(mid, Mode::All, 0);
    CHECK(arrow < mid.arrow);
    const f32 letter = 14.0f;
    CHECK(uv_gizmo::HandleAt(mid, Mode::All, Vector2f{mid.centre.x + arrow + letter, mid.centre.y}).handle ==
          Handle::AxisU);
    CHECK(uv_gizmo::HandleAt(mid, Mode::All, Vector2f{mid.centre.x + arrow + letter + 2, mid.centre.y}).handle ==
          Handle::Inside);
    CHECK(uv_gizmo::HandleAt(mid, Mode::All, uv_gizmo::SideOf(mid, 1)) == Hit{Handle::Side, 1});

    // One vertex, the smallest box there is: centre, corners and arrows apart.
    const uv_gizmo::Layout dot = uv_gizmo::LayoutOf(Vector2f{300, 300}, Vector2f{300, 300}, Vector2f{800, 600}, 1.0f);
    CHECK(uv_gizmo::HandleAt(dot, Mode::All, dot.centre).handle == Handle::Centre);
    for (u8 i = 0; i < 4; ++i)
        CHECK(uv_gizmo::HandleAt(dot, Mode::All, uv_gizmo::CornerOf(dot, i)) == Hit{Handle::Corner, i});
    CHECK(uv_gizmo::HandleAt(dot, Mode::All, Vector2f{dot.centre.x + 20, dot.centre.y}).handle == Handle::AxisU);
    CHECK(uv_gizmo::HandleAt(dot, Mode::All, Vector2f{dot.centre.x, dot.centre.y + 20}).handle == Handle::AxisV);
}

TEST_CASE("UV gizmo: the ring follows a pivot moved off the box, the handles stay on it", "[uv][gizmo]") {
    // The 2D cursor as the pivot (W3): Rotate's ring stands round it, and
    // Scale's handles are still the box's.
    uv_gizmo::Layout g = Box();
    CHECK(g.pivot.x == Approx(g.centre.x));
    CHECK(g.pivot.y == Approx(g.centre.y));
    g.pivot = Vector2f{600, 400};
    CHECK(uv_gizmo::HandleAt(g, Mode::Rotate, Vector2f{600 + g.ring, 400}).handle == Handle::Ring);
    CHECK(uv_gizmo::HandleAt(g, Mode::Rotate, Vector2f{g.centre.x + g.ring, g.centre.y}).handle == Handle::None);
    CHECK(uv_gizmo::HandleAt(g, Mode::Scale, Vector2f{300, 150}) == Hit{Handle::Side, 1});
}

TEST_CASE("UV gizmo: a typed transform reads as the drag's plate does", "[uv][gizmo]") {
    // W3's status line: r in degrees anticlockwise on screen, which is the
    // transform's negative since v runs down.
    const uv_gizmo::Typed r = uv_gizmo::ParseTyped("r 90");
    CHECK(r.kind == uv_gizmo::Typed::Kind::Rotate);
    CHECK(r.radians == Approx(-kPi / 2.0f));
    CHECK(uv_gizmo::ParseTyped("  rotate -45 ").radians == Approx(kPi / 4.0f));
    const uv_gizmo::Typed s = uv_gizmo::ParseTyped("s 0.5");
    CHECK(s.kind == uv_gizmo::Typed::Kind::Scale);
    CHECK(s.scale.x == Approx(0.5f));
    CHECK(s.scale.y == Approx(0.5f));
    const uv_gizmo::Typed su = uv_gizmo::ParseTyped("S 2, 1");
    CHECK(su.scale.x == Approx(2.0f));
    CHECK(su.scale.y == Approx(1.0f));
    const uv_gizmo::Typed m = uv_gizmo::ParseTyped("m0.25");
    CHECK(m.kind == uv_gizmo::Typed::Kind::Move);
    CHECK(m.delta.x == Approx(0.25f));
    CHECK(m.delta.y == 0.0f);
    CHECK(uv_gizmo::ParseTyped("move 0.1 -0.2").delta.y == Approx(-0.2f));
    // What it cannot read, and a scale that would crush the selection.
    for (const char* bad : {"", "r", "r 90 5", "x 1", "s 0", "s 1 0", "m 1 2 3", "r 90deg", "s nan", "r inf"})
        CHECK(uv_gizmo::ParseTyped(bad).kind == uv_gizmo::Typed::Kind::None);
}

TEST_CASE("UV gizmo: Scale's corners and sides go round from the top left", "[uv][gizmo]") {
    const uv_gizmo::Layout g = Box();
    CHECK(uv_gizmo::HandleAt(g, Mode::Scale, Vector2f{102, 98}) == Hit{Handle::Corner, 0});
    CHECK(uv_gizmo::HandleAt(g, Mode::Scale, Vector2f{300, 100}) == Hit{Handle::Corner, 1});
    CHECK(uv_gizmo::HandleAt(g, Mode::Scale, Vector2f{300, 200}) == Hit{Handle::Corner, 2});
    CHECK(uv_gizmo::HandleAt(g, Mode::Scale, Vector2f{100, 200}) == Hit{Handle::Corner, 3});
    CHECK(uv_gizmo::HandleAt(g, Mode::Scale, Vector2f{200, 100}) == Hit{Handle::Side, 0});
    CHECK(uv_gizmo::HandleAt(g, Mode::Scale, Vector2f{300, 150}) == Hit{Handle::Side, 1});
    CHECK(uv_gizmo::HandleAt(g, Mode::Scale, Vector2f{200, 200}) == Hit{Handle::Side, 2});
    CHECK(uv_gizmo::HandleAt(g, Mode::Scale, Vector2f{100, 150}) == Hit{Handle::Side, 3});
    // The odd sides stretch U, the even ones V.
    CHECK(uv_gizmo::SideAxis(1) == 0);
    CHECK(uv_gizmo::SideAxis(0) == 1);
    // Inside is nothing: a press there picks.
    CHECK(uv_gizmo::HandleAt(g, Mode::Scale, Vector2f{150, 130}).handle == Handle::None);
}

TEST_CASE("UV gizmo: a move holds to its arrow, or with Shift to its main axis", "[uv][gizmo]") {
    const Vector2f press{10, 10};
    const Vector2f now{13, 17};
    const Vector2f u = uv_gizmo::MoveDelta(Handle::AxisU, press, now, false);
    CHECK(u.x == Approx(3.0f));
    CHECK(u.y == 0.0f);
    const Vector2f v = uv_gizmo::MoveDelta(Handle::AxisV, press, now, false);
    CHECK(v.x == 0.0f);
    CHECK(v.y == Approx(7.0f));
    const Vector2f free = uv_gizmo::MoveDelta(Handle::Centre, press, now, false);
    CHECK(free.x == Approx(3.0f));
    CHECK(free.y == Approx(7.0f));
    const Vector2f main = uv_gizmo::MoveDelta(Handle::Inside, press, now, true);
    CHECK(main.x == 0.0f);
    CHECK(main.y == Approx(7.0f));
}

TEST_CASE("UV gizmo: a turn goes round more than once, and Ctrl steps it", "[uv][gizmo]") {
    const Vector2f pivot{0, 0};
    // A full circle and a quarter, in eighths: never a jump at the half turn.
    f32 total = 0.0f;
    Vector2f before{1, 0};
    for (u32 i = 1; i <= 10; ++i) {
        const f32 a = static_cast<f32>(i) * kPi / 4.0f;
        const Vector2f now{std::cos(a), std::sin(a)};
        total = uv_gizmo::Turn(total, pivot, before, now);
        before = now;
    }
    CHECK(total == Approx(2.5f * kPi).margin(1e-4f));
    // On the pivot the turn holds.
    CHECK(uv_gizmo::Turn(total, pivot, before, pivot) == total);
    const f32 step = 15.0f * kPi / 180.0f;
    CHECK(uv_gizmo::SnapTurn(20.0f * kPi / 180.0f, step) == Approx(15.0f * kPi / 180.0f));
    CHECK(uv_gizmo::SnapTurn(0.3f, 0.0f) == 0.3f);
}

TEST_CASE("UV gizmo: a corner keeps the shape, Shift frees it, a side stretches one axis", "[uv][gizmo]") {
    const Vector2f pivot{0, 0};
    const Vector2f corner{100, 50};
    // Along the diagonal: twice as far is twice the size, both ways.
    const Vector2f twice = uv_gizmo::ScaleFactors({Handle::Corner, 2}, pivot, corner, Vector2f{200, 100}, false, 0);
    CHECK(twice.x == Approx(2.0f));
    CHECK(twice.y == Approx(2.0f));
    // Off the diagonal it still keeps the shape: the pointer's share of it.
    const Vector2f kept = uv_gizmo::ScaleFactors({Handle::Corner, 2}, pivot, corner, Vector2f{200, 50}, false, 0);
    CHECK(kept.x == Approx(kept.y));
    CHECK(kept.x > 1.0f);
    // Shift: each axis follows the pointer.
    const Vector2f free = uv_gizmo::ScaleFactors({Handle::Corner, 2}, pivot, corner, Vector2f{200, 75}, true, 0);
    CHECK(free.x == Approx(2.0f));
    CHECK(free.y == Approx(1.5f));
    // The right side stretches U alone; the top side V alone.
    const Vector2f right = uv_gizmo::ScaleFactors({Handle::Side, 1}, pivot, Vector2f{100, 0}, Vector2f{150, 80}, false, 0);
    CHECK(right.x == Approx(1.5f));
    CHECK(right.y == 1.0f);
    const Vector2f top = uv_gizmo::ScaleFactors({Handle::Side, 0}, pivot, Vector2f{0, -50}, Vector2f{30, -25}, false, 0);
    CHECK(top.x == 1.0f);
    CHECK(top.y == Approx(0.5f));
}

TEST_CASE("UV gizmo: a scale never mirrors, and Ctrl steps it by tenths", "[uv][gizmo]") {
    const Vector2f pivot{0, 0};
    // Dragged through the pivot: held at 1 %, not turned inside out.
    const Vector2f through =
        uv_gizmo::ScaleFactors({Handle::Corner, 2}, pivot, Vector2f{100, 50}, Vector2f{-100, -50}, false, 0);
    CHECK(through.x == Approx(0.01f));
    CHECK(through.y == Approx(0.01f));
    const Vector2f stepped =
        uv_gizmo::ScaleFactors({Handle::Side, 1}, pivot, Vector2f{100, 0}, Vector2f{123, 0}, false, 0.1f);
    CHECK(stepped.x == Approx(1.2f));
    // The axis a side does not reach is left exactly alone by the step.
    CHECK(stepped.y == 1.0f);
}

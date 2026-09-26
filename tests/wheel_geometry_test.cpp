// ============================================================================
// G-W3 — the node wheel's ring geometry (EDIT_MODE_WHEEL_PLAN.md §6).
//
// `SectorAt` is the whole of what a user aims at: which of N equal sectors a
// pointer is in, N first and clockwise, with a dead zone at the centre. It is a
// free function for exactly this reason — no ImGui context, no window, no
// device — so the arithmetic the ring is drawn with is the arithmetic driven
// here.
// ============================================================================

#include "imgui_wheel.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;

namespace {

constexpr f32 kPi = 3.14159265358979323846f;
constexpr ImVec2 kCentre{400.0f, 300.0f};
constexpr f32 kDeadZone = 26.0f;

/// A point @p radius away from the centre at @p degrees clockwise from North,
/// on a Y-down screen.
ImVec2 At(f32 degrees, f32 radius) {
    const f32 a = degrees * kPi / 180.0f;
    return ImVec2(kCentre.x + std::sin(a) * radius, kCentre.y - std::cos(a) * radius);
}

} // namespace

TEST_CASE("the dead zone answers with no sector", "[wheel]") {
    CHECK(tools::SectorAt(kCentre, kCentre, 8, kDeadZone) == tools::kNoSector);
    // Every direction, just inside and just outside.
    for (i32 d = 0; d < 360; d += 15) {
        const f32 deg = static_cast<f32>(d);
        CHECK(tools::SectorAt(kCentre, At(deg, kDeadZone - 1.0f), 8, kDeadZone) ==
              tools::kNoSector);
        CHECK(tools::SectorAt(kCentre, At(deg, kDeadZone + 1.0f), 8, kDeadZone) !=
              tools::kNoSector);
    }
}

TEST_CASE("each sector claims the direction it is drawn at", "[wheel]") {
    // Sector 0 is North and the rest run clockwise, which is the order
    // `DrawWheel` lays the labels out in.
    for (i32 n : {4, 6, 8, 12}) {
        const f32 step = 360.0f / static_cast<f32>(n);
        for (i32 i = 0; i < n; ++i) {
            const f32 centreOf = step * static_cast<f32>(i);
            CHECK(tools::SectorAt(kCentre, At(centreOf, 90.0f), n, kDeadZone) == i);
            // And well past the ring: SectorAt is the direction alone, and the
            // ring's own edge is `SectorInReach`'s to apply.
            CHECK(tools::SectorAt(kCentre, At(centreOf, 4000.0f), n, kDeadZone) == i);
        }
    }
}

TEST_CASE("the two sides of a boundary go to the two neighbours", "[wheel]") {
    constexpr i32 kN = 8;
    const f32 step = 360.0f / static_cast<f32>(kN);
    for (i32 i = 0; i < kN; ++i) {
        // The boundary between sector i and sector i+1.
        const f32 edge = step * (static_cast<f32>(i) + 0.5f);
        CHECK(tools::SectorAt(kCentre, At(edge - 1.0f, 90.0f), kN, kDeadZone) == i);
        CHECK(tools::SectorAt(kCentre, At(edge + 1.0f, 90.0f), kN, kDeadZone) == (i + 1) % kN);
    }
}

TEST_CASE("the ring wraps at N with no gap and no overlap", "[wheel]") {
    constexpr i32 kN = 8;
    // A full turn in fine steps: every answer is a valid sector, and the run of
    // answers changes exactly N times.
    std::vector<i32> seen;
    for (i32 d = 0; d < 3600; ++d) {
        const i32 sector = tools::SectorAt(kCentre, At(static_cast<f32>(d) * 0.1f, 120.0f), kN,
                                           kDeadZone);
        REQUIRE(sector >= 0);
        REQUIRE(sector < kN);
        if (seen.empty() || seen.back() != sector)
            seen.push_back(sector);
    }
    // North straddles 0 degrees, so the sweep starts and ends inside sector 0:
    // N changes, plus the closing one back into it.
    CHECK(seen.size() == static_cast<usize>(kN) + 1);
    CHECK(seen.front() == 0);
    CHECK(seen.back() == 0);
    for (usize i = 1; i + 1 < seen.size(); ++i)
        CHECK(seen[i] == static_cast<i32>(i));
}

TEST_CASE("past the ring's edge is no sector, so a click there chooses nothing", "[wheel]") {
    // EDIT_MODE_WHEEL_PLAN.md §6: a click outside the ring closes it. Firing the
    // direction instead hid the selection every time the ring was dismissed
    // with a click below it, which is where Hide sits.
    tools::WheelStyle style;
    style.deadZone = kDeadZone;
    const f32 edge = style.radius + style.reach;
    for (i32 i = 0; i < 8; ++i) {
        const f32 deg = 45.0f * static_cast<f32>(i);
        CHECK(tools::SectorInReach(kCentre, At(deg, style.radius), 8, style) == i);
        CHECK(tools::SectorInReach(kCentre, At(deg, edge - 1.0f), 8, style) == i);
        CHECK(tools::SectorInReach(kCentre, At(deg, edge + 1.0f), 8, style) == tools::kNoSector);
        CHECK(tools::SectorInReach(kCentre, At(deg, 4000.0f), 8, style) == tools::kNoSector);
        // The dead zone still answers none, as SectorAt's does.
        CHECK(tools::SectorInReach(kCentre, At(deg, kDeadZone - 1.0f), 8, style) ==
              tools::kNoSector);
    }
}

TEST_CASE("a ring with no sectors answers with none", "[wheel]") {
    CHECK(tools::SectorAt(kCentre, At(0.0f, 90.0f), 0, kDeadZone) == tools::kNoSector);
    CHECK(tools::SectorAt(kCentre, At(0.0f, 90.0f), -3, kDeadZone) == tools::kNoSector);
}

TEST_CASE("the dead zone takes a click only on a wheel with a centre entry", "[wheel]") {
    // The UV wheel's repeat (EDIT_MODE_UV_REDESIGN.md §14.8) lives there; every
    // other wheel has none, and its dead zone still chooses nothing.
    tools::WheelStyle style;
    style.deadZone = kDeadZone;
    CHECK(tools::WheelHit(kCentre, kCentre, 8, style, true) == tools::kCentre);
    CHECK(tools::WheelHit(kCentre, At(30.0f, kDeadZone - 1.0f), 8, style, true) == tools::kCentre);
    CHECK(tools::WheelHit(kCentre, kCentre, 8, style, false) == tools::kNoSector);
    CHECK(tools::WheelHit(kCentre, At(30.0f, kDeadZone - 1.0f), 8, style, false) == tools::kNoSector);
    for (i32 i = 0; i < 8; ++i) {
        const f32 deg = 45.0f * static_cast<f32>(i);
        CHECK(tools::WheelHit(kCentre, At(deg, style.radius), 8, style, true) == i);
        CHECK(tools::WheelHit(kCentre, At(deg, style.radius), 8, style, false) == i);
        CHECK(tools::WheelHit(kCentre, At(deg, 4000.0f), 8, style, true) == tools::kNoSector);
    }
}

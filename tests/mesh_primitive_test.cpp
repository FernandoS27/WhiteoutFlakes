// What each of Create's steps MEASURES (EDIT_MODE_MODELLING_UX_DESIGN.md §7.6).
//
// `mesh_steps_test` holds the order -- a box is a place, a base and a height, a
// sphere is a place and a radius. This is the other half: what the pointer
// actually says at each one, and where the shape ends up because of it. The
// defect it stands against is the one every naive placement has: a shape built
// around the origin, dropped at the point that was clicked, is half buried in
// the ground, and a height measured where the pointer lands cannot be measured
// at all from straight above.
//
// Device-free: no ImGui, no session, no document, no camera. The rays are
// orthographic, so every answer is one the reader can check by hand -- a
// perspective camera's rays fan out, but a step only ever asks "where does this
// ray meet that plane?", and parallel rays answer that just as well.

#include "edit/mesh_primitive.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace whiteout;
using namespace whiteout::flakes;
using edit::MeshStep;
using edit::PrimitiveDraft;
using edit::PrimitiveKind;
using edit::PrimitiveRay;

namespace {

/// A view three quarters on, which is how a model is usually looked at: it
/// meets the ground well (its pitch is past the 0.34 the ground plane needs)
/// and its screen-up is half world Z.
const Vector3f kAhead = Vector3f{0.0f, 1.0f, -1.0f}.normalized();
const Vector3f kUp = Vector3f{0.0f, 1.0f, 1.0f}.normalized();

/// A view level with the ground, which nothing on the ground can be measured
/// from: a front elevation.
const Vector3f kLevelAhead = Vector3f{0, 1, 0};
const Vector3f kLevelUp = Vector3f{0, 0, 1};

/// The pointer over @p at, seen along @p ahead: an orthographic ray THROUGH
/// that point, from far enough back that everything is in front of it. So any
/// plane containing @p at is met at @p at exactly, whichever plane a step picks.
PrimitiveRay Over(const Vector3f& at, const Vector3f& ahead = kAhead,
                  const Vector3f& up = kUp) {
    PrimitiveRay ray;
    ray.origin = at - ahead * 500.0f;
    ray.direction = ahead;
    ray.forward = ahead;
    ray.up = up;
    return ray;
}

bool Near(const Vector3f& a, const Vector3f& b, f32 slack = 1e-3f) {
    return (a - b).length() <= slack;
}

} // namespace

TEST_CASE("A shape opens at the numbers the tool already has", "[mesh][primitive]") {
    // Before a step has measured anything the box on screen is still a box, at
    // the size the caddy says -- and it STANDS ON the point it will be placed
    // at, because that point is its base. A shape drawn round the click would
    // be half underground and would then be made somewhere else.
    const PrimitiveDraft draft = edit::BeginPrimitive(PrimitiveKind::Box, {5, -3, 2}, {4, 5, 6});
    CHECK(Near(draft.base, {5, -3, 2}));
    CHECK(Near(draft.size, {4, 5, 6}));
    CHECK(Near(edit::PrimitiveCentre(draft), {5, -3, 8}));
    // Which is the box spanning centre.z +/- size.z: 2 up to 14, sitting on 2.
    CHECK(edit::PrimitiveCentre(draft).z - draft.size.z == Catch::Approx(2.0f));
}

TEST_CASE("A box's base is drawn corner to corner, then grown up from it",
          "[mesh][primitive]") {
    PrimitiveDraft draft = edit::BeginPrimitive(PrimitiveKind::Box, {0, 0, 0}, {10, 10, 10});

    // Placed: the first corner, on the ground plane through where it stands,
    // which is the plane its base will be cut in.
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Where, Over({30, -12, 0}), 0.0f));
    CHECK(Near(draft.base, {30, -12, 0}));
    CHECK(Near(draft.corner, {30, -12, 0}));

    // Sized: the pointer is the opposite corner, so the base's middle sits
    // halfway and each half-extent is half the span.
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Base, Over({42, -4, 0}), 0.0f));
    CHECK(draft.size.x == Catch::Approx(6.0f));
    CHECK(draft.size.y == Catch::Approx(4.0f));
    CHECK(Near(draft.base, {36, -8, 0}));
    // The other side of the corner spans the same, the other way.
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Base, Over({18, -20, 0}), 0.0f));
    CHECK(draft.size.x == Catch::Approx(6.0f));
    CHECK(draft.size.y == Catch::Approx(4.0f));
    CHECK(Near(draft.base, {24, -16, 0}));

    // Raised: the step opens at nothing and grows with the hand, measured by
    // moving UP the screen from where the pointer was when it opened.
    edit::OpenPrimitiveStep(draft, MeshStep::Rise, Over(draft.base));
    CHECK(Near(draft.grab, draft.base));
    CHECK(draft.rise == Catch::Approx(0.0f));
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Rise, Over(draft.base + kUp * 20.0f), 0.0f));
    CHECK(draft.rise == Catch::Approx(20.0f));
    CHECK(draft.size.z == Catch::Approx(10.0f));

    // And it stands ON its base, not around it: `MakeBox` cuts about the
    // origin, so the shape is placed half its height above what was clicked.
    CHECK(Near(edit::PrimitiveCentre(draft), {24, -16, 10}));
    CHECK(Near(draft.size, {6, 4, 10}));
}

TEST_CASE("A height dragged downward builds downward", "[mesh][primitive]") {
    // The sign is the whole reason `rise` is kept beside `size.z`: a half-extent
    // has none, so a shape hung below its base could not be told from one
    // standing on it.
    PrimitiveDraft draft = edit::BeginPrimitive(PrimitiveKind::Cylinder, {0, 0, 50}, {3, 3, 3});
    edit::OpenPrimitiveStep(draft, MeshStep::Rise, Over(draft.base));
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Rise, Over(draft.base - kUp * 12.0f), 0.0f));
    CHECK(draft.rise == Catch::Approx(-12.0f));
    CHECK(draft.size.z == Catch::Approx(6.0f));
    CHECK(Near(edit::PrimitiveCentre(draft), {0, 0, 44}));
}

TEST_CASE("A height is measured from a level view, which is where one is set",
          "[mesh][primitive]") {
    // The plane that answers a height is the one FACING the camera, never the
    // ground: a front elevation -- the view you go to precisely BECAUSE you
    // want to see how tall a thing is -- runs along the ground and could not
    // measure against it at all.
    PrimitiveDraft draft = edit::BeginPrimitive(PrimitiveKind::Box, {0, 0, 0}, {5, 5, 5});
    edit::OpenPrimitiveStep(draft, MeshStep::Rise, Over(draft.base, kLevelAhead, kLevelUp));
    CHECK(Near(draft.grab, draft.base));
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Rise,
                               Over(draft.base + kLevelUp * 9.0f, kLevelAhead, kLevelUp), 0.0f));
    CHECK(draft.rise == Catch::Approx(9.0f));
    CHECK(draft.size.z == Catch::Approx(4.5f));
}

TEST_CASE("A sphere is its own middle, and is sized where it is seen", "[mesh][primitive]") {
    // The node editor's rule, and for its reason: a sphere has no base to
    // measure a radius in, so the plane facing the camera is the only one that
    // answers from every angle -- including one looking straight down it.
    PrimitiveDraft draft = edit::BeginPrimitive(PrimitiveKind::Sphere, {0, 0, 0}, {10, 10, 10});
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Where, Over({8, 8, 0}), 0.0f));
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Radius, Over(draft.base + kUp * 7.0f), 0.0f));
    CHECK(draft.size.x == Catch::Approx(7.0f));
    // `MakeSphere` reads x for everything, so the box drawn round it is the
    // ball's own reach rather than three unrelated numbers.
    CHECK(Near(draft.size, {7, 7, 7}));
    CHECK(Near(edit::PrimitiveCentre(draft), draft.base));

    // And it is sized from a level view just as well, which is the point of
    // measuring it where it is seen.
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Radius,
                               Over(draft.base + kLevelUp * 3.0f, kLevelAhead, kLevelUp), 0.0f));
    CHECK(draft.size.x == Catch::Approx(3.0f));
}

TEST_CASE("A round base is measured in the base, not at the camera", "[mesh][primitive]") {
    // A cylinder and a cone DO have a base, and their radius belongs in it --
    // otherwise a view looking down would size them by how far up the screen
    // the pointer went.
    for (const PrimitiveKind kind : {PrimitiveKind::Cylinder, PrimitiveKind::Cone}) {
        PrimitiveDraft draft = edit::BeginPrimitive(kind, {0, 0, 0}, {10, 10, 10});
        REQUIRE(edit::AimPrimitive(draft, MeshStep::Radius, Over({9, 0, 0}), 0.0f));
        CHECK(draft.size.x == Catch::Approx(9.0f));
        CHECK(draft.size.y == Catch::Approx(9.0f));
        // A round shape has no separate height yet: the radius left `size.z`
        // alone, which is the step after it.
        CHECK(draft.size.z == Catch::Approx(10.0f));
    }
}

TEST_CASE("A plane has no height to rise by", "[mesh][primitive]") {
    PrimitiveDraft draft = edit::BeginPrimitive(PrimitiveKind::Plane, {0, 0, 0}, {10, 10, 10});
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Where, Over({-4, 6, 0}), 0.0f));
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Base, Over({2, 16, 0}), 0.0f));
    CHECK(draft.size.x == Catch::Approx(3.0f));
    CHECK(draft.size.y == Catch::Approx(5.0f));
    // Flat on the ground between its corners, however tall the last shape was.
    CHECK(Near(edit::PrimitiveCentre(draft), {-1, 11, 0}));
}

TEST_CASE("A view too level to meet the ground places in the air instead",
          "[mesh][primitive]") {
    // A front elevation cannot answer "where on the ground?", so the placement
    // moves to the plane facing the camera -- which is how a shape is put up in
    // the air from the front, and is `FacingPlane`'s rule in the node editor.
    PrimitiveDraft draft = edit::BeginPrimitive(PrimitiveKind::Box, {0, 0, 0}, {10, 10, 10});
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Where, Over({5, 0, 40}, kLevelAhead, kLevelUp),
                               0.0f));
    CHECK(Near(draft.base, {5, 0, 40}));
}

TEST_CASE("A ray that cannot answer a step leaves the shape where it was",
          "[mesh][primitive]") {
    // The base IS the ground plane, so a level view runs along it and measures
    // nothing. The draft keeps what it had, which is what stops a grazing ray
    // from throwing the shape across the scene.
    PrimitiveDraft draft = edit::BeginPrimitive(PrimitiveKind::Box, {2, 2, 0}, {6, 7, 8});
    const PrimitiveDraft before = draft;
    CHECK_FALSE(edit::AimPrimitive(draft, MeshStep::Base,
                                   Over({20, 20, 0}, kLevelAhead, kLevelUp), 0.0f));
    CHECK(Near(draft.size, before.size));
    CHECK(Near(draft.base, before.base));

    // And a step that is not one of Create's is never measured at all.
    CHECK_FALSE(edit::AimPrimitive(draft, MeshStep::Target, Over({20, 20, 0}), 0.0f));
    CHECK_FALSE(edit::AimPrimitive(draft, MeshStep::Amount, Over({20, 20, 0}), 0.0f));
    CHECK(Near(draft.size, before.size));
}

TEST_CASE("The grid snaps a placement and a size", "[mesh][primitive]") {
    PrimitiveDraft draft = edit::BeginPrimitive(PrimitiveKind::Box, {0, 0, 0}, {10, 10, 10});
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Where, Over({12, -7, 0}), 5.0f));
    CHECK(Near(draft.base, {10, -5, 0}));
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Base, Over({21, -5, 0}), 5.0f));
    CHECK(draft.size.x == Catch::Approx(5.0f));
    // Snapped to nothing is still a shape: a half-extent of zero is a shape
    // with no inside, which the kernel would take and nobody could see.
    CHECK(draft.size.y == Catch::Approx(0.01f));

    edit::OpenPrimitiveStep(draft, MeshStep::Rise, Over(draft.base));
    REQUIRE(edit::AimPrimitive(draft, MeshStep::Rise, Over(draft.base + kUp * 17.0f), 5.0f));
    CHECK(draft.rise == Catch::Approx(15.0f));
}

// ============================================================================
// G2 — the arithmetic every host-side overlay in the editor rests on
// (EDIT_MODE_DESIGN.md §15, G2).
//
// The markers, the picker and the gizmo all project through one header
// (tools/common/camera_project.h) precisely so they cannot drift apart; this is
// where that header is held to its claims:
//
//   * project / unproject round-trips, so a marker is drawn where it can be
//     clicked;
//   * the closest-point and ray-plane solves against hand-computed answers;
//   * screen-constant sizing across a zoom range;
//   * the degenerate parallel-ray cases REFUSE rather than answer, which is
//     what lets a drag hold its last good delta instead of throwing the model
//     across the scene;
//   * snapping quantises the delta and not the result.
//
// Device-free: a camera object and arithmetic. No window, no ImGui context, no
// GPU — `ImVec2` is only the pair of floats the overlay already holds pixels in.
// ============================================================================

#include "camera_project.h"
#include "imgui_gizmo.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace whiteout;
using namespace whiteout::flakes;

namespace {

constexpr f32 kWidth = 1280.0f;
constexpr f32 kHeight = 800.0f;

/// Looking down -X at the origin from 200 units out, which puts the fixture's
/// points comfortably in front of the near plane.
renderer::Camera MakeCamera(f32 distance = 200.0f) {
    renderer::Camera camera;
    camera.Reset();
    camera.SetYaw(0.0f);
    camera.SetPitch(0.0f);
    camera.SetTarget(0.0f, 0.0f, 0.0f);
    camera.SetDistance(distance);
    return camera;
}

tools::CameraProjection Projection(const renderer::Camera& camera) {
    return tools::MakeCameraProjection(camera, ImVec2(0.0f, 0.0f), ImVec2(kWidth, kHeight));
}

f32 DistanceToRay(const Vector3f& point, const Vector3f& origin, const Vector3f& dir) {
    const Vector3f w = point - origin;
    return cross(w, dir).length();
}

} // namespace

TEST_CASE("a projected point unprojects onto the ray that hits it", "[gizmo]") {
    const renderer::Camera camera = MakeCamera();
    const tools::CameraProjection cp = Projection(camera);

    const Vector3f points[] = {
        {0, 0, 0}, {0, 30, 10}, {0, -20, -15}, {-40, 10, 5}, {25, -35, 60},
    };
    for (const Vector3f& p : points) {
        ImVec2 screen;
        f32 depth = 0.0f;
        INFO(p.x << ", " << p.y << ", " << p.z);
        REQUIRE(tools::WorldToScreen(cp, p, &screen, &depth));
        CHECK(depth > 0.0f);

        Vector3f origin, dir;
        tools::ScreenToRay(cp, screen, &origin, &dir);
        // On the ray, and in front of it rather than behind.
        CHECK(DistanceToRay(p, origin, dir) == Catch::Approx(0.0f).margin(1e-2f));
        CHECK((p - origin).dot(dir) > 0.0f);
    }
}

TEST_CASE("an orthographic view has no vanishing point, and is the perspective one's size at the target",
          "[gizmo][camera]") {
    renderer::Camera camera = MakeCamera();
    const tools::CameraProjection perspective = Projection(camera);
    camera.SetOrthographic(true);
    REQUIRE(camera.IsOrthographic());
    const tools::CameraProjection cp = Projection(camera);
    REQUIRE(cp.orthographic);

    // What is at the target's depth lands where the perspective view put it.
    for (const Vector3f& p : {Vector3f{0, 0, 0}, Vector3f{0, 30, 10}, Vector3f{0, -55, -40}}) {
        ImVec2 was, now;
        REQUIRE(tools::WorldToScreen(perspective, p, &was));
        REQUIRE(tools::WorldToScreen(cp, p, &now));
        CHECK(now.x == Catch::Approx(was.x).margin(0.05));
        CHECK(now.y == Catch::Approx(was.y).margin(0.05));
    }
    // Nearer or further, a point stays on its pixel, and a unit is as wide.
    ImVec2 at, nearer, further;
    f32 depth = 0.0f, depthNearer = 0.0f;
    REQUIRE(tools::WorldToScreen(cp, Vector3f{0, 30, 10}, &at, &depth));
    REQUIRE(tools::WorldToScreen(cp, Vector3f{120, 30, 10}, &nearer, &depthNearer));
    REQUIRE(tools::WorldToScreen(cp, Vector3f{-150, 30, 10}, &further));
    CHECK(nearer.x == Catch::Approx(at.x).margin(0.01));
    CHECK(nearer.y == Catch::Approx(at.y).margin(0.01));
    CHECK(further.x == Catch::Approx(at.x).margin(0.01));
    CHECK(tools::PixelsPerUnit(cp, Vector3f{120, 0, 0}) == Catch::Approx(tools::PixelsPerUnit(cp, Vector3f{-150, 0, 0})));
    // The depth still orders them, where clip w no longer does.
    CHECK(depthNearer == Catch::Approx(depth - 120.0f).margin(0.01));

    // Every pixel's ray runs along the view, and still reaches its point.
    Vector3f origin, dir, centreOrigin, centreDir;
    tools::ScreenToRay(cp, ImVec2(kWidth * 0.5f, kHeight * 0.5f), &centreOrigin, &centreDir);
    tools::ScreenToRay(cp, at, &origin, &dir);
    CHECK(dir.dot(centreDir) == Catch::Approx(1.0f).margin(1e-5));
    CHECK(dir.dot(cp.forward) == Catch::Approx(1.0f).margin(1e-5));
    CHECK(DistanceToRay(Vector3f{0, 30, 10}, origin, dir) < 0.05f);

    // A zoom is still the distance, and never brings the eye into what was framed.
    camera.SetSubjectRadius(60.0f);
    camera.SetDistance(20.0f);
    const tools::CameraProjection close = Projection(camera);
    CHECK(tools::PixelsPerUnit(close, Vector3f{0, 0, 0}) == Catch::Approx(tools::PixelsPerUnit(cp, Vector3f{0, 0, 0}) * 10.0f));
    CHECK((camera.GetSource() - camera.GetTarget()).length() == Catch::Approx(140.0f));
    CHECK((camera.GetOrbitSource() - camera.GetTarget()).length() == Catch::Approx(20.0f));
    const Vector4f front = tools::MulRow(Vector3f{59, 0, 0}, 1.0f, close.viewProj);
    CHECK(front.z > 0.0f);
    CHECK(front.z < 1.0f);

    // A model's own camera is its lens, whatever the orbit is drawn through.
    camera.SetDirectPose(Vector3f{200, 0, 0}, Vector3f{0, 0, 0});
    CHECK_FALSE(camera.IsOrthographic());
    CHECK_FALSE(Projection(camera).orthographic);
}

TEST_CASE("the screen rect is where the projection lands", "[gizmo]") {
    const renderer::Camera camera = MakeCamera();
    const tools::CameraProjection cp = Projection(camera);
    ImVec2 centre;
    REQUIRE(tools::WorldToScreen(cp, Vector3f{0, 0, 0}, &centre));
    // The camera's target is the middle of the rect, and the rect is the
    // caller's rather than the render target's.
    CHECK(centre.x == Catch::Approx(kWidth * 0.5f).margin(0.5f));
    CHECK(centre.y == Catch::Approx(kHeight * 0.5f).margin(0.5f));

    // Screen y runs DOWN: a point higher in the world lands nearer the top.
    ImVec2 above;
    REQUIRE(tools::WorldToScreen(cp, Vector3f{0, 0, 30}, &above));
    CHECK(above.y < centre.y);

    const tools::CameraProjection offset =
        tools::MakeCameraProjection(camera, ImVec2(100.0f, 50.0f), ImVec2(kWidth, kHeight));
    ImVec2 shifted;
    REQUIRE(tools::WorldToScreen(offset, Vector3f{0, 0, 0}, &shifted));
    CHECK(shifted.x == Catch::Approx(centre.x + 100.0f).margin(0.5f));
    CHECK(shifted.y == Catch::Approx(centre.y + 50.0f).margin(0.5f));
}

TEST_CASE("a point behind the eye has no screen position", "[gizmo]") {
    const renderer::Camera camera = MakeCamera();
    const tools::CameraProjection cp = Projection(camera);
    // The camera sits at +X looking towards the origin, so this is behind it.
    ImVec2 screen{-1.0f, -1.0f};
    CHECK_FALSE(tools::WorldToScreen(cp, Vector3f{400, 0, 0}, &screen));
    // Untouched, not wrapped round to a plausible-looking pixel.
    CHECK(screen.x == -1.0f);
    CHECK(screen.y == -1.0f);
}

TEST_CASE("ray against a plane, and the degenerate case that refuses", "[gizmo]") {
    Vector3f hit{9, 9, 9};
    REQUIRE(tools::RayPlane(Vector3f{0, 0, 10}, Vector3f{0, 0, -1}, Vector3f{0, 0, 0},
                            Vector3f{0, 0, 1}, &hit));
    CHECK(hit.x == Catch::Approx(0.0f).margin(1e-4f));
    CHECK(hit.y == Catch::Approx(0.0f).margin(1e-4f));
    CHECK(hit.z == Catch::Approx(0.0f).margin(1e-4f));

    // An oblique ray, hand-computed: from (0,0,10) along (1,0,-1)/sqrt2 the
    // plane z = 0 is met at (10, 0, 0).
    REQUIRE(tools::RayPlane(Vector3f{0, 0, 10}, Vector3f{1, 0, -1}.normalized(), Vector3f{0, 0, 0},
                            Vector3f{0, 0, 1}, &hit));
    CHECK(hit.x == Catch::Approx(10.0f).margin(1e-3f));
    CHECK(hit.z == Catch::Approx(0.0f).margin(1e-3f));

    // Parallel to the plane: no answer at all, so the caller holds its last
    // good delta rather than snapping.
    const Vector3f before = hit;
    CHECK_FALSE(tools::RayPlane(Vector3f{0, 0, 10}, Vector3f{1, 0, 0}, Vector3f{0, 0, 0},
                                Vector3f{0, 0, 1}, &hit));
    CHECK(hit.x == before.x);
    // Behind the ray's origin is a refusal too.
    CHECK_FALSE(tools::RayPlane(Vector3f{0, 0, 10}, Vector3f{0, 0, 1}, Vector3f{0, 0, 0},
                                Vector3f{0, 0, 1}, &hit));
}

TEST_CASE("closest point between an eye ray and an axis", "[gizmo]") {
    f32 t = 0.0f;
    // The X axis through the origin, and a ray crossing it at x = 5.
    REQUIRE(tools::RayAxisClosest(Vector3f{5, 3, 0}, Vector3f{0, -1, 0}, Vector3f{0, 0, 0},
                                  Vector3f{1, 0, 0}, &t));
    CHECK(t == Catch::Approx(5.0f).margin(1e-4f));

    // Offset in z as well: the closest approach is still x = 5.
    REQUIRE(tools::RayAxisClosest(Vector3f{5, 3, 7}, Vector3f{0, -1, 0}, Vector3f{0, 0, 0},
                                  Vector3f{1, 0, 0}, &t));
    CHECK(t == Catch::Approx(5.0f).margin(1e-4f));

    // An axis that does not pass through the origin.
    REQUIRE(tools::RayAxisClosest(Vector3f{5, 3, 0}, Vector3f{0, -1, 0}, Vector3f{2, 0, 0},
                                  Vector3f{1, 0, 0}, &t));
    CHECK(t == Catch::Approx(3.0f).margin(1e-4f));

    // Parallel: refused, for the reason above.
    const f32 held = t;
    CHECK_FALSE(tools::RayAxisClosest(Vector3f{0, 3, 0}, Vector3f{1, 0, 0}, Vector3f{0, 0, 0},
                                      Vector3f{1, 0, 0}, &t));
    CHECK(t == held);
}

TEST_CASE("a screen-constant handle is a world size that tracks the zoom", "[gizmo]") {
    const f32 atNear =
        tools::WorldSizeForPixels(Projection(MakeCamera(200.0f)), Vector3f{0, 0, 0}, 110.0f);
    const f32 atFar =
        tools::WorldSizeForPixels(Projection(MakeCamera(400.0f)), Vector3f{0, 0, 0}, 110.0f);
    CHECK(atNear > 0.0f);
    // Twice as far away, twice as big in the world, so the same size on screen.
    CHECK(atFar == Catch::Approx(atNear * 2.0f).epsilon(0.02));

    // And the size really does cover the pixels it was asked for.
    const tools::CameraProjection cp = Projection(MakeCamera(200.0f));
    ImVec2 a, b;
    REQUIRE(tools::WorldToScreen(cp, Vector3f{0, 0, 0}, &a));
    REQUIRE(tools::WorldToScreen(cp, Vector3f{0, 0, 0} + cp.right * atNear, &b));
    const f32 dx = b.x - a.x;
    const f32 dy = b.y - a.y;
    CHECK(std::sqrt(dx * dx + dy * dy) == Catch::Approx(110.0f).epsilon(0.01));
}

TEST_CASE("snapping quantises the delta and not the result", "[gizmo]") {
    // A drag that started at 0.37 and moved 1.1 lands at 1.37 with a step of 1,
    // not at 1.0: the handle moves in whole steps from wherever it was grabbed.
    CHECK(tools::SnapDelta(1.1f, 1.0f) == Catch::Approx(1.0f));
    CHECK(tools::SnapDelta(1.6f, 1.0f) == Catch::Approx(2.0f));
    CHECK(tools::SnapDelta(-1.6f, 1.0f) == Catch::Approx(-2.0f));
    CHECK(tools::SnapDelta(0.4f, 1.0f) == Catch::Approx(0.0f).margin(1e-6f));
    CHECK(tools::SnapDelta(7.3f, 2.5f) == Catch::Approx(7.5f));
    // Off is off, at zero and below.
    CHECK(tools::SnapDelta(1.234f, 0.0f) == Catch::Approx(1.234f));
    CHECK(tools::SnapDelta(1.234f, -1.0f) == Catch::Approx(1.234f));
}

TEST_CASE("a rotate ring's far half is not there to be grabbed", "[gizmo]") {
    // G-R6, EDIT_MODE_READABILITY_DESIGN.md §9. The draw culled the back half
    // of every ring and the hit test walked all 72 segments, so the far side
    // was invisible AND grabbable: the pointer landed on nothing and the click
    // turned the node about an axis nobody aimed at. Both now read this.
    const Vector3f origin{0, 0, 0};
    const Vector3f eye{0, -10, 0};

    // A ring about Z, lying in XY, seen from -Y: the half toward the eye is
    // the one drawn, and the one that can be picked.
    CHECK(tools::RingPointFacesEye(Vector3f{0, -1, 0}, origin, eye));
    CHECK_FALSE(tools::RingPointFacesEye(Vector3f{0, 1, 0}, origin, eye));

    // The SAME screen point can be either: from straight above, the near and
    // far points of a ring about X overlap exactly, and only the near one is
    // real. A hit test that measured screen distance alone could not tell.
    const Vector3f above{0, 0, 10};
    CHECK(tools::RingPointFacesEye(Vector3f{0, 0, 1}, origin, above));
    CHECK_FALSE(tools::RingPointFacesEye(Vector3f{0, 0, -1}, origin, above));

    // Perspective moves the silhouette toward the eye: a point square to the
    // view direction is already just past it, so it is not offered.
    CHECK_FALSE(tools::RingPointFacesEye(Vector3f{1, 0, 0}, origin, eye));
    CHECK(tools::RingPointFacesEye(Vector3f{1, -0.2f, 0}.normalized(), origin, eye));

    // And it is the ring's own centre that decides, not the world's.
    const Vector3f moved{5, 5, 5};
    CHECK(tools::RingPointFacesEye(moved + Vector3f{0, -1, 0}, moved, moved + eye));
    CHECK_FALSE(tools::RingPointFacesEye(moved + Vector3f{0, 1, 0}, moved, moved + eye));
}

TEST_CASE("distance to a segment clamps at both ends", "[gizmo]") {
    const ImVec2 a(0.0f, 0.0f);
    const ImVec2 b(10.0f, 0.0f);
    CHECK(tools::DistanceToSegment(ImVec2(5.0f, 3.0f), a, b) == Catch::Approx(3.0f));
    // Past the end is measured to the end, not to the infinite line.
    CHECK(tools::DistanceToSegment(ImVec2(14.0f, 0.0f), a, b) == Catch::Approx(4.0f));
    CHECK(tools::DistanceToSegment(ImVec2(-3.0f, 4.0f), a, b) == Catch::Approx(5.0f));
    // A degenerate segment is a point.
    CHECK(tools::DistanceToSegment(ImVec2(3.0f, 4.0f), a, a) == Catch::Approx(5.0f));
}

TEST_CASE("a zoom along the pointer's ray holds what is under the pointer", "[gizmo][camera]") {
    for (const f32 step : {20.0f, -30.0f}) {
        INFO("step " << step);
        renderer::Camera camera = MakeCamera();
        const tools::CameraProjection before = Projection(camera);
        const ImVec2 pointer(900.0f, 250.0f);
        Vector3f origin, dir;
        tools::ScreenToRay(before, pointer, &origin, &dir);
        Vector3f focus;
        REQUIRE(tools::RayPlane(origin, dir, camera.GetTarget(), before.forward, &focus));

        tools::ZoomAlongRay(camera, origin, dir, before.forward, step);
        CHECK(camera.GetDistance() == Catch::Approx(200.0f - step));
        ImVec2 after;
        REQUIRE(tools::WorldToScreen(Projection(camera), focus, &after));
        CHECK(after.x == Catch::Approx(pointer.x).margin(0.5f));
        CHECK(after.y == Catch::Approx(pointer.y).margin(0.5f));
    }
}

TEST_CASE("a zoom past the closest approach carries on through the target", "[gizmo][camera]") {
    renderer::Camera camera = MakeCamera();
    camera.SetMinDistance(10.0f);
    camera.SetDistance(12.0f);
    const tools::CameraProjection cp = Projection(camera);
    Vector3f origin, dir;
    tools::ScreenToRay(cp, ImVec2(kWidth * 0.5f, kHeight * 0.5f), &origin, &dir);
    // Ten units in from twelve out: two take the orbit to its closest, and the
    // other eight move the eye and the target on together, down -X.
    tools::ZoomAlongRay(camera, origin, dir, cp.forward, 10.0f);
    CHECK(camera.GetDistance() == Catch::Approx(10.0f));
    CHECK(camera.GetTarget().x == Catch::Approx(-8.0f).margin(1e-3f));
    CHECK(camera.GetSource().x == Catch::Approx(2.0f).margin(1e-3f));
}

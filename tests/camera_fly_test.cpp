// The orbit camera's fly and look moves: Fly carries the eye and the target
// together along the view's axes, and Look turns the view about the eye.

#include "renderer/camera.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using Catch::Approx;
using whiteout::flakes::f32;
using whiteout::flakes::Vector3f;
using whiteout::flakes::renderer::Camera;

namespace {

// The eye on −x of the origin, 100 away, level: it looks toward +x.
Camera LookingDownX() {
    Camera cam;
    cam.SetOrbitalMode();
    cam.SetTarget(Vector3f{0.0f, 0.0f, 0.0f});
    cam.SetYaw(3.14159265f);
    cam.SetPitch(0.0f);
    cam.SetDistance(100.0f);
    return cam;
}

void CheckNear(const Vector3f& a, const Vector3f& b) {
    CHECK(a.x == Approx(b.x).margin(1e-3));
    CHECK(a.y == Approx(b.y).margin(1e-3));
    CHECK(a.z == Approx(b.z).margin(1e-3));
}

} // namespace

TEST_CASE("Fly moves the eye and the target together along the view", "[camera]") {
    Camera cam = LookingDownX();
    cam.Fly(0.0f, 10.0f, 0.0f);
    CheckNear(cam.GetTarget(), {10.0f, 0.0f, 0.0f});
    CheckNear(cam.GetSource(), {-90.0f, 0.0f, 0.0f});
    CHECK(cam.GetDistance() == Approx(100.0f));

    // Right of a view down +x with +z up is −y; up is the world's.
    cam = LookingDownX();
    cam.Fly(5.0f, 0.0f, 2.0f);
    CheckNear(cam.GetTarget(), {0.0f, -5.0f, 2.0f});

    // Forward follows the pitch: looking down at 45°, forward drops too.
    cam = LookingDownX();
    cam.SetPitch(0.78539816f);
    cam.Fly(0.0f, 10.0f, 0.0f);
    CheckNear(cam.GetTarget(), {7.0710678f, 0.0f, -7.0710678f});
}

TEST_CASE("Look turns the view about the eye, as Rotate turns it about the target", "[camera]") {
    Camera look = LookingDownX();
    Camera orbit = LookingDownX();
    const Vector3f eye = look.GetSource();
    look.Look(20, -10);
    orbit.Rotate(20, -10);
    CheckNear(look.GetSource(), eye);
    CHECK(look.GetYaw() == Approx(orbit.GetYaw()));
    CHECK(look.GetPitch() == Approx(orbit.GetPitch()));
    CHECK(look.GetDistance() == Approx(100.0f));
}

TEST_CASE("SetOrbitFromPose orbits the target from the eye it was given", "[camera]") {
    Camera cam;
    const Vector3f eye{30.0f, -40.0f, 25.0f};
    const Vector3f target{-10.0f, 5.0f, 60.0f};
    cam.SetOrbitFromPose(eye, target);
    CheckNear(cam.GetTarget(), target);
    CheckNear(cam.GetSource(), eye);
}

TEST_CASE("A host-set closest distance replaces kMinDistance", "[camera]") {
    Camera cam = LookingDownX();
    cam.SetDistance(1.0f);
    CHECK(cam.GetDistance() == Approx(Camera::kMinDistance));
    cam.SetMinDistance(0.5f);
    cam.SetDistance(1.0f);
    CHECK(cam.GetDistance() == Approx(1.0f));
    // PanBy moves along the view's right (−y here) and up, in world units.
    cam.PanBy(3.0f, 2.0f);
    CheckNear(cam.GetTarget(), {0.0f, -3.0f, 2.0f});
}

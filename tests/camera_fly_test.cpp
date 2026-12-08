// The orbit camera's fly and look moves: Fly carries the eye and the target
// together along the view's axes, and Look turns the view about the eye. And
// what the navigation round added: an orbit about a pivot, and the glide's
// blend between two poses.

#include "renderer/camera.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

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

// @p p in the view's own axes, from the eye: what fixes where it is drawn.
Vector3f InView(const Camera& cam, const Vector3f& p) {
    const f32 y = cam.GetYaw(), pitch = cam.GetPitch();
    const Vector3f right{-std::sin(y), std::cos(y), 0.0f};
    const Vector3f up{-std::sin(pitch) * std::cos(y), -std::sin(pitch) * std::sin(y), std::cos(pitch)};
    const Vector3f back{std::cos(pitch) * std::cos(y), std::cos(pitch) * std::sin(y), std::sin(pitch)};
    const Vector3f d = p - cam.GetSource();
    return {d.dot(right), d.dot(up), d.dot(back)};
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

TEST_CASE("OrbitAboutBy turns as Rotate does, and the pivot holds still in the view", "[camera]") {
    Camera about = LookingDownX();
    Camera plain = LookingDownX();
    const Vector3f pivot{20.0f, 10.0f, 5.0f};
    const Vector3f before = InView(about, pivot);
    about.OrbitAboutBy(pivot, 15.0f, -8.0f);
    plain.RotateBy(15.0f, -8.0f);
    CHECK(about.GetYaw() == Approx(plain.GetYaw()));
    CHECK(about.GetPitch() == Approx(plain.GetPitch()));
    CHECK(about.GetDistance() == Approx(100.0f));
    CheckNear(InView(about, pivot), before);

    // About the target itself, it is Rotate.
    Camera target = LookingDownX();
    target.OrbitAboutBy(target.GetTarget(), 15.0f, -8.0f);
    CheckNear(target.GetTarget(), plain.GetTarget());
    CheckNear(target.GetSource(), plain.GetSource());
}

TEST_CASE("A glide's blend takes the yaw the short way and the distance by ratio", "[camera]") {
    const Camera::OrbitPose a{{0.0f, 0.0f, 0.0f}, 3.0f, 0.1f, 100.0f};
    const Camera::OrbitPose b{{10.0f, 0.0f, 0.0f}, -3.0f, 0.5f, 400.0f};
    CHECK(Camera::BlendOrbitPose(a, b, 0.0f) == a);
    const Camera::OrbitPose half = Camera::BlendOrbitPose(a, b, 0.5f);
    // From 3 to −3 across the half turn, not back through zero.
    CHECK(half.yaw == Approx(3.0f + (2.0f * 3.14159265f - 6.0f) * 0.5f));
    CHECK(half.pitch == Approx(0.3f));
    CHECK(half.distance == Approx(200.0f));
    CheckNear(half.target, {5.0f, 0.0f, 0.0f});
    const Camera::OrbitPose end = Camera::BlendOrbitPose(a, b, 1.0f);
    CHECK(std::cos(end.yaw) == Approx(std::cos(b.yaw)));
    CHECK(std::sin(end.yaw) == Approx(std::sin(b.yaw)));

    // A pose keeps an orthographic plan's straight-down pitch.
    Camera cam = LookingDownX();
    cam.SetOrbitPose({{0.0f, 0.0f, 0.0f}, 0.0f, Camera::kHalfTurnPitch, 100.0f});
    CHECK(cam.GetPitch() == Approx(Camera::kHalfTurnPitch));
}

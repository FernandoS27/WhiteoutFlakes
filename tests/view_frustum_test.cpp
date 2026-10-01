// The camera's view volume as culling planes: a box in view passes, one wholly
// behind, beside or past the far plane does not, and one across an edge does.

#include "renderer/core/view_frustum.h"

#include <catch2/catch_test_macros.hpp>

using whiteout::flakes::f32;
using whiteout::flakes::Vector3f;
using whiteout::flakes::renderer::Camera;
using whiteout::flakes::renderer::core::ViewFrustum;

namespace {

Camera LookingDownX() {
    Camera cam;
    cam.SetOrbitalMode();
    cam.SetTarget(Vector3f{0.0f, 0.0f, 0.0f});
    cam.SetYaw(3.14159265f); // the eye on −x, looking toward +x
    cam.SetPitch(0.0f);
    cam.SetDistance(100.0f);
    cam.SetClip(1.0f, 1000.0f);
    return cam;
}

bool Touches(const ViewFrustum& f, const Vector3f& c, f32 half) {
    return f.TouchesBox(c - Vector3f{half, half, half}, c + Vector3f{half, half, half});
}

} // namespace

TEST_CASE("the view frustum keeps what the camera sees", "[camera][cull]") {
    const Camera cam = LookingDownX();
    REQUIRE(cam.GetSource().x < -99.0f);
    const ViewFrustum f = ViewFrustum::FromCamera(cam, 16.0f / 9.0f);

    CHECK(Touches(f, {0.0f, 0.0f, 0.0f}, 1.0f));      // the target
    CHECK(Touches(f, {500.0f, 0.0f, 0.0f}, 1.0f));    // straight ahead
    CHECK_FALSE(Touches(f, {-300.0f, 0.0f, 0.0f}, 1.0f)); // behind the eye
    CHECK_FALSE(Touches(f, {0.0f, 400.0f, 0.0f}, 1.0f));  // far to one side
    CHECK_FALSE(Touches(f, {0.0f, 0.0f, -400.0f}, 1.0f)); // far below
    CHECK_FALSE(Touches(f, {1200.0f, 0.0f, 0.0f}, 1.0f)); // past the far plane
    // Wholly outside the left edge, then grown until it reaches back in.
    CHECK_FALSE(Touches(f, {0.0f, 300.0f, 0.0f}, 10.0f));
    CHECK(Touches(f, {0.0f, 300.0f, 0.0f}, 250.0f));
}

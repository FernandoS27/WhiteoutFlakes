// StarCraft II's shadow maps: what each light's own view takes in, and the
// radius of the soft kernel under the game's cap.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "renderer/profiles/sc2_heroes/sc2_ground.h"
#include "renderer/profiles/sc2_heroes/sc2_shadow.h"

#include <cmath>

using namespace whiteout::flakes;
using namespace whiteout::flakes::renderer::profiles::sc2_heroes;
using Catch::Matchers::WithinAbs;

namespace {

/// @p p in the map: xy in -1..1, z in 0..1 where the light sees it.
Vector3f InMap(const Sc2ShadowFrame& f, const Vector3f& p) {
    const Matrix44f m = f.view * f.proj;
    f32 v[4];
    for (i32 c = 0; c < 4; ++c)
        v[c] = p.x * m.data[0][c] + p.y * m.data[1][c] + p.z * m.data[2][c] + m.data[3][c];
    return {v[0] / v[3], v[1] / v[3], v[2] / v[3]};
}

} // namespace

TEST_CASE("sc2 shadows: a spot sees its whole cone, from 0.1 to its range", "[sc2]") {
    const Vector3f at{3.0f, -2.0f, 5.0f};
    const f32 half = 0.6f, range = 8.0f;
    for (const Vector3f& along : {Vector3f{0.0f, 0.0f, -1.0f}, Vector3f{1.0f, 0.0f, 0.0f},
                                  Vector3f{0.6f, -0.48f, -0.64f}}) {
        const Sc2ShadowFrame f = Sc2SpotShadowFrame(at, along, std::cos(half), range, 1.0f);
        const Vector3f near = InMap(f, at + along * 0.1f), far = InMap(f, at + along * range);
        CHECK_THAT(near.z, WithinAbs(0.0, 1e-4));
        CHECK_THAT(far.z, WithinAbs(1.0, 1e-4));
        CHECK_THAT(far.x, WithinAbs(0.0, 1e-4));
        CHECK_THAT(far.y, WithinAbs(0.0, 1e-4));
        // On the cone's skin the map ends.
        const Vector3f other = std::abs(along.z) < 0.9f ? Vector3f{0.0f, 0.0f, 1.0f} : Vector3f{1.0f, 0.0f, 0.0f};
        const Vector3f side = ::whiteout::cross(along, other).normalized();
        const Vector3f edge = InMap(f, at + along * 4.0f + side * (4.0f * std::tan(half)));
        CHECK_THAT(std::hypot(edge.x, edge.y), WithinAbs(1.0, 1e-3));
    }
}

TEST_CASE("sc2 shadows: the key's map reaches a floor under a low sun", "[sc2]") {
    const Vector3f center{0.0f, 0.0f, 2.0f};
    const Vector3f sun = Vector3f{0.9f, 0.0f, -0.2f}.normalized();
    const f32 floor = 0.0f;
    // Where the top of the sphere throws its shadow.
    const Vector3f top{0.0f, 0.0f, 3.0f};
    const Vector3f hit = top + sun * (3.0f / -sun.z);
    CHECK(InMap(Sc2KeyShadowFrame(center, 1.0f, sun), hit).z > 1.0f);
    const Vector3f seen = InMap(Sc2KeyShadowFrame(center, 1.0f, sun, &floor), hit);
    CHECK(seen.z < 1.0f);
    CHECK(seen.z > 0.0f);
    CHECK(std::abs(seen.x) <= 1.0f);
    CHECK(std::abs(seen.y) <= 1.0f);
}

TEST_CASE("sc2 ground: its depth at a pixel is the floor's under it", "[sc2]") {
    const Vector3f eye{4.0f, -6.0f, 5.0f};
    const f32 floor = -0.5f;
    const Matrix44f view = Matrix44f::look_at_lh_sgcompat(eye, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f});
    // A lens off its middle, as a cropped export has, and a parallel one.
    Matrix44f lens{}, flat{};
    lens.data[0][0] = 1.2f;
    lens.data[1][1] = 1.9f;
    lens.data[2][0] = 0.1f;
    lens.data[2][1] = -0.2f;
    lens.data[2][2] = 1.01f;
    lens.data[2][3] = 1.0f;
    lens.data[3][2] = -0.1f;
    flat.data[0][0] = 0.1f;
    flat.data[1][1] = 0.2f;
    flat.data[2][2] = 0.01f;
    flat.data[3][0] = 0.3f;
    flat.data[3][1] = -0.1f;
    flat.data[3][3] = 1.0f;
    for (const Matrix44f& proj : {lens, flat}) {
        const Vector4f k = Sc2GroundLens(view, proj, eye, floor);
        for (const Vector3f& p : {Vector3f{0.0f, 0.0f, floor}, Vector3f{-3.0f, 2.0f, floor}, Vector3f{1.5f, -2.0f, floor}}) {
            const auto at = [&](const Matrix44f& m, i32 c) {
                return p.x * m.data[0][c] + p.y * m.data[1][c] + p.z * m.data[2][c] + m.data[3][c];
            };
            const Matrix44f m = view * proj;
            const f32 v = k.x * at(m, 0) / at(m, 3) + k.y * at(m, 1) / at(m, 3) + k.z;
            CHECK_THAT(k.w > 0.5f ? v : 1.0f / v, WithinAbs(at(view, 2), 1e-3));
        }
    }
}

TEST_CASE("sc2 shadows: the soft kernel is capped by what the camera sees", "[sc2]") {
    // Under the cap: the penumbra over the map's width.
    CHECK_THAT(Sc2KeyShadowRadius(0.02f, 40.0f, 4.0f), WithinAbs(0.02 / 8.0, 1e-7));
    // Over it: 8 of 2048 texels of the view's width.
    CHECK_THAT(Sc2KeyShadowRadius(5.0f, 40.0f, 4.0f), WithinAbs(40.0 * 8.0 / 2048.0 / 8.0, 1e-7));
    // Never so narrow that one texel's stair shows.
    CHECK_THAT(Sc2KeyShadowRadius(0.0f, 40.0f, 4.0f), WithinAbs(1.5 / 2048.0, 1e-7));
}

// A WMO doodad as the `.m2` path takes it (wmo_doodads.h): where MODD puts its
// model, and the light an interior one is drawn with.
//
// The placement is pinned to 12.1's own quaternion matrix, whose rows are
// written out below from `C44Matrix(C4Quaternion)` (0x14367CA60) rather than
// taken from our matrix helpers.

#include "renderer/profiles/wow/wmo_doodads.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace whiteout::flakes::renderer::profiles::wow;
namespace wmo = whiteout::models::wow::wmo;
using Catch::Approx;
using whiteout::f32;

namespace {

void CheckNear(const whiteout::Vector3f& a, const whiteout::Vector3f& b) {
    CHECK(a.x == Approx(b.x).margin(1e-5));
    CHECK(a.y == Approx(b.y).margin(1e-5));
    CHECK(a.z == Approx(b.z).margin(1e-5));
}

} // namespace

TEST_CASE("a doodad lands where MODD puts it: scale, turn, then move", "[wow][wmo][doodad]") {
    wmo::DoodadDef def;
    def.position = {10.0f, 20.0f, 30.0f};
    def.scale = 2.0f;
    const f32 h = std::sqrt(0.5f);
    def.rotation = {0.0f, 0.0f, h, h}; // a quarter turn about +Z
    const auto m = WmoDoodadTransform(def);
    // 12.1's rows for it: (0, 1, 0), (-1, 0, 0), (0, 0, 1).
    CheckNear(whiteout::transform_point({1.0f, 0.0f, 0.0f}, m), {10.0f, 22.0f, 30.0f});
    CheckNear(whiteout::transform_point({0.0f, 1.0f, 0.0f}, m), {8.0f, 20.0f, 30.0f});
    CheckNear(whiteout::transform_point({0.0f, 0.0f, 1.0f}, m), {10.0f, 20.0f, 32.0f});
}

TEST_CASE("any doodad turn is 12.1's quaternion matrix", "[wow][wmo][doodad]") {
    wmo::DoodadDef def;
    const f32 n = std::sqrt(0.1f * 0.1f + 0.5f * 0.5f + 0.3f * 0.3f + 0.8f * 0.8f);
    def.rotation = {0.1f / n, -0.5f / n, 0.3f / n, 0.8f / n};
    const f32 x = def.rotation.x, y = def.rotation.y, z = def.rotation.z, w = def.rotation.w;
    const whiteout::Vector3f rows[3] = {
        {1.0f - 2.0f * (z * z + y * y), 2.0f * x * y + 2.0f * z * w, 2.0f * x * z - 2.0f * y * w},
        {2.0f * x * y - 2.0f * z * w, 1.0f - 2.0f * (z * z + x * x), 2.0f * y * z + 2.0f * x * w},
        {2.0f * x * z + 2.0f * y * w, 2.0f * y * z - 2.0f * x * w, 1.0f - 2.0f * (y * y + x * x)},
    };
    const auto m = WmoDoodadTransform(def);
    CheckNear(whiteout::transform_normal({1.0f, 0.0f, 0.0f}, m), rows[0]);
    CheckNear(whiteout::transform_normal({0.0f, 1.0f, 0.0f}, m), rows[1]);
    CheckNear(whiteout::transform_normal({0.0f, 0.0f, 1.0f}, m), rows[2]);
}

TEST_CASE("an interior doodad's light reaches its model as SelectLights reads it",
          "[wow][wmo][doodad]") {
    wmo::DoodadDef def;
    const f32 h = std::sqrt(0.5f);
    def.rotation = {0.0f, 0.0f, h, h};
    wmo::DoodadLighting lit;
    lit.sky = {0, 0, 255, 0};
    lit.horizon = {0, 255, 0, 0};
    lit.ground = {255, 0, 0, 0};
    lit.direct = {51, 102, 204, 7};
    lit.direction = {1.0f, 0.0f, 0.0f};
    const M2LightInfo light = WmoDoodadLight(lit, def);
    CheckNear(light.sky, {1.0f, 0.0f, 0.0f});
    CheckNear(light.horizon, {0.0f, 1.0f, 0.0f});
    CheckNear(light.ground, {0.0f, 0.0f, 1.0f});
    CheckNear(light.diffuse, {0.8f, 0.4f, 0.2f});
    CHECK(light.attenuationEnd == 0.0f);
    // In the model's space, and the placement carries it back.
    CheckNear(light.direction, {0.0f, -1.0f, 0.0f});
    CheckNear(whiteout::transform_normal(light.direction, WmoDoodadTransform(def)),
              {1.0f, 0.0f, 0.0f});
}

// A WMO's local lights as the light buffer takes them (wmo_lights.h): the
// gather's distance cull, a record made a buffer light, and the spot and
// colour-blend terms `LightBufferSpotlight` / `LightBufferOmni` add
// (WMO_RENDER_RE.md part 4), each worked by hand.

#include "renderer/profiles/wow/wmo_lights.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace whiteout::flakes::renderer::profiles::wow;
namespace wmo = whiteout::models::wow::wmo;
using Catch::Approx;
using whiteout::f32;
using whiteout::Matrix44f;
using whiteout::Vector3f;

TEST_CASE("a WMO light is gathered out to 30 + 3 end / 0.19 yards", "[wow][wmo][lights]") {
    CHECK(WmoLightInReach(10.0f, 1.0f));
    CHECK(WmoLightInReach(30.0f + 3.0f * 2.0f / 0.19f - 0.01f, 2.0f));
    CHECK_FALSE(WmoLightInReach(30.0f + 3.0f * 2.0f / 0.19f + 0.01f, 2.0f));
    // Past the far clip beyond its reach, however large.
    CHECK_FALSE(WmoLightInReach(2100.0f, 50.0f));
}

TEST_CASE("an MNLD record as the buffer takes it", "[wow][wmo][lights]") {
    wmo::GatheredLight l;
    l.source = wmo::GatheredLight::Source::Mnld;
    l.spot = true;
    l.position = {1.0f, 2.0f, 3.0f};
    l.rotation = {1.5707964f, 0.0f, 0.0f}; // +Z turned to −Y
    l.colorA = {0, 0, 255, 255};           // BGRA: red
    l.colorB = {255, 0, 0, 255};           // blue
    l.attenuationStart = 1.0f;
    l.attenuationEnd = 4.0f;
    l.intensity = 0.5f;
    l.flags = 1;
    l.blendNear = 2.0f;
    l.blendFar = 3.0f;
    l.innerAngle = 1.0f;
    l.outerAngle = 2.0f;
    l.falloff = 2.0f;
    const Matrix44f world = Matrix44f::scaling({100.0f, 100.0f, 100.0f});
    const WowPointLight p = WmoPointLight(l, world, 100.0f, 0.5f, 0);
    CHECK(p.position.y == Approx(200.0f));
    // rgb/255 × intensity × fade.
    CHECK(p.color.x == Approx(0.25f));
    CHECK(p.outerColor.z == Approx(0.25f));
    CHECK(p.blend);
    // Reach in yards, then to the world's units, whatever the placement scale.
    CHECK(p.attenuationEnd == Approx(400.0f));
    CHECK(p.blendNear == Approx(200.0f));
    CHECK(p.spot);
    CHECK(p.axis.y == Approx(-1.0f));
    CHECK(std::abs(p.axis.z) < 1e-5f);
    CHECK(p.cosInner == Approx(std::cos(0.5f)));
    CHECK(p.cosOuter == Approx(std::cos(1.0f)));
}

TEST_CASE("a spot attenuates along its axis inside its cone", "[wow][wmo][lights]") {
    WowPointLight s;
    s.position = {0.0f, 0.0f, 10.0f};
    s.color = {1.0f, 1.0f, 1.0f};
    s.attenuationStart = 0.0f;
    s.attenuationEnd = 20.0f;
    s.spot = true;
    s.axis = {0.0f, 0.0f, -1.0f};
    s.cosInner = std::cos(0.2f);
    s.cosOuter = std::cos(0.6f);
    s.falloff = 2.0f;
    const Vector3f up{0.0f, 0.0f, 1.0f};
    // On the axis, 10 yd along: (1 − 10/20)².
    CHECK(WowPointLightTerm(s, {0.0f, 0.0f, 0.0f}, up).x == Approx(0.25f));
    // Outside the outer cone: nothing.
    CHECK(WowPointLightTerm(s, {10.0f, 0.0f, 0.0f}, up).x == 0.0f);
    // Between the cones: pow((cosA − cosO)/(cosI − cosO), falloff), the
    // falloff by the axial distance.
    const f32 a = 0.4f;
    const Vector3f p{10.0f * std::tan(a), 0.0f, 0.0f};
    const f32 cosA = std::cos(a);
    const f32 share = std::pow((cosA - s.cosOuter) / (s.cosInner - s.cosOuter), 2.0f);
    const f32 ndl = cosA;
    CHECK(WowPointLightTerm(s, p, up).x == Approx(0.25f * ndl * share).epsilon(1e-4));
}

TEST_CASE("MNLD flag 1 blends the colour at the light into the outer one", "[wow][wmo][lights]") {
    WowPointLight b;
    b.position = {0.0f, 0.0f, 0.0f};
    b.color = {1.0f, 0.0f, 0.0f};
    b.outerColor = {0.0f, 0.0f, 1.0f};
    b.attenuationStart = 100.0f;
    b.attenuationEnd = 200.0f;
    b.blend = true;
    b.blendNear = 2.0f;
    b.blendFar = 6.0f;
    const Vector3f down{0.0f, 0.0f, 1.0f};
    const Vector3f nearTerm = WowPointLightTerm(b, {0.0f, 0.0f, -1.0f}, down);
    CHECK(nearTerm.x == Approx(1.0f));
    CHECK(nearTerm.z == 0.0f);
    const Vector3f farTerm = WowPointLightTerm(b, {0.0f, 0.0f, -8.0f}, down);
    CHECK(farTerm.x == 0.0f);
    CHECK(farTerm.z == Approx(1.0f));
    // Halfway: smoothstep 0.5, each colour at half, squared.
    const Vector3f mid = WowPointLightTerm(b, {0.0f, 0.0f, -4.0f}, down);
    CHECK(mid.x == Approx(0.25f));
    CHECK(mid.z == Approx(0.25f));
}

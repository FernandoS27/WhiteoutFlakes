// CM2Lighting, 12.1 — the per-model light accumulator, device-free, and the
// point lights that reach a model through the light buffer instead.
//
// Transcribed from `CM2Lighting_AddLight` 0x1418EDCF0, `CM2Lighting__AddDiffuse`
// 0x1418EDAD0, `CM2Lighting_SetupSunlight` 0x1418EDF60 and
// `CShaderEffect_SetLocalLighting` 0x1419C9E40 in a WoW 12.1 client, and
// `LightBufferOmni`'s pixel shader (M2_FLAGS_RE.md §5.1e).

#include "renderer/profiles/wow/m2_lighting.h"
#include "renderer/profiles/wow/wow_light_buffer.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <memory>

using namespace whiteout::flakes::renderer::profiles::wow;
using whiteout::Vector3f;
using whiteout::f32;
using Catch::Approx;

namespace {

M2LightInfo Sun(const Vector3f& ambient, const Vector3f& diffuse, const Vector3f& direction) {
    M2LightInfo l;
    l.sky = ambient;
    l.horizon = {ambient.x * 0.5f, ambient.y * 0.5f, ambient.z * 0.5f};
    l.ground = {ambient.x * 0.25f, ambient.y * 0.25f, ambient.z * 0.25f};
    l.diffuse = diffuse;
    l.direction = direction;
    return l;
}

} // namespace

TEST_CASE("the three ambients sum and the sun is the last light's", "[m2][lighting]") {
    M2Lighting acc;
    acc.AddLight(Sun({0.2f, 0.2f, 0.2f}, {1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}));
    acc.AddLight(Sun({0.1f, 0.1f, 0.1f}, {0.0f, 0.5f, 0.0f}, {0.0f, 0.0f, -2.0f}));
    const M2LocalLighting r = acc.Resolve({0.0f, 0.0f, 0.0f});
    CHECK(r.sky.x == Approx(0.3f));
    CHECK(r.horizon.x == Approx(0.15f));
    CHECK(r.ground.x == Approx(0.075f));
    // `AddDiffuse` assigns: the first light's red sun is gone.
    CHECK(r.diffuse.x == Approx(0.0f));
    CHECK(r.diffuse.y == Approx(0.5f));
    CHECK(r.direction.z == Approx(-1.0f));
}

TEST_CASE("the diffuse is clamped to 1 and the ambients are not", "[m2][lighting]") {
    M2Lighting acc;
    acc.AddLight(Sun({0.9f, 0.9f, 0.9f}, {1.5f, 0.5f, 2.0f}, {0.0f, 0.0f, -1.0f}));
    acc.AddLight(Sun({0.9f, 0.9f, 0.9f}, {1.5f, 0.5f, 2.0f}, {0.0f, 0.0f, -1.0f}));
    const M2LocalLighting r = acc.Resolve({0.0f, 0.0f, 0.0f});
    CHECK(r.sky.x == Approx(1.8f));
    CHECK(r.diffuse.x == Approx(1.0f));
    CHECK(r.diffuse.y == Approx(0.5f));
    CHECK(r.diffuse.z == Approx(1.0f));
}

TEST_CASE("the model's ambient add joins all three ambients", "[m2][lighting]") {
    M2Lighting acc;
    acc.AddLight(Sun({0.4f, 0.4f, 0.4f}, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}));
    const M2LocalLighting r = acc.Resolve({0.1f, 0.2f, 0.3f});
    CHECK(r.sky.z == Approx(0.7f));
    CHECK(r.horizon.z == Approx(0.5f));
    CHECK(r.ground.y == Approx(0.3f));
}

TEST_CASE("the sun direction is normalised, and a degenerate one points down", "[m2][lighting]") {
    M2Lighting acc;
    acc.AddLight(Sun({}, {}, {-0.537091f, -0.537091f, -0.581925f}));
    const M2LocalLighting r = acc.Resolve({0.0f, 0.0f, 0.0f});
    const f32 len = std::sqrt(r.direction.x * r.direction.x + r.direction.y * r.direction.y +
                              r.direction.z * r.direction.z);
    CHECK(len == Approx(1.0f));
    M2Lighting none;
    none.AddLight(Sun({}, {}, {0.001f, 0.0f, 0.0f}));
    CHECK(none.Resolve({0.0f, 0.0f, 0.0f}).direction.z == Approx(-1.0f));
}

TEST_CASE("the sun fades only when it has a span", "[m2][lighting]") {
    M2Lighting still;
    still.AddLight(Sun({}, {1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, -1.0f}));
    CHECK(still.Resolve({0.0f, 0.0f, 0.0f}).attenuation.z == 0.0f);

    WowZoneLight zone;
    zone.sunPositional = true;
    zone.sunPosition = {1.0f, 2.0f, 3.0f};
    zone.sunAttenuationStart = 10.0f;
    zone.sunAttenuationEnd = 30.0f;
    M2Lighting acc;
    acc.AddLight(M2ZoneSunLight(zone, 100.0f));
    const M2LocalLighting r = acc.Resolve({0.0f, 0.0f, 0.0f});
    CHECK(r.position.y == Approx(200.0f));
    CHECK(r.attenuation.x == Approx(1000.0f));
    CHECK(r.attenuation.y == Approx(1.0f / 2000.0f));
    CHECK(r.attenuation.z == 1.0f);
}

TEST_CASE("the zone's sun carries its colours into the three ambients", "[m2][lighting]") {
    WowZoneLight zone;
    zone.ambient = {0.5f, 0.6f, 0.7f};
    zone.horizon = {0.3f, 0.3f, 0.3f};
    zone.ground = {0.1f, 0.1f, 0.1f};
    zone.direct = {0.4f, 0.3f, 0.2f};
    const M2LightInfo sun = M2ZoneSunLight(zone, 100.0f);
    CHECK(sun.sky.z == Approx(0.7f));
    CHECK(sun.horizon.x == Approx(0.3f));
    CHECK(sun.ground.x == Approx(0.1f));
    CHECK(sun.diffuse.x == Approx(0.4f));
    CHECK(sun.attenuationEnd == 0.0f);
}

TEST_CASE("a unit's three ambients take the character multiplier and its sun does not", "[m2][lighting]") {
    M2LocalLighting world;
    world.sky = {0.4f, 0.5f, 0.6f};
    world.horizon = {0.2f, 0.2f, 0.2f};
    world.ground = {0.1f, 0.3f, 0.2f};
    world.diffuse = {0.7f, 0.6f, 0.5f};
    const M2LocalLighting unit = M2UnitLighting(world, 2.0f);
    CHECK(unit.sky.z == 1.0f); // over its largest channel, 1.2
    CHECK(unit.sky.x == Catch::Approx(0.8f / 1.2f));
    CHECK(unit.horizon.x == Catch::Approx(0.4f));
    CHECK(unit.ground.y == Catch::Approx(0.6f));
    CHECK(unit.diffuse.x == 0.7f);
}

TEST_CASE("a point light adds its squared colour by its falloff and N.L", "[m2][lighting]") {
    WowPointLight light;
    light.position = {0.0f, 0.0f, 10.0f};
    light.color = {0.5f, 1.0f, 0.0f};
    light.attenuationStart = 2.0f;
    light.attenuationEnd = 12.0f;
    // Straight below, facing it, 10 away: att = 1 − (10 − 2)/10 = 0.2.
    const Vector3f up = WowPointLightTerm(light, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
    CHECK(up.x == Approx(0.1f * 0.1f));
    CHECK(up.y == Approx(0.2f * 0.2f));
    // Inside the start it is full; turned away it is nothing.
    const Vector3f near = WowPointLightTerm(light, {0.0f, 0.0f, 9.0f}, {0.0f, 0.0f, 1.0f});
    CHECK(near.y == Approx(1.0f));
    CHECK(WowPointLightTerm(light, {0.0f, 0.0f, 9.0f}, {0.0f, 0.0f, -1.0f}).y == 0.0f);
    // At 45 degrees the undivided normal scales it by the cosine.
    const Vector3f slant = WowPointLightTerm(light, {0.0f, 0.0f, 9.0f}, {0.0f, 0.70710678f, 0.70710678f});
    CHECK(slant.y == Approx(0.70710678f));
    // Past the end, nothing.
    CHECK(WowPointLightTerm(light, {0.0f, 0.0f, -5.0f}, {0.0f, 0.0f, 1.0f}).y == 0.0f);
}

TEST_CASE("the light buffer takes every visible .m2's enabled point lights", "[m2][lighting]") {
    namespace model = whiteout::flakes::renderer::model;
    namespace core = whiteout::flakes::renderer::core;
    using Kind = model::FrameState::LightKind;
    model::ActorManager::Map actors;
    const auto add = [&](whiteout::u32 handle, core::ShadingModelId shading, float visibility) {
        auto a = std::make_unique<model::Actor>();
        a->handle = handle;
        a->shadingModel = shading;
        a->parentVisibility = visibility;
        a->worldScale = 100.0f;
        model::FrameState::LightState point;
        point.kind = Kind::Omni;
        point.worldPos = {static_cast<float>(handle), 0.0f, 0.0f};
        point.diffuse = {1.0f, 1.0f, 1.0f};
        point.attenStart = 1.0f;
        point.attenEnd = 2.0f;
        model::FrameState::LightState off = point;
        off.enabled = false;
        model::FrameState::LightState directional = point;
        directional.kind = Kind::Directional;
        a->render.activeLights = {point, off, directional};
        actors.emplace(handle, std::move(a));
    };
    add(7, core::ShadingModelId::M2Combiners, 1.0f);
    add(3, core::ShadingModelId::M2Combiners, 1.0f);
    add(5, core::ShadingModelId::None, 1.0f);         // not a WoW model
    add(9, core::ShadingModelId::M2Combiners, 0.0f);  // faded out
    const auto lights = CollectWowPointLights(actors);
    REQUIRE(lights.size() == 2u);
    // Handle order, whatever the map's.
    CHECK(lights[0].position.x == 3.0f);
    CHECK(lights[1].position.x == 7.0f);
    // Model units to world ones by the actor's scale.
    CHECK(lights[0].attenuationEnd == Approx(200.0f));
}

// 12.1's point-light flicker, against values worked through the client's code
// (`M2Light_ApplyFlicker`, `Noise1D_HermiteSmooth01`, `Color_RGBToHSV` /
// `Color_HSVToRGB`) in float32, apart from this implementation.
TEST_CASE("the flicker noise is 12.1's hashed 1-D noise", "[m2][lighting][flicker]") {
    CHECK(WowFlickerNoise(0.0) == Approx(0.056921351701021194f).margin(1e-6f));
    CHECK(WowFlickerNoise(0.5) == Approx(0.5648581385612488f).margin(1e-6f));
    CHECK(WowFlickerNoise(1.25) == Approx(0.6200858354568481f).margin(1e-6f));
    CHECK(WowFlickerNoise(-0.75) == Approx(0.6684604287147522f).margin(1e-6f));
    // The client's floor takes a negative integer one lower: -2 samples [-3, -2].
    CHECK(WowFlickerNoise(-2.0) == Approx(0.9374218583106995f).margin(1e-6f));
    CHECK(WowFlickerNoise(37.3) == Approx(0.5345515012741089f).margin(1e-6f));
}

TEST_CASE("12.1's HSV turns a colour outside [0, 1] grey", "[m2][lighting][flicker]") {
    const Vector3f hsv = WowRgbToHsv({0.2f, 0.6f, 0.4f});
    CHECK(hsv.x == Approx(150.0f));
    CHECK(hsv.y == Approx(0.6666667f));
    CHECK(hsv.z == Approx(0.6f));
    const Vector3f back = WowHsvToRgb(hsv);
    CHECK(back.x == Approx(0.2f));
    CHECK(back.z == Approx(0.4f));
    const Vector3f grey = WowRgbToHsv({0.3f, 0.3f, 0.3f});
    CHECK(grey.x == -1.0f);
    CHECK(WowHsvToRgb(grey).y == Approx(0.3f));
    // Any channel out of range: (-1, 0, 0), whatever the others.
    const Vector3f bright = WowRgbToHsv({1.5f, 0.2f, 0.1f});
    CHECK(bright.x == -1.0f);
    CHECK(bright.z == 0.0f);
}

TEST_CASE("a TEXL light flickers by its mode", "[m2][lighting][flicker]") {
    const Vector3f c{0.8f, 0.4f, 0.2f};
    // Mode 0 leaves it alone.
    CHECK(WowFlickerLight(c, {0, 0.6f, 2.0f}, 12345, 0.25f).x == 0.8f);
    // Mode 1: a sine added to every channel.
    const Vector3f sine = WowFlickerLight(c, {1, 0.6f, 2.0f}, 12345, 0.25f);
    CHECK(sine.x == Approx(0.8171684145927429f).margin(1e-5f));
    CHECK(sine.z == Approx(0.2171684056520462f).margin(1e-5f));
    // Its clock wraps at 62831 ms, the noise modes' at 60000.
    CHECK(WowFlickerLight(c, {1, 0.6f, 2.0f}, 70000, 0.25f).x ==
          Approx(1.0292915105819702f).margin(1e-5f));
    // Mode 2: the noise moves the HSV value.
    const Vector3f value = WowFlickerLight(c, {2, 0.6f, 2.0f}, 12345, 0.25f);
    CHECK(value.x == Approx(0.5569962859153748f).margin(1e-5f));
    CHECK(value.y == Approx(0.2784981429576874f).margin(1e-5f));
    const Vector3f up = WowFlickerLight(c, {2, 0.6f, 2.0f}, 5444, 0.25f);
    CHECK(up.x == Approx(0.841998815536499f).margin(1e-5f));
    // Mode 3: off below half the noise, else the amount as the value.
    CHECK(WowFlickerLight(c, {3, 0.7f, 2.0f}, 12345, 0.25f).x == 0.0f);
    const Vector3f on = WowFlickerLight(c, {3, 0.7f, 2.0f}, 5444, 0.25f);
    CHECK(on.x == Approx(0.7f).margin(1e-5f));
    CHECK(on.y == Approx(0.35f).margin(1e-5f));
    // An over-bright light turns grey under modes 2 and 3: the quirk.
    const Vector3f grey = WowFlickerLight({1.6f, 0.4f, 0.2f}, {2, 0.6f, 2.0f}, 5444, 0.25f);
    CHECK(grey.x == Approx(0.04199881851673126f).margin(1e-5f));
    CHECK(grey.y == grey.x);
    CHECK(grey.z == grey.x);
}


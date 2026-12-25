// A Diablo III weather as a rig (D3LightRigs): which of its lights reach a
// draw, where they hang and which way its sun travels.
//
// `[install]`: every weather of the install is read by the name the list
// gives it, and picked through the settings.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "io/file_content_provider.h"
#include "renderer/profiles/diablo3/d3_light_rig.h"
#include "renderer/render_settings.h"

#include <whiteout/sno/d3/native/d3_native.h>

#include <cmath>
#include <cstdio>
#include <string>

using namespace whiteout::flakes;
using Catch::Matchers::WithinAbs;
namespace d3p = whiteout::flakes::renderer::profiles::diablo3;
namespace d3n = whiteout::sno::d3::native;

namespace {

constexpr d3p::D3LightPlaces kPlaces{{1.0f, 2.0f, 3.0f}, {4.0f, 5.0f, 6.0f}};

// Light id n reaches what `reach` says, and is a point but for the suns.
std::optional<d3n::Light> LightOf(i32 sno) {
    d3n::Light light;
    light.dwSnoId = sno;
    light.eLightType = static_cast<i32>(sno <= 2 ? d3n::LightType::Directional : d3n::LightType::Cylindrical);
    // Scene, actor, scene, actor, both.
    constexpr i32 kReach[] = {0x5, 0x10, 0x1, 0x10, 0x0};
    light.dwUnknown10 = kReach[sno - 1];
    return light;
}

} // namespace

TEST_CASE("A weather's lights reach the draws their mask names", "[d3]") {
    d3n::Weather weather;
    weather.tState0.snoSunLightScene.id = 1;
    weather.tState0.snoSunLightActor.id = 2;
    weather.tState0.snoPlayerLightScene.id = 3;
    weather.tState0.snoPlayerLightActor.id = 4;
    weather.tState0.snoHeadLight.id = 5;
    weather.tState0.flSunZenith = 90.0f; // held to 75
    weather.tState0.flSunAzimuth = 45.0f;
    const d3p::D3Lighting lighting{
        LightingMode::InGame, std::make_shared<const d3p::D3WeatherLights>(d3p::D3WeatherLightsOf(weather, LightOf))};
    d3p::D3LightRigs rigs;
    for (const bool scene : {false, true}) {
        const auto rig = rigs.Rig(lighting, kPlaces, nullptr, scene);
        REQUIRE(rig.size() == 3);
        CHECK(rig[0].type == d3n::LightType::Directional);
        CHECK(rig[1].position.x == kPlaces.hero.x);
        CHECK(rig[2].position.x == kPlaces.head.x);
        // 45 degrees about +Z, less the viewer's turn: along +X, and down.
        const f32 zenith = 75.0f * 0.0174532925f;
        CHECK_THAT(rig[0].direction.x, WithinAbs(std::sin(zenith), 1e-5));
        CHECK_THAT(rig[0].direction.y, WithinAbs(0.0, 1e-5));
        CHECK_THAT(rig[0].direction.z, WithinAbs(-std::cos(zenith), 1e-5));
    }
    CHECK(d3p::D3LightRigs::LightTurn(lighting) == d3p::kD3WeatherLightTurn);
    CHECK(d3p::D3LightRigs::LightTurn({}) == d3p::kD3ViewerLightTurn);
    CHECK(d3p::D3LightRigs::LightTurn({LightingMode::Glue, nullptr}) == 0.0f);
}

TEST_CASE("Every weather of the install lights an actor", "[d3][install]") {
    io::FileContentProvider reader;
    const std::string root = reader.GamePath(ProductId::D3);
    if (root.empty())
        SKIP("no Diablo III install found");
    reader.SetGame(ProductId::D3);
    reader.SetInstallPath(root);

    renderer::RenderSettings settings;
    d3p::D3LightRigs rigs;
    CHECK_FALSE(rigs.Picked(settings, &reader).weather);
    const usize byDefault = rigs.Rig(rigs.Picked(settings, &reader), kPlaces, &reader).size();
    CHECK(byDefault == 2);

    usize listed = 0, read = 0, suns = 0, heads = 0, dark = 0;
    for (const std::string& path : reader.ListFiles("base/weather", false)) {
        const usize slash = path.find_last_of("/\\");
        std::string name = path.substr(slash == std::string::npos ? 0 : slash + 1);
        if (!name.ends_with(".wth"))
            continue;
        ++listed;
        settings.SetD3Weather(name.substr(0, name.size() - 4));
        const d3p::D3Lighting lighting = rigs.Picked(settings, &reader);
        if (!lighting.weather)
            continue;
        ++read;
        const auto rig = rigs.Rig(lighting, kPlaces, &reader);
        if (rig.empty()) {
            ++dark;
            std::printf("[d3] %s lights no actor\n", settings.D3Weather().c_str());
        }
        for (const d3p::D3RigLight& l : rig) {
            suns += l.type == d3n::LightType::Directional;
            heads += l.position.x == kPlaces.head.x;
        }
    }
    std::printf("[d3] %zu weathers listed, %zu read: %zu suns and %zu head lights on actors, %zu light no actor\n",
                listed, read, suns, heads, dark);
    CHECK(listed > 600);
    CHECK(read == listed);
    CHECK(suns > 200);
    CHECK(heads > 0);
    // Two set only lights that reach the scene.
    CHECK(dark <= 2);

    settings.SetD3Weather("no_such_weather");
    CHECK_FALSE(rigs.Picked(settings, &reader).weather);
    settings.SetLightingMode(LightingMode::Glue);
    CHECK_FALSE(rigs.Picked(settings, &reader).weather);
}

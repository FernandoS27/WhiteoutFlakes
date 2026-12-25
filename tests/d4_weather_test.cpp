// A Diablo IV weather as light (io/d4/d4_weather.h): the engine's values where
// a file sets none, its paths over the clock, its modifiers and what the sky
// gives.
//
// `[install]`: the install's own. weather_default evaluates to the built-in
// one, a weather that names a skylight reads its picture, and one with grading
// tables gives another map by day than by night.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_weather.h"
#include "io/file_content_provider.h"
#include "renderer/core/d4_display.h"
#include "renderer/core/tonemap_math.h"
#include "renderer/profiles/diablo4/d4_light_rig.h"

#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/weather.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>

using namespace whiteout::flakes;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
namespace d4 = whiteout::sno::d4;
namespace d4p = whiteout::flakes::renderer::profiles::diablo4;

namespace {

d4::InterpPath Constant(f32 v) {
    d4::InterpPath p;
    p.nodes.push_back({{v, v, v, v}, {v, v, v, v}, 0.0f});
    return p;
}

void CheckClose(const Vector3f& a, const Vector3f& b, f32 tolerance) {
    CHECK_THAT(a.x, WithinAbs(b.x, tolerance));
    CHECK_THAT(a.y, WithinAbs(b.y, tolerance));
    CHECK_THAT(a.z, WithinAbs(b.z, tolerance));
}

} // namespace

TEST_CASE("A weather that sets nothing has the engine's lights", "[d4]") {
    const d4p::D4WeatherLight w = io::D4EvaluateWeather({}, 720);
    // The sun is off until a file turns it on, and the sky goes with it.
    CHECK(w.sunIntensity == 0.0f);
    CHECK(w.skyScale.x == 0.0f);
    CHECK(w.sunAltitude == 45.0f);
    CHECK(w.sunAzimuth == 50.0f);
    CHECK(w.hero[1].azimuth == 218.0f);
    CHECK(w.hero[0].color.x == 0.0f);
    CHECK_THAT(w.exposure, WithinRel(1.0f, 1e-6f)); // EV 3
    CHECK(w.whiteLevel == 1.0f);
    CHECK(d4p::D4Daytime(w.timeOfDay));
    for (const u32 minutes : {0u, 6u * 60, 18u * 60, 23u * 60})
        CHECK_FALSE(d4p::D4Daytime(io::D4EvaluateWeather({}, minutes).timeOfDay));
}

TEST_CASE("A weather's paths run by the clock and its modifiers over them", "[d4]") {
    d4::Weather weather;
    weather.sunEnabled = true;
    // 4 at noon, 0 at midnight, straight between.
    d4::InterpPath day;
    for (const auto& [t, v] : {std::pair{0.0f, 0.0f}, std::pair{0.5f, 4.0f}, std::pair{1.0f, 0.0f}})
        day.nodes.push_back({{v, v, v, v}, {v, v, v, v}, t});
    weather.paths.paths["pathSunIntensity"] = day;
    weather.paths.paths["pathLightGridIntensity"] = Constant(0.5f);
    CHECK_THAT(io::D4EvaluateWeather(weather, 720).sunIntensity, WithinAbs(4.0, 1e-4));
    CHECK_THAT(io::D4EvaluateWeather(weather, 0).sunIntensity, WithinAbs(0.0, 1e-4));
    CHECK_THAT(io::D4EvaluateWeather(weather, 18 * 60).sunIntensity, WithinAbs(2.0, 1e-3));

    weather.modifiers["tSunIntensity"] = {true, Constant(3.0f)};
    CHECK_THAT(io::D4EvaluateWeather(weather, 720).sunIntensity, WithinAbs(12.0, 1e-3));
    weather.modifiers["tSunIntensity"] = {false, Constant(3.0f)};
    const d4p::D4WeatherLight w = io::D4EvaluateWeather(weather, 720);
    CHECK_THAT(w.sunIntensity, WithinAbs(7.0, 1e-3));
    // The scattered sky is as bright as its sun; a picture's is the grid's alone.
    CHECK_THAT(w.skyScale.y, WithinAbs(3.5, 1e-3));
    weather.skylightTexture = 1;
    CHECK_THAT(io::D4EvaluateWeather(weather, 720).skyScale.y, WithinAbs(0.5, 1e-5));
}

TEST_CASE("A sky cube's harmonics follow the turn of its picture", "[d4]") {
    // Lit from +X alone, then turned a quarter to +Y.
    std::vector<Vector3f> faces(6 * 8 * 8, Vector3f{0.0f, 0.0f, 0.0f});
    std::fill_n(faces.begin(), 64, Vector3f{1.0f, 1.0f, 1.0f});
    const auto cube = d4p::D4MakeSkyCube(faces, 8);
    REQUIRE(cube);
    const auto lit = [&](const std::array<Vector4f, 3>& sh, const Vector3f& n) {
        const Vector4f& r = sh[0];
        return 0.886228f * r.x - 1.02333f * n.y * r.y + 1.02333f * n.z * r.z - 1.02333f * n.x * r.w;
    };
    const auto still = d4p::D4TurnedSh(cube->sh, 0.0f, {1.0f, 1.0f, 1.0f});
    const auto turned = d4p::D4TurnedSh(cube->sh, 1.5707963f, {2.0f, 2.0f, 2.0f});
    CHECK(lit(still, {1, 0, 0}) > lit(still, {0, 1, 0}));
    CHECK(lit(still, {1, 0, 0}) > lit(still, {-1, 0, 0}));
    CHECK_THAT(lit(turned, {0, 1, 0}), WithinAbs(2.0f * lit(still, {1, 0, 0}), 1e-4));
    CHECK_THAT(lit(turned, {-1, 0, 0}), WithinAbs(2.0f * lit(still, {0, 1, 0}), 1e-4));
}

TEST_CASE("The install's weathers light as the game sets them", "[d4][install]") {
    io::FileContentProvider reader;
    const std::string root = reader.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    io::D4AssetCache cache(&reader);
    io::D4Weathers weathers;

    // Nothing here opens the install.
    CHECK(weathers.Names(cache).empty());
    CHECK(&weathers.Light(cache, "", 720) == &d4p::D4DefaultWeatherLight());
    CHECK_FALSE(cache.Asked());

    REQUIRE(cache.Game());
    CHECK(weathers.Names(cache).size() > 1000);
    const auto timed = [&](const char* name, u32 minutes) -> const d4p::D4WeatherLight& {
        const auto t0 = std::chrono::steady_clock::now();
        const d4p::D4WeatherLight& w = weathers.Light(cache, name, minutes);
        std::printf("[d4] %s at %02u:%02u: sun %.2f, sky %.2f, EV exposure %.3f, white %.1f, %s, %.0f ms\n",
                    *name ? name : "default", minutes / 60, minutes % 60, w.sunIntensity, w.skyScale.y, w.exposure,
                    w.whiteLevel, w.grading ? "graded" : "ungraded",
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        return w;
    };

    {
        const d4p::D4WeatherLight& w = timed("", 720);
        const d4p::D4WeatherLight& built = d4p::D4DefaultWeatherLight();
        CHECK(&w != &built);
        CHECK(w.sunAltitude == built.sunAltitude);
        CHECK(w.sunAzimuth == built.sunAzimuth);
        CHECK_THAT(w.sunIntensity, WithinAbs(built.sunIntensity, 1e-3));
        CheckClose(w.sunTint, built.sunTint, 1e-3f);
        for (usize i = 0; i < 2; ++i) {
            CHECK_THAT(std::remainder(w.hero[i].azimuth - built.hero[i].azimuth, 360.0f), WithinAbs(0.0, 1e-3));
            CHECK(w.hero[i].altitude == built.hero[i].altitude);
            CheckClose(w.hero[i].color, built.hero[i].color, 1e-3f);
        }
        CHECK_THAT(w.exposure, WithinAbs(built.exposure, 1e-5));
        CHECK_THAT(w.whiteLevel, WithinAbs(built.whiteLevel, 1e-4));
        CheckClose(w.skyScale, built.skyScale, 1e-3f);
        REQUIRE(w.sky);
        CHECK(w.sky->texels == built.sky->texels);
    }
    {
        // Kept while the name and the hour stay, and read again when they do not.
        const auto sky = weathers.Light(cache, "", 720).sky;
        CHECK(weathers.Light(cache, "", 720).sky == sky);
        CHECK(weathers.Light(cache, "", 60).sky == sky);
    }
    {
        const auto scattered = weathers.Light(cache, "", 720).sky;
        const d4p::D4WeatherLight& w = timed("weather_preview", 720);
        REQUIRE(w.sky);
        CHECK(w.sky != scattered);
        CHECK(w.sky->sh[0].x > 0.0f);
    }
    // The first weathers with a grading of their own differ by day and night, or not at all.
    usize graded = 0, changing = 0;
    for (const std::string& name : weathers.Names(cache)) {
        const auto noon = weathers.Light(cache, name, 720).grading;
        if (!noon)
            continue;
        CHECK(noon->clut.size() == 64 * 64 * 64 * 4);
        const auto night = weathers.Light(cache, name, 0).grading;
        changing += night && night->clut != noon->clut;
        if (++graded == 6)
            break;
    }
    std::printf("[d4] of %zu graded weathers, %zu change by night\n", graded, changing);
    CHECK(graded > 0);

    // The viewer's own marks and background come out as themselves, whatever
    // the weather does to the scene.
    for (const char* name : {"", "weather_preview", "weather_FracturedPeaks_physical", "weather_Hawezar_physical"}) {
        const d4p::D4WeatherLight& w = weathers.Light(cache, name, 720);
        renderer::core::DisplayCurve curve;
        curve.kind = renderer::core::DisplayCurve::Kind::D4;
        curve.exposure = w.exposure;
        curve.d4WhiteLevel = w.whiteLevel;
        curve.d4Clut = w.grading ? &w.grading->clut : nullptr;
        for (const f32 grey : {0.05f, 0.2f, 0.4f, 0.6f}) {
            f32 mark[3] = {grey, grey, grey * 1.1f};
            renderer::core::HdrMarkColorFor(curve, mark);
            const f32 x[3] = {mark[0] * w.exposure, mark[1] * w.exposure, mark[2] * w.exposure};
            f32 back[3];
            renderer::core::D4Display(w.grading ? w.grading->clut : renderer::core::D4Clut(), x, back, w.whiteLevel);
            CHECK_THAT(renderer::core::detail::SrgbEncode(back[0]), WithinAbs(grey, 2e-3));
            CHECK_THAT(renderer::core::detail::SrgbEncode(back[2]), WithinAbs(grey * 1.1f, 2e-3));
        }
    }

    CHECK(&weathers.Light(cache, "no_such_weather", 720) == &d4p::D4DefaultWeatherLight());
}

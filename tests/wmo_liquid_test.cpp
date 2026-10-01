// A WMO liquid's per-draw values (wmo_liquid.h), worked by hand from 12.1's
// `Liquid_Settings_GetTexture`, `Liquid_ScrollMatrix` and
// `Liquid_Water_SetColors` (WMO_RENDER_RE.md part 7 §1-3).

#include "renderer/profiles/wow/wmo_liquid.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace whiteout::flakes::renderer::profiles::wow;
using Catch::Approx;

TEST_CASE("a liquid's frame steps through its period", "[wow][wmo][liquid]") {
    CHECK(WmoLiquidFrame(30, 1250, 0) == 0);
    CHECK(WmoLiquidFrame(30, 1250, 625) == 15);
    CHECK(WmoLiquidFrame(30, 1250, 1249) == 29);
    CHECK(WmoLiquidFrame(30, 1250, 1250 + 42) == 1);
    CHECK(WmoLiquidFrame(1, 1250, 700) == 0);
    // A period of 0 reads as 1: the first frame.
    CHECK(WmoLiquidFrame(30, 0, 700) == 0);
    // No frames: 12.1's grey.
    CHECK(WmoLiquidFrame(0, 1250, 700) == -1);
}

TEST_CASE("a liquid scrolls a whole texture a period, backwards when negative",
          "[wow][wmo][liquid]") {
    // 0.05 a second: 20 s a turn.
    CHECK(WmoLiquidScroll({0.05f, 0.0f}, 10000).x == Approx(0.5f));
    CHECK(WmoLiquidScroll({0.05f, 0.0f}, 10000).y == 0.0f);
    CHECK(WmoLiquidScroll({-0.05f, 0.0f}, 5000).x == Approx(0.75f));
    // Too slow or too fast to scroll at all.
    CHECK(WmoLiquidScroll({1.0e-6f, 2000.0f}, 5000).x == 0.0f);
    CHECK(WmoLiquidScroll({1.0e-6f, 2000.0f}, 5000).y == 0.0f);
}

TEST_CASE("a liquid's colours follow its depth texture", "[wow][wmo][liquid]") {
    WowZoneLight zone;
    zone.waterColor = {
        {{0.1f, 0.0f, 0.0f}, {0.2f, 0.0f, 0.0f}, {0.3f, 0.0f, 0.0f}, {0.4f, 0.0f, 0.0f}}};
    zone.waterAlpha = {0.5f, 0.6f, 0.7f, 0.8f};
    // Ocean: OceanClose, OceanFar, the ocean opacities.
    auto c = WmoLiquidColors(0, false, zone);
    CHECK(c[0].x == 0.1f);
    CHECK(c[1].x == 0.2f);
    CHECK(c[0].w == 0.7f);
    CHECK(c[1].w == 0.8f);
    // River: RiverClose, RiverFar.
    c = WmoLiquidColors(1, false, zone);
    CHECK(c[0].x == 0.3f);
    CHECK(c[1].x == 0.4f);
    CHECK(c[0].w == 0.5f);
    // WMO water: RiverFar twice outdoors, white indoors.
    c = WmoLiquidColors(2, false, zone);
    CHECK(c[0].x == 0.4f);
    CHECK(c[1].x == 0.4f);
    c = WmoLiquidColors(2, true, zone);
    CHECK(c[0].x == 1.0f);
    CHECK(c[1].z == 1.0f);
    CHECK(c[1].w == 0.6f);
}

TEST_CASE("medium water reflects the colour of fog record 1", "[wow][wmo][liquid]") {
    WowZoneLight zone;
    // No fog: 12.1's null record, black.
    CHECK(WmoLiquidReflection(zone).x == 0.0f);
    zone.hasFog = true;
    zone.fog.skyFog = {0.25f, 0.5f, 0.75f};
    auto r = WmoLiquidReflection(zone);
    CHECK(r.x == 0.25f);
    CHECK(r.y == 0.5f);
    CHECK(r.z == 0.75f);
    // With a fog list, record 1 is its strongest layer, not the blend.
    zone.fogLayerCount = 2;
    zone.fogLayers[0].fog.skyFog = {0.1f, 0.2f, 0.3f};
    zone.fogLayers[1].fog.skyFog = {0.9f, 0.9f, 0.9f};
    r = WmoLiquidReflection(zone);
    CHECK(r.x == 0.1f);
    CHECK(r.z == 0.3f);
}

// ============================================================================
// 12.1's zone light (profiles/wow/wow_zone_light.h, M2_FLAGS_RE.md §5.1e).
//
// The pure half pins the client's own arithmetic: its cubic sine and cosine,
// the four-key sun tables, the half-minute key walk with its wrap, byte lerps
// that truncate, and horizon/ground falling back to ambient. The install half
// reads the real tables and checks them against an independent evaluation of
// the same client code (the research's lightcalc.py); it skips without a World
// of Warcraft install.
// ============================================================================

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "io/file_content_provider.h"
#include "io/wow/light_tables.h"
#include "io/wow/place_names.h"
#include "renderer/profiles/wow/wow_replaceable_textures.h"
#include "renderer/profiles/wow/wow_sun_query.h"
#include "renderer/profiles/wow/wow_zone_light.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <set>
#include <string>
#include <vector>

using Catch::Approx;
using whiteout::u32;
namespace io = whiteout::flakes::io;
namespace wow = whiteout::flakes::renderer::profiles::wow;

namespace {

io::wow::LightDataRow Key(whiteout::u16 time, u32 ambient, u32 horizon = 0) {
    io::wow::LightDataRow r;
    r.time = time;
    r.ambient = ambient;
    r.horizon = horizon;
    return r;
}

} // namespace

TEST_CASE("the sun follows 12.1's tables through its cubic sine and cosine", "[wow][light]") {
    // The client's cubic is not libm: at noon a true sine and cosine would give a unit
    // vector, and this one is 0.957 long.
    const auto noon = wow::WowSunDirection(wow::WowSunPolar(0.5f), wow::WowSunAzimuth(0.5f));
    CHECK(noon.x == Approx(-0.537091f).margin(1e-5f));
    CHECK(noon.y == Approx(-0.537091f).margin(1e-5f));
    CHECK(noon.z == Approx(-0.581925f).margin(1e-5f));
    const auto six = wow::WowSunDirection(wow::WowSunPolar(0.25f), wow::WowSunAzimuth(0.25f));
    CHECK(six.x == Approx(-0.640347f).margin(1e-5f));
    CHECK(six.z == Approx(-0.327846f).margin(1e-5f));
    // Halfway from 00:00 to 06:00 the polar angle is halfway between its keys.
    CHECK(wow::WowSunPolar(0.125f) == Approx((2.2165682f + 1.9198622f) * 0.5f));
    // Past the last key it wraps back to the first through 1.0.
    CHECK(wow::WowSunPolar(0.875f) == Approx((1.9198622f + 2.2165682f) * 0.5f));
}

TEST_CASE("zone colours lerp as bytes between time keys and wrap the day", "[wow][light]") {
    const std::vector<io::wow::LightDataRow> keys = {Key(720, 0x000000u, 0x100000u),
                                                     Key(1440, 0x0A0A0Au, 0x200000u),
                                                     Key(2160, 0x646464u, 0x000000u)};
    // 09:00 is 0.5 of the way from 06:00 to 12:00: 5 per channel.
    CHECK(wow::EvaluateWowZoneColors(keys, 0.375f).ambient == 0x050505u);
    // Seven half-minutes past 12:00 the channel is 10.875: truncated, not rounded.
    CHECK(wow::EvaluateWowZoneColors(keys, 0.50260419f).ambient == 0x0A0A0Au);
    // After the last key the pair is (last, first) across midnight: 03:00 is 1080 of 1440
    // half-minutes from 18:00 to 06:00, three quarters of the way from 100 to 0.
    CHECK(wow::EvaluateWowZoneColors(keys, 0.125f).ambient == 0x191919u);
    // A black horizon is no horizon: it takes the ambient.
    CHECK(wow::EvaluateWowZoneColors(keys, 0.75f).horizon ==
          wow::EvaluateWowZoneColors(keys, 0.75f).ambient);
    CHECK(wow::EvaluateWowZoneColors(keys, 0.5f).horizon == 0x200000u);
}

TEST_CASE("zone fog takes each key's fallbacks before the lerp", "[wow][light][fog]") {
    io::wow::LightDataRow a = Key(0, 0);
    a.skyFog = 0x102030u;
    a.fogEnd = 300.0f;
    a.fogScaler = 0.5f;
    a.fogDensity = 0.0f; // none authored: from its end
    a.fogHeightScaler = 0.0f;
    a.fogHeightDensity = 9.0f; // unread without a height scaler
    std::vector<io::wow::LightDataRow> keys = {a};
    const wow::WowZoneFog fog = wow::EvaluateWowZoneFog(keys, 0.0f, 1000.0f);
    // span 300 − 150 against min(1000, 700) − 200: (1 − 150/500)·5.5 + 1.5.
    CHECK(fog.density == Approx(5.35f));
    CHECK(fog.heightDensity == Approx(5.35f));
    CHECK(fog.scaler == Approx(0.5f));
    // No end colour of its own: the sky's fog.
    CHECK(fog.endFog.x == Approx(16.0f / 255.0f));
    CHECK(fog.heightFog.z == Approx(48.0f / 255.0f));
    CHECK(fog.mix == 1.0f);

    // An authored density floors the start at −0.2 of the far clip, and authored
    // curves turn the pure exponential off.
    a.fogDensity = 2.0f;
    a.fogScaler = -0.8f;
    a.fogHeightScaler = 0.5f;
    a.mainFogCoefficients = {0.0f, 0.0f, 0.5f, 0.0f};
    keys = {a};
    const wow::WowZoneFog authored = wow::EvaluateWowZoneFog(keys, 0.0f, 1000.0f);
    CHECK(authored.scaler == Approx(-0.2f));
    CHECK(authored.density == Approx(2.0f));
    CHECK(authored.heightDensity == Approx(9.0f));
    CHECK(authored.mix == 0.0f);
    // And the density never drops under 0.9.
    a.fogDensity = 0.1f;
    keys = {a};
    CHECK(wow::EvaluateWowZoneFog(keys, 0.0f, 1000.0f).density == Approx(0.9f));
}

TEST_CASE("an AFRA model's fog strength is field 43 times its scale", "[wow][light][fog]") {
    // Field 43 lerps like the other floats, with no fallback: 0 stays 0.
    io::wow::LightDataRow a = Key(0, 0);
    io::wow::LightDataRow b = Key(1440, 0);
    a.field43 = 0.4f;
    b.field43 = 0.0f;
    const std::vector<io::wow::LightDataRow> keys = {a, b};
    const wow::WowZoneFog fog = wow::EvaluateWowZoneFog(keys, 0.25f, 1000.0f);
    CHECK(fog.modelFogScale == Approx(0.2f));
    // `M2DrawCtx_GetFogStrength`: 1 without the chunk, whatever the zone says.
    CHECK(wow::WowFogStrength(fog, std::nullopt) == 1.0f);
    CHECK(wow::WowFogStrength(fog, 0.5f) == Approx(0.1f));
}

TEST_CASE("the fog record is 12.1's, in yards", "[wow][light][fog]") {
    wow::WowZoneLight light;
    light.hasFog = true;
    light.gameZ = 12.0f;
    light.fog.scaler = 0.25f;
    light.fog.density = 4.5f;
    light.fog.height = 2.0f;
    light.fog.heightDensity = 3.0f;
    light.fog.mainStart = 10.0f;
    light.fog.mainEnd = 5.0f;
    light.fog.mix = 1.0f;
    light.fog.skyFog = {0.1f, 0.2f, 0.3f};
    const wow::WowFogRecord r = wow::MakeWowFogRecord(light, 1000.0f);
    // Start a quarter of the far clip out, end at it, 0.0005 per unit of density.
    CHECK(r.reg[0].x == Approx(250.0f));
    CHECK(r.reg[0].y == Approx(1000.0f));
    CHECK(r.reg[0].z == Approx(0.00225f));
    CHECK(r.reg[4].x == Approx(0.0015f));
    // The height plane: the model's game height less the fog's.
    CHECK(r.reg[2].w == Approx(10.0f));
    CHECK(r.reg[3].y == Approx(0.2f));
    // No height curve authored: the identity (0, 0, 1, 0).
    CHECK(r.reg[9].z == 1.0f);
    // The curves' span never inverts, and the zone's weight is 1.
    CHECK(r.reg[12].x == Approx(10.001f));
    CHECK(r.reg[12].y == Approx(10.0f));
    CHECK(r.reg[12].w == 1.0f);
    // No sun sprite here to scale the in-scatter.
    CHECK(r.reg[7].x == 0.0f);
    // A far clip past 1300 is held there.
    CHECK(wow::MakeWowFogRecord(light, 5000.0f).reg[0].y == Approx(1300.0f));

    // Without light data, the null record: no density.
    CHECK(wow::MakeWowFogRecord(wow::WowZoneLight{}, 1000.0f).reg[0].z == 0.0f);
}

TEST_CASE("an SSAOSettings row overrides the AO, and k is taken inside [0, 1]", "[wow][light]") {
    io::wow::SsaoSettingsRow row;
    row.radius = 1.5f;
    row.shadowMult = 5.0f;
    row.shadowPower = 3.0f;
    row.shadowClamp = 0.98f;
    row.k = 1.0f;
    wow::WowZoneLight light;
    wow::ApplyWowSsaoSettings(&row, light);
    CHECK(light.hasSsao);
    CHECK(light.ssaoRadius == 1.5f);
    CHECK(light.ssaoShadowMult == 5.0f);
    CHECK(light.ssaoShadowPower == 3.0f);
    CHECK(light.ssaoShadowClamp == 0.98f);
    CHECK(light.ssaoK == 1.0f);
    row.k = 1.5f;
    wow::WowZoneLight over;
    wow::ApplyWowSsaoSettings(&row, over);
    CHECK(over.hasSsao);
    CHECK(over.ssaoK == 0.0f);
    row.k = -0.25f;
    wow::ApplyWowSsaoSettings(&row, over);
    CHECK(over.ssaoK == 0.0f);
    wow::WowZoneLight none;
    wow::ApplyWowSsaoSettings(nullptr, none);
    CHECK_FALSE(none.hasSsao);
    CHECK(none.ssaoK == 0.0f);
}

TEST_CASE("the real zone lights name their SSAOSettings rows", "[wow][light][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    io::wow::LightTables tables;
    REQUIRE(tables.Load(provider));
    // Light 16312's params 7418 name row 110: radius 1.5, multiplier 1, power 3, k 1.
    const wow::WowZoneLight a = wow::EvaluateWowZoneLight(tables, 16312, 0, 0.5f);
    CHECK(a.hasSsao);
    CHECK(a.ssaoRadius == Approx(1.5f));
    CHECK(a.ssaoShadowMult == Approx(1.0f));
    CHECK(a.ssaoShadowPower == Approx(3.0f));
    CHECK(a.ssaoShadowClamp == Approx(0.98f));
    CHECK(a.ssaoK == 1.0f);
    // 15279's params 6677 name row 109: multiplier and power 5.
    const wow::WowZoneLight b = wow::EvaluateWowZoneLight(tables, 15279, 0, 0.5f);
    CHECK(b.ssaoShadowMult == Approx(5.0f));
    CHECK(b.ssaoShadowPower == Approx(5.0f));
    CHECK(b.ssaoK == 1.0f);
    // 15579's params 6735 name row 112: radius 8, k 0.
    const wow::WowZoneLight c = wow::EvaluateWowZoneLight(tables, 15579, 0, 0.5f);
    CHECK(c.ssaoRadius == Approx(8.0f));
    CHECK(c.ssaoK == 0.0f);
    // Eastern Kingdoms' global light names none: the CVars stand, k is 0.
    const wow::WowZoneLight d = wow::EvaluateWowZoneLight(tables, 1, 0, 0.5f);
    CHECK_FALSE(d.hasSsao);
    CHECK(d.ssaoK == 0.0f);
}

TEST_CASE("the real zone lights evaluate as the client's code does", "[wow][light][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    io::wow::LightTables tables;
    REQUIRE(tables.Load(provider));

    CHECK(tables.GlobalLightFor(0) == 1u);
    CHECK(tables.GlobalLightFor(1) == 191u);
    CHECK(tables.GlobalLightFor(36) == 97u);

    const auto colors = [&](u32 light, float tod) {
        const io::wow::LightRow* row = tables.FindLight(light);
        REQUIRE(row);
        return wow::EvaluateWowZoneColors(tables.Keys(row->paramsId[0]), tod);
    };
    // Eastern Kingdoms: its params 12 are out of time order in the file.
    const auto ek9 = colors(1, 0.375f);
    CHECK(ek9.ambient == 0x768A9Fu);
    CHECK(ek9.direct == 0x6A5631u);
    CHECK(ek9.horizon == ek9.ambient);
    const auto ek15 = colors(1, 0.625f);
    CHECK(ek15.ambient == 0x8693A7u);
    CHECK(ek15.direct == 0x704E32u);
    CHECK(colors(1, 0.5f).ambient == 0x7F95AAu);
    // Kalimdor keeps its own horizon and ground.
    const auto kal18 = colors(191, 0.75f);
    CHECK(kal18.ambient == 0x60617Au);
    CHECK(kal18.horizon == 0x55566Fu);
    CHECK(kal18.ground == 0x52546Cu);
    CHECK(kal18.direct == 0x9C5E28u);

    const wow::WowZoneLight noon = wow::EvaluateWowZoneLight(tables, 1, 0, 0.5f);
    CHECK(noon.ambient.x == Approx(127.0f / 255.0f));
    CHECK(noon.direct.z == Approx(66.0f / 255.0f));
    CHECK(noon.sunDirection.z == Approx(-0.581925f).margin(1e-5f));
    // Eastern Kingdoms' fog: a quarter of the way out at noon at density 4.5, from
    // the camera at midnight at 5, toward its sky fog colour.
    REQUIRE(noon.hasFog);
    CHECK(noon.fog.scaler == Approx(0.25f));
    CHECK(noon.fog.density == Approx(4.5f));
    CHECK(noon.fog.skyFog.x == Approx(0x4D / 255.0f));
    CHECK(noon.fog.endFog.z == Approx(0x8F / 255.0f));
    const wow::WowZoneLight midnight = wow::EvaluateWowZoneLight(tables, 1, 0, 0.0f);
    CHECK(midnight.fog.scaler == Approx(0.0f));
    CHECK(midnight.fog.density == Approx(5.0f));
    // A row that does not exist lights as 12.1 does without light data.
    const wow::WowZoneLight none = wow::EvaluateWowZoneLight(tables, 0xFFFFFFu, 0, 0.5f);
    CHECK(none.ambient.x == 1.0f);
    CHECK(none.direct.x == 0.0f);
    CHECK_FALSE(none.hasFog);
}

TEST_CASE("zone layers blend per byte, truncated, as DayNight_BlendOutputs does", "[wow][light][zone]") {
    CHECK(wow::WowBlendByte(10, 20, 0.55f) == 15); // 15.5
    CHECK(wow::WowBlendByte(200, 100, 0.25f) == 175);
    CHECK(wow::WowBlendByte(200, 101, 0.3f) == 170); // 170.3
    CHECK(wow::WowBlendByte(7, 250, 1.0f) == 250);
    CHECK(wow::WowBlendByte(7, 250, 0.0f) == 7);
}

TEST_CASE("a ZoneLight weighs 0.5 on its edge, 1 from 50 yd in, 0 from 50 yd out", "[wow][light][zone]") {
    io::wow::ZoneLightRow zone;
    zone.points = {{0.0f, 0.0f}, {100.0f, 0.0f}, {100.0f, 100.0f}, {0.0f, 100.0f}};
    CHECK(wow::WowZoneLightPolygonDistance(zone.points, {50.0f, 50.0f}) == Approx(-50.0f));
    CHECK(wow::WowZoneLightPolygonDistance(zone.points, {50.0f, 10.0f}) == Approx(-10.0f));
    CHECK(wow::WowZoneLightPolygonDistance(zone.points, {150.0f, 50.0f}) == Approx(50.0f));
    CHECK(wow::WowZoneLightPolygonDistance(zone.points, {130.0f, 140.0f}) == Approx(50.0f));

    // No height band: the box test is skipped, but the height counts from 0,
    // a band of no thickness, so the zone weighs at most 0.5.
    CHECK(wow::WowZoneLightWeight(zone, {50.0f, 50.0f, 900.0f}) == 0.0f);
    CHECK(wow::WowZoneLightWeight(zone, {50.0f, 10.0f, 0.0f}) == Approx(0.5f));
    CHECK(wow::WowZoneLightWeight(zone, {50.0f, 10.0f, -20.0f}) == Approx(0.3f));
    CHECK(wow::WowZoneLightWeight(zone, {110.0f, 50.0f, 0.0f}) == Approx(0.4f));
    CHECK(wow::WowZoneLightWeight(zone, {160.0f, 50.0f, 0.0f}) == 0.0f);
    // The margin is min(|edge − 50|, |height − 50|), weighed as 1 − (100 − m)·0.01.
    REQUIRE(wow::WowZoneLightMargin(zone, {50.0f, 10.0f, -20.0f}).has_value());
    CHECK(*wow::WowZoneLightMargin(zone, {50.0f, 10.0f, -20.0f}) == Approx(30.0f));
    CHECK_FALSE(wow::WowZoneLightMargin(zone, {50.0f, 10.0f, 50.0f}).has_value());
    CHECK(wow::WowZoneLightWeight(150.0f) == 1.0f);
    CHECK(wow::WowZoneLightWeight(50.0f) == Approx(0.5f));
    CHECK(wow::WowZoneLightWeight(0.0f) == 0.0f);

    // A band: above it by 10 yd it is 10 yd out, inside it the nearer bound counts.
    zone.zMin = 0.0f;
    zone.zMax = 20.0f;
    CHECK(wow::WowZoneLightWeight(zone, {50.0f, 50.0f, 30.0f}) == Approx(0.4f));
    CHECK(wow::WowZoneLightWeight(zone, {50.0f, 50.0f, 10.0f}) == Approx(0.6f));
    CHECK(wow::WowZoneLightWeight(zone, {50.0f, 50.0f, 80.0f}) == 0.0f);
}

TEST_CASE("an area light weighs 1 within its falloff start, falling to 0 at its end", "[wow][light][zone]") {
    CHECK(wow::WowAreaLightWeight(5.0f, 10.0f, 30.0f) == 1.0f);
    CHECK(wow::WowAreaLightWeight(20.0f, 10.0f, 30.0f) == Approx(0.5f));
    CHECK(wow::WowAreaLightWeight(30.0f, 10.0f, 30.0f) == 0.0f);
    CHECK(wow::WowAreaLightWeight(40.0f, 10.0f, 30.0f) == 0.0f);
}

TEST_CASE("the weather blends colour bytes in fixed point, as DayNight_BlendColors does", "[wow][light][zone]") {
    CHECK(wow::WowWeatherBlendByte(0, 255, 0.5f) == 126); // w8 127: (127·255) >> 8
    CHECK(wow::WowBlendByte(0, 255, 0.5f) == 127);        // where the zone blend gives 127
    CHECK(wow::WowWeatherBlendByte(255, 0, 0.5f) == 128); // the u16 wraps: 255 + 129
    CHECK(wow::WowWeatherBlendByte(200, 100, 0.5f) == 150);
    CHECK(wow::WowWeatherBlendByte(0, 255, 0.999f) == 253); // w8 254 is not the layer's
    CHECK(wow::WowWeatherBlendByte(7, 250, 1.0f) == 250);
    CHECK(wow::WowWeatherBlendByte(7, 250, 0.0f) == 7);
    CHECK(wow::WowWeatherBlendByte(7, 250, 2.0f) == 250);
    CHECK(wow::WowWeatherBlendByte(7, 250, -1.0f) == 7);
}

TEST_CASE("water darkens the HSV value, and the round trip truncates", "[wow][light][zone]") {
    // Against a float32 replica of Color_RGBToHSV, Color_HSVToRGB and the pack.
    CHECK(wow::WowDarkenColor(0xC86432u, 1.0f) == 0xC86331u);
    CHECK(wow::WowDarkenColor(0x2F5F7Fu, 1.0f) == 0x2E5E7Fu);
    CHECK(wow::WowDarkenColor(0x646464u, 1.0f) == 0x646464u);
    CHECK(wow::WowDarkenColor(0xC86432u, 0.5f) == 0x643118u);
    CHECK(wow::WowDarkenColor(0x808080u, 0.5f) == 0x404040u);
    CHECK(wow::WowDarkenColor(0x000000u, 0.7f) == 0x000000u);
    CHECK(wow::WowDarkenColor(0xFF0000u, 0.8f) == 0xCC0000u);
    CHECK(wow::WowDarkenColor(0x10A0F0u, 0.75f) == 0x0C77B4u);
    CHECK(wow::WowDarkenColor(0x4D6B8Fu, 0.9f) == 0x456080u);

    // The factors: 1 − (depth/MaxDarkenDepth)·intensity, the depth clamped.
    io::wow::LiquidTypeRow water;
    water.maxDarkenDepth = 30.0f;
    water.ambientDarken = 0.5f;
    water.directDarken = 0.25f;
    wow::WowUnderwaterDarkening d = wow::WowUnderwaterDarkeningFor(&water, 0.0f, 12.0f);
    CHECK(d.ambient == Approx(0.8f));
    CHECK(d.direct == Approx(0.9f));
    d = wow::WowUnderwaterDarkeningFor(&water, 0.0f, 45.0f);
    CHECK(d.ambient == Approx(0.5f));
    CHECK(d.direct == Approx(0.75f));
    d = wow::WowUnderwaterDarkeningFor(&water, 0.0f, -5.0f);
    CHECK(d.ambient == 1.0f);
    // LightParams Flags 0x1 keeps the water light, and half of it half.
    d = wow::WowUnderwaterDarkeningFor(&water, 1.0f, 12.0f);
    CHECK(d.ambient == 1.0f);
    d = wow::WowUnderwaterDarkeningFor(&water, 0.5f, 12.0f);
    CHECK(d.ambient == Approx(0.9f));
    CHECK(wow::WowUnderwaterDarkeningFor(nullptr, 0.0f, 12.0f).ambient == 1.0f);
    water.maxDarkenDepth = 0.0f;
    CHECK(wow::WowUnderwaterDarkeningFor(&water, 0.0f, 12.0f).direct == 1.0f);
}

TEST_CASE("the darkening chases its target by 12.1's damped spring", "[wow][light][zone]") {
    // Against a float32 replica of sub_14367FE20: omega 1, sixty steps a second.
    const whiteout::Vector4f target = {0.6f, 0.5f, 0.5f, 0.25f};
    whiteout::Vector4f value = {0.0f, 0.0f, 0.0f, 0.0f};
    whiteout::Vector4f velocity = {0.0f, 0.0f, 0.0f, 0.0f};
    wow::WowSpringStep(value, velocity, target, 1.0f, 1.0f / 60.0f, 0.0f);
    CHECK(value.x == 0x1.4ccp-14f);
    CHECK(value.w == 0x1.154p-15f);
    for (int n = 1; n < 60; ++n)
        wow::WowSpringStep(value, velocity, target, 1.0f, 1.0f / 60.0f, 0.0f);
    CHECK(value.x == 0x1.446b74p-3f);
    CHECK(value.y == 0x1.0e5994p-3f);
    CHECK(value.w == 0x1.0e5994p-4f);
    // One ten-second step lands short of the target rather than passing it.
    value = {0.0f, 0.0f, 0.0f, 0.0f};
    velocity = {0.0f, 0.0f, 0.0f, 0.0f};
    wow::WowSpringStep(value, velocity, target, 1.0f, 10.0f, 0.0f);
    CHECK(value.x == Approx(0.5775510668754578));
    // Within 1e-5 it snaps, and stops.
    value = {0.6f + 0.000005f, 0.5f, 0.5f, 0.25f};
    velocity = {1.0f, 1.0f, 1.0f, 1.0f};
    wow::WowSpringStep(value, velocity, target, 1.0f, 1.0f / 60.0f, 0.0f);
    CHECK(value.x == 0.6f);
    CHECK(velocity.y == 0.0f);
    // But not from 1e-4 off.
    value = {0.6f + 0.0001f, 0.5f, 0.5f, 0.25f};
    velocity = {0.0f, 0.0f, 0.0f, 0.0f};
    wow::WowSpringStep(value, velocity, target, 1.0f, 1.0f / 60.0f, 0.0f);
    CHECK(value.x != 0.6f);
    CHECK(velocity.x != 0.0f);
    // Its state is the factors' input: halfway, half the darkening.
    const wow::WowUnderwaterDarkening d = wow::WowUnderwaterDarkeningOf({0.75f, 0.5f, 0.5f, 0.25f});
    CHECK(d.ambient == Approx(0.875f));
    CHECK(d.direct == Approx(0.9375f));
}

TEST_CASE("a unit's ambient takes the character multiplier, over its largest channel past 1",
          "[wow][light][zone]") {
    // The chase: by dt while more than 0.01 off, and whole from a second on.
    CHECK(wow::WowChaseCharacterAmbient(1.0f, 3.0f, 0.1f) == Approx(1.2f));
    CHECK(wow::WowChaseCharacterAmbient(1.0f, 1.005f, 0.1f) == 1.005f);
    CHECK(wow::WowChaseCharacterAmbient(1.0f, 3.0f, 2.0f) == 3.0f);
    const whiteout::Vector3f bright = wow::WowCharacterAmbient({0.4f, 0.5f, 0.6f}, 2.0f);
    CHECK(bright.x == Approx(0.8f / 1.2f));
    CHECK(bright.y == Approx(1.0f / 1.2f));
    CHECK(bright.z == 1.0f);
    const whiteout::Vector3f dim = wow::WowCharacterAmbient({0.2f, 0.3f, 0.1f}, 1.5f);
    CHECK(dim.x == Approx(0.3f));
    CHECK(dim.y == Approx(0.45f));
    CHECK(dim.z == Approx(0.15f));
}

TEST_CASE("a fog without an authored EndFogColorDistance says so", "[wow][light][fog]") {
    std::vector<io::wow::LightDataRow> keys = {Key(0, 0x101010), Key(1440, 0x202020)};
    CHECK(wow::EvaluateWowZoneFog(keys, 0.25f, 1000.0f).endColorDistanceUnset);
    keys[1].endFogColorDistance = 300.0f;
    const wow::WowZoneFog fog = wow::EvaluateWowZoneFog(keys, 0.25f, 1000.0f);
    CHECK_FALSE(fog.endColorDistanceUnset);
    CHECK(fog.endColorDistance == Approx(650.0f));
}

TEST_CASE("each fog's share is its weight times what the later ones leave", "[wow][light][zone][fog]") {
    std::vector<float> w = {1.0f, 0.5f, 0.25f};
    wow::WowFogShares(w);
    CHECK(w[0] == Approx(0.375f));
    CHECK(w[1] == Approx(0.375f));
    CHECK(w[2] == Approx(0.25f));
    // A list that starts at 1 sums to 1.
    std::vector<float> v = {1.0f, 0.3f, 0.9f, 0.6f, 0.2f};
    wow::WowFogShares(v);
    float sum = 0.0f;
    for (float x : v)
        sum += x;
    CHECK(sum == Approx(1.0f));
}

TEST_CASE("the fog records carry each layer's share, one blended record without a list", "[wow][light][fog]") {
    wow::WowZoneLight light;
    light.hasFog = true;
    light.fog.density = 3.0f;
    light.fog.skyFog = {0.2f, 0.4f, 0.6f};
    light.fogLayerCount = 2;
    light.fogLayers[0].fog = light.fog;
    light.fogLayers[0].fog.density = 5.0f;
    light.fogLayers[0].weight = 0.7f;
    light.fogLayers[1].fog = light.fog;
    light.fogLayers[1].fog.density = 2.0f;
    light.fogLayers[1].weight = 0.3f;
    const wow::WowFogRecords records = wow::MakeWowFogRecords(light, wow::kWowFarClip);
    REQUIRE(records.count == 2);
    CHECK(records.rec[0].reg[0].z == Approx(5.0f * 0.0005f));
    CHECK(records.rec[0].reg[12].w == 0.7f);
    CHECK(records.rec[1].reg[0].z == Approx(2.0f * 0.0005f));
    CHECK(records.rec[1].reg[12].w == 0.3f);
    CHECK(records.rec[1].reg[3].y == 0.4f);
    light.fogLayerCount = 0;
    const wow::WowFogRecords blended = wow::MakeWowFogRecords(light, wow::kWowFarClip);
    REQUIRE(blended.count == 1);
    CHECK(blended.rec[0].reg[0].z == Approx(3.0f * 0.0005f));
    CHECK(blended.rec[0].reg[12].w == 1.0f);
    // DayNight_BuildFogInfos floors the density at 0.5, before the underwater
    // record's doubling.
    light.fog.density = 0.2f;
    light.fogDensityScale = 2.0f;
    CHECK(wow::MakeWowFogRecords(light, wow::kWowFarClip).rec[0].reg[0].z == Approx(0.5f * 2.0f * 0.0005f));
    const wow::WowFogRecords none = wow::MakeWowFogRecords(wow::WowZoneLightWithoutData(), wow::kWowFarClip);
    REQUIRE(none.count == 1);
    CHECK(none.rec[0].reg[0].z == 0.0f);
}

namespace {

std::uint32_t Byte(float c) {
    return static_cast<std::uint32_t>(std::lround(c / 0.0039215689f));
}

// Whether any other area light, or any ZoneLight polygon, reaches @p p on @p map.
bool Crowded(const io::wow::LightTables& t, int map, const whiteout::Vector3f& p, std::uint32_t except) {
    for (const auto& r : t.Lights()) {
        const auto& c = r.gameCoords;
        if (r.id == except || r.continentId != map || r.falloffEnd < 3.0f ||
            c.x * c.x + c.y * c.y + c.z * c.z < 2.3841858e-7f)
            continue;
        const float dx = p.x - c.x, dy = p.y - c.y, dz = p.z - c.z;
        if (dx * dx + dy * dy + dz * dz < r.falloffEnd * r.falloffEnd)
            return true;
    }
    for (const auto& z : t.ZoneLights()) {
        if (z.mapId == map && z.id != except && wow::WowZoneLightWeight(z, p) > 0.0f)
            return true;
    }
    return false;
}

bool AreaReaches(const io::wow::LightTables& t, int map, const whiteout::Vector3f& p) {
    for (const auto& r : t.Lights()) {
        const auto& c = r.gameCoords;
        if (r.continentId != map || r.falloffEnd < 3.0f || c.x * c.x + c.y * c.y + c.z * c.z < 2.3841858e-7f)
            continue;
        const float dx = p.x - c.x, dy = p.y - c.y, dz = p.z - c.z;
        if (dx * dx + dy * dy + dz * dz < r.falloffEnd * r.falloffEnd)
            return true;
    }
    return false;
}

// The polygons of @p map that reach @p p, the first 5 in table order; none when
// one names a missing Light row, where the client's search stops unsorted.
std::vector<const io::wow::ZoneLightRow*> Reaching(const io::wow::LightTables& t, int map,
                                                   const whiteout::Vector3f& p) {
    std::vector<const io::wow::ZoneLightRow*> out;
    for (const auto& z : t.ZoneLights()) {
        if (z.mapId != map || !wow::WowZoneLightMargin(z, p))
            continue;
        if (!t.FindLight(z.lightId))
            return {};
        if (out.size() < 5)
            out.push_back(&z);
    }
    return out;
}

// The fog list walked here: a weight of 1 or more clears it, then each entry
// takes its weight times 1 − w of every later one, largest first, cut to 4.
struct FogList {
    std::vector<std::pair<float, float>> entries; // density, weight

    void Push(float density, float weight, float w) {
        if (w >= 1.0f)
            entries.clear();
        if (w > 0.0f)
            entries.push_back({density, weight});
    }

    void Check(const wow::WowZoneLight& got) const {
        std::vector<std::pair<float, float>> shares = entries;
        for (std::size_t i = 0; i < shares.size(); ++i)
            for (std::size_t j = i + 1; j < entries.size(); ++j)
                shares[i].second *= 1.0f - entries[j].second;
        std::stable_sort(shares.begin(), shares.end(),
                         [](const auto& a, const auto& b) { return a.second > b.second; });
        if (shares.size() > 4)
            shares.resize(4);
        REQUIRE(got.fogLayerCount == shares.size());
        for (std::size_t i = 0; i < shares.size(); ++i) {
            CHECK(got.fogLayers[i].weight == Approx(shares[i].second).margin(1e-6f));
            CHECK(got.fogLayers[i].fog.density == shares[i].first);
        }
    }
};

} // namespace

TEST_CASE("the real zone blends the global light, a polygon and an area light", "[wow][light][zone][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    io::wow::LightTables tables;
    REQUIRE(tables.Load(provider));
    REQUIRE_FALSE(tables.ZoneLights().empty());
    const float noon = 0.5f;

    // Map 0's origin, where Eastern Kingdoms' global light (Light 1) stands, lies
    // 50 yd and more inside ZoneLight 162, which names Light 13: its light wins.
    CHECK(tables.GlobalLightFor(0) == 1);
    const io::wow::ZoneLightRow* z162 = nullptr;
    for (const auto& z : tables.ZoneLights())
        z162 = z.id == 162 ? &z : z162;
    REQUIRE(z162 != nullptr);
    CHECK(z162->lightId == 13);
    CHECK(wow::WowZoneLightWeight(*z162, {0.0f, 0.0f, 0.0f}) == 1.0f);
    const auto origin = wow::EvaluateWowZoneLightAt(tables, 0, {0.0f, 0.0f, 0.0f}, {}, noon);
    const auto light13 = wow::EvaluateWowZoneLight(tables, 13, 0, noon);
    CHECK(Byte(origin.ambient.x) == Byte(light13.ambient.x));
    CHECK(Byte(origin.direct.z) == Byte(light13.direct.z));
    CHECK(origin.fog.density == light13.fog.density);
    // Taken whole, the polygon clears the fog list: its fog alone.
    REQUIRE(origin.fogLayerCount == 1);
    CHECK(origin.fogLayers[0].weight == 1.0f);
    CHECK(origin.fogLayers[0].fog.density == light13.fog.density);

    // An area light no other light reaches: its own colours at its position, and
    // halfway down its falloff the byte blend of the global light and it. One
    // whose fog differs from the global light's, so the fog's blend shows.
    const auto global = wow::EvaluateWowZoneLight(tables, tables.GlobalLightFor(0), 0, noon);
    const io::wow::LightRow* area = nullptr;
    for (const auto& r : tables.Lights()) {
        const auto& c = r.gameCoords;
        if (r.continentId == 0 && r.falloffEnd > r.falloffStart + 20.0f && r.falloffStart > 0.0f &&
            c.x * c.x + c.y * c.y + c.z * c.z > 1.0f && !Crowded(tables, 0, c, r.id) &&
            !Crowded(tables, 0, {c.x + (r.falloffStart + r.falloffEnd) * 0.5f, c.y, c.z}, r.id) &&
            !Crowded(tables, 0, {c.x + r.falloffStart + (r.falloffEnd - r.falloffStart) * 0.75f, c.y, c.z}, r.id)) {
            const auto candidate = wow::EvaluateWowZoneLight(tables, r.id, 0, noon);
            if (candidate.fog.density != global.fog.density || candidate.fog.mainEnd != global.fog.mainEnd) {
                area = &r;
                break;
            }
        }
    }
    REQUIRE(area != nullptr);
    INFO("area light " << area->id);
    const auto own = wow::EvaluateWowZoneLight(tables, area->id, 0, noon);
    const auto at = wow::EvaluateWowZoneLightAt(tables, 0, area->gameCoords, {}, noon);
    CHECK(Byte(at.ambient.x) == Byte(own.ambient.x));
    CHECK(Byte(at.ambient.y) == Byte(own.ambient.y));
    CHECK(Byte(at.direct.x) == Byte(own.direct.x));
    const float d = (area->falloffStart + area->falloffEnd) * 0.5f;
    const float w = wow::WowAreaLightWeight(d, area->falloffStart, area->falloffEnd);
    const auto half = wow::EvaluateWowZoneLightAt(
        tables, 0, {area->gameCoords.x + d, area->gameCoords.y, area->gameCoords.z}, {}, noon);
    CHECK(Byte(half.ambient.x) ==
          wow::WowBlendByte(static_cast<std::uint8_t>(Byte(global.ambient.x)), static_cast<std::uint8_t>(Byte(own.ambient.x)), w));
    CHECK(Byte(half.direct.y) ==
          wow::WowBlendByte(static_cast<std::uint8_t>(Byte(global.direct.y)), static_cast<std::uint8_t>(Byte(own.direct.y)), w));
    CHECK(half.fog.density == Approx(global.fog.density + (own.fog.density - global.fog.density) * w));
    CHECK(half.fog.mainEnd == Approx(global.fog.mainEnd + (own.fog.mainEnd - global.fog.mainEnd) * w));
    CHECK(half.fog.mix == Approx(global.fog.mix + (own.fog.mix - global.fog.mix) * w));
    // An unauthored EndFogColorDistance stays out of the blend; an authored one
    // over an unauthored one is taken whole.
    const float endColor =
        own.fog.endColorDistanceUnset      ? global.fog.endColorDistance
        : global.fog.endColorDistanceUnset ? own.fog.endColorDistance
                                           : global.fog.endColorDistance +
                                                 (own.fog.endColorDistance - global.fog.endColorDistance) * w;
    CHECK(half.fog.endColorDistance == Approx(endColor));
    CHECK(half.gameZ == area->gameCoords.z);
    // The fog list keeps both fogs, the global light's at 1 − w and the area
    // light's at w, each with the blended colours.
    REQUIRE(half.fogLayerCount == 2);
    CHECK(half.fogLayers[0].weight >= half.fogLayers[1].weight);
    float globalShare = -1.0f, areaShare = -1.0f;
    for (u32 i = 0; i < 2; ++i) {
        const auto& f = half.fogLayers[i];
        if (f.fog.density == global.fog.density && f.fog.mainEnd == global.fog.mainEnd)
            globalShare = f.weight;
        else if (f.fog.density == own.fog.density && f.fog.mainEnd == own.fog.mainEnd)
            areaShare = f.weight;
        CHECK(f.fog.skyFog.x == half.fog.skyFog.x);
        CHECK(f.fog.endFog.z == half.fog.endFog.z);
    }
    CHECK(globalShare == Approx(1.0f - w));
    CHECK(areaShare == Approx(w));
    // Three quarters of the way out the shares differ: the global light's fog
    // first at 1 − w, the area light's after it.
    const float d3 = area->falloffStart + (area->falloffEnd - area->falloffStart) * 0.75f;
    const float w3 = wow::WowAreaLightWeight(d3, area->falloffStart, area->falloffEnd);
    const auto far = wow::EvaluateWowZoneLightAt(
        tables, 0, {area->gameCoords.x + d3, area->gameCoords.y, area->gameCoords.z}, {}, noon);
    REQUIRE(far.fogLayerCount == 2);
    CHECK(far.fogLayers[0].weight == Approx(1.0f - w3));
    CHECK(far.fogLayers[0].fog.density == global.fog.density);
    CHECK(far.fogLayers[0].fog.mainEnd == global.fog.mainEnd);
    CHECK(far.fogLayers[1].weight == Approx(w3));
    CHECK(far.fogLayers[1].fog.density == own.fog.density);
    CHECK(far.fogLayers[1].fog.mainEnd == own.fog.mainEnd);

    // Deep inside a ZoneLight polygon nothing else reaches: its row's light.
    const io::wow::ZoneLightRow* poly = nullptr;
    whiteout::Vector3f inside = {0.0f, 0.0f, 0.0f};
    for (const auto& z : tables.ZoneLights()) {
        if (z.mapId != 0 || z.points.size() < 3 || !tables.FindLight(z.lightId))
            continue;
        whiteout::Vector2f c = {0.0f, 0.0f};
        for (const auto& q : z.points)
            c = {c.x + q.x, c.y + q.y};
        c = {c.x / static_cast<float>(z.points.size()), c.y / static_cast<float>(z.points.size())};
        const whiteout::Vector3f p = {c.x, c.y, z.zMin == 0.0f && z.zMax == 0.0f ? 0.0f : (z.zMin + z.zMax) * 0.5f};
        if (wow::WowZoneLightWeight(z, p) == 1.0f && !Crowded(tables, 0, p, z.id)) {
            poly = &z;
            inside = p;
            break;
        }
    }
    REQUIRE(poly != nullptr);
    INFO("zone light " << poly->id);
    const auto zoneRow = wow::EvaluateWowZoneLight(tables, poly->lightId, 0, noon);
    const auto inZone = wow::EvaluateWowZoneLightAt(tables, 0, inside, {}, noon);
    CHECK(Byte(inZone.ambient.z) == Byte(zoneRow.ambient.z));
    CHECK(Byte(inZone.direct.x) == Byte(zoneRow.direct.x));
    CHECK(Byte(inZone.horizon.y) == Byte(zoneRow.horizon.y));
}

TEST_CASE("an area light's fog mix lerps and its EndFogColorDistance counts only when authored",
          "[wow][light][zone][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    io::wow::LightTables tables;
    REQUIRE(tables.Load(provider));
    const float noon = 0.5f;
    // An area light no other light reaches, halfway down its falloff, on a map
    // whose global light has data, and whose fog differs from that light's as
    // @p wanted says.
    struct Found {
        int map = 0;
        const io::wow::LightRow* row = nullptr;
    };
    const auto isolated = [&](auto&& wanted) {
        for (const auto& r : tables.Lights()) {
            const auto& c = r.gameCoords;
            const int map = r.continentId;
            if (r.falloffEnd <= r.falloffStart + 20.0f || r.falloffStart <= 0.0f ||
                c.x * c.x + c.y * c.y + c.z * c.z <= 1.0f || Crowded(tables, map, c, r.id) ||
                Crowded(tables, map, {c.x + (r.falloffStart + r.falloffEnd) * 0.5f, c.y, c.z}, r.id))
                continue;
            const auto global = wow::EvaluateWowZoneLight(tables, tables.GlobalLightFor(map), 0, noon);
            const auto own = wow::EvaluateWowZoneLight(tables, r.id, 0, noon);
            if (global.hasFog && own.hasFog && wanted(global.fog, own.fog))
                return Found{map, &r};
        }
        return Found{};
    };
    const auto halfway = [&](const Found& f) {
        const float d = (f.row->falloffStart + f.row->falloffEnd) * 0.5f;
        const auto& c = f.row->gameCoords;
        return wow::EvaluateWowZoneLightAt(tables, f.map, {c.x + d, c.y, c.z}, {}, noon);
    };
    const auto weight = [](const Found& f) {
        return wow::WowAreaLightWeight((f.row->falloffStart + f.row->falloffEnd) * 0.5f, f.row->falloffStart,
                                       f.row->falloffEnd);
    };

    const Found mixed = isolated([](const wow::WowZoneFog& g, const wow::WowZoneFog& o) { return g.mix != o.mix; });
    REQUIRE(mixed.row != nullptr);
    {
        INFO("area light " << mixed.row->id << " on map " << mixed.map);
        const auto g = wow::EvaluateWowZoneLight(tables, tables.GlobalLightFor(mixed.map), 0, noon).fog;
        const auto o = wow::EvaluateWowZoneLight(tables, mixed.row->id, 0, noon).fog;
        CHECK(halfway(mixed).fog.mix == Approx(g.mix + (o.mix - g.mix) * weight(mixed)));
    }

    // An authored distance over a global light without one is taken whole.
    const Found authored = isolated([](const wow::WowZoneFog& g, const wow::WowZoneFog& o) {
        return g.endColorDistanceUnset && !o.endColorDistanceUnset && o.endColorDistance != g.endColorDistance;
    });
    REQUIRE(authored.row != nullptr);
    {
        INFO("area light " << authored.row->id << " on map " << authored.map);
        const auto o = wow::EvaluateWowZoneLight(tables, authored.row->id, 0, noon).fog;
        CHECK(halfway(authored).fog.endColorDistance == o.endColorDistance);
    }
}

namespace {

std::uint32_t Rgb(const whiteout::Vector3f& c) {
    return Byte(c.x) << 16 | Byte(c.y) << 8 | Byte(c.z);
}

} // namespace

TEST_CASE("the storm, the ghost and the water pick their LightParams slots", "[wow][light][zone][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    io::wow::LightTables tables;
    REQUIRE(tables.Load(provider));
    const float noon = 0.5f;
    // Map 0's origin takes Light 13 whole through ZoneLight 162, so each case is
    // Light 13's slots.
    const whiteout::Vector3f origin = {0.0f, 0.0f, 0.0f};
    const auto slot = [&](u32 s) { return wow::EvaluateWowZoneLight(tables, 13, s, noon); };
    const auto clear = slot(0);
    const auto storm = slot(2);
    const auto ghost = slot(4);
    const auto water = slot(1);
    const auto waterStorm = slot(3);
    REQUIRE((clear.hasFog && storm.hasFog && ghost.hasFog && water.hasFog && waterStorm.hasFog));
    const auto blend = [](const whiteout::Vector3f& a, const whiteout::Vector3f& b, float w) {
        return std::uint32_t{wow::WowWeatherBlendByte(static_cast<std::uint8_t>(Byte(a.x)),
                                                      static_cast<std::uint8_t>(Byte(b.x)), w)}
                   << 16 |
               std::uint32_t{wow::WowWeatherBlendByte(static_cast<std::uint8_t>(Byte(a.y)),
                                                      static_cast<std::uint8_t>(Byte(b.y)), w)}
                   << 8 |
               std::uint32_t{wow::WowWeatherBlendByte(static_cast<std::uint8_t>(Byte(a.z)),
                                                      static_cast<std::uint8_t>(Byte(b.z)), w)};
    };

    // A storm of intensity 0.125 weighs 0.5: the fixed-point bytes, the fog's
    // floats lerped.
    wow::WowZoneConditions half;
    half.weather = 0;
    for (const float w : {0.25f, 0.5f, 0.75f}) {
        INFO("storm " << w);
        half.weatherIntensity = w * 0.25f;
        const auto stormy = wow::EvaluateWowZoneLightAt(tables, 0, origin, half, noon);
        CHECK(Rgb(stormy.ambient) == blend(clear.ambient, storm.ambient, w));
        CHECK(Rgb(stormy.direct) == blend(clear.direct, storm.direct, w));
        CHECK(stormy.fog.density == Approx(clear.fog.density + (storm.fog.density - clear.fog.density) * w));
    }
    // At an area light that stands alone (no polygon, no other light) and whose
    // storm slot has another sun fog strength, the weather lerps it; the
    // in-scatter's weight stays the base's.
    bool strengthShown = false;
    for (const auto& r : tables.Lights()) {
        if (strengthShown)
            break;
        const auto& c = r.gameCoords;
        if (r.falloffEnd < 3.0f || r.falloffStart <= 0.0f || c.x * c.x + c.y * c.y + c.z * c.z < 2.3841858e-7f)
            continue;
        const auto calmSky = wow::EvaluateWowZoneLight(tables, r.id, 0, noon);
        const auto stormSky = wow::EvaluateWowZoneLight(tables, r.id, 2, noon);
        if (!calmSky.hasFog || !stormSky.hasFog || calmSky.fog.sunFogStrength == stormSky.fog.sunFogStrength)
            continue;
        bool alone = true;
        for (const auto& z : tables.ZoneLights())
            alone = alone && !(z.mapId == r.continentId && wow::WowZoneLightWeight(z, c) > 0.0f);
        for (const auto& o : tables.Lights()) {
            const auto& oc = o.gameCoords;
            const float dx = c.x - oc.x, dy = c.y - oc.y, dz = c.z - oc.z;
            alone = alone && (&o == &r || o.continentId != r.continentId ||
                              dx * dx + dy * dy + dz * dz >= o.falloffEnd * o.falloffEnd ||
                              oc.x * oc.x + oc.y * oc.y + oc.z * oc.z < 2.3841858e-7f);
        }
        if (!alone)
            continue;
        half.weatherIntensity = 0.125f;
        const auto got = wow::EvaluateWowZoneLightAt(tables, r.continentId, c, half, noon);
        if (!got.hasFog)
            continue;
        INFO("at area light " << r.id << " on map " << r.continentId);
        CHECK(got.fog.sunFogStrength ==
              Approx((calmSky.fog.sunFogStrength + stormSky.fog.sunFogStrength) * 0.5f));
        CHECK(got.fog.sunFogWeight == Approx(calmSky.fog.sunFogWeight));
        strengthShown = true;
    }
    CHECK(strengthShown);
    // From 0.25 the storm is whole.
    half.weatherIntensity = 0.3f;
    CHECK(Rgb(wow::EvaluateWowZoneLightAt(tables, 0, origin, half, noon).ambient) == Rgb(storm.ambient));
    // Weather with no storm light blends slot 0 toward itself.
    wow::WowZoneConditions calm;
    calm.weather = 1;
    calm.weatherIntensity = 0.5f;
    CHECK(Rgb(wow::EvaluateWowZoneLightAt(tables, 0, origin, calm, noon).ambient) == Rgb(clear.ambient));

    // A ghost: slot 4, and no storm even under one.
    wow::WowZoneConditions dead;
    dead.ghost = true;
    dead.weather = 0;
    dead.weatherIntensity = 1.0f;
    const auto deadLight = wow::EvaluateWowZoneLightAt(tables, 0, origin, dead, noon);
    CHECK(Rgb(deadLight.ambient) == Rgb(ghost.ambient));
    CHECK(Rgb(deadLight.direct) == Rgb(ghost.direct));

    // Under water: slot 1, the ambient and the direct darkened by depth through
    // LiquidType 2 while horizon keeps the undarkened light, and one fog record
    // at twice the density; the sun stays the one above.
    const io::wow::LiquidTypeRow* liquid = tables.FindLiquidType(2);
    REQUIRE(liquid != nullptr);
    CHECK(liquid->maxDarkenDepth == 30.0f);
    CHECK(liquid->fogDarken == 0.5f);
    CHECK(liquid->ambientDarken == 0.5f);
    CHECK(liquid->directDarken == 0.25f);
    CHECK(liquid->lightParamsId == 0);
    const io::wow::LightParamsRow* params = tables.FindParams(tables.FindLight(13)->paramsId[1]);
    REQUIRE(params != nullptr);
    wow::WowZoneConditions wet;
    wet.underwater = true;
    wet.liquidType = 2;
    wet.liquidDepth = 12.0f;
    const auto under = wow::EvaluateWowZoneLightAt(tables, 0, origin, wet, noon);
    const auto dark = wow::WowUnderwaterDarkeningFor(liquid, (params->flags & 0x1) ? 1.0f : 0.0f, 12.0f);
    CHECK(dark.ambient < 1.0f);
    CHECK(Rgb(under.ambient) == wow::WowDarkenColor(Rgb(water.ambient), dark.ambient));
    CHECK(Rgb(under.direct) == wow::WowDarkenColor(Rgb(water.direct), dark.direct));
    CHECK(Rgb(under.horizon) == Rgb(water.horizon));
    CHECK(under.fog.density == water.fog.density);
    CHECK(under.fogLayerCount == 0);
    CHECK_FALSE(tables.KeepsUnderwaterFogDensity(0));
    const wow::WowFogRecords records = wow::MakeWowFogRecords(under, wow::kWowFarClip);
    REQUIRE(records.count == 1);
    CHECK(records.rec[0].reg[0].z == Approx(std::max(water.fog.density, 0.5f) * 2.0f * 0.0005f));
    const auto above = wow::EvaluateWowZoneLightAt(tables, 0, origin, {}, noon);
    CHECK(under.sunDirection.z == above.sunDirection.z);
    // A storm under water blends toward slot 3; the outside slot it crossfades
    // to has no weight once the weather has settled.
    wet.weather = 0;
    wet.weatherIntensity = 0.125f;
    wet.liquidDepth = 0.0f;
    const auto wetStorm = wow::EvaluateWowZoneLightAt(tables, 0, origin, wet, noon);
    CHECK(Rgb(wetStorm.horizon) == blend(water.horizon, waterStorm.horizon, 0.5f));
    CHECK(Rgb(wetStorm.ambient) == wow::WowDarkenColor(blend(water.ambient, waterStorm.ambient, 0.5f), 1.0f));
    CHECK(Rgb(wetStorm.direct) == wow::WowDarkenColor(blend(water.direct, waterStorm.direct, 0.5f), 1.0f));
    CHECK(wetStorm.fog.density ==
          Approx(water.fog.density + (waterStorm.fog.density - water.fog.density) * 0.5f));

    // Under a storm, a light whose storm slot has no data drops out whole: on
    // an area light alone, the global light's storm is all that is left.
    const io::wow::LightRow* bare = nullptr;
    for (const auto& r : tables.Lights()) {
        const auto& c = r.gameCoords;
        const int map = r.continentId;
        if (r.falloffStart <= 0.0f || c.x * c.x + c.y * c.y + c.z * c.z <= 1.0f ||
            !tables.Keys(r.paramsId[2]).empty() || tables.Keys(r.paramsId[0]).empty() || Crowded(tables, map, c, r.id))
            continue;
        const u32 g = tables.GlobalLightFor(map);
        if (wow::EvaluateWowZoneLight(tables, g, 2, noon).hasFog &&
            Rgb(wow::EvaluateWowZoneLight(tables, r.id, 0, noon).ambient) !=
                Rgb(wow::EvaluateWowZoneLight(tables, g, 0, noon).ambient)) {
            bare = &r;
            break;
        }
    }
    REQUIRE(bare != nullptr);
    {
        INFO("light " << bare->id << " on map " << bare->continentId);
        const int map = bare->continentId;
        const auto global0 = wow::EvaluateWowZoneLight(tables, tables.GlobalLightFor(map), 0, noon);
        const auto global2 = wow::EvaluateWowZoneLight(tables, tables.GlobalLightFor(map), 2, noon);
        const auto calmThere = wow::EvaluateWowZoneLightAt(tables, map, bare->gameCoords, {}, noon);
        CHECK(Rgb(calmThere.ambient) == Rgb(wow::EvaluateWowZoneLight(tables, bare->id, 0, noon).ambient));
        wow::WowZoneConditions squall;
        squall.weather = 0;
        squall.weatherIntensity = 0.125f;
        const auto stormThere = wow::EvaluateWowZoneLightAt(tables, map, bare->gameCoords, squall, noon);
        CHECK(Rgb(stormThere.ambient) == blend(global0.ambient, global2.ambient, 0.5f));
    }

    // Standing on an area light whose underwater params set Flags 0x1, the
    // water keeps its light at any depth.
    const io::wow::LightRow* keeper = nullptr;
    for (const auto& r : tables.Lights()) {
        const auto& c = r.gameCoords;
        const io::wow::LightParamsRow* p = tables.FindParams(r.paramsId[1]);
        if (r.falloffEnd >= 3.0f && c.x * c.x + c.y * c.y + c.z * c.z > 1.0f && p && (p->flags & 0x1) &&
            !tables.Keys(r.paramsId[1]).empty() &&
            wow::EvaluateWowZoneLight(tables, tables.GlobalLightFor(r.continentId), 1, noon).hasFog) {
            keeper = &r;
            break;
        }
    }
    REQUIRE(keeper != nullptr);
    {
        INFO("light " << keeper->id);
        wow::WowZoneConditions deep;
        deep.underwater = true;
        deep.liquidType = 2;
        deep.liquidDepth = 25.0f;
        const auto kept = wow::EvaluateWowZoneLightAt(tables, keeper->continentId, keeper->gameCoords, deep, noon);
        const auto own = wow::EvaluateWowZoneLight(tables, keeper->id, 1, noon);
        CHECK(Rgb(kept.ambient) == wow::WowDarkenColor(Rgb(own.ambient), 1.0f));
    }

    // A liquid with a light of its own: that LightParams row's colours.
    const io::wow::LiquidTypeRow* magma = tables.FindLiquidType(3);
    REQUIRE(magma != nullptr);
    REQUIRE(magma->lightParamsId != 0);
    wow::WowZoneConditions lava;
    lava.underwater = true;
    lava.liquidType = 3;
    const auto own = wow::EvaluateWowZoneColors(tables.Keys(magma->lightParamsId), wow::WowQuantizeTimeOfDay(noon));
    const auto inLava = wow::EvaluateWowZoneLightAt(tables, 0, origin, lava, noon);
    CHECK(Rgb(inLava.ambient) == wow::WowDarkenColor(own.ambient, 1.0f));
    CHECK(Rgb(inLava.direct) == wow::WowDarkenColor(own.direct, 1.0f));
}

TEST_CASE("the area sets the character multiplier, and the zone's chases step with the clock",
          "[wow][light][zone][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    io::wow::LightTables tables;
    REQUIRE(tables.Load(provider));
    const float noon = 0.5f;

    // Elwynn Forest (12) has no parent: 1 + 2·0.15. Area 13 takes its parent's
    // (10, 0.3) over its own 0.15; area 11468 keeps its own 0.7 by Flags 0x2000.
    REQUIRE(tables.FindArea(13) != nullptr);
    CHECK(tables.FindArea(13)->flags == 0x40004040u);
    CHECK(tables.FindArea(13)->parentAreaId == 10);
    REQUIRE(tables.FindArea(11468) != nullptr);
    CHECK((tables.FindArea(11468)->flags & 0x2000u) != 0);
    CHECK(*wow::WowCharacterAmbientTarget(tables, 12) == Approx(1.3f));
    CHECK(*wow::WowCharacterAmbientTarget(tables, 13) == Approx(1.6f));
    CHECK(*wow::WowCharacterAmbientTarget(tables, 11468) == Approx(2.4f));
    CHECK_FALSE(wow::WowCharacterAmbientTarget(tables, 0).has_value());
    CHECK_FALSE(wow::WowCharacterAmbientTarget(tables, 0xFFFFFFu).has_value());

    // Without a state the light is the target; with one, the multiplier
    // chases it by the frame's dt, and a missing area leaves it where it is.
    const whiteout::Vector3f origin = {0.0f, 0.0f, 0.0f};
    wow::WowZoneConditions elwynn;
    elwynn.areaId = 12;
    CHECK(wow::EvaluateWowZoneLightAt(tables, 0, origin, elwynn, noon).characterAmbient == Approx(1.3f));
    wow::WowZoneState state;
    const float dt = 0.1f;
    CHECK(wow::EvaluateWowZoneLightAt(tables, 0, origin, elwynn, noon, &state, dt).characterAmbient ==
          Approx(1.03f));
    CHECK(state.characterAmbient == Approx(1.03f));
    wow::WowZoneConditions nowhere;
    wow::EvaluateWowZoneLightAt(tables, 0, origin, nowhere, noon, &state, dt);
    CHECK(state.characterAmbient == Approx(1.03f));

    // Under water the darkening's spring steps from where it stands toward its
    // target, and the light darkens by where it has reached.
    wow::WowZoneConditions wet;
    wet.underwater = true;
    wet.liquidType = 2;
    wet.liquidDepth = 12.0f;
    const auto target = wow::EvaluateWowZoneLightAt(tables, 0, origin, wet, noon);
    const auto water = wow::EvaluateWowZoneLight(tables, 13, 1, noon);
    whiteout::Vector4f expected = state.darkening;
    whiteout::Vector4f velocity = state.darkeningVelocity;
    wow::WowSpringStep(expected, velocity,
                       wow::WowUnderwaterDarkeningTarget(tables.FindLiquidType(2), 0.0f, 12.0f), 1.0f, dt, 0.0f);
    const auto stepped = wow::EvaluateWowZoneLightAt(tables, 0, origin, wet, noon, &state, dt);
    CHECK(state.darkening.x == expected.x);
    CHECK(state.darkening.z == expected.z);
    CHECK(Rgb(stepped.ambient) ==
          wow::WowDarkenColor(Rgb(water.ambient), wow::WowUnderwaterDarkeningOf(expected).ambient));
    CHECK(Rgb(stepped.ambient) != Rgb(target.ambient));
    // Out of the water it chases 0 again: past its momentum, back below where
    // it left.
    const whiteout::Vector4f before = state.darkening;
    wow::EvaluateWowZoneLightAt(tables, 0, origin, nowhere, noon, &state, dt);
    CHECK(state.darkening.x > before.x);
    for (int n = 0; n < 100; ++n)
        wow::EvaluateWowZoneLightAt(tables, 0, origin, nowhere, noon, &state, dt);
    CHECK(state.darkening.x < before.x);
}

TEST_CASE("a model a creature display names is a unit", "[wow][light][zone][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    wow::WowReplaceableTextures replaceables;
    replaceables.SetContentProvider(&provider);
    // Not until the tables are read, which a load never forces.
    CHECK_FALSE(replaceables.IsCreatureModel(whiteout::flakes::ContentRef::FromFileId(123288)));
    REQUIRE(replaceables.Prewarm());
    CHECK(replaceables.IsCreatureModel(whiteout::flakes::ContentRef::FromFileId(123288))); // creature/cow
    CHECK(replaceables.IsCreatureModel(whiteout::flakes::ContentRef::FromFileId(122877))); // creature/airelemental
    CHECK_FALSE(replaceables.IsCreatureModel(whiteout::flakes::ContentRef::FromFileId(1375580))); // light data
}

TEST_CASE("overlapping area lights blend far to near over the global light", "[wow][light][zone][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    io::wow::LightTables tables;
    REQUIRE(tables.Load(provider));
    const float noon = 0.5f;
    // A point on map 0 two or more area lights reach and no polygon does: an
    // area light's own position, when another reaches it with a weight between
    // 0 and 1 (so the order shows).
    struct Reach {
        const io::wow::LightRow* row;
        float d2;
    };
    std::vector<Reach> reach;
    whiteout::Vector3f p = {0.0f, 0.0f, 0.0f};
    const auto reaching = [&](const whiteout::Vector3f& q) {
        std::vector<Reach> out;
        for (const auto& r : tables.Lights()) {
            const auto& c = r.gameCoords;
            if (r.continentId != 0 || r.falloffEnd < 3.0f || c.x * c.x + c.y * c.y + c.z * c.z < 2.3841858e-7f ||
                !tables.FindParams(r.paramsId[0]))
                continue;
            const float dx = q.x - c.x, dy = q.y - c.y, dz = q.z - c.z;
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < r.falloffEnd * r.falloffEnd)
                out.push_back({&r, d2});
        }
        return out;
    };
    for (const auto& r : tables.Lights()) {
        if (r.continentId != 0 || r.falloffEnd < 3.0f)
            continue;
        bool inZone = false;
        for (const auto& z : tables.ZoneLights())
            inZone = inZone || (z.mapId == 0 && wow::WowZoneLightWeight(z, r.gameCoords) > 0.0f);
        if (inZone)
            continue;
        auto found = reaching(r.gameCoords);
        // A partial light whose colour differs from a nearer one's, or the
        // order could not show.
        bool partial = false;
        for (const Reach& x : found) {
            const float w = wow::WowAreaLightWeight(std::sqrt(x.d2), x.row->falloffStart, x.row->falloffEnd);
            if (w <= 0.05f || w >= 0.95f)
                continue;
            const auto a = wow::EvaluateWowZoneLight(tables, x.row->id, 0, noon);
            for (const Reach& y : found) {
                const auto b = wow::EvaluateWowZoneLight(tables, y.row->id, 0, noon);
                partial = partial || (y.d2 < x.d2 && Byte(a.ambient.x) != Byte(b.ambient.x));
            }
        }
        if (found.size() >= 2 && partial) {
            reach = found;
            p = r.gameCoords;
            break;
        }
    }
    REQUIRE(reach.size() >= 2);
    // The expected bytes, walked here: the global light, then far to near.
    std::stable_sort(reach.begin(), reach.end(), [](const Reach& a, const Reach& b) { return a.d2 > b.d2; });
    const auto global = wow::EvaluateWowZoneLight(tables, tables.GlobalLightFor(0), 0, noon);
    std::uint8_t ambientR = static_cast<std::uint8_t>(Byte(global.ambient.x));
    std::uint8_t directB = static_cast<std::uint8_t>(Byte(global.direct.z));
    FogList fogs;
    fogs.Push(global.fog.density, 1.0f, 1.0f);
    for (const Reach& x : reach) {
        const auto own = wow::EvaluateWowZoneLight(tables, x.row->id, 0, noon);
        const float w = wow::WowAreaLightWeight(std::sqrt(x.d2), x.row->falloffStart, x.row->falloffEnd);
        ambientR = wow::WowBlendByte(ambientR, static_cast<std::uint8_t>(Byte(own.ambient.x)), w);
        directB = wow::WowBlendByte(directB, static_cast<std::uint8_t>(Byte(own.direct.z)), w);
        fogs.Push(own.fog.density, w, w);
    }
    const auto got = wow::EvaluateWowZoneLightAt(tables, 0, p, {}, noon);
    INFO("at area light position with " << reach.size() << " lights reaching");
    CHECK(Byte(got.ambient.x) == ambientR);
    CHECK(Byte(got.direct.z) == directB);
    fogs.Check(got);
}

TEST_CASE("ZoneLight polygons blend by Flags and id, one by one or in runs of equal Flags",
          "[wow][light][zone][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    io::wow::LightTables tables;
    REQUIRE(tables.Load(provider));
    const float noon = 0.5f;
    // Eastern Kingdoms blends its polygons one by one; some newer maps group them.
    CHECK_FALSE(tables.GroupsZoneLights(0));
    CHECK(tables.GroupsZoneLights(2512));

    // A polygon corner, halfway up its band, that two or more polygons with
    // data and unlike colours reach and no area light does; for the grouped
    // map, two of one Flags. Preferably one whose table order is not the blend
    // order, or whose run's total is far from 1, so each rule shows.
    const auto find = [&](bool grouped, bool strict, int& map, whiteout::Vector3f& at) {
        for (const auto& z : tables.ZoneLights()) {
            if (tables.GroupsZoneLights(z.mapId) != grouped ||
                !wow::EvaluateWowZoneLight(tables, tables.GlobalLightFor(z.mapId), 0, noon).hasFog)
                continue;
            for (const auto& v : z.points) {
                const whiteout::Vector3f p = {v.x, v.y, (z.zMin + z.zMax) * 0.5f};
                const auto reach = Reaching(tables, z.mapId, p);
                if (reach.size() < 2 || AreaReaches(tables, z.mapId, p))
                    continue;
                bool data = true, unlike = false, pair = false, swapped = false, spread = false;
                const auto first = wow::EvaluateWowZoneLight(tables, reach[0]->lightId, 0, noon);
                for (std::size_t i = 0; i < reach.size(); ++i) {
                    const auto own = wow::EvaluateWowZoneLight(tables, reach[i]->lightId, 0, noon);
                    data = data && own.hasFog;
                    unlike = unlike || Byte(own.ambient.x) != Byte(first.ambient.x);
                    for (std::size_t k = 0; k < i; ++k) {
                        pair = pair || reach[k]->flags == reach[i]->flags;
                        swapped = swapped || reach[i]->flags < reach[k]->flags ||
                                  (reach[i]->flags == reach[k]->flags && reach[i]->id < reach[k]->id);
                    }
                }
                for (const auto* a : reach) {
                    float total = 0.0f;
                    int count = 0;
                    for (const auto* b : reach) {
                        if (b->flags == a->flags) {
                            total += wow::WowZoneLightWeight(*b, p);
                            ++count;
                        }
                    }
                    spread = spread || (count >= 2 && std::fabs(total - 1.0f) > 0.25f);
                }
                if (data && unlike && (!grouped || pair) && (!strict || (grouped ? spread : swapped))) {
                    map = z.mapId;
                    at = p;
                    return true;
                }
            }
        }
        return false;
    };

    for (const bool grouped : {false, true}) {
        int map = 0;
        whiteout::Vector3f p = {0.0f, 0.0f, 0.0f};
        REQUIRE((find(grouped, true, map, p) || find(grouped, false, map, p)));
        auto reach = Reaching(tables, map, p);
        INFO((grouped ? "grouped" : "one by one") << " on map " << map << " at " << p.x << ", " << p.y << ", "
                                                  << p.z << " with " << reach.size() << " polygons");
        std::stable_sort(reach.begin(), reach.end(), [](const auto* a, const auto* b) {
            return a->flags != b->flags ? a->flags < b->flags : a->id < b->id;
        });
        const auto global = wow::EvaluateWowZoneLight(tables, tables.GlobalLightFor(map), 0, noon);
        std::uint8_t ambientR = static_cast<std::uint8_t>(Byte(global.ambient.x));
        std::uint8_t directB = static_cast<std::uint8_t>(Byte(global.direct.z));
        FogList fogs;
        fogs.Push(global.fog.density, 1.0f, 1.0f);
        for (std::size_t first = 0; first < reach.size();) {
            std::size_t end = first + 1;
            while (grouped && end < reach.size() && reach[end]->flags == reach[first]->flags)
                ++end;
            float total = 0.0f;
            for (std::size_t k = first; k < end; ++k)
                total += wow::WowZoneLightWeight(*reach[k], p);
            // One by one: each at its weight. Grouped: from black by its share of
            // the run, then the run by its total; the fog list takes the run's
            // last polygon's own fog at its share.
            std::uint8_t runR = 0, runB = 0;
            float lastDensity = 0.0f, lastShare = 1.0f;
            for (std::size_t k = first; k < end; ++k) {
                const auto own = wow::EvaluateWowZoneLight(tables, reach[k]->lightId, 0, noon);
                const float w = wow::WowZoneLightWeight(*reach[k], p);
                const float share = grouped ? w / total : w;
                runR = grouped ? wow::WowBlendByte(runR, static_cast<std::uint8_t>(Byte(own.ambient.x)), share)
                               : static_cast<std::uint8_t>(Byte(own.ambient.x));
                runB = grouped ? wow::WowBlendByte(runB, static_cast<std::uint8_t>(Byte(own.direct.z)), share)
                               : static_cast<std::uint8_t>(Byte(own.direct.z));
                lastDensity = own.fog.density;
                lastShare = share;
            }
            const float w = grouped ? std::min(total, 1.0f) : total;
            ambientR = wow::WowBlendByte(ambientR, runR, w);
            directB = wow::WowBlendByte(directB, runB, w);
            fogs.Push(lastDensity, lastShare, w);
            first = end;
        }
        const auto got = wow::EvaluateWowZoneLightAt(tables, map, p, {}, noon);
        CHECK(Byte(got.ambient.x) == ambientR);
        CHECK(Byte(got.direct.z) == directB);
        fogs.Check(got);
    }
}

namespace {

// Textures that load when told to, counting what was asked for and let go.
class FakeCloudTextures final : public wow::WowCloudTextures {
public:
    wow::WowCloudTexture Acquire(u32 fileId) override {
        acquired.push_back(fileId);
        const u32 handle = static_cast<u32>(acquired.size());
        return {handle, std::shared_ptr<const void>(released.get(), [list = released, handle](const void*) {
                    list->push_back(handle);
                })};
    }
    bool Loaded(u32) const override {
        return loaded;
    }
    std::vector<u32> acquired;
    std::shared_ptr<std::vector<u32>> released = std::make_shared<std::vector<u32>>();
    bool loaded = true;
};

wow::WowWorldShadow Shadow(u32 key, float intensity, float scale = 500.0f, whiteout::Vector2f speed = {1.0f, 2.0f},
                           u32 fileId = 99) {
    wow::WowWorldShadow s;
    s.key = key;
    s.textureFileId = fileId;
    s.intensity = intensity;
    s.scale = scale;
    s.speed = speed;
    return s;
}

std::array<wow::WowWorldShadow, wow::kWowWorldShadows> Entries(std::initializer_list<wow::WowWorldShadow> list) {
    std::array<wow::WowWorldShadow, wow::kWowWorldShadows> out{};
    std::copy(list.begin(), list.end(), out.begin());
    return out;
}

} // namespace

TEST_CASE("a light's cloud layer walks its keys in file order", "[wow][light][clouds][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    io::wow::LightTables tables;
    REQUIRE(tables.Load(provider));

    // WorldShadow 53: speed (−2, −1), the egg icon, 1000 yd, 0.9.
    const io::wow::WorldShadowRow* row = tables.FindWorldShadow(53);
    REQUIRE(row != nullptr);
    CHECK(row->speed.x == -2.0f);
    CHECK(row->speed.y == -1.0f);
    CHECK(row->textureFileId == 132832u);
    CHECK(row->scale == 1000);
    CHECK(row->intensity == Approx(0.9f));
    // LightParams 5764's keys, in file order, at their LightData rows' times.
    const auto keys = tables.WorldShadowKeys(5764);
    REQUIRE(keys.size() == 5);
    CHECK(keys[0].worldShadowId == 53u);
    CHECK(keys[0].time == 630);
    CHECK(keys[1].time == 1090);
    CHECK(keys[4].worldShadowId == 57u);
    CHECK(keys[4].time == 2560);

    // On a key its own row, keyed by the params id.
    const auto noon = wow::EvaluateWowWorldShadow(tables, 5764, 0.5f);
    CHECK(noon.key == 5764u);
    CHECK(noon.textureFileId == 132832u);
    CHECK(noon.intensity == Approx(0.5f));
    CHECK(noon.scale == Approx(1000.0f));
    CHECK(noon.speed.x == 0.0f);
    // Halfway from 1090 (WorldShadow 54) to 1440 (55).
    const auto mid = wow::EvaluateWowWorldShadow(tables, 5764, 1265.5f / 2880.0f);
    CHECK(mid.intensity == Approx((0.67284f + 0.5f) * 0.5f));
    CHECK(mid.speed.x == Approx(-0.864197f * 0.5f).margin(1e-5f));
    CHECK(mid.speed.y == Approx(-0.432099f * 0.5f).margin(1e-5f));
    // After the last key and before the first: from 2560 (57) across midnight to 630 (53).
    const float lateF = 140.0f / 950.0f;
    const auto late = wow::EvaluateWowWorldShadow(tables, 5764, 2700.5f / 2880.0f);
    CHECK(late.intensity == Approx(0.622628f + (0.9f - 0.622628f) * lateF));
    CHECK(late.speed.y == Approx(1.08029f + (-1.0f - 1.08029f) * lateF));
    const auto early = wow::EvaluateWowWorldShadow(tables, 5764, 300.5f / 2880.0f);
    CHECK(early.intensity == Approx(0.622628f + (0.9f - 0.622628f) * (620.0f / 950.0f)));
    // 6680's keys run 1440, 1080, 0, 1980, …: at noon the first pair around it
    // in file order is 0 → 1980 (WorldShadow 512 → 525), not the noon key.
    const auto unsorted = wow::EvaluateWowWorldShadow(tables, 6680, 0.5f);
    CHECK(unsorted.intensity == Approx(1440.0f / 1980.0f));
    CHECK(unsorted.speed.x == Approx(1.0f + 1440.0f / 1980.0f));
    CHECK(unsorted.scale == Approx(400.0f));
    // The scale lerps too: 6521 from 840 (WorldShadow 755, 400 yd) to 1080 (756, 800 yd).
    const auto widening = wow::EvaluateWowWorldShadow(tables, 6521, 960.5f / 2880.0f);
    CHECK(widening.scale == Approx(600.0f));
    CHECK(widening.intensity == Approx(0.75f));
    // One key holds all day; a params id without keys has no layer.
    const auto single = wow::EvaluateWowWorldShadow(tables, 6273, 0.1f);
    CHECK(single.key == 6273u);
    CHECK(single.textureFileId == 4993332u);
    CHECK(single.intensity == Approx(2.0f));
    CHECK(single.scale == Approx(500.0f));
    CHECK(wow::EvaluateWowWorldShadow(tables, 6046, 0.5f).key == 0u);
}

TEST_CASE("cloud layers join a light by key, only their intensity weighted", "[wow][light][clouds]") {
    std::array<wow::WowWorldShadow, wow::kWowWorldShadows> acc{};
    wow::WowBlendWorldShadow(acc, Shadow(7, 2.0f, 500.0f, {1.0f, 2.0f}, 99), 0.25f);
    CHECK(acc[0].key == 7u);
    CHECK(acc[0].intensity == Approx(0.5f));
    CHECK(acc[0].scale == 500.0f);
    CHECK(acc[0].speed.y == 2.0f);
    CHECK(acc[0].textureFileId == 99u);
    // Its key again adds into its slot; the look stays the first's.
    wow::WowBlendWorldShadow(acc, Shadow(7, 1.0f, 900.0f, {3.0f, 4.0f}, 98), 0.5f);
    CHECK(acc[0].intensity == Approx(1.0f));
    CHECK(acc[0].scale == 500.0f);
    CHECK(acc[0].speed.x == 1.0f);
    CHECK(acc[0].textureFileId == 99u);
    CHECK(acc[1].key == 0u);
    // An empty entry adds nothing; new keys take the next empty slots, even at
    // weight 0, and a ninth is dropped.
    wow::WowBlendWorldShadow(acc, {}, 1.0f);
    CHECK(acc[1].key == 0u);
    wow::WowBlendWorldShadow(acc, Shadow(8, 1.0f), 0.0f);
    CHECK(acc[1].key == 8u);
    CHECK(acc[1].intensity == 0.0f);
    for (u32 k = 9; k < 16; ++k)
        wow::WowBlendWorldShadow(acc, Shadow(k, 1.0f), 1.0f);
    CHECK(acc[7].key == 14u);
    for (const auto& s : acc)
        CHECK(s.key != 15u);
}

TEST_CASE("the cloud layers are made, kept, faded and dropped as 12.1's are", "[wow][light][clouds]") {
    wow::WowZoneState state;
    FakeCloudTextures tex;
    const float dt = 0.1f;
    const auto entries = Entries({Shadow(7, 2.0f, 500.0f, {1.0f, 2.0f}, 99), {}, Shadow(9, 1.0f)});
    wow::WowStepCloudLayers(state, entries, {10.0f, 20.0f}, dt, &tex);
    // Read up to the first empty slot: one layer, its texture asked for once.
    REQUIRE(state.clouds.size() == 1);
    CHECK(tex.acquired == std::vector<u32>{99});
    {
        const wow::WowCloudLayer& c = state.clouds[0];
        CHECK(c.key == 7u);
        CHECK(c.texture == 1u);
        CHECK(c.target == 2.0f);
        CHECK(c.scale == 500.0f);
        // Made at the camera and scrolled once; up from 0 at 0.5 a second.
        CHECK(c.offset.x == Approx(10.1f));
        CHECK(c.offset.y == Approx(20.2f));
        CHECK(c.intensity == Approx(0.05f));
        CHECK(c.keepalive == 59);
    }
    // Refreshed, it scrolls twice: as its entry is read, and again in the chase.
    wow::WowStepCloudLayers(state, entries, {0.0f, 0.0f}, dt, &tex);
    REQUIRE(state.clouds.size() == 1);
    CHECK(state.clouds[0].offset.x == Approx(10.3f));
    CHECK(state.clouds[0].offset.y == Approx(20.6f));
    CHECK(state.clouds[0].intensity == Approx(0.1f));
    CHECK(tex.acquired.size() == 1);
    // A texture still loading holds the chase, not the scroll.
    tex.loaded = false;
    wow::WowStepCloudLayers(state, entries, {0.0f, 0.0f}, dt, &tex);
    CHECK(state.clouds[0].intensity == Approx(0.1f));
    CHECK(state.clouds[0].offset.x == Approx(10.5f));
    tex.loaded = true;
    // Unnamed, it fades toward 0 from the next frame and goes on its 59th.
    const auto none = Entries({});
    wow::WowStepCloudLayers(state, none, {0.0f, 0.0f}, dt, &tex);
    CHECK(state.clouds[0].target == 0.0f);
    CHECK(state.clouds[0].intensity == Approx(0.05f));
    CHECK(state.clouds[0].offset.x == Approx(10.6f));
    for (int n = 1; n < 58; ++n)
        wow::WowStepCloudLayers(state, none, {0.0f, 0.0f}, dt, &tex);
    REQUIRE(state.clouds.size() == 1);
    CHECK(state.clouds[0].intensity == 0.0f);
    CHECK(tex.released->empty());
    wow::WowStepCloudLayers(state, none, {0.0f, 0.0f}, dt, &tex);
    CHECK(state.clouds.empty());
    CHECK(*tex.released == std::vector<u32>{1});
    // Without textures a layer holds none and counts as loaded.
    wow::WowZoneState bare;
    wow::WowStepCloudLayers(bare, entries, {0.0f, 0.0f}, dt, nullptr);
    REQUIRE(bare.clouds.size() == 1);
    CHECK(bare.clouds[0].texture == 0u);
    CHECK(bare.clouds[0].intensity == Approx(0.05f));
}

TEST_CASE("only the first three cloud layers show, gone ones counted", "[wow][light][clouds]") {
    wow::WowZoneState state;
    FakeCloudTextures tex;
    const float dt = 0.1f;
    const auto four = Entries({Shadow(1, 1.0f), Shadow(2, 1.0f), Shadow(3, 1.0f), Shadow(4, 1.0f)});
    wow::WowStepCloudLayers(state, four, {5.0f, 6.0f}, dt, &tex);
    REQUIRE(state.clouds.size() == 4);
    CHECK(state.clouds[2].intensity == Approx(0.05f));
    // The fourth is off, and scrolls only as its entry is read.
    CHECK(state.clouds[3].intensity == 0.0f);
    CHECK(state.clouds[3].offset.x == 5.0f);
    wow::WowStepCloudLayers(state, four, {5.0f, 6.0f}, dt, &tex);
    CHECK(state.clouds[3].offset.x == Approx(5.1f));
    CHECK(state.clouds[3].intensity == 0.0f);
    // The first goes after 59 frames unnamed; the frame it goes, the fourth is
    // still counted fourth, and the next it chases.
    const auto three = Entries({Shadow(2, 1.0f), Shadow(3, 1.0f), Shadow(4, 1.0f)});
    for (int n = 0; n < 59; ++n)
        wow::WowStepCloudLayers(state, three, {5.0f, 6.0f}, dt, &tex);
    REQUIRE(state.clouds.size() == 3);
    CHECK(state.clouds[0].key == 2u);
    CHECK(state.clouds[2].key == 4u);
    CHECK(state.clouds[2].intensity == 0.0f);
    wow::WowStepCloudLayers(state, three, {5.0f, 6.0f}, dt, &tex);
    CHECK(state.clouds[2].intensity == Approx(0.05f));
}

TEST_CASE("the zone's clouds weigh by their light and stay the outside's under water",
          "[wow][light][clouds][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    io::wow::LightTables tables;
    REQUIRE(tables.Load(provider));
    const float noon = 0.5f;

    // Light 14255 is map 0's only light with LightParams 6645: WorldShadow 469,
    // 0.5 over 1000 yd, drifting (1, 1). ZoneLight 2973 names it too.
    const io::wow::LightRow* light = tables.FindLight(14255);
    REQUIRE(light != nullptr);
    const auto own = wow::EvaluateWowZoneLight(tables, 14255, 0, noon);
    CHECK(own.worldShadows[0].key == 6645u);
    CHECK(own.worldShadows[0].textureFileId == 4993332u);
    CHECK(own.worldShadows[0].intensity == Approx(0.5f));
    CHECK(own.worldShadows[0].scale == Approx(1000.0f));
    CHECK(own.worldShadows[0].speed.x == 1.0f);
    CHECK(own.worldShadows[1].key == 0u);

    // Between the area light's falloff start and end, inside the polygon, the
    // two add: its intensity times each weight.
    const whiteout::Vector3f at = {light->gameCoords.x + (light->falloffStart + light->falloffEnd) * 0.5f,
                                   light->gameCoords.y, light->gameCoords.z};
    // Measured as stored: 8 thousand yards out, a float moves by a thousandth.
    const float w = wow::WowAreaLightWeight(at.x - light->gameCoords.x, light->falloffStart, light->falloffEnd);
    REQUIRE(w > 0.05f);
    REQUIRE(w < 0.95f);
    const io::wow::ZoneLightRow* zone = nullptr;
    for (const auto& z : tables.ZoneLights())
        if (z.id == 2973u)
            zone = &z;
    REQUIRE(zone != nullptr);
    REQUIRE(zone->lightId == 14255u);
    const float wz = wow::WowZoneLightWeight(*zone, at);
    REQUIRE(wz > 0.0f);
    const auto dry = wow::EvaluateWowZoneLightAt(tables, 0, at, {}, noon);
    const wow::WowWorldShadow* found = nullptr;
    for (const auto& s : dry.worldShadows)
        if (s.key == 6645u)
            found = &s;
    REQUIRE(found != nullptr);
    CHECK(found->intensity == Approx(0.5f * wz + 0.5f * w));
    CHECK(found->scale == Approx(1000.0f));
    // Filled from slot 0, each key once.
    for (std::size_t i = 0; i < dry.worldShadows.size(); ++i) {
        if (dry.worldShadows[i].key == 0u)
            continue;
        CHECK((i == 0 || dry.worldShadows[i - 1].key != 0u));
        for (std::size_t j = i + 1; j < dry.worldShadows.size(); ++j)
            CHECK(dry.worldShadows[j].key != dry.worldShadows[i].key);
    }
    // Under water the clouds are still the outside light's.
    wow::WowZoneConditions wet;
    wet.underwater = true;
    wet.liquidType = 2;
    wet.liquidDepth = 5.0f;
    const auto under = wow::EvaluateWowZoneLightAt(tables, 0, at, wet, noon);
    for (std::size_t i = 0; i < dry.worldShadows.size(); ++i) {
        CHECK(under.worldShadows[i].key == dry.worldShadows[i].key);
        CHECK(under.worldShadows[i].intensity == dry.worldShadows[i].intensity);
    }
}

TEST_CASE("the in-scatter weighs by the keys that have a sun fog, at their strength", "[wow][light][sunfog]") {
    const auto key = [](whiteout::u16 time, u32 color, float angle, float strength) {
        io::wow::LightDataRow r = Key(time, 0);
        r.sunFogColor = color;
        r.sunFogAngle = angle;
        r.sunFogStrength = strength;
        return r;
    };
    // 06:00 to 18:00; 09:00 is a quarter of the way.
    const float nine = 0.375f;
    const auto at = [&](const io::wow::LightDataRow& a, const io::wow::LightDataRow& b) {
        const std::vector<io::wow::LightDataRow> keys = {a, b};
        return wow::EvaluateWowZoneFog(keys, nine, 1000.0f);
    };
    const auto both = at(key(720, 0x808080u, 0.2f, 0.4f), key(2160, 0x808080u, 0.6f, 0.8f));
    CHECK(both.sunFogWeight == 1.0f);
    CHECK(both.sunFogAngle == Approx(0.3f));
    CHECK(both.sunFogStrength == Approx(0.5f));
    // One side only: that side's angle and strength, at its share of the pair.
    const auto first = at(key(720, 0x808080u, 0.2f, 0.4f), key(2160, 0u, 0.6f, 0.8f));
    CHECK(first.sunFogWeight == Approx(0.75f));
    CHECK(first.sunFogAngle == Approx(0.2f));
    CHECK(first.sunFogStrength == Approx(0.4f));
    const auto second = at(key(720, 0x808080u, 1.0f, 0.4f), key(2160, 0x808080u, 0.6f, 0.8f));
    CHECK(second.sunFogWeight == Approx(0.25f));
    CHECK(second.sunFogAngle == Approx(0.6f));
    CHECK(second.sunFogStrength == Approx(0.8f));
    const auto none = at(key(720, 0u, 0.2f, 0.4f), key(2160, 0x808080u, 1.0f, 0.8f));
    CHECK(none.sunFogWeight == 0.0f);
    CHECK(none.sunFogAngle == 1.0f);
    CHECK(none.sunFogStrength == 0.0f);
}

TEST_CASE("the in-scatter blends its angle by the weight, and a black sun fog stays out",
          "[wow][light][sunfog]") {
    wow::WowZoneFog acc;
    acc.sunFogWeight = 0.0f;
    acc.sunFogAngle = 1.0f;
    acc.sunFogStrength = 0.0f;
    wow::WowZoneFog layer;
    layer.sunFogWeight = 1.0f;
    layer.sunFogAngle = 0.4f;
    layer.sunFogStrength = 1.0f;
    // Over no weight the angle is taken whole; weight and strength lerp.
    wow::WowBlendSunFog(acc, layer, 0.25f);
    CHECK(acc.sunFogAngle == 0.4f);
    CHECK(acc.sunFogWeight == Approx(0.25f));
    CHECK(acc.sunFogStrength == Approx(0.25f));
    // Toward a layer with a weight it lerps; toward one without, it stays.
    layer.sunFogAngle = 0.8f;
    wow::WowBlendSunFog(acc, layer, 0.5f);
    CHECK(acc.sunFogAngle == Approx(0.6f));
    CHECK(acc.sunFogWeight == Approx(0.625f));
    wow::WowZoneFog bare;
    bare.sunFogWeight = 0.0f;
    bare.sunFogAngle = 0.0f;
    bare.sunFogStrength = 0.0f;
    wow::WowBlendSunFog(acc, bare, 0.5f);
    CHECK(acc.sunFogAngle == Approx(0.6f));
    CHECK(acc.sunFogWeight == Approx(0.3125f));
    CHECK(acc.sunFogStrength == Approx(0.3125f));

    CHECK(wow::WowBlendSunFogColor(0x000000u, 0x406080u, 0.25f) == 0x406080u);
    CHECK(wow::WowBlendSunFogColor(0x406080u, 0x000000u, 0.75f) == 0x406080u);
    CHECK(wow::WowBlendSunFogColor(0x000000u, 0x000000u, 0.5f) == 0x000000u);
    CHECK(wow::WowBlendSunFogColor(0x204060u, 0x406080u, 0.5f) == 0x305070u);
}

TEST_CASE("the sun body follows 12.1's tables, its override by day", "[wow][light][sunfog]") {
    // The in-scatter's day: 06:30 to 07:00 up, 18:00 to 18:30 down.
    CHECK(wow::WowSunFogRamp(0.25f) == 0.0f);
    CHECK(wow::WowSunFogRamp(0.28125f) == Approx(0.5f));
    CHECK(wow::WowSunFogRamp(0.5f) == 1.0f);
    CHECK(wow::WowSunFogRamp(0.7604167f) == Approx(0.5f));
    CHECK(wow::WowSunFogRamp(0.9f) == 0.0f);
    // The body: 2 yd at dawn and dusk, 1 by day.
    CHECK(wow::WowSunBodySize(0.270833343f) == 2.0f);
    CHECK(wow::WowSunBodySize(0.5f) == 1.0f);
    CHECK(wow::WowSunBodySize(0.28645834f) == Approx(1.5f));
    CHECK(wow::WowSunBodySize(0.1f) == 2.0f);
    // Noon: 5° from the zenith at 45°, through the client's cubics, unit length.
    const auto noon = wow::WowSunBodyDirection(0.5f);
    const auto raw = wow::WowSunDirection(0.0872664601f, 0.785398185f);
    const float len = std::sqrt(raw.x * raw.x + raw.y * raw.y + raw.z * raw.z);
    CHECK(noon.x == Approx(raw.x / len));
    CHECK(noon.z == Approx(raw.z / len));
    CHECK(noon.x == Approx(noon.y));
    CHECK(noon.x > 0.0f);
    // 06:00 is 100° from the zenith, under the horizon; halfway to 11:55 the
    // polar angle is halfway down.
    CHECK(wow::WowSunBodyDirection(0.25f).z < 0.0f);
    const auto mid = wow::WowSunBodyDirection((0.25f + 0.496527791f) * 0.5f);
    const auto half = wow::WowSunDirection((1.74532926f + 0.0872664601f) * 0.5f, 0.785398185f);
    CHECK(mid.z == Approx(half.z / std::sqrt(half.x * half.x + half.y * half.y + half.z * half.z)));

    // The override replaces it by day, keeping its weight of the table's.
    wow::WowZoneLight light;
    light.celestialOverride = true;
    light.celestialSphere = {0.0f, 0.0f, -2.0f};
    light.celestialWeight = 0.0f;
    const auto down = wow::WowSunBodyDirection(0.5f, light);
    CHECK(down.z == Approx(-1.0f));
    CHECK(down.x == Approx(0.0f).margin(1e-6f));
    light.celestialWeight = 0.5f;
    const auto blend = wow::WowSunBodyDirection(0.5f, light);
    const whiteout::Vector3f lerped = {raw.x * 0.5f, raw.y * 0.5f, raw.z * 0.5f - 1.0f};
    const float lerpedLen = std::sqrt(lerped.x * lerped.x + lerped.y * lerped.y + lerped.z * lerped.z);
    CHECK(blend.z == Approx(lerped.z / lerpedLen));
    // By night it does not apply, nor without the flag.
    light.celestialWeight = 0.0f;
    CHECK(wow::WowSunBodyDirection(0.9f, light).z == Approx(wow::WowSunBodyDirection(0.9f).z));
    CHECK(wow::WowSunBodyDirection(0.2f, light).z == Approx(wow::WowSunBodyDirection(0.2f).z));
    light.celestialOverride = false;
    CHECK(wow::WowSunBodyDirection(0.5f, light).z == Approx(noon.z));
}

TEST_CASE("the sun's visibility chases its measure, and scales the in-scatter", "[wow][light][sunfog]") {
    CHECK(wow::WowStepSunVisibility(0.0f, 1.0f, 0.1f) == Approx(0.125f));
    CHECK(wow::WowStepSunVisibility(0.0f, 1.0f, 1.0f) == Approx(0.25f));
    CHECK(wow::WowStepSunVisibility(0.9f, 0.0f, 1.0f) == Approx(0.65f));
    CHECK(wow::WowStepSunVisibility(0.95f, 2.0f, 0.1f) == 1.0f);
    CHECK(wow::WowStepSunVisibility(0.05f, -2.0f, 0.1f) == 0.0f);
    CHECK(wow::WowSunVisibilityOf(100, 50.0f) == 1.0f);
    CHECK(wow::WowSunVisibilityOf(25, 50.0f) == Approx(0.5f));
    CHECK(wow::WowSunVisibilityOf(1, 1.0f) == 0.0f);

    wow::WowZoneLight light;
    light.hasFog = true;
    light.fog.sunFogWeight = 0.5f;
    light.fog.sunFogStrength = 0.8f;
    CHECK(wow::WowSunInScatter(light, 0.25f) == Approx(0.1f));
    light.sunPositional = true;
    CHECK(wow::WowSunInScatter(light, 0.25f) == Approx(0.8f));
    light.sunInScatter = 0.3f;
    CHECK(wow::MakeWowFogRecord(light, 1000.0f).reg[7].x == 0.3f);
}

TEST_CASE("the sun query's square faces the view at the body", "[wow][light][sunfog]") {
    // Looking along +x from the origin, a body straight ahead sits mid-screen.
    const whiteout::Matrix44f view =
        whiteout::Matrix44f::look_at_rh({0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
    const float tanY = 0.5f;
    whiteout::Matrix44f proj = whiteout::Matrix44f::identity();
    proj.data[0][0] = 1.0f / tanY;
    proj.data[1][1] = 1.0f / tanY;
    proj.data[2][2] = -1.0f;
    proj.data[2][3] = -1.0f;
    proj.data[3][2] = -0.1f;
    proj.data[3][3] = 0.0f;
    const float k = 2.0f;
    const auto q = wow::WowSunQuadFor(view, view * proj, {0.0f, 0.0f, 0.0f}, k, {1.0f, 0.0f, 0.0f}, 1.0f, 400, 400);
    REQUIRE(q.valid);
    const float mx = (q.corner[0].x + q.corner[3].x) * 0.5f;
    const float my = (q.corner[0].y + q.corner[3].y) * 0.5f;
    CHECK(mx == Approx(200.0f));
    CHECK(my == Approx(200.0f));
    // 1 yd at 12 yd: 1/12 of the half-height over tan, in pixels, squared.
    const float side = (1.0f / 12.0f) / tanY * 200.0f;
    CHECK(q.area == Approx(side * side));
    // The first corner is the square's left and top.
    CHECK(q.corner[0].x < q.corner[1].x);
    CHECK(q.corner[0].y < q.corner[2].y);
    // Behind the eye there is no square.
    CHECK_FALSE(wow::WowSunQuadFor(view, view * proj, {0.0f, 0.0f, 0.0f}, k, {-1.0f, 0.0f, 0.0f}, 1.0f, 400, 400)
                    .valid);
}

TEST_CASE("the zone's in-scatter follows the day, and a sunless light has none",
          "[wow][light][sunfog][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    io::wow::LightTables tables;
    REQUIRE(tables.Load(provider));
    const whiteout::Vector3f origin = {0.0f, 0.0f, 0.0f};

    // The default place: a sun fog at strength 0.2 all day, weighed 1 by day,
    // part of the way at 06:40 and none by night.
    const auto morning = wow::EvaluateWowZoneLightAt(tables, 0, origin, {}, 450.0f / 1440.0f);
    CHECK(morning.fog.sunFogWeight == 1.0f);
    CHECK(morning.fog.sunFogStrength == Approx(0.2f));
    CHECK(morning.sunVisible);
    const float early = 400.0f / 1440.0f;
    const auto dawn = wow::EvaluateWowZoneLightAt(tables, 0, origin, {}, early);
    CHECK(dawn.fog.sunFogWeight == Approx(wow::WowSunFogRamp(wow::WowQuantizeTimeOfDay(early))));
    CHECK(wow::EvaluateWowZoneLightAt(tables, 0, origin, {}, 0.9f).fog.sunFogWeight == 0.0f);
    // At Light 16312 at 09:00: its keys' angle and strength.
    const io::wow::LightRow* warmRow = tables.FindLight(16312);
    REQUIRE(warmRow != nullptr);
    const auto warm =
        wow::EvaluateWowZoneLightAt(tables, warmRow->continentId, warmRow->gameCoords, {}, 540.0f / 1440.0f);
    CHECK(warm.fog.sunFogAngle == Approx(0.906308f));
    CHECK(warm.fog.sunFogStrength == Approx(1.0f));
    // Light 13004's params have Flags 0x4: no sun, and an angle past reach.
    const auto sunless = wow::EvaluateWowZoneLight(tables, 13004, 0, 0.5f);
    CHECK_FALSE(sunless.sunVisible);
    CHECK(sunless.fog.sunFogAngle == Approx(1.1f));
    // Where it stands, its bit replaces the global light's in the blend.
    const io::wow::LightRow* darkRow = tables.FindLight(13004);
    REQUIRE(darkRow != nullptr);
    REQUIRE(wow::EvaluateWowZoneLight(tables, tables.GlobalLightFor(darkRow->continentId), 0, 0.5f).sunVisible);
    CHECK_FALSE(wow::EvaluateWowZoneLightAt(tables, darkRow->continentId, darkRow->gameCoords, {}, 0.5f).sunVisible);
    // A params id with Flags 0x20 carries its field 0 as the sky's direction.
    const io::wow::LightParamsRow* params = tables.FindParams(2716);
    REQUIRE(params != nullptr);
    CHECK((params->flags & 0x20) != 0);
    CHECK(params->overrideCelestialSphere.z == -1.0f);
    const io::wow::LightRow* owner = nullptr;
    u32 slot = 0;
    for (const auto& row : tables.Lights())
        for (u32 s = 0; s < 8 && !owner; ++s)
            if (row.paramsId[s] == 2716) {
                owner = &row;
                slot = s;
            }
    REQUIRE(owner != nullptr);
    const auto sky = wow::EvaluateWowZoneLight(tables, owner->id, slot, 0.5f);
    CHECK(sky.celestialOverride);
    CHECK(sky.celestialSphere.z == -1.0f);
    CHECK(sky.celestialWeight == 0.0f);
}

TEST_CASE("the zone's in-scatter blends as DayNight_BlendOutputs does", "[wow][light][sunfog][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    io::wow::LightTables tables;
    REQUIRE(tables.Load(provider));
    const float noon = 0.5f;
    // An area light's position that no polygon reaches, where on the walk from
    // the global light, far to near, one side of a blend has no weight or a
    // black sun fog: where the rules show.
    struct Reach {
        const io::wow::LightRow* row;
        float d2;
    };
    bool shown = false;
    for (const auto& r : tables.Lights()) {
        const auto& c = r.gameCoords;
        if (r.falloffEnd < 3.0f || c.x * c.x + c.y * c.y + c.z * c.z < 2.3841858e-7f)
            continue;
        const int map = r.continentId;
        bool inZone = false;
        for (const auto& z : tables.ZoneLights())
            inZone = inZone || (z.mapId == map && wow::WowZoneLightWeight(z, c) > 0.0f);
        if (inZone)
            continue;
        std::vector<Reach> reach;
        for (const auto& o : tables.Lights()) {
            const auto& oc = o.gameCoords;
            if (o.continentId != map || o.falloffEnd < 3.0f || oc.x * oc.x + oc.y * oc.y + oc.z * oc.z < 2.3841858e-7f)
                continue;
            const float dx = c.x - oc.x, dy = c.y - oc.y, dz = c.z - oc.z;
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < o.falloffEnd * o.falloffEnd)
                reach.push_back({&o, d2});
        }
        std::stable_sort(reach.begin(), reach.end(), [](const Reach& a, const Reach& b) { return a.d2 > b.d2; });
        const auto global = wow::EvaluateWowZoneLight(tables, tables.GlobalLightFor(map), 0, noon);
        if (!global.hasFog)
            continue;
        wow::WowZoneFog acc = global.fog;
        std::uint32_t color = Rgb(global.fog.sunFog);
        bool rule = false;
        bool valid = true;
        for (const Reach& x : reach) {
            const auto own = wow::EvaluateWowZoneLight(tables, x.row->id, 0, noon);
            valid = valid && tables.FindParams(x.row->paramsId[0]) && !tables.Keys(x.row->paramsId[0]).empty();
            const float w =
                wow::WowAreaLightWeight(std::sqrt(x.d2), x.row->falloffStart, x.row->falloffEnd);
            const std::uint32_t ownColor = Rgb(own.fog.sunFog);
            rule = rule || (w > 0.0f && w < 1.0f &&
                            ((acc.sunFogWeight == 0.0f) != (own.fog.sunFogWeight == 0.0f) ||
                             (color == 0) != (ownColor == 0)));
            wow::WowBlendSunFog(acc, own.fog, w);
            color = wow::WowBlendSunFogColor(color, ownColor, w);
        }
        if (!valid || !rule)
            continue;
        const auto got = wow::EvaluateWowZoneLightAt(tables, map, c, {}, noon);
        INFO("at area light " << r.id << " on map " << map << " with " << reach.size() << " reaching");
        CHECK(got.fog.sunFogWeight == Approx(acc.sunFogWeight));
        CHECK(got.fog.sunFogAngle == Approx(acc.sunFogAngle));
        CHECK(got.fog.sunFogStrength == Approx(acc.sunFogStrength));
        CHECK(Rgb(got.fog.sunFog) == color);
        shown = true;
        break;
    }
    CHECK(shown);
}

namespace {

wow::WowZoneLight FoggedZone() {
    wow::WowZoneLight light;
    light.hasFog = true;
    light.fog.scaler = 0.25f;
    light.fog.density = 4.0f;
    light.fog.height = 2.0f;
    light.fog.heightScaler = 0.5f;
    light.fog.heightDensity = 3.0f;
    light.fog.zScalar = 8.0f;
    light.fog.mix = 0.5f;
    light.fog.skyFog = {51.0f / 255.0f, 102.0f / 255.0f, 0.0f};
    light.fog.endHeightFog = {1.0f, 0.0f, 0.0f};
    light.sunInScatter = 0.75f;
    return light;
}

// Fog end 200 yd, starting halfway, the colour 0xFFFF8000.
wow::WowWmoFogView ChapelFog(whiteout::f32 portalDistance) {
    wow::WowWmoFogView v;
    v.valid = true;
    v.inInterior = true;
    v.portalDistance = portalDistance;
    v.end = 200.0f;
    v.startScalar = 0.5f;
    v.color = 0xFFFF8000u;
    return v;
}

} // namespace

TEST_CASE("outside an interior the interior record is the zone's, twice as dense", "[wow][light][fog][wmo]") {
    wow::WowZoneLight light = FoggedZone();
    wow::WowZoneState state;
    wow::MergeWmoFog(light, wow::WowWmoFogView{}, wow::kWowFarClip, false, 0, nullptr, false, 0, state);
    CHECK_FALSE(light.fog.rangeSet);
    CHECK(light.wmoFogWeight == 0.0f);
    const wow::WowFogRecord zone = wow::MakeWowFogRecord(light, wow::kWowFarClip);
    const wow::WowFogRecord inner = wow::MakeWowInteriorFogRecord(light, wow::kWowFarClip);
    CHECK(inner.reg[0].x == zone.reg[0].x);
    CHECK(inner.reg[0].y == zone.reg[0].y);
    CHECK(inner.reg[0].z == Approx(2.0f * zone.reg[0].z));
    CHECK(inner.reg[4].x == Approx(2.0f * zone.reg[4].x));
    CHECK(inner.reg[7].x == 0.75f);
    // In an interior without a WMO fog: the zone's at 0.0005.
    wow::WowWmoFogView in;
    in.inInterior = true;
    wow::WowZoneLight inside = FoggedZone();
    wow::MergeWmoFog(inside, in, wow::kWowFarClip, false, 0, nullptr, false, 0, state);
    CHECK(wow::MakeWowInteriorFogRecord(inside, wow::kWowFarClip).reg[0].z == Approx(zone.reg[0].z));
}

TEST_CASE("in an interior the WMO fog blends in by the portal distance", "[wow][light][fog][wmo]") {
    wow::WowZoneLight light = FoggedZone();
    wow::WowZoneState state;
    wow::MergeWmoFog(light, ChapelFog(10.0f), wow::kWowFarClip, false, 0, nullptr, false, 0, state);
    const whiteout::f32 t = 10.0f * 0.039999999f;
    const whiteout::f32 u = 1.0f - t;
    CHECK(light.wmoFogWeight == t);
    const wow::WowZoneFog& o = light.interiorFog;
    // The WMO info: end at the far clip, start at 100, density 1.5 + 5.5·(1 − 100/500).
    const whiteout::f32 d = (1.0f - 100.0f / 500.0f) * 5.5f + 1.5f;
    CHECK(o.start == Approx(u * 250.0f + t * 100.0f));
    CHECK(o.end == Approx(1000.0f));
    CHECK(o.density == Approx(u * 4.0f + t * d));
    // Its height is −10000: the zone keeps its plane and the height density
    // goes toward the WMO's density.
    CHECK(o.height == 2.0f);
    CHECK(o.heightScaler == 0.5f);
    CHECK(o.heightDensity == Approx(u * 3.0f + t * d));
    CHECK(o.zScalar == Approx(u * 8.0f));
    CHECK(o.mix == Approx(u * 0.5f + t));
    // Colours by byte at the rounded weight; the end-height colour not at all.
    const int w8 = static_cast<int>(std::lrint(t * 255.0f));
    CHECK(o.skyFog.x == static_cast<float>(51 + ((w8 * (255 - 51)) >> 8)) * 0.0039215689f);
    CHECK(o.skyFog.y == static_cast<float>(102 + ((w8 * (128 - 102)) >> 8)) * 0.0039215689f);
    CHECK(o.endHeightFog.x == 1.0f);
    CHECK(*o.sunInScatter == Approx(u * 0.75f));
    CHECK(o.densityPerYard == Approx((1.0f + t) * 0.0005f));
    // The zone record takes the range and the height block, not the colours.
    CHECK(light.fog.rangeSet);
    CHECK(light.fog.start == o.start);
    CHECK(light.fog.density == o.density);
    CHECK(light.fog.heightDensity == o.heightDensity);
    CHECK(light.fog.mix == o.mix);
    CHECK(light.fog.skyFog.x == 51.0f / 255.0f);
    CHECK(light.fog.densityPerYard == 0.0005f);
    CHECK(wow::MakeWowFogRecord(light, wow::kWowFarClip).reg[0].x == Approx(o.start));
    // 25 yd in, the WMO's colour outright.
    wow::WowZoneLight deep = FoggedZone();
    wow::MergeWmoFog(deep, ChapelFog(40.0f), wow::kWowFarClip, false, 0, nullptr, false, 0, state);
    CHECK(deep.wmoFogWeight == 1.0f);
    CHECK(deep.interiorFog.skyFog.x == 1.0f);
    CHECK(deep.interiorFog.skyFog.y == Approx(128.0f / 255.0f));
}

TEST_CASE("the interior record's end-height colour freezes while it blends", "[wow][light][fog][wmo]") {
    wow::WowZoneState state;
    wow::WowZoneLight outside = FoggedZone();
    wow::MergeWmoFog(outside, wow::WowWmoFogView{}, wow::kWowFarClip, false, 0, nullptr, false, 0, state);
    wow::WowZoneLight inside = FoggedZone();
    inside.fog.endHeightFog = {0.0f, 1.0f, 0.0f};
    wow::MergeWmoFog(inside, ChapelFog(5.0f), wow::kWowFarClip, false, 0, nullptr, false, 0, state);
    CHECK(inside.interiorFog.endHeightFog.x == 1.0f);
    CHECK(inside.interiorFog.endHeightFog.y == 0.0f);
}

TEST_CASE("a liquid without a row vetoes the WMO fog", "[wow][light][fog][wmo]") {
    wow::WowZoneLight light = FoggedZone();
    wow::WowZoneState state;
    wow::MergeWmoFog(light, ChapelFog(40.0f), wow::kWowFarClip, false, 17, nullptr, false, 0, state);
    // The WMO info is the zone's own: the colours stay, the mix still moves.
    CHECK(light.interiorFog.skyFog.x == 51.0f / 255.0f);
    CHECK(light.interiorFog.density == Approx(4.0f));
    CHECK(light.interiorFog.mix == Approx(1.0f));
    CHECK(state.wmoFog[0].sunInScatter == 0.75f);
}

TEST_CASE("the real liquid tables: WMO water and magma", "[wow][light][liquid][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    io::wow::LightTables tables;
    REQUIRE(tables.Load(provider));
    // WMO Water - Interior (WMO_RENDER_RE.md part 7, db2/LIQUID_DB2.md).
    const io::wow::LiquidTypeRow* water = tables.FindLiquidType(17);
    REQUIRE(water != nullptr);
    CHECK(water->materialId == 1);
    CHECK(water->materialFlags == 1);
    CHECK(water->lvf == 0);
    CHECK(water->ints[0] == 1);
    CHECK(water->ints[1] == 1250);
    CHECK(water->floats[2] == 1.0f);
    CHECK(water->floats[3] == Approx(0.25f));
    CHECK(water->floats[4] == Approx(0.5f));
    CHECK(water->depthTexture == 2);
    CHECK(water->slotFiles[0].size() == 30);
    CHECK(water->slotFiles[1] == std::vector<u32>{0});
    CHECK(water->slotFiles[2] == std::vector<u32>{463849});
    CHECK(water->slotFiles[3] == std::vector<u32>{317230});
    // WMO Magma: the opaque list, its own vertex format.
    const io::wow::LiquidTypeRow* magma = tables.FindLiquidType(19);
    REQUIRE(magma != nullptr);
    CHECK(magma->materialId == 2);
    CHECK(magma->materialFlags == 0);
    CHECK(magma->lvf == 1);
    CHECK(magma->floats[0] == Approx(0.025f));
    CHECK(magma->floats[1] == Approx(0.1f));
    CHECK((magma->ints[2] & 0xFFFFFFu) == 0xFF6600u);
    // The ocean keeps its exterior flag.
    const io::wow::LiquidTypeRow* ocean = tables.FindLiquidType(14);
    REQUIRE(ocean != nullptr);
    CHECK((ocean->flags & 0x200u) != 0);
    CHECK(ocean->depthTexture == 0);
}

// By id: the names are in the install's language.
TEST_CASE("the game's own places have a name, an area and a light", "[wow][light][places][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    io::wow::LightTables tables;
    REQUIRE(tables.Load(provider));
    io::wow::PlaceNames names;
    REQUIRE(names.Load(provider));
    REQUIRE(names.Places().size() > 1000);

    // Elwynn Forest, a zone.
    const io::wow::PlaceRow* elwynn = names.FindPlace(37);
    REQUIRE(elwynn != nullptr);
    CHECK(elwynn->mapId == 0);
    CHECK(elwynn->areaId == 12);
    CHECK(elwynn->continent == 13);
    CHECK_FALSE(names.ContinentName(13).empty());
    CHECK(names.PlaceAround(0, {-9458.0f, 63.0f, 56.0f}) != nullptr);

    // The Seat of the Pantheon, a floor of Antorus: its name has the dungeon's
    // before it, its area is the dungeon's, and its light its own, not the map's.
    const io::wow::PlaceRow* antorus = names.FindPlace(909);
    const io::wow::PlaceRow* seat = names.FindPlace(918);
    REQUIRE(antorus != nullptr);
    REQUIRE(seat != nullptr);
    CHECK(seat->name.starts_with(antorus->name + ": "));
    CHECK(seat->mapId == 1712);
    CHECK(seat->areaId == antorus->areaId);
    const wow::WowZoneSpot spot = wow::FindWowZoneSpot(tables, seat->mapId, seat->lo, seat->hi);
    CHECK(spot.lightId == 8987);
    CHECK(spot.lightId != tables.GlobalLightFor(1712));
    const auto lit = wow::EvaluateWowZoneLightAt(tables, seat->mapId, spot.position, {}, 0.5f);
    const auto own = wow::EvaluateWowZoneLight(tables, spot.lightId, 0, 0.5f);
    CHECK(lit.ambient.x == Approx(own.ambient.x).margin(0.02f));
    CHECK(lit.direct.z == Approx(own.direct.z).margin(0.02f));

    // No two rows read alike, and each stands in its own box, in some light.
    std::set<std::string> seen;
    std::string twice, outside, dark;
    for (const io::wow::PlaceRow& p : names.Places()) {
        if (!seen.insert(p.name).second)
            twice += p.name + "; ";
        const wow::WowZoneSpot s = wow::FindWowZoneSpot(tables, p.mapId, p.lo, p.hi);
        if (s.position.x < p.lo.x || s.position.x > p.hi.x || s.position.y < p.lo.y || s.position.y > p.hi.y)
            outside += p.name + "; ";
        if (!wow::EvaluateWowZoneLightAt(tables, p.mapId, s.position, {}, 0.5f).hasFog)
            dark += p.name + "; ";
    }
    CHECK(twice == "");
    CHECK(outside == "");
    CHECK(dark == "");

    // The lists a row is picked from tell their rows apart.
    std::set<std::string> liquids;
    for (const io::wow::NamedRow& r : names.Liquids())
        CHECK(liquids.insert(r.name).second);
    CHECK_FALSE(io::wow::PlaceNames::NameOf(names.Maps(), 1643).empty());
    CHECK(io::wow::PlaceNames::NameOf(names.Maps(), 999999).empty());
}

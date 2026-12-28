// World of Warcraft 12.1's ASSAO (assao/assao_service.h, M2_FLAGS_RE.md
// §5.1i): the settings SSAO_Render hands it, its pass sizes, and its cb0 per
// pass as ASSAO_UpdateConstants fills it, each checked against the formula the
// RE reads, quirks included. The programs themselves are the E0 oracle's
// (`--case assao`). Pure.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "renderer/profiles/wc3/wc3_post_config.h"
#include "renderer/profiles/wow/wow_assao.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

using Catch::Approx;
using whiteout::flakes::f32;
using whiteout::flakes::u32;
namespace assao = whiteout::flakes::renderer::assao;
namespace wc3 = whiteout::flakes::renderer::profiles::wc3;
namespace wow = whiteout::flakes::renderer::profiles::wow;

TEST_CASE("WoW ASSAO takes the assao CVars, and the zone's SSAOSettings row over four", "[wow][ao]") {
    wow::WowZoneLight none;
    const assao::AssaoSettings ultra = wow::WowAssaoSettingsFor(4, none);
    CHECK(ultra.quality == 3);
    CHECK(ultra.radius == 1.85f);
    CHECK(ultra.shadowMultiplier == 1.1f);
    CHECK(ultra.shadowPower == 1.34f);
    CHECK(ultra.shadowClamp == 0.98f);
    CHECK(ultra.horizonAngleThreshold == 0.4f);
    CHECK(ultra.fadeOutFrom == 50.0f);
    CHECK(ultra.fadeOutTo == 300.0f);
    CHECK(ultra.adaptiveQualityLimit == 0.45f);
    CHECK(ultra.sharpness == 0.98f);
    CHECK(ultra.detailShadowStrength == 0.0f);
    CHECK(wow::WowAssaoSettingsFor(1, none).quality == -1);

    wow::WowZoneLight zone;
    zone.hasSsao = true;
    zone.ssaoRadius = 8.0f;
    zone.ssaoShadowMult = 0.75f;
    zone.ssaoShadowPower = 3.0f;
    zone.ssaoShadowClamp = 0.5f;
    const assao::AssaoSettings s = wow::WowAssaoSettingsFor(4, zone);
    CHECK(s.radius == 8.0f);
    CHECK(s.shadowMultiplier == 0.75f);
    CHECK(s.shadowPower == 3.0f);
    CHECK(s.shadowClamp == 0.5f);
    CHECK(s.horizonAngleThreshold == 0.4f);
}

TEST_CASE("WoW ASSAO's half and quarter sizes round up; its depths keep 8x8 above quality 1",
          "[wow][ao]") {
    const assao::AssaoSizes s = assao::AssaoSizesFor(1281, 721, 3);
    CHECK(s.halfWidth == 641);
    CHECK(s.halfHeight == 361);
    CHECK(s.quarterWidth == 321);
    CHECK(s.quarterHeight == 181);
    CHECK(s.halfDepthWidth == 641);
    const assao::AssaoSizes tiny = assao::AssaoSizesFor(9, 5, 3);
    CHECK(tiny.halfWidth == 5);
    CHECK(tiny.halfDepthWidth == 8);
    CHECK(tiny.halfDepthHeight == 8);
    CHECK(assao::AssaoSizesFor(9, 5, 1).halfDepthWidth == 5);
}

TEST_CASE("WoW ASSAO's cb0 is ASSAO_UpdateConstants', row for row", "[wow][ao]") {
    // The shader's layout: 15 rows, ints at [3].xy and [8].y.
    CHECK(offsetof(assao::AssaoConstants, perPassFullResCoordOffset) == 48);
    CHECK(offsetof(assao::AssaoConstants, effectRadius) == 80);
    CHECK(offsetof(assao::AssaoConstants, depthPrecisionOffsetMod) == 112);
    CHECK(offsetof(assao::AssaoConstants, passIndex) == 132);
    CHECK(offsetof(assao::AssaoConstants, patternRotScaleMatrices) == 144);
    CHECK(offsetof(assao::AssaoConstants, depthScale) == 236);

    const assao::AssaoSettings s = wow::WowAssaoSettingsFor(4, wow::WowZoneLight{});
    const assao::AssaoSizes sz = assao::AssaoSizesFor(1280, 720, 3);
    const f32 p0 = 1.2f;
    const f32 p5 = 2.1f;
    const f32 eps = 9.3132257e-10f;
    const assao::AssaoConstants c = assao::BuildAssaoConstants(s, sz, p0, p5, 3, 0.01f);
    CHECK(c.viewportPixelSize[0] == 1.0f / 1280.0f);
    CHECK(c.halfViewportPixelSize[1] == 1.0f / 360.0f);
    CHECK(c.ndcToViewMul[0] == 2.0f / (p0 + eps));
    CHECK(c.ndcToViewMul[1] == -2.0f / (p5 + eps));
    CHECK(c.ndcToViewAdd[0] == -1.0f / (p0 + eps));
    CHECK(c.ndcToViewAdd[1] == 1.0f / (p5 + eps));
    // Pass 3 is the bottom-right texel of each 2x2 block.
    CHECK(c.perPassFullResCoordOffset[0] == 1);
    CHECK(c.perPassFullResCoordOffset[1] == 1);
    CHECK(c.perPassFullResUVOffset[0] == 1.0f / 1280.0f);
    CHECK(c.viewport2xPixelSize[0] == 2.0f / 1280.0f);
    CHECK(c.viewport2xPixelSize_x_025[1] == 0.5f / 720.0f);
    CHECK(c.effectRadius == 1.85f);
    CHECK(c.effectShadowStrength == Approx(4.73f));
    CHECK(c.effectShadowPow == 1.34f);
    CHECK(c.effectShadowClamp == 0.98f);
    CHECK(c.effectFadeOutMul == Approx(-1.0f / 250.0f));
    CHECK(c.effectFadeOutAdd == Approx(1.2f));
    CHECK(c.effectHorizonAngleThreshold == 0.4f);
    CHECK(c.effectSamplingRadiusNearLimitRec == Approx(1.0f / (p5 * 1.85f * 1.2f)));
    u32 precision = 0;
    std::memcpy(&precision, &c.depthPrecisionOffsetMod, sizeof(precision));
    CHECK(precision == 0x3F7FCB92u);
    CHECK(c.negRecEffectRadius == Approx(-1.0f / 1.85f));
    CHECK(c.loadCounterAvgDiv == static_cast<f32>(9.0 / (320.0 * 180.0 * 255.0)));
    CHECK(c.adaptiveSampleCountLimit == 0.45f);
    CHECK(c.invSharpness == Approx(0.02f));
    CHECK(c.passIndex == 3);
    CHECK(c.quarterResPixelSize[0] == 1.0f / 320.0f);
    CHECK(c.normalsUnpackMul == 2.0f);
    CHECK(c.normalsUnpackAdd == -1.0f);
    CHECK(c.depthScale == 0.01f);

    // Pass 2 is the bottom-left texel.
    const assao::AssaoConstants c2 = assao::BuildAssaoConstants(s, sz, p0, p5, 2, 0.01f);
    CHECK(c2.perPassFullResCoordOffset[0] == 0);
    CHECK(c2.perPassFullResCoordOffset[1] == 1);
    CHECK(c2.perPassFullResUVOffset[1] == 1.0f / 720.0f);

    // Sub-pass 1 of pass 3: a quarter turn per pass plus pi/10, scaled 0.986 +
    // (3 - 1.5)·0.07.
    const f32 angle = 3.0f * 1.5707964f + 0.31415927f;
    const f32 scale = 1.5f * 0.07f + 0.986f;
    CHECK(c.patternRotScaleMatrices[1][0] == Approx(scale * std::cos(angle)));
    CHECK(c.patternRotScaleMatrices[1][1] == Approx(-scale * std::sin(angle)));
    CHECK(c.patternRotScaleMatrices[1][2] == Approx(-scale * std::sin(angle)));
    CHECK(c.patternRotScaleMatrices[1][3] == Approx(-scale * std::cos(angle)));
    // Sub-pass 2 takes the pattern's fifth angle, 4·pi/10.
    CHECK(c.patternRotScaleMatrices[2][0] ==
          Approx((1.5f * 0.07f + 1.028f) * std::cos(3.0f * 1.5707964f + 1.2566371f)));
}

TEST_CASE("WoW ASSAO's lowest quality shrinks the radius but not the near limit's", "[wow][ao]") {
    assao::AssaoSettings s = wow::WowAssaoSettingsFor(1, wow::WowZoneLight{});
    const assao::AssaoSizes sz = assao::AssaoSizesFor(640, 480, s.quality);
    const assao::AssaoConstants c = assao::BuildAssaoConstants(s, sz, 1.0f, 1.0f, 0, 1.0f);
    CHECK(c.effectRadius == Approx(1.85f * 0.8f));
    CHECK(c.negRecEffectRadius == Approx(-1.0f / (1.85f * 0.8f)));
    // The raw setting, ×1.5 at quality ≤ 0.
    CHECK(c.effectSamplingRadiusNearLimitRec == Approx(1.0f / (1.85f * 1.2f * 1.5f)));
    // Quality 0 (`SSAO` 2) widens the near limit too, at the full radius.
    const assao::AssaoSettings good = wow::WowAssaoSettingsFor(2, wow::WowZoneLight{});
    const assao::AssaoConstants c0 = assao::BuildAssaoConstants(good, sz, 1.0f, 1.0f, 0, 1.0f);
    CHECK(c0.effectRadius == 1.85f);
    CHECK(c0.effectSamplingRadiusNearLimitRec == Approx(1.0f / (1.85f * 1.2f * 1.5f)));
    // A radius below 0.01 takes 0.01, the near limit still the raw one.
    s.radius = 0.001f;
    s.quality = 3;
    const assao::AssaoConstants tiny = assao::BuildAssaoConstants(s, sz, 1.0f, 1.0f, 0, 1.0f);
    CHECK(tiny.effectRadius == 0.01f);
    CHECK(tiny.effectSamplingRadiusNearLimitRec == Approx(1.0f / (0.001f * 1.2f)));
    s.shadowMultiplier = 5.0f;
    s.shadowClamp = 2.0f;
    const assao::AssaoConstants clamped = assao::BuildAssaoConstants(s, sz, 1.0f, 1.0f, 0, 1.0f);
    CHECK(clamped.effectShadowStrength == 10.0f);
    CHECK(clamped.effectShadowClamp == 1.0f);
}

TEST_CASE("WoW's magic normals ramp from 50 to 25 degrees", "[wow][ao]") {
    const assao::SsaoNormalsConstants c = assao::BuildSsaoNormalsConstants(1280, 720, 1.2f, 2.1f);
    CHECK(c.viewRay[0] == Approx(2.0f / (1280.0f * 1.2f)));
    CHECK(c.viewRay[1] == Approx(-2.0f / (720.0f * 2.1f)));
    CHECK(c.viewRay[2] == Approx(-1.0f / 1.2f));
    CHECK(c.viewRay[3] == Approx(1.0f / 2.1f));
    CHECK(c.blend[0] == Approx(3.794776f));
    CHECK(c.blend[1] == Approx(-2.439235f));
}

TEST_CASE("Warcraft III's ASSAO runs with its file's values", "[wc3][ao]") {
    const wc3::Wc3AssaoValues shipped;
    const assao::AssaoSettings s = wc3::Wc3AssaoSettingsFor(shipped, 1920, 1080, false);
    CHECK(s.quality == 3);
    CHECK(s.detailShadowStrength == 1.0f);
    CHECK(wc3::Wc3AssaoSettingsFor(shipped, 1920, 1080, true).detailShadowStrength == 5.0f);
    // 2560 x 1440 is the most it draws at full quality.
    CHECK(wc3::Wc3AssaoSettingsFor(shipped, 2560, 1440, false).quality == 3);
    CHECK(wc3::Wc3AssaoSettingsFor(shipped, 2561, 1440, false).quality == 1);
    wc3::Wc3AssaoValues low = shipped;
    low.qualityLevel = -1;
    CHECK(wc3::Wc3AssaoSettingsFor(low, 3840, 2160, false).quality == -1);

    const assao::AssaoSizes sz = assao::AssaoSizesFor(1920, 1080, 3);
    const f32 p0 = 1.0f, p5 = 16.0f / 9.0f;
    const assao::AssaoConstants c = assao::BuildAssaoConstants(s, sz, p0, p5, 0, 1.0f);
    CHECK(c.effectRadius == 40.0f);
    CHECK(c.effectShadowStrength == Approx(1.2f * 4.3f));
    CHECK(c.effectShadowPow == 5.0f);
    CHECK(c.effectShadowClamp == 1.0f);
    CHECK(c.effectHorizonAngleThreshold == 0.5f);
    CHECK(c.effectSamplingRadiusNearLimitRec == Approx(1.0f / (p5 * 40.0f * 1.2f)));
    CHECK(c.negRecEffectRadius == Approx(-1.0f / 40.0f));
    CHECK(c.adaptiveSampleCountLimit == 0.45f);
    CHECK(c.invSharpness == 0.0f);
    CHECK(c.detailAoStrength == 1.0f);
    // Every pattern at half its radius.
    CHECK(c.patternRotScaleMatrices[0][0] == Approx(0.5f * (0.972f - 1.5f * 0.07f)));
    // Nothing at the camera, all of it from 1,300 units on.
    const auto strength = [](const assao::AssaoConstants& k, f32 z) {
        return std::min(std::max(z * k.effectFadeOutMul + k.effectFadeOutAdd, 0.0f), 1.0f);
    };
    CHECK(strength(c, 0.0f) == Approx(0.0f).margin(1e-6));
    CHECK(strength(c, 650.0f) == Approx(0.5f));
    CHECK(strength(c, 1300.0f) == Approx(1.0f));
    CHECK(strength(c, 5000.0f) == 1.0f);
    assao::AssaoSettings full = s;
    full.fade = false;
    CHECK(strength(assao::BuildAssaoConstants(full, sz, p0, p5, 0, 1.0f), 10.0f) == 1.0f);
}

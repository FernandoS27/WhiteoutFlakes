// World of Warcraft 12.1's shadow map (M2_FLAGS_RE.md §5.1f, §5.1h): the
// Shadow Quality presets, the CVars' limits, the cascades and the mask's
// constants, each checked against a value worked from the RE formulas. Pure.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "renderer/profiles/wow/wow_shadow.h"
#include "renderer/render_settings.h"

#include <bit>
#include <cmath>
#include <vector>

using Catch::Approx;
using whiteout::Matrix44f;
using whiteout::Vector3f;
using whiteout::flakes::f32;
using whiteout::flakes::u32;
using whiteout::flakes::renderer::RenderSettings;
namespace wow = whiteout::flakes::renderer::profiles::wow;

namespace {

Vector3f Apply(const Vector3f& p, const Matrix44f& m) {
    return {p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
            p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
            p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
}

} // namespace

TEST_CASE("WoW Shadow Quality presets are 12.1's graphics rows", "[wow][shadow]") {
    // (mode, size, soft, blend, cascades) at rows 0, 3, 4, 5, 7, 8.
    const wow::WowShadowSettings ultra = wow::WowShadowQuality(wow::kWowShadowQualityUltra);
    CHECK(ultra.mode == 3);
    CHECK(ultra.textureSize == 2048);
    CHECK(ultra.soft);
    CHECK(ultra.blendCascades);
    CHECK(ultra.numCascades == 3);
    const wow::WowShadowSettings high = wow::WowShadowQuality(3);
    CHECK_FALSE(high.soft);
    CHECK(high.blendCascades);
    CHECK(wow::WowShadowQuality(2).numCascades == 2);
    CHECK(wow::WowShadowQuality(1).mode == 1);
    CHECK(wow::WowShadowQuality(0).mode == 0);
    CHECK(wow::WowShadowQuality(99).mode == 4);

    for (u32 q = 0; q < wow::kWowShadowQualityCount; ++q)
        CHECK(wow::WowShadowQualityOf(wow::WowShadowQuality(q)) == static_cast<int>(q));
    wow::WowShadowSettings custom = ultra;
    custom.numCascades = 2;
    CHECK(wow::WowShadowQualityOf(custom) == -1);

    // Decision 1: the viewer starts at Ultra.
    CHECK(RenderSettings{}.GetWowShadows() == ultra);
}

TEST_CASE("WoW shadows need a mode and shadow mapping, within the CVars' limits",
          "[wow][shadow]") {
    wow::WowShadowSettings s = wow::WowShadowQuality(4);
    CHECK(wow::WowShadowsEnabled(s));
    s.useShadowMapping = false;
    CHECK_FALSE(wow::WowShadowsEnabled(s));
    CHECK_FALSE(wow::WowShadowsEnabled(wow::WowShadowQuality(0)));

    RenderSettings settings;
    RenderSettings::WowShadows odd;
    odd.mode = 7;
    odd.numCascades = 0;
    odd.textureSize = 1536;
    settings.SetWowShadows(odd);
    CHECK(settings.GetWowShadows().mode == 4);
    CHECK(settings.GetWowShadows().numCascades == 1);
    CHECK(settings.GetWowShadows().textureSize == 1024);
    odd.numCascades = 9;
    odd.textureSize = 512;
    settings.SetWowShadows(odd);
    CHECK(settings.GetWowShadows().numCascades == 4);
    CHECK(settings.GetWowShadows().textureSize == 512);
}

TEST_CASE("WoW SSAO maps to ASSAO's quality and runs only with the shadows", "[wow][shadow]") {
    // `SSAO_CreateForDevice`: 1..4 -> -1, 0, 1, 3 (3 is the adaptive one).
    CHECK(wow::WowAssaoQuality(1) == -1);
    CHECK(wow::WowAssaoQuality(2) == 0);
    CHECK(wow::WowAssaoQuality(3) == 1);
    CHECK(wow::WowAssaoQuality(4) == 3);
    CHECK(wow::WowAssaoQuality(9) == 3);

    const wow::WowShadowSettings ultra = wow::WowShadowQuality(wow::kWowShadowQualityUltra);
    CHECK(wow::WowAoEnabled(ultra, 1));
    CHECK_FALSE(wow::WowAoEnabled(ultra, 0));
    CHECK_FALSE(wow::WowAoEnabled(wow::WowShadowQuality(0), 4));
    wow::WowShadowSettings unmapped = ultra;
    unmapped.useShadowMapping = false;
    CHECK_FALSE(wow::WowAoEnabled(unmapped, 4));

    // Decision 1: Ultra; past 4 the CVar's limit.
    RenderSettings settings;
    CHECK(settings.WowSsao() == 4);
    settings.SetWowSsao(2);
    CHECK(settings.WowSsao() == 2);
    settings.SetWowSsao(7);
    CHECK(settings.WowSsao() == 4);
}

TEST_CASE("WoW cascades split, round and steepen as 12.1's CSM does", "[wow][shadow]") {
    CHECK(wow::WowCascadeSplit(0, 1000.0f) == Approx(20.0f));
    CHECK(wow::WowCascadeSplit(1, 1000.0f) == Approx(60.0f));
    CHECK(wow::WowCascadeSplit(2, 1000.0f) == Approx(180.0f));
    CHECK(wow::WowCascadeSplit(3, 1000.0f) == Approx(540.0f));
    CHECK(wow::WowCascadeSplit(3, 300.0f) == 300.0f);

    CHECK(wow::WowRoundRadius16th(3.0f) == 3.0f);
    CHECK(wow::WowRoundRadius16th(3.01f) == 3.0625f);
    CHECK(wow::WowRoundRadius16th(0.0f) == 0.0f);

    // Tripled toward the ground, but no steeper than −1.2 before normalising.
    const Vector3f shallow = wow::WowShadowLight({1.0f, 0.0f, -0.2f});
    const Vector3f expectShallow = Vector3f{1.0f, 0.0f, -0.6f}.normalized();
    CHECK(shallow.x == Approx(expectShallow.x));
    CHECK(shallow.z == Approx(expectShallow.z));
    const Vector3f steep = wow::WowShadowLight({0.3f, 0.1f, -0.9f});
    const Vector3f expectSteep = Vector3f{0.3f, 0.1f, -1.2f}.normalized();
    CHECK(steep.x == Approx(expectSteep.x));
    CHECK(steep.y == Approx(expectSteep.y));
    CHECK(steep.z == Approx(expectSteep.z));
}

TEST_CASE("WoW cascades fit a sphere per slice and snap it to texels", "[wow][shadow]") {
    wow::WowShadowView v;
    const f32 k = 100.0f;
    v.unitsPerYard = k;
    v.view = Matrix44f::look_at_rh({300.0f, -900.0f, 400.0f}, {20.0f, 40.0f, 90.0f}, {0.0f, 0.0f, 1.0f});
    v.tanHalfFovY = std::tan(0.5f * 0.8f);
    v.aspect = 16.0f / 9.0f;
    v.nearYd = 0.25f;
    v.farYd = 1000.0f;
    const Vector3f sun = {0.4f, 0.2f, -0.5f};
    const wow::WowShadowSettings s = wow::WowShadowQuality(wow::kWowShadowQualityUltra);
    const wow::WowCascades c = wow::WowComputeCascades(v, sun, s);

    REQUIRE(c.count == 3);
    CHECK(c.layer[0].nearYd == 0.25f);
    CHECK(c.layer[0].farYd == Approx(20.0f));
    // Blended cascades start 5% inside the previous one.
    CHECK(c.layer[1].nearYd == Approx(19.0f));
    CHECK(c.layer[2].nearYd == Approx(57.0f));
    CHECK(c.layer[2].farYd == Approx(180.0f));

    // The fit, worked independently: slice corners in world yards.
    const Matrix44f inv = Matrix44f::inverse(v.view);
    const f32 tanX = v.tanHalfFovY * v.aspect;
    for (u32 i = 0; i < c.count; ++i) {
        const wow::WowCascade& L = c.layer[i];
        Vector3f corners[8];
        Vector3f sum = {0.0f, 0.0f, 0.0f};
        u32 n = 0;
        for (f32 d : {L.nearYd, L.farYd})
            for (f32 sy : {-1.0f, 1.0f})
                for (f32 sx : {-1.0f, 1.0f}) {
                    corners[n] = Apply({sx * d * tanX * k, sy * d * v.tanHalfFovY * k, -d * k}, inv) * (1.0f / k);
                    sum = sum + corners[n++];
                }
        const Vector3f centre = sum * 0.125f;
        CHECK(L.centre.x == Approx(centre.x).margin(1e-3));
        CHECK(L.centre.y == Approx(centre.y).margin(1e-3));
        CHECK(L.centre.z == Approx(centre.z).margin(1e-3));
        f32 longest = 0.0f;
        for (const Vector3f& p : corners)
            longest = std::fmax(longest, (p - centre).length());
        CHECK(L.radius == Approx(std::ceil(longest * 16.0f) / 16.0f).margin(1e-4));
        CHECK(L.radius >= longest);

        // The eye stands r back along the light, which it looks along with +Z up:
        // the centre lands on the view axis at depth r.
        const Vector3f centreInLight = Apply(L.centre, L.lightView);
        CHECK(centreInLight.x == Approx(0.0f).margin(1e-3));
        CHECK(centreInLight.y == Approx(0.0f).margin(1e-3));
        CHECK(centreInLight.z == Approx(L.radius).margin(1e-3));
        const Vector3f right = {L.lightView.data[0][0], L.lightView.data[1][0], L.lightView.data[2][0]};
        CHECK(right.z == Approx(0.0f).margin(1e-6));

        // Depth 0.1 to 2r; the world origin falls on a whole texel.
        const Vector3f centreClip = Apply(L.centre * k, L.worldToClip);
        CHECK(centreClip.z == Approx((L.radius - 0.1f) / (2.0f * L.radius - 0.1f)).margin(1e-4));
        const Vector3f origin = Apply({0.0f, 0.0f, 0.0f}, L.lightView * L.projection);
        const f32 px = origin.x * 1024.0f;
        const f32 py = origin.y * 1024.0f;
        CHECK(std::fabs(px - std::round(px)) < 2e-2f);
        CHECK(std::fabs(py - std::round(py)) < 2e-2f);
        // Snapping moves the map by under a texel.
        CHECK(std::fabs(centreClip.x) <= 1.0f / 1024.0f + 1e-4f);
        CHECK(std::fabs(centreClip.y) <= 1.0f / 1024.0f + 1e-4f);
    }
    // The interior layer copies cascade 0.
    CHECK(c.layer[3].radius == c.layer[0].radius);
    CHECK(c.layer[3].worldToClip.data[3][0] == c.layer[0].worldToClip.data[3][0]);

    // Without blending, a cascade starts where the last ended.
    wow::WowShadowSettings hard = s;
    hard.blendCascades = false;
    CHECK(wow::WowComputeCascades(v, sun, hard).layer[1].nearYd == Approx(20.0f));
}

TEST_CASE("WoW cascades gather casters from the slice's x/y and far behind the light's eye", "[wow][shadow]") {
    wow::WowShadowView v;
    v.unitsPerYard = 100.0f;
    v.view = Matrix44f::look_at_rh({300.0f, -900.0f, 400.0f}, {20.0f, 40.0f, 90.0f}, {0.0f, 0.0f, 1.0f});
    v.tanHalfFovY = std::tan(0.5f * 0.8f);
    v.aspect = 16.0f / 9.0f;
    v.nearYd = 0.25f;
    v.farYd = 1000.0f;
    const wow::WowCascades c =
        wow::WowComputeCascades(v, {0.4f, 0.2f, -0.5f}, wow::WowShadowQuality(wow::kWowShadowQualityUltra));
    REQUIRE(c.count == 3);
    const f32 last = c.layer[c.count - 1].radius;
    for (u32 i = 0; i < c.count; ++i) {
        const wow::WowCascade& L = c.layer[i];
        CHECK(L.casterMin.x == Approx(L.radius * L.ndcMin.x));
        CHECK(L.casterMax.y == Approx(L.radius * L.ndcMax.y));
        CHECK(L.casterMin.z == Approx(L.radius - 2.0f * last));
        CHECK(L.casterMax.z == Approx(2.0f * L.radius));
        // A small box at a point given in the look's yards.
        const Matrix44f toWorld = Matrix44f::inverse(L.lightView);
        const auto touches = [&](const Vector3f& inLight) {
            const Vector3f p = Apply(inLight, toWorld);
            const Vector3f h = {0.01f, 0.01f, 0.01f};
            return wow::WowCascadeTouches(L, p - h, p + h);
        };
        CHECK(touches({0.0f, 0.0f, L.radius}));
        CHECK_FALSE(touches({L.casterMax.x + 1.0f, 0.0f, L.radius}));
        CHECK_FALSE(touches({0.0f, L.casterMin.y - 1.0f, L.radius}));
        // Behind the light's eye still casts, out to 2·r_last before the centre.
        CHECK(touches({0.0f, 0.0f, L.casterMin.z + 1.0f}));
        CHECK_FALSE(touches({0.0f, 0.0f, L.casterMin.z - 1.0f}));
        CHECK_FALSE(touches({0.0f, 0.0f, L.casterMax.z + 1.0f}));
    }
}

TEST_CASE("WoW's shadow mask block is 12.1's cb1, row for row", "[wow][shadow]") {
    wow::WowShadowView v;
    const f32 k = 100.0f;
    v.unitsPerYard = k;
    v.view = Matrix44f::look_at_rh({300.0f, -900.0f, 400.0f}, {20.0f, 40.0f, 90.0f}, {0.0f, 0.0f, 1.0f});
    v.tanHalfFovY = std::tan(0.4f);
    v.aspect = 16.0f / 9.0f;
    v.nearYd = 0.25f;
    const Vector3f sun = {0.4f, 0.2f, -0.5f};
    const wow::WowShadowSettings ultra = wow::WowShadowQuality(wow::kWowShadowQualityUltra);
    const wow::WowCascades c = wow::WowComputeCascades(v, sun, ultra);
    const wow::WowShadowMaskBlock b = wow::WowBuildShadowMaskBlock(c, ultra, v.view, k, true);

    // [46] the layers and the interior, as ints; [47] (AO, ray-traced, blend);
    // [48] the taps as an int; [30..45] the 32-tap disk over the size.
    CHECK(std::bit_cast<u32>(b.row[46].x) == 4u);
    CHECK(std::bit_cast<u32>(b.row[46].y) == 1u);
    CHECK(b.row[47].x == 1.0f);
    CHECK(b.row[47].y == 0.0f);
    CHECK(b.row[47].z == 1.0f);
    CHECK(std::bit_cast<u32>(b.row[48].x) == 32u);
    CHECK(b.row[30].x == Approx(0.0177294407f / 2048.0f));
    CHECK(b.row[45].w == Approx(0.849917829f / 2048.0f));
    wow::WowShadowSettings hard = ultra;
    hard.soft = false;
    const wow::WowShadowMaskBlock h = wow::WowBuildShadowMaskBlock(c, hard, v.view, k, false);
    CHECK(std::bit_cast<u32>(h.row[48].x) == 5u);
    CHECK(h.row[30].x == Approx(-0.942016244f / 2048.0f));
    CHECK(h.row[31].w == Approx(0.293877602f / 2048.0f));
    CHECK(h.row[32].x == 0.0f);
    CHECK(h.row[47].x == 0.0f);

    for (u32 j = 0; j <= c.count; ++j) {
        const wow::WowCascade& L = c.layer[j];
        // A point in 12.1's view space (yards, +z forward) reaches the layer's
        // clip space, flipped in y, as the world point does through worldToClip.
        const Vector3f world = L.centre + Vector3f{3.0f, -2.0f, 1.5f};
        const Vector3f ours = Apply(world * k, v.view);
        const float p[4] = {ours.x / k, ours.y / k, -ours.z / k, 1.0f};
        float clip[4];
        for (u32 r = 0; r < 4; ++r) {
            const auto& row = b.row[6 * j + r];
            clip[r] = row.x * p[0] + row.y * p[1] + row.z * p[2] + row.w * p[3];
        }
        const Vector3f expect = Apply(world * k, L.worldToClip);
        CHECK(clip[0] / clip[3] == Approx(expect.x).margin(1e-3));
        CHECK(clip[1] / clip[3] == Approx(-expect.y).margin(1e-3));
        CHECK(clip[2] / clip[3] == Approx(expect.z).margin(1e-3));
        CHECK(b.row[6 * j + 5].x == L.farYd);
        CHECK(b.row[6 * j + 5].y == L.radius);
        // The bounds sit in [0, 1] and span the slice's footprint.
        const auto& uv = b.row[6 * j + 4];
        CHECK(uv.x >= 0.0f);
        CHECK(uv.z <= 1.0f);
        CHECK(uv.x < uv.z);
        CHECK(uv.y < uv.w);
        CHECK(uv.x <= (L.ndcMin.x + 1.0f) * 0.5f + 1e-6f);
        CHECK(uv.z >= (L.ndcMax.x + 1.0f) * 0.5f - 1e-6f);
        // Each side opens to the map's edge toward where the point a yard ahead
        // of the camera lands (CSM_BuildShaderConstants).
        const f32 w = b.row[6 * j + 3].z + b.row[6 * j + 3].w;
        const f32 ax = (b.row[6 * j + 0].z + b.row[6 * j + 0].w) / w;
        const f32 ay = (b.row[6 * j + 1].z + b.row[6 * j + 1].w) / w;
        CHECK(uv.x == Approx(ax < 0.0f ? 0.0f : (L.ndcMin.x + 1.0f) * 0.5f));
        CHECK(uv.z == Approx(ax > 0.0f ? 1.0f : (L.ndcMax.x + 1.0f) * 0.5f));
        CHECK(uv.y == Approx(ay < 0.0f ? 0.0f : 0.5f - L.ndcMax.y * 0.5f));
        CHECK(uv.w == Approx(ay > 0.0f ? 1.0f : 0.5f - L.ndcMin.y * 0.5f));
    }

    // The steepened light, in 12.1's view.
    const Vector3f l = c.light;
    const Vector3f lv = {l.x * v.view.data[0][0] + l.y * v.view.data[1][0] + l.z * v.view.data[2][0],
                         l.x * v.view.data[0][1] + l.y * v.view.data[1][1] + l.z * v.view.data[2][1],
                         l.x * v.view.data[0][2] + l.y * v.view.data[1][2] + l.z * v.view.data[2][2]};
    CHECK(b.row[49].x == Approx(lv.x));
    CHECK(b.row[49].y == Approx(lv.y));
    CHECK(b.row[49].z == Approx(-lv.z));
}

TEST_CASE("WoW's mask takes the first three cloud layers, from shadow mode 2", "[wow][shadow]") {
    std::vector<wow::WowCloudLayer> clouds(4);
    clouds[0].texture = 1;
    clouds[0].intensity = 0.75f;
    clouds[0].scale = 400.0f;
    clouds[0].offset = {3.0f, -4.0f};
    clouds[1].texture = 2;
    clouds[1].intensity = 0.2f;
    clouds[1].scale = 0.5f; // under a yard: 1/1
    clouds[2].intensity = 0.9f; // loading: 1 over black
    clouds[3].texture = 4;
    clouds[3].intensity = 0.6f;
    const auto loaded = [](const wow::WowCloudLayer& c) { return c.texture != 0; };
    const f32 k = 2.0f;
    const Matrix44f view = Matrix44f::look_at_rh({30.0f, -90.0f, 40.0f}, {2.0f, 4.0f, 9.0f}, {0.0f, 0.0f, 1.0f});
    const whiteout::Vector2f place = {100.0f, 200.0f};

    // Fair has no clouds: every layer 0 over black.
    const wow::WowCloudBlock off = wow::WowBuildCloudBlock(clouds, 1, view, k, place, loaded);
    for (u32 i = 0; i < 3; ++i) {
        CHECK(off.row[2 + i].x == 0.0f);
        CHECK(off.row[2 + i].y == 1.0f);
        CHECK(off.layer[i] == nullptr);
    }
    CHECK(off.row[0].x == 0.0f);
    CHECK(off.row[1].w == 0.0f);

    const wow::WowCloudBlock b = wow::WowBuildCloudBlock(clouds, 2, view, k, place, loaded);
    // Rows 0-1 take a point in 12.1's view (yards, +z forward) to the game's x and y.
    const Vector3f world = {6.0f, -4.0f, 10.0f};
    const Vector3f ours = Apply(world, view);
    const float p[4] = {ours.x / k, ours.y / k, -ours.z / k, 1.0f};
    const auto dot = [&p](const whiteout::Vector4f& r) { return r.x * p[0] + r.y * p[1] + r.z * p[2] + r.w * p[3]; };
    CHECK(dot(b.row[0]) == Approx(world.x / k + place.x));
    CHECK(dot(b.row[1]) == Approx(world.y / k + place.y));
    CHECK(b.layer[0] == &clouds[0]);
    CHECK(b.row[2].x == 0.75f);
    CHECK(b.row[2].y == Approx(1.0f / 400.0f));
    CHECK(b.row[2].z == 3.0f);
    CHECK(b.row[2].w == -4.0f);
    CHECK(b.row[3].x == 0.2f);
    CHECK(b.row[3].y == 1.0f);
    CHECK(b.layer[2] == nullptr);
    CHECK(b.row[4].x == 1.0f);
    CHECK(b.row[4].y == 1.0f);
    CHECK(b.row[4].z == 0.0f);
}

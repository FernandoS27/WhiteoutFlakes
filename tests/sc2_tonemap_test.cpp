// StarCraft II's tonemap and light rigs, device-free: pstonemap.fx's five
// operators at sample points, their inverses, the background clear through
// the whole resolve, and the lightdata.xml reader's layering on a synthetic
// catalog.

#include "io/sc2/sc2_light_data.h"
#include "renderer/core/tonemap_math.h"
#include "renderer/profiles/sc2_heroes/sc2_light_rig.h"
#include "renderer/render_settings.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/coordinate_system.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace whiteout::flakes::renderer;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
namespace wio = whiteout::flakes::io;

namespace {

// sc2_tonemap.slang's resolve, on one pixel: a scene colour (gamma-space
// light, or linear when the curve says so) to the display colour the operator
// gives it.
void Resolve(const core::DisplayCurve& c, const f32 scene[3], f32 out[3]) {
    f32 g[3];
    for (int k = 0; k < 3; ++k)
        g[k] = c.sc2SceneLinear ? std::pow(scene[k], 1.0f / core::kSc2Gamma) : scene[k];
    const f32 L = core::kSc2LumR * g[0] + core::kSc2LumG * g[1] + core::kSc2LumB * g[2];
    const f32 grey = c.sc2Operator != 0 ? std::max(L - core::kSc2WhiteShift, 0.0f) / L : 0.0f;
    const f32 m = core::Sc2Tonemap(L, c.sc2Operator, c.exposure, c.sc2WhitePoint, c.sc2Contrast);
    f32 p[3];
    for (int k = 0; k < 3; ++k)
        p[k] = (g[k] + (L - g[k]) * grey) * m / L;
    if (c.sc2Grade)
        c.sc2Grade->Apply(p, out);
    else
        std::copy(p, p + 3, out);
}

// The gradings of the lights the viewer falls back to, and one that uses
// every other field.
core::Sc2Grade DefaultLightGrade() {
    core::Sc2Grade g;
    g.colorize = true;
    g.contrast = 1.06f;
    g.hue = 0.08f;
    g.saturation = 0.22f;
    g.blend = 0.3f;
    return g;
}

core::Sc2Grade KingsCrestGrade() {
    core::Sc2Grade g;
    g.colorize = true;
    g.inputHigh = 0.975f;
    g.blend = 0.0f;
    return g;
}

core::Sc2Grade MadeGrade() {
    core::Sc2Grade g;
    g.inputLow = 0.05f;
    g.inputHigh = 0.9f;
    g.inputGamma = 0.95f;
    g.outputLow = 0.02f;
    g.outputHigh = 0.97f;
    g.brightness = 1.1f;
    g.contrast = 1.2f;
    g.hue = 0.9f;
    g.saturation = -0.1f;
    g.lightness = 0.03f;
    return g;
}

} // namespace

TEST_CASE("Each operator matches pstonemap.fx at sample points", "[sc2-tonemap]") {
    // Exposure 1.6 and white point 1.85, DefaultLight's; float64 references.
    const f32 L[5] = {0.05f, 0.25f, 0.5f, 1.0f, 2.0f};
    const f32 expected[5][5] = {
        {0.0758055f, 0.3191068f, 0.5483321f, 0.9030736f, 1.4742774f}, // Reinhard
        {0.0768837f, 0.3296800f, 0.5506710f, 0.7981035f, 0.9592378f}, // exponential
        {0.0510618f, 0.2335331f, 0.4243435f, 0.7254201f, 1.1497636f}, // logarithmic
        {0.05f, 0.25f, 0.5f, 1.0f, 2.0f},                             // linear
        {0.0401394f, 0.2756249f, 0.5734769f, 0.8517463f, 0.9629060f}, // Filmic
    };
    for (u8 op = 0; op < 5; ++op)
        for (int i = 0; i < 5; ++i)
            CHECK_THAT(core::Sc2Tonemap(L[i], op, 1.6f, 1.85f), WithinAbs(expected[op][i], 2e-6));
}

TEST_CASE("Each operator's inverse lands back on its luminance", "[sc2-tonemap]") {
    for (u8 op = 0; op < 5; ++op) {
        for (const f32 L : {0.02f, 0.3f, 0.9f, 1.7f}) {
            const f32 y = core::Sc2Tonemap(L, op, 1.45f, 2.0f);
            CHECK_THAT(core::Sc2TonemapInverse(y, op, 1.45f, 2.0f), WithinAbs(L, 2e-4 * (1.0f + L)));
        }
    }
}

TEST_CASE("A background colour clears to what the resolve hands back as itself", "[sc2-tonemap]") {
    // In the game's gamma-space scene, and in a linear one.
    for (const bool linear : {false, true}) {
        for (u8 op = 0; op < 5; ++op) {
            INFO("linear " << linear << " operator " << int(op));
            core::DisplayCurve c;
            c.kind = core::DisplayCurve::Kind::Sc2;
            c.exposure = 1.6f;
            c.sc2Operator = op;
            c.sc2WhitePoint = 1.85f;
            c.sc2SceneLinear = linear;
            f32 scene[3] = {0.25f, 0.4f, 0.6f};
            core::HdrClearColorFor(c, scene);
            f32 display[3];
            Resolve(c, scene, display);
            CHECK_THAT(display[0], WithinAbs(0.25f, 1e-4));
            CHECK_THAT(display[1], WithinAbs(0.4f, 1e-4));
            CHECK_THAT(display[2], WithinAbs(0.6f, 1e-4));
        }
    }
}

TEST_CASE("The contrast bends the luminance ahead of every operator but Filmic", "[sc2-tonemap]") {
    for (u8 op = 0; op < 5; ++op) {
        INFO("operator " << int(op));
        const f32 bent = core::Sc2Tonemap(0.4f, op, 1.6f, 1.85f, 1.3f);
        CHECK_THAT(bent, WithinAbs(core::Sc2Tonemap(op < 4 ? std::pow(0.4f, 1.3f) : 0.4f, op, 1.6f, 1.85f), 1e-6));
        CHECK_THAT(core::Sc2TonemapInverse(bent, op, 1.6f, 1.85f, 1.3f), WithinAbs(0.4f, 1e-4));
    }
}

TEST_CASE("A light's grading makes the game's colour map", "[sc2-tonemap]") {
    // From the game's own fill (sc2.i64 4.8, 0x102837B40), worked in float64:
    // a colour through the function, and through the map the shader reads.
    const f32 in[6][3] = {{0.0f, 0.0f, 0.0f}, {0.5f, 0.5f, 0.5f}, {0.8f, 0.3f, 0.1f},
                          {0.2f, 0.4f, 0.7f}, {1.0f, 1.0f, 1.0f}, {0.05f, 0.6f, 0.55f}};
    struct Want {
        core::Sc2Grade grade;
        f32 color[6][3];
        f32 map[6][3];
    };
    const Want wants[] = {
        {DefaultLightGrade(),
         {{0.0f, 0.0f, 0.0f}, {0.51129f, 0.47837f, 0.44798f}, {0.6908f, 0.32773f, 0.1671f},
          {0.29045f, 0.39445f, 0.56745f}, {1.0f, 1.0f, 1.0f}, {0.14391f, 0.48295f, 0.43098f}},
         {{0.0f, 0.0f, 0.0f}, {0.51373f, 0.47843f, 0.45098f}, {0.6938f, 0.32947f, 0.16784f},
          {0.29176f, 0.39602f, 0.56941f}, {0.94118f, 0.93725f, 0.93333f}, {0.1451f, 0.48549f, 0.43209f}}},
        {KingsCrestGrade(),
         {{0.0f, 0.0f, 0.0f}, {0.51282f, 0.51282f, 0.51282f}, {0.82051f, 0.30769f, 0.10256f},
          {0.20513f, 0.41026f, 0.71795f}, {1.0f, 1.0f, 1.0f}, {0.05128f, 0.61538f, 0.5641f}},
         {{0.0f, 0.0f, 0.0f}, {0.51373f, 0.51373f, 0.51373f}, {0.82275f, 0.30902f, 0.10275f},
          {0.20596f, 0.41123f, 0.72188f}, {0.96471f, 0.96471f, 0.96471f}, {0.0502f, 0.61804f, 0.56706f}}},
        {MadeGrade(),
         {{0.04025f, 0.04025f, 0.04025f}, {0.40087f, 0.40087f, 0.40087f}, {0.56297f, 0.10812f, 0.25107f},
          {0.18269f, 0.48841f, 0.48841f}, {1.0f, 1.0f, 1.0f}, {0.0501f, 0.34465f, 0.14115f}},
         {{0.03922f, 0.03922f, 0.03922f}, {0.40392f, 0.40392f, 0.40392f}, {0.56737f, 0.1098f, 0.25324f},
          {0.18275f, 0.48238f, 0.48238f}, {1.0f, 1.0f, 1.0f}, {0.05129f, 0.34698f, 0.14268f}}},
    };
    for (const Want& want : wants) {
        const core::Sc2GradeTable table(want.grade);
        for (int i = 0; i < 6; ++i) {
            f32 color[3], map[3];
            core::Sc2GradeColor(want.grade, in[i], color);
            table.Apply(in[i], map);
            for (int k = 0; k < 3; ++k) {
                INFO("colour " << i << " channel " << k);
                CHECK_THAT(color[k], WithinAbs(want.color[i][k], 2e-5));
                CHECK_THAT(map[k], WithinAbs(want.map[i][k], 2e-5));
            }
        }
    }
    // Ungraded, a colour leaves as it came, but nothing past 240.
    const core::Sc2GradeTable plain{core::Sc2Grade{}};
    f32 white[3], mid[3];
    plain.Apply(in[4], white);
    plain.Apply(in[3], mid);
    CHECK_THAT(white[0], WithinAbs(240.0 / 255.0, 1e-6));
    for (int k = 0; k < 3; ++k)
        CHECK_THAT(mid[k], WithinAbs(in[3][k], 0.004));
}

TEST_CASE("A background colour comes back through every light's grading", "[sc2-tonemap]") {
    // The viewer's own backgrounds, dark to light, and a tinted one.
    const f32 picks[][3] = {{0.0f, 0.0f, 0.0f}, {0.11f, 0.11f, 0.12f}, {0.2f, 0.22f, 0.27f}, {0.25f, 0.4f, 0.6f},
                            {0.5f, 0.5f, 0.5f}, {0.7f, 0.7f, 0.7f},    {0.9f, 0.9f, 0.9f}};
    for (const core::Sc2Grade& grade : {core::Sc2Grade{}, DefaultLightGrade(), KingsCrestGrade()}) {
        const core::Sc2GradeTable table(grade);
        for (u8 op = 0; op < 5; ++op) {
            core::DisplayCurve c;
            c.kind = core::DisplayCurve::Kind::Sc2;
            c.exposure = 1.6f;
            c.sc2Operator = op;
            c.sc2WhitePoint = 1.85f;
            c.sc2Contrast = grade.contrast;
            c.sc2Grade = &table;
            for (const auto& pick : picks) {
                INFO("operator " << int(op) << " pick " << pick[0] << " " << pick[1] << " " << pick[2]);
                f32 scene[3] = {pick[0], pick[1], pick[2]};
                core::HdrClearColorFor(c, scene);
                f32 display[3] = {};
                if (scene[0] + scene[1] + scene[2] > 0.0f)
                    Resolve(c, scene, display);
                for (int k = 0; k < 3; ++k)
                    CHECK_THAT(display[k], WithinAbs(pick[k], 0.5 / 255.0));
            }
        }
    }
}

TEST_CASE("The game's scene is gamma-space light: the clear is the operator's inverse alone",
          "[sc2-tonemap]") {
    core::DisplayCurve c;
    c.kind = core::DisplayCurve::Kind::Sc2;
    c.exposure = 1.6f;
    c.sc2Operator = 4;
    c.sc2WhitePoint = 1.85f;
    REQUIRE_FALSE(c.sc2SceneLinear);
    f32 gamma[3] = {0.5f, 0.5f, 0.5f};
    core::HdrClearColorFor(c, gamma);
    c.sc2SceneLinear = true;
    f32 linear[3] = {0.5f, 0.5f, 0.5f};
    core::HdrClearColorFor(c, linear);
    // A grey's luminance is the grey; the linear scene holds that value to the 2.2.
    const f32 want = core::Sc2TonemapInverse(0.5f * (core::kSc2LumR + core::kSc2LumG + core::kSc2LumB),
                                             4, 1.6f, 1.85f) /
                     (core::kSc2LumR + core::kSc2LumG + core::kSc2LumB);
    CHECK_THAT(gamma[0], WithinRel(want, 1e-5f));
    CHECK_THAT(linear[0], WithinRel(std::pow(want, core::kSc2Gamma), 1e-5f));
}

TEST_CASE("A mark keeps its hue and needs no scene value past 1", "[sc2-tonemap]") {
    for (const bool linear : {false, true}) {
        INFO("linear " << linear);
        core::DisplayCurve c;
        c.kind = core::DisplayCurve::Kind::Sc2;
        c.exposure = 1.0f;
        c.sc2Operator = 4;
        c.sc2SceneLinear = linear;
        f32 orange[3] = {1.0f, 0.5f, 0.0f};
        core::HdrMarkColorFor(c, orange);
        CHECK(orange[0] <= 1.0f + 1e-5f);
        f32 display[3];
        Resolve(c, orange, display);
        CHECK_THAT(display[1] / display[0], WithinAbs(0.5f, 1e-3));
        CHECK_THAT(display[2], WithinAbs(0.0f, 1e-6));
    }
}

TEST_CASE("The ACES curve keeps its own clear", "[sc2-tonemap]") {
    f32 rgb[3] = {0.2f, 0.5f, 0.8f};
    core::HdrClearColorFor(core::DisplayCurve::Aces(1.3f), rgb);
    CHECK(rgb[0] == core::HdrForDisplay(0.2f, 1.3f));
    CHECK(rgb[1] == core::HdrForDisplay(0.5f, 1.3f));
    CHECK(rgb[2] == core::HdrForDisplay(0.8f, 1.3f));
}

// Diablo II Resurrected's SDR display transform (d2r_tonemap.slang), whose
// table the game builds in cs_generate_sdr_lut_c: a grey under the knee (0.42)
// comes out as itself, the shoulder reaches white near 1.17, and the clear
// behind a background colour resolves back to that colour.
// wc3_present.slang: exposure, a cut at 1, the sRGB encode.
TEST_CASE("Warcraft III's scene leaves without a curve, and its clear comes back", "[wc3-tonemap]") {
    core::DisplayCurve c;
    c.kind = core::DisplayCurve::Kind::Linear;
    for (const f32 exposure : {1.0f, 0.5f, 2.0f}) {
        c.exposure = exposure;
        for (int step = 0; step <= 255; step += 5) {
            const f32 d = static_cast<f32>(step) / 255.0f;
            f32 rgb[3] = {d, d * 0.5f, 0.0f};
            core::HdrClearColorFor(c, rgb);
            CHECK_THAT(core::detail::SrgbEncode(rgb[0] * exposure), WithinAbs(d, 1e-4));
            CHECK_THAT(core::detail::SrgbEncode(rgb[1] * exposure), WithinAbs(d * 0.5f, 1e-4));
            CHECK(rgb[2] == 0.0f);
        }
    }
    // A mark never needs a scene value past 1, where bloom would take it.
    c.exposure = 0.25f;
    f32 mark[3] = {1.0f, 0.5f, 0.0f};
    core::HdrMarkColorFor(c, mark);
    CHECK_THAT(mark[0], WithinAbs(1.0, 1e-5));
    CHECK_THAT(mark[1], WithinAbs(core::SrgbToLinear(0.5f), 1e-5));
}

TEST_CASE("D2R's display transform passes a mid grey and rolls off at white", "[d2r-tonemap]") {
    for (const f32 g : {0.02f, 0.18f, 0.4f}) {
        const f32 in[3] = {g, g, g};
        f32 out[3];
        core::D2rDisplay(in, out);
        for (const f32 v : out)
            CHECK_THAT(v, WithinRel(g, 0.01f));
    }
    const f32 bright[3] = {1.0f, 1.0f, 1.0f};
    f32 out[3];
    core::D2rDisplay(bright, out);
    CHECK_THAT(out[0], WithinAbs(0.896f, 0.002f)); // on the shoulder

    const f32 white[3] = {1.3f, 1.3f, 1.3f};
    core::D2rDisplay(white, out);
    CHECK_THAT(out[0], WithinAbs(1.0f, 1e-6));
}

TEST_CASE("D2R's clear resolves back to the background colour", "[d2r-tonemap]") {
    core::DisplayCurve curve = core::DisplayCurve::Aces(1.0f);
    curve.kind = core::DisplayCurve::Kind::D2r;
    const f32 background[3] = {0.2f, 0.22f, 0.27f};
    f32 scene[3] = {background[0], background[1], background[2]};
    core::HdrClearColorFor(curve, scene);
    f32 display[3];
    core::D2rDisplay(scene, display);
    for (int k = 0; k < 3; ++k)
        CHECK_THAT(display[k], WithinAbs(core::SrgbToLinear(background[k]), 1e-4));
}

// Synthetic, in the shipped files' spellings: <SLightInfo> defaults, a class
// default with an empty entry, a record with no parent=, a child, a second
// mod's field-by-field edit, attributes and X/Y/Z components.
constexpr const char* kCore = R"(<?xml version="1.0" encoding="us-ascii"?>
<Catalog>
    <SLightInfo>
        <AmbientColor value="0.1,0.2,0.3"/>
        <Param index="HDRExposure" value="2.000000"/>
        <Param index="HDRWhitePoint" value="3.000000"/>
        <UseSeparateDetailSSAO value="1"/>
        <Param index="AOOcclusionPower" value="2.500000"/>
        <DirectionalLight index="Key">
            <Color value="1.000000,1.000000,1.000000"/>
            <ColorMultiplier value="0.800000"/>
            <SpecularColor value="1.000000,1.000000,1.000000"/>
            <SpecColorMultiplier value="1.020000"/>
            <Direction value="-0.5,0.5,-0.7"/>
        </DirectionalLight>
        <DirectionalLight index="Back">
            <ColorMultiplier value="0.700000"/>
        </DirectionalLight>
    </SLightInfo>
    <CLight default="1" id="default">
        <TimePerDay value="24:00:00"/>
        <ToDInfoArray/>
    </CLight>
    <CLight id="Plain">
        <ToDInfoArray AmbientColor="0.4,0.5,0.6" Colorize="1">
            <Param index="HDRExposure" value="1.500000"/>
            <Param index="ColorizationContrast" value="1.250000"/>
            <Param index="ColorizationHue" value="0.600000"/>
            <DirectionalLight index="Key">
                <Color value="0.9,0.8,0.7"/>
                <Direction value="0.1,0.2,-0.9"/>
            </DirectionalLight>
            <DirectionalLight index="Fill" Color="0.3,0.3,0.6" ColorMultiplier="0.5" Direction="1,0,0"/>
        </ToDInfoArray>
        <ToDInfoArray>
            <Param index="HDRExposure" value="9.000000"/>
        </ToDInfoArray>
    </CLight>
    <CLight id="Child" parent="Plain">
        <ToDInfoArray index="0" OperatorHDR="4">
            <DirectionalLightShadows value="0"/>
            <UseSeparateDetailSSAO value="0"/>
            <Param index="AOFullOcclusion" value="0.050000"/>
        </ToDInfoArray>
        <AmbientEnvironmentMap value="Assets\Textures\cube.dds"/>
    </CLight>
</Catalog>
)";

constexpr const char* kLaterMod = R"(<?xml version="1.0" encoding="utf-8"?>
<Catalog>
  <CLight id="Plain">
    <ToDInfoArray index="0">
      <OperatorHDR value="3" />
      <DirectionalLight index="Key" ColorMultiplier="0.25">
        <Color X="0.5" Y="0.6" />
      </DirectionalLight>
    </ToDInfoArray>
  </CLight>
</Catalog>
)";

TEST_CASE("A record resolves through every layer below it", "[sc2-tonemap][sc2-lights]") {
    wio::Sc2LightCatalog catalog;
    catalog.Add(kCore);
    const auto plain = catalog.Resolve("Plain");
    REQUIRE(plain);
    // The entry's constructor: what no layer names.
    CHECK(plain->operatorHdr == 1);
    CHECK(plain->directionalLightShadows);
    CHECK_FALSE(plain->correctGamma);
    CHECK(plain->ambientEnvironmentMultiplier == 1.0f);
    CHECK(plain->colorize);
    CHECK(plain->back.color.x == 0.0f);
    // <SLightInfo>, under the record.
    CHECK(plain->key.colorMultiplier == 0.8f);
    CHECK(plain->Param("HDRWhitePoint") == 3.0f);
    CHECK(plain->back.colorMultiplier == 0.7f);
    // The record's own entry 0, and not its entry 1.
    CHECK(plain->Param("HDRExposure") == 1.5f);
    CHECK(plain->ambientColor.y == 0.5f);
    CHECK(plain->key.color.x == 0.9f);
    CHECK(plain->key.direction.z == -0.9f);
    CHECK(plain->fill.colorMultiplier == 0.5f);
    CHECK(plain->fill.color.z == 0.6f);
    CHECK(plain->fill.direction.x == 1.0f);

    const auto child = catalog.Resolve("Child");
    REQUIRE(child);
    CHECK(child->operatorHdr == 4);
    CHECK_FALSE(child->directionalLightShadows);
    CHECK(child->Param("HDRExposure") == 1.5f);
    CHECK(child->key.color.y == 0.8f);
    CHECK(plain->separateDetailSsao);
    CHECK_FALSE(child->separateDetailSsao);
    const auto ao = whiteout::flakes::renderer::profiles::sc2_heroes::RigFromLightInfo(*child).ao;
    CHECK_FALSE(ao.separateDetail);
    CHECK(ao.power == 2.5f);
    CHECK(ao.fullOcclusion == 0.05f);
    CHECK(ao.detailPower == 3.61f); // named nowhere: the core <SLightInfo>'s
    CHECK(child->ambientEnvironmentMap == "Assets\\Textures\\cube.dds");

    CHECK_FALSE(catalog.Resolve("Missing"));
}

TEST_CASE("A later mod edits a record field by field", "[sc2-tonemap][sc2-lights]") {
    wio::Sc2LightCatalog catalog;
    catalog.Add(kCore);
    catalog.Add(kLaterMod);
    const auto plain = catalog.Resolve("Plain");
    REQUIRE(plain);
    CHECK(plain->operatorHdr == 3);
    CHECK(plain->key.colorMultiplier == 0.25f);
    CHECK(plain->key.color.x == 0.5f);
    CHECK(plain->key.color.y == 0.6f);
    CHECK(plain->key.color.z == 0.7f); // Z unwritten: the core mod's
    CHECK(plain->Param("HDRExposure") == 1.5f);
    // A child of the edited record sees the edit.
    CHECK(catalog.Resolve("Child")->key.colorMultiplier == 0.25f);
}

TEST_CASE("A light with several times of day is blended between them", "[sc2-tonemap][sc2-lights]") {
    wio::Sc2LightCatalog catalog;
    // As KorhalTOD writes them: the first by index, the rest after it, out of order.
    catalog.Add(R"(<Catalog>
  <CLight default="1" id="default"><ToDInfoArray/></CLight>
  <CLight id="Day">
    <EditorCategories value="LightGroup:Tilesets"/>
    <ToDInfoArray index="0" TimeOfDay="08:00:00" AmbientColor="0.4,0,0"/>
    <ToDInfoArray TimeOfDay="06:00:00" AmbientColor="0.2,0,0" OperatorHDR="3"/>
    <ToDInfoArray AmbientColor="0.8,0,0"><TimeOfDay value="20:00:00"/></ToDInfoArray>
  </CLight>
  <CLight id="Still"><EditorCategories value="LightGroup:Tilesets"/><ToDInfoArray AmbientColor="0.3,0,0"/></CLight>
</Catalog>)");
    CHECK(catalog.Times("Day") == std::vector<whiteout::i32>{8 * 3600, 6 * 3600, 20 * 3600});
    CHECK(catalog.Daily() == std::vector<std::string>{"Day"});
    const auto red = [&](whiteout::u32 minutes) {
        return profiles::sc2_heroes::Sc2RigAt(catalog, "Day", minutes)->ambient.x;
    };
    CHECK(std::abs(red(6 * 60) - 0.2f) < 1e-5f);
    CHECK(std::abs(red(7 * 60) - 0.3f) < 1e-5f);
    CHECK(std::abs(red(8 * 60) - 0.4f) < 1e-5f);
    CHECK(std::abs(red(14 * 60) - 0.6f) < 1e-5f);
    CHECK(std::abs(red(20 * 60) - 0.8f) < 1e-5f);
    // Ten hours from the last to the first, over midnight.
    CHECK(std::abs(red(0) - 0.56f) < 1e-5f);
    // What cannot be in between is the nearer one's.
    CHECK(profiles::sc2_heroes::Sc2RigAt(catalog, "Day", 6 * 60 + 59)->tonemapOperator == 3);
    CHECK(profiles::sc2_heroes::Sc2RigAt(catalog, "Day", 7 * 60)->tonemapOperator == 1);
    CHECK(std::abs(profiles::sc2_heroes::Sc2RigAt(catalog, "Still", 900)->ambient.x - 0.3f) < 1e-5f);
    CHECK_FALSE(profiles::sc2_heroes::Sc2RigAt(catalog, "Missing", 0));
}

TEST_CASE("A map's ground and creep come from its terrain record") {
    wio::Sc2TerrainCatalog catalog;
    catalog.Add(R"(<?xml version="1.0"?><Catalog>
  <CTerrain default="1"><Lighting value="##id##"/><CreepBaseTexture value="Creep.dds"/><FogColor value="255,0,0,0"/></CTerrain>
  <CTerrainTex default="1" id="Wiz"><Texture value="A\##texId##.dds"/><Normalmap value="A\##texId##Normal.dds"/></CTerrainTex>
  <CTerrain id="Char">
    <BlendTextures value="CharDirt"/><BlendTextures value="CharMud"/>
    <FogEnabled value="1"/><FogColor value="255,255,51,0"/><FogDensity value="0.16"/><FogFalloff value="0.35"/>
    <FogStartingHeight value="-0.9"/>
  </CTerrain>
  <CTerrain id="Ice" parent="Char"><BlendTextures index="0" value="IceSnow"/><Lighting value="Frost"/><CreepBaseTexture value="Blue.dds"/></CTerrain>
  <CTerrainTex id="CharDirt"><Texture value="Char_Dirt.dds"/><Normalmap value="Char_DirtNormal.dds"/></CTerrainTex>
  <CTerrainTex id="IceSnow" parent="Wiz" texId="Snow"/>
  <CTerrain id="Bare"/>
</Catalog>)");
    const auto maps = catalog.All();
    REQUIRE(maps.size() == 2);
    const auto file = [](const wio::Sc2Terrain& t, wio::Sc2MapTexture which) {
        return t.textures[static_cast<std::size_t>(which)];
    };
    CHECK(maps[0].lighting == "Char");
    CHECK(file(maps[0], wio::Sc2MapTexture::GroundDiffuse) == "Char_Dirt.dds");
    CHECK(file(maps[0], wio::Sc2MapTexture::CreepBase) == "Creep.dds");
    CHECK(maps[0].fog.enabled);
    CHECK(maps[0].fog.color.x == 1.0f);
    CHECK(std::abs(maps[0].fog.color.y - 0.2f) < 1e-6f);
    CHECK(maps[0].fog.startHeight == -0.9f);
    CHECK(maps[1].lighting == "Frost");
    CHECK(file(maps[1], wio::Sc2MapTexture::GroundDiffuse) == R"(A\Snow.dds)");
    CHECK(file(maps[1], wio::Sc2MapTexture::GroundNormal) == R"(A\SnowNormal.dds)");
    CHECK(file(maps[1], wio::Sc2MapTexture::CreepBase) == "Blue.dds");
    CHECK(maps[1].fog.density == 0.16f);
}

TEST_CASE("A resolved record becomes the rig the frame uses", "[sc2-tonemap][sc2-lights]") {
    wio::Sc2LightCatalog catalog;
    catalog.Add(kCore);
    const auto rig = profiles::sc2_heroes::RigFromLightInfo(*catalog.Resolve("Child"));
    CHECK(rig.tonemapOperator == 4);
    CHECK(rig.exposure == 1.5f);
    CHECK(rig.whitePoint == 3.0f);
    CHECK(rig.keyMul == 0.8f);
    CHECK(rig.fillMul == 0.5f);
    // A direction turns with the models, which the renderer puts on its own axes.
    const auto child = catalog.Resolve("Child");
    for (const auto& [game, ours] : {std::pair{child->key.direction, rig.keyDir}, std::pair{child->fill.direction, rig.fillDir}}) {
        const auto d = CoordinateSystem::ConvertDirection(CoordSpace::Sc2, CoordSpace::Blizzard, game);
        CHECK(ours.x == d.x);
        CHECK(ours.y == d.y);
        CHECK(ours.z == d.z);
    }
    CHECK_FALSE(rig.keyShadows);
    CHECK_FALSE(rig.correctGamma);
    // The multipliers <SLightInfo> leaves unnamed take its shipped 1.
    CHECK(rig.hdrSpecMul == 1.0f);
    CHECK(rig.grade.colorize);
    CHECK(rig.grade.contrast == 1.25f);
    CHECK(rig.grade.hue == 0.6f);
    CHECK(rig.grade.inputHigh == 1.0f);
    CHECK(rig.grade.blend == 0.5f);
}

TEST_CASE("An Evt_Light's blend passes through the grading between", "[sc2-tonemap][sc2-lights]") {
    profiles::sc2_heroes::Sc2LightRig a, b;
    b.grade = DefaultLightGrade();
    const auto third = profiles::sc2_heroes::BlendSc2LightRigs(a, b, 0.25f);
    CHECK_THAT(third.grade.contrast, WithinAbs(1.015, 1e-6));
    CHECK_THAT(third.grade.saturation, WithinAbs(0.055, 1e-6));
    CHECK_FALSE(third.grade.colorize);
    CHECK(profiles::sc2_heroes::BlendSc2LightRigs(a, b, 1.0f).grade == b.grade);
}

TEST_CASE("No install lights with the transcribed core rigs", "[sc2-tonemap][sc2-lights]") {
    profiles::sc2_heroes::Sc2LightRigs rigs;
    rigs.SetContentProvider(nullptr, false);
    CHECK_FALSE(rigs.FromGame());
    CHECK(rigs.Rig(false).exposure == 1.6f);
    CHECK(rigs.Rig(false).tonemapOperator == 1);
    CHECK(rigs.Rig(false).grade == DefaultLightGrade());
    CHECK(rigs.Rig(true).keyMul == 1.799f);
    // Heroes' is King's Crest: a key from high above, not DefaultLight's.
    rigs.SetContentProvider(nullptr, true);
    CHECK(rigs.Heroes());
    CHECK(rigs.Rig(false).tonemapOperator == 4);
    CHECK(rigs.Rig(false).keyDir.z == -0.750919f);
    CHECK(rigs.Rig(false).grade == KingsCrestGrade());
    CHECK(rigs.Tilesets(true).empty());
}

namespace {

// Heroes' layering in miniature: core's DefaultLight is a tileset light,
// heroesdata rewrites it as a media rig and adds King's Crest; a UI light is
// no tileset's.
constexpr const char* kHeroesCore = R"(<?xml version="1.0" encoding="us-ascii"?>
<Catalog>
    <SLightInfo>
        <Param index="HDRExposure" value="2.350000"/>
    </SLightInfo>
    <CLight default="1" id="default">
        <ToDInfoArray/>
    </CLight>
    <CLight id="DefaultLight">
        <ToDInfoArray>
            <Param index="HDRExposure" value="1.600000"/>
        </ToDInfoArray>
        <EditorCategories value="LightGroup:Tilesets"/>
    </CLight>
    <CLight id="GlueBackground" parent="default">
        <ToDInfoArray>
            <Param index="HDRExposure" value="1.450000"/>
        </ToDInfoArray>
        <EditorCategories value="LightGroup:UI"/>
    </CLight>
</Catalog>
)";

constexpr const char* kHeroesData = R"(<?xml version="1.0" encoding="utf-8"?>
<Catalog>
  <CLight id="DefaultLight">
    <ToDInfoArray index="0">
      <Param index="HDRExposure" value="1.000000" />
    </ToDInfoArray>
  </CLight>
  <CLight id="StormKingsCrestALL" parent="default">
    <ToDInfoArray index="0" OperatorHDR="4">
      <Param index="HDRExposure" value="1.700000" />
    </ToDInfoArray>
    <EditorCategories value="LightGroup:Tilesets" />
  </CLight>
  <CLight id="agria" parent="default">
    <ToDInfoArray index="0">
      <Param index="HDRExposure" value="1.800000" />
    </ToDInfoArray>
    <EditorCategories value="LightGroup:Tilesets" />
  </CLight>
</Catalog>
)";

class HeldFiles final : public wio::IContentProvider {
public:
    std::map<std::string, std::string> files;

    wio::RequestId Request(const wio::ContentRef& ref, wio::CompletionCallback cb) override {
        wio::RequestResult result;
        if (const auto found = files.find(ref.path); found != files.end()) {
            result.ok = true;
            result.data.assign(found->second.begin(), found->second.end());
        }
        cb(std::move(result));
        return ++last_;
    }
    using wio::IContentProvider::Request;
    void Wait(wio::RequestId) override {}
    void Cancel(wio::RequestId) override {}
    void Pump() override {}

private:
    wio::RequestId last_ = wio::kInvalidRequestId;
};

} // namespace

TEST_CASE("The tileset lights are the records the editor files under Tilesets", "[sc2-tonemap][sc2-lights]") {
    wio::Sc2LightCatalog catalog;
    catalog.Add(kHeroesCore);
    catalog.Add(kHeroesData);
    // A later definition that names no category keeps the record's.
    CHECK(catalog.Tilesets() == std::vector<std::string>{"agria", "DefaultLight", "StormKingsCrestALL"});
}

TEST_CASE("Heroes lights with King's Crest until the host picks a tileset", "[sc2-tonemap][sc2-lights]") {
    HeldFiles install;
    install.files["mods/core.stormmod/base.stormdata/gamedata/lightdata.xml"] = kHeroesCore;
    install.files["mods/heroesdata.stormmod/base.stormdata/gamedata/lightdata.xml"] = kHeroesData;
    profiles::sc2_heroes::Sc2LightRigs rigs;
    rigs.SetContentProvider(&install, true);
    REQUIRE(rigs.FromGame());
    CHECK(rigs.Heroes());
    CHECK(rigs.Tilesets(true).size() == 3);
    CHECK(rigs.Tilesets(false).empty());
    CHECK(rigs.Rig(false).exposure == 1.7f);
    CHECK(rigs.Rig(false).tonemapOperator == 4);
    CHECK(rigs.Rig(false, "DefaultLight").exposure == 1.0f);
    CHECK(rigs.Rig(false, "agria").exposure == 1.8f);
    // Not a tileset light, and not in the install: the default.
    CHECK(rigs.Rig(false, "GlueBackground").exposure == 1.7f);
    CHECK(rigs.Rig(false, "Missing").exposure == 1.7f);
    CHECK(rigs.Rig(true).exposure == 1.45f);

    // Through the settings, which keep a pick per game.
    RenderSettings settings;
    settings.SetSc2TilesetLight(true, "agria");
    settings.SetSc2TilesetLight(false, "DefaultLight");
    CHECK(rigs.Rig(settings).exposure == 1.8f);
    settings.SetLightingMode(LightingMode::Glue);
    CHECK(rigs.Rig(settings).exposure == 1.45f);
}

TEST_CASE("An install with both games lists both, and lights with the model's", "[sc2-tonemap][sc2-lights]") {
    HeldFiles install;
    install.files["mods/core.sc2mod/base.sc2data/gamedata/lightdata.xml"] = kHeroesCore;
    install.files["mods/core.stormmod/base.stormdata/gamedata/lightdata.xml"] = kHeroesCore;
    install.files["mods/heroesdata.stormmod/base.stormdata/gamedata/lightdata.xml"] = kHeroesData;
    profiles::sc2_heroes::Sc2LightRigs rigs;
    rigs.SetContentProvider(&install, true);
    CHECK(rigs.Tilesets(false) == std::vector<std::string>{"DefaultLight"});
    CHECK(rigs.Tilesets(true).size() == 3);
    RenderSettings settings;
    settings.SetSc2TilesetLight(true, "agria");
    CHECK(rigs.Rig(settings).exposure == 1.8f);
    // The same install for a StarCraft II model: its own default.
    rigs.SetContentProvider(&install, false);
    CHECK_FALSE(rigs.Heroes());
    CHECK(rigs.Rig(settings).exposure == 1.6f);
}

TEST_CASE("An install with only the other game's mods answers as that game", "[sc2-tonemap][sc2-lights]") {
    HeldFiles install;
    install.files["mods/core.sc2mod/base.sc2data/gamedata/lightdata.xml"] = kHeroesCore;
    install.files["mods/liberty.sc2mod/base.sc2data/gamedata/lightdata.xml"] = kHeroesData;
    profiles::sc2_heroes::Sc2LightRigs rigs;
    rigs.SetContentProvider(&install, true);
    REQUIRE(rigs.FromGame());
    CHECK_FALSE(rigs.Heroes());
    CHECK(rigs.Tilesets(false).size() == 3);
    CHECK(rigs.Tilesets(true).empty());
    // StarCraft II's default, DefaultLight, and its pick, not Heroes'.
    CHECK(rigs.Rig(false).exposure == 1.0f);
    RenderSettings settings;
    settings.SetSc2TilesetLight(true, "agria");
    CHECK(rigs.Rig(settings).exposure == 1.0f);
    settings.SetSc2TilesetLight(false, "agria");
    CHECK(rigs.Rig(settings).exposure == 1.8f);
}

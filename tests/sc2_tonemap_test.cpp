// StarCraft II's tonemap and light rigs, device-free: pstonemap.fx's five
// operators at sample points, their inverses, the background clear through
// the whole resolve, and the lightdata.xml reader's layering on a synthetic
// catalog.

#include "io/sc2/sc2_light_data.h"
#include "renderer/core/tonemap_math.h"
#include "renderer/profiles/sc2_heroes/sc2_light_rig.h"

#include <cmath>
#include <string>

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
    const f32 m = core::Sc2Tonemap(L, c.sc2Operator, c.exposure, c.sc2WhitePoint);
    for (int k = 0; k < 3; ++k)
        out[k] = g[k] * m / L;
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

// Synthetic, in the shipped files' spellings: <SLightInfo> defaults, a class
// default with an empty entry, a record with no parent=, a child, a second
// mod's field-by-field edit, attributes and X/Y/Z components.
constexpr const char* kCore = R"(<?xml version="1.0" encoding="us-ascii"?>
<Catalog>
    <SLightInfo>
        <AmbientColor value="0.1,0.2,0.3"/>
        <Param index="HDRExposure" value="2.000000"/>
        <Param index="HDRWhitePoint" value="3.000000"/>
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

TEST_CASE("A resolved record becomes the rig the frame uses", "[sc2-tonemap][sc2-lights]") {
    wio::Sc2LightCatalog catalog;
    catalog.Add(kCore);
    const auto rig = profiles::sc2_heroes::RigFromLightInfo(*catalog.Resolve("Child"));
    CHECK(rig.tonemapOperator == 4);
    CHECK(rig.exposure == 1.5f);
    CHECK(rig.whitePoint == 3.0f);
    CHECK(rig.keyMul == 0.8f);
    CHECK(rig.fillMul == 0.5f);
    CHECK_FALSE(rig.keyShadows);
    CHECK_FALSE(rig.correctGamma);
    // The multipliers <SLightInfo> leaves unnamed take its shipped 1.
    CHECK(rig.hdrSpecMul == 1.0f);
}

TEST_CASE("No install lights with the transcribed core rigs", "[sc2-tonemap][sc2-lights]") {
    profiles::sc2_heroes::Sc2LightRigs rigs;
    rigs.SetContentProvider(nullptr, false);
    CHECK_FALSE(rigs.FromGame());
    CHECK(rigs.Rig(false).exposure == 1.6f);
    CHECK(rigs.Rig(false).tonemapOperator == 1);
    CHECK(rigs.Rig(true).keyMul == 1.799f);
}

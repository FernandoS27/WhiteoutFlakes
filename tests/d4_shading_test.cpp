// Diablo IV's shading pieces that need no device and no install: the display
// transform (core/d4_display.h), the split-sum table, the actor's dye block,
// the solid-texture read and the sun map's fit.

#include "renderer/core/d4_display.h"
#include "renderer/core/tonemap_math.h"
#include "renderer/profiles/diablo4/d4_actor_appearance.h"
#include "renderer/profiles/diablo4/d4_light_rig.h"
#include "renderer/profiles/diablo4/d4_material_block.h"

#include <whiteout/sno/d4/material.h>
#include <whiteout/sno/d4/player.h>
#include <whiteout/sno/d4/shader.h>
#include <whiteout/textures/texture.h>

#include <cmath>
#include <cstring>
#include <utility>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace whiteout::flakes::renderer;
using Catch::Matchers::WithinAbs;

// The game reads its identity table at i / 63 to build the display table and
// reads that at sat((log2(x + 2^-10) + 10) / 20): both between texel centres,
// so a grey under the shoulder comes out darker than itself. On the shoulder
// the read's neighbours are not grey, so the channels part. The values are
// the two reads modelled outside the program; the curve alone gives the input.
TEST_CASE("D4's display transform reads its table as the game does", "[d4-tonemap]") {
    struct Grey {
        f32 in, out[3];
    };
    for (const Grey& g : {Grey{0.05f, {0.045754f, 0.045759f, 0.045754f}},
                          Grey{0.2f, {0.190851f, 0.190851f, 0.190851f}},
                          Grey{1.0f, {0.813422f, 0.814090f, 0.816836f}}}) {
        const f32 in[3] = {g.in, g.in, g.in};
        f32 out[3];
        core::D4Display(in, out);
        for (int k = 0; k < 3; ++k)
            CHECK_THAT(out[k], WithinAbs(g.out[k], 2e-5));
    }
    const f32 black[3] = {0.0f, 0.0f, 0.0f};
    f32 out[3];
    core::D4Display(black, out);
    CHECK(out[0] == 0.0f);

    // Past the white level the brightest channel is held there, hue kept.
    const f32 hot[3] = {80.0f, 40.0f, 0.0f};
    const f32 held[3] = {20.0f, 10.0f, 0.0f};
    f32 a[3], b[3];
    core::D4Display(hot, a);
    core::D4Display(held, b);
    for (int k = 0; k < 3; ++k)
        CHECK_THAT(a[k], WithinAbs(b[k], 1e-4));
}

TEST_CASE("D4's clear resolves back to the background colour", "[d4-tonemap]") {
    core::DisplayCurve curve = core::DisplayCurve::Aces(core::kD4WeatherExposure);
    curve.kind = core::DisplayCurve::Kind::D4;
    const f32 background[3] = {0.2f, 0.22f, 0.27f};
    f32 scene[3] = {background[0], background[1], background[2]};
    core::HdrClearColorFor(curve, scene);
    const f32 exposed[3] = {scene[0] * curve.exposure, scene[1] * curve.exposure, scene[2] * curve.exposure};
    f32 display[3];
    core::D4Display(exposed, display);
    for (int k = 0; k < 3; ++k)
        CHECK_THAT(display[k], WithinAbs(core::SrgbToLinear(background[k]), 2e-4));
}

// The game's 256^2 split-sum table read with its linear clamp, modelled
// outside the program; the 64^2 table in the pass's constants keeps within
// 0.005 of it.
TEST_CASE("D4's split-sum table reads as the game's does", "[d4-lighting]") {
    using renderer::profiles::diablo4::D4SplitSumRead;
    struct Point {
        f32 roughness, nov, a, b;
    };
    for (const Point& p : {Point{0.251953f, 0.501953f, 0.900391f, 0.029816f},
                           Point{0.5f, 0.25f, 0.613525f, 0.061012f}, Point{0.8f, 0.9f, 0.533691f, 0.000288f},
                           Point{0.1f, 0.05f, 0.204159f, 0.623857f}, Point{0.05f, 0.01f, 0.045105f, 0.741916f}}) {
        f32 ab[2];
        D4SplitSumRead(p.roughness, p.nov, ab);
        CHECK_THAT(ab[0], WithinAbs(p.a, 5e-3));
        CHECK_THAT(ab[1], WithinAbs(p.b, 5e-3));
    }
}

TEST_CASE("A Diablo IV actor's dye block is off until a dye fills it", "[d4-dye]") {
    using renderer::profiles::diablo4::D4ActorAppearance;
    CHECK_FALSE(D4ActorAppearance::Off().On());

    sno::d4::Dye dye;
    for (usize i = 0; i < dye.colors.size(); ++i)
        dye.colors[i] = {0.1f * static_cast<f32>(i % 10), 0.5f, 0.25f, 1.0f};
    for (usize i = 0; i < dye.roughness.size(); ++i)
        dye.roughness[i] = 0.05f * static_cast<f32>(i);
    const D4ActorAppearance a = D4ActorAppearance::FromDye(dye);
    CHECK(a.On());
    CHECK(a.dye[29].x == dye.colors[29].x);
    CHECK(a.roughness[0].w == dye.roughness[3]);
    CHECK(a.roughness[1].w == dye.roughness[7]);
}

// The game sorts each layer's draws by the material's nSortPri plus the pass's
// offset, kept in 25 bits and read back signed (`sub_140C97940`), and draws
// layer 0 before layer 1, and layer 27 after it.
TEST_CASE("A Diablo IV draw's transparent plane is its layer, then its sort priority", "[d4-sort]") {
    namespace d4p = renderer::profiles::diablo4;
    const auto plane = [](i32 layer, i32 sortPri, i32 offset) {
        sno::d4::Material m;
        m.sortPriority = sortPri;
        sno::d4::ShaderPass pass;
        pass.layer = layer;
        pass.state.sortPriorityOffset = offset;
        const d4p::D4MaterialBlock b =
            d4p::BuildD4MaterialBlock(d4p::D4Family::VfxParticle, m, pass, nullptr, {}, {});
        return std::pair{b.sortPriority, d4p::D4TransparentPlane(b)};
    };
    CHECK(plane(1, 0, 0) == std::pair{0, 0});
    CHECK(plane(1, 3, -5).first == -2);
    CHECK(plane(1, (1 << 24) - 1, 1).first == -(1 << 24));
    // The lowest priority of a later layer still draws after the highest of an earlier one.
    CHECK(plane(0, (1 << 24) - 1, 0).second < plane(1, -(1 << 24), 0).second);
    CHECK(plane(1, (1 << 24) - 1, 0).second < plane(27, -(1 << 24), 0).second);
    CHECK(plane(0, (1 << 24) - 1, 0).second < plane(2, -(1 << 24), 0).second);
    CHECK(plane(2, (1 << 24) - 1, 0).second < plane(1, -(1 << 24), 0).second);
    CHECK(plane(14, 7, 0).second == 7);
}

// Any shader's model surface on a forward layer is a VFX mesh; the emissive
// layer 9 waits for its target.
TEST_CASE("A Diablo IV VFX mesh is any shader's on layers 0, 1, 2 and 27", "[d4-sort]") {
    namespace d4p = renderer::profiles::diablo4;
    const auto family = [](std::string_view name, i32 layer) {
        sno::d4::ShaderPass pass;
        pass.layer = layer;
        return d4p::D4FamilyOf(name, pass, sno::d4::Material{});
    };
    CHECK(family("vfx_actor_opaque_uber", 0) == d4p::D4Family::Vfx);
    CHECK(family("vfx_actor_blend_uber_unlit_noDOF", 27) == d4p::D4Family::Vfx);
    CHECK(family("actor_transparent_pbr", 0) == d4p::D4Family::Vfx);
    CHECK(family("igc_atmo_gradient", 27) == d4p::D4Family::Vfx);
    CHECK(family("ui_model_blend", 1) == d4p::D4Family::Vfx);
    CHECK(family("sky_dome", 2) == d4p::D4Family::Vfx);
    CHECK(family("IGC_POP_VAT_fire", 9) == d4p::D4Family::NotDrawn);
}

// Layer 14's particle, rope and trail shaders draw off the effects' records
// into the G-buffer; the same names elsewhere draw as their layer says.
TEST_CASE("A Diablo IV G-buffer particle or trail is its shader's in layer 14", "[d4-sort]") {
    namespace d4p = renderer::profiles::diablo4;
    const auto family = [](std::string_view name, i32 layer) {
        sno::d4::ShaderPass pass;
        pass.layer = layer;
        return d4p::D4FamilyOf(name, pass, sno::d4::Material{});
    };
    CHECK(family("vfx_particle_gBuffer_uber_lit", 14) == d4p::D4Family::GBufferParticle);
    CHECK(family("particle_pbr", 14) == d4p::D4Family::GBufferParticle);
    CHECK(family("vfx_hollow_goop_puddle_proc_particle", 14) == d4p::D4Family::GBufferParticle);
    CHECK(family("vfx_ropeOrTrail_gbuffer_uber_lit_pbr_pbrTex", 14) == d4p::D4Family::GBufferTrail);
    CHECK(family("vfx_hatred_trail", 14) == d4p::D4Family::GBufferTrail);
    CHECK(family("vfx_particle_gBuffer_uber_lit", 22) == d4p::D4Family::NotDrawn);
    CHECK(family("vfx_hatred_trail", 1) == d4p::D4Family::Vfx);
    CHECK(d4p::D4ReadsEffectRecord(d4p::D4Family::GBufferTrail));
}

// Layer 22's (gsoft) and 18's (the water) model surfaces lay over the G-buffer;
// the gSoft particle is a G-buffer particle laid in 22.
TEST_CASE("A Diablo IV G-buffer blend is a model surface in layers 22 and 18", "[d4-sort]") {
    namespace d4p = renderer::profiles::diablo4;
    const auto family = [](std::string_view name, i32 layer) {
        sno::d4::ShaderPass pass;
        pass.layer = layer;
        return d4p::D4FamilyOf(name, pass, sno::d4::Material{});
    };
    CHECK(family("item_gsoft", 22) == d4p::D4Family::GBufferBlend);
    CHECK(family("scene_def_gsoft_basic", 22) == d4p::D4Family::GBufferBlend);
    CHECK(family("procgen_water_golem", 18) == d4p::D4Family::GBufferBlend);
    CHECK(family("vfx_particle_gSoft_uber_lit_dithered", 22) == d4p::D4Family::GBufferParticle);
    CHECK(family("vfx_particle_gSoft_uber_lit_dithered", 18) == d4p::D4Family::NotDrawn);
    CHECK_FALSE(d4p::D4ReadsEffectRecord(d4p::D4Family::GBufferBlend));
}

// The forward particle and trail shaders only the module carries draw off the
// effects' records on layers 1 and 27, as route A's own do.
TEST_CASE("A Diablo IV module particle or trail is its shader's in layers 1 and 27", "[d4-sort]") {
    namespace d4p = renderer::profiles::diablo4;
    const auto family = [](std::string_view name, i32 layer) {
        sno::d4::ShaderPass pass;
        pass.layer = layer;
        return d4p::D4FamilyOf(name, pass, sno::d4::Material{});
    };
    CHECK(family("vfx_particle_blend_uber_unlit_polar", 1) == d4p::D4Family::ModuleParticle);
    CHECK(family("vfx_ropeOrTrail_blend_uber_lit_pbr", 1) == d4p::D4Family::ModuleTrail);
    CHECK(family("vfx_ropeOrTrail_blend_uber_lit_pbr_pbrTex_noDOF", 27) == d4p::D4Family::ModuleTrail);
    CHECK(family("vfx_ropeOrTrail_blend_uber_lit_pbr", 22) == d4p::D4Family::NotDrawn);
    CHECK(d4p::D4ReadsEffectRecord(d4p::D4Family::ModuleParticle));
    CHECK(d4p::D4ReadsEffectRecord(d4p::D4Family::ModuleTrail));
}

// A texture of one colour in every mip reads as that colour, linear; one texel
// off in any mip and it is a texture again.
TEST_CASE("A Diablo IV texture of one colour reads as a constant", "[d4-solid]") {
    using renderer::profiles::diablo4::D4SolidColor;
    auto solid = [](bool srgb) {
        textures::Texture t = textures::Texture::create2D(textures::PixelFormat::RGBA8, 4, 4);
        t.setSrgb(srgb);
        for (u32 mip = 0; mip < t.mipCount(); ++mip) {
            const std::span<u8> px = t.mipData(mip);
            for (usize i = 0; i < px.size(); i += 4) {
                const u8 c[4] = {255, 128, 0, 255};
                std::memcpy(px.data() + i, c, 4);
            }
        }
        return t;
    };
    const auto lin = D4SolidColor(solid(false));
    REQUIRE(lin.has_value());
    CHECK_THAT(lin->y, WithinAbs(128.0f / 255.0f, 1e-6));
    const auto srgb = D4SolidColor(solid(true));
    REQUIRE(srgb.has_value());
    CHECK_THAT(srgb->x, WithinAbs(1.0f, 1e-6));
    CHECK_THAT(srgb->y, WithinAbs(0.215861f, 1e-5));
    CHECK(srgb->z == 0.0f);
    CHECK(srgb->w == 1.0f);

    textures::Texture spotted = solid(false);
    spotted.mipData(spotted.mipCount() - 1)[0] = 254;
    CHECK_FALSE(D4SolidColor(spotted).has_value());
}

// The map covers the sphere and puts its centre mid-depth, snapped to texels.
TEST_CASE("Diablo IV's sun map fits the actors", "[d4-shadow]") {
    using renderer::profiles::diablo4::D4KeyShadowFrame;
    const Vector3f center{10.0f, -4.0f, 50.0f};
    const auto f = D4KeyShadowFrame(center, 60.0f, {0.3f, 0.2f, 0.8f}, 2048);
    CHECK(f.halfExtent == 60.0f);
    CHECK_THAT(f.texel, WithinAbs(120.0f / 2048.0f, 1e-7));
    const Matrix44f m = f.view * f.proj;
    const f32 z = center.x * m.data[0][2] + center.y * m.data[1][2] + center.z * m.data[2][2] + m.data[3][2];
    CHECK_THAT(z, WithinAbs(0.5f, 1e-4));
    const f32 x = center.x * m.data[0][0] + center.y * m.data[1][0] + center.z * m.data[2][0] + m.data[3][0];
    CHECK(std::abs(x) <= 1.0f / 2048.0f + 1e-5f);
}

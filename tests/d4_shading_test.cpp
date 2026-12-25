// Diablo IV's shading pieces that need no device and no install: the display
// transform (core/d4_display.h), the split-sum table, the actor's dye block,
// the solid-texture read, the draw order, the last frame's poses, a material's
// moving textures and values, and the sun map's fit.

#include "renderer/core/d4_display.h"
#include "renderer/core/draw_list.h"
#include "renderer/core/tonemap_math.h"
#include "renderer/particle/d4/d4_material_anim.h"
#include "renderer/profiles/diablo4/d4_actor_appearance.h"
#include "renderer/profiles/diablo4/d4_game_constants.h"
#include "renderer/profiles/diablo4/d4_game_gbuffer.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/profiles/diablo4/d4_game_ripples.h"
#include "renderer/profiles/diablo4/d4_light_rig.h"
#include "renderer/profiles/diablo4/d4_material_block.h"
#include "renderer/profiles/diablo4/d4_pose_history.h"
#include "renderer/profiles/diablo4/d4_surface_table.h"

#include <whiteout/sno/d4/material.h>
#include <whiteout/sno/d4/player.h>
#include <whiteout/sno/d4/shader.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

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

// Any shader's model surface on a forward layer, or on one that moves the
// scene, is a VFX mesh; the emissive layer 9 waits for its target.
TEST_CASE("A Diablo IV VFX mesh is any shader's on layers 0, 1, 2, 27, 4 and 23", "[d4-sort]") {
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
    CHECK(family("vfx_actor_distortionSphere", 4) == d4p::D4Family::Vfx);
    CHECK(family("monster_opaque_apparitions", 23) == d4p::D4Family::Vfx);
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

// Layer 22's (gsoft), 18's (the water) and 17's (the velocity's) model surfaces
// lay over the G-buffer; the gSoft particle is a G-buffer particle laid in 22.
TEST_CASE("A Diablo IV G-buffer blend is a model surface in layers 22, 18 and 17", "[d4-sort]") {
    namespace d4p = renderer::profiles::diablo4;
    const auto family = [](std::string_view name, i32 layer) {
        sno::d4::ShaderPass pass;
        pass.layer = layer;
        return d4p::D4FamilyOf(name, pass, sno::d4::Material{});
    };
    CHECK(family("item_gsoft", 22) == d4p::D4Family::GBufferBlend);
    CHECK(family("scene_def_gsoft_basic", 22) == d4p::D4Family::GBufferBlend);
    CHECK(family("procgen_water_golem", 18) == d4p::D4Family::GBufferBlend);
    CHECK(family("death_damageType_firePseudo_hell", 17) == d4p::D4Family::GBufferBlend);
    CHECK(family("vfx_particle_gSoft_uber_lit_dithered", 22) == d4p::D4Family::GBufferParticle);
    CHECK(family("vfx_particle_gSoft_uber_lit_dithered", 18) == d4p::D4Family::NotDrawn);
    CHECK_FALSE(d4p::D4ReadsEffectRecord(d4p::D4Family::GBufferBlend));
}

// Layers 15 (gdeca) and 3 (sdecal): the effects' boxes, which test the box's mark
// and a receiver's bit (0x5), their trails and the meshes laid on the ground. The
// world's own decals (0x9) come with no actor.
TEST_CASE("A Diablo IV decal is a box, a trail or a grounded mesh by its shader", "[d4-sort]") {
    namespace d4p = renderer::profiles::diablo4;
    const auto family = [](std::string_view name, i32 layer, u8 ref) {
        sno::d4::ShaderPass pass;
        pass.layer = layer;
        pass.state.stencil.enable = ref != 0;
        pass.state.stencil.ref = ref;
        return d4p::D4FamilyOf(name, pass, sno::d4::Material{});
    };
    CHECK(family("vfx_decal_uber_lit", 15, 0x5) == d4p::D4Family::Decal);
    CHECK(family("vfx_decal_uber_unlit", 3, 0x5) == d4p::D4Family::Decal);
    CHECK(family("matDecal_blood", 15, 0x9) == d4p::D4Family::NotDrawn);
    CHECK(family("vfx_ropeOrTrail_uber_decalTrail_mid", 15, 0) == d4p::D4Family::DecalTrail);
    CHECK(family("accessibility_inWorldNav_trail", 3, 0) == d4p::D4Family::DecalTrail);
    CHECK(family("scene_def_gdeca_basic", 15, 0) == d4p::D4Family::GBufferBlend);
    CHECK(family("vfx_actor_weaponTrail_grounded", 15, 0) == d4p::D4Family::GBufferBlend);
    CHECK(d4p::D4ReadsEffectRecord(d4p::D4Family::Decal));
    CHECK(d4p::D4ReadsEffectRecord(d4p::D4Family::DecalTrail));
}

// monster_opaque_apparitions: a blur, the depth pre-pass, then the body at that
// depth. monster_ghost2: its depth, then its colour EQUAL to it, both in layer 1,
// where no pre-pass of another layer is asked for.
TEST_CASE("A Diablo IV G-buffer pass at EQUAL depth draws at its shader's pre-pass", "[d4-sort]") {
    namespace d4p = renderer::profiles::diablo4;
    constexpr i32 kEqual = 3, kLessEqual = 4;
    const auto pass = [](i32 layer, bool depthWrite, i32 depthFunc, i32 effect = -1) {
        sno::d4::ShaderPass p;
        p.layer = layer;
        p.shaderEffect = effect;
        p.state.depthWrite = depthWrite;
        p.state.depthFunc = depthFunc;
        return p;
    };
    sno::d4::Shader apparition;
    apparition.passes = {pass(23, false, kLessEqual), pass(20, true, kLessEqual), pass(14, false, kEqual)};
    CHECK(d4p::D4DepthPassOf(apparition, 0) == -1);
    CHECK(d4p::D4DepthPassOf(apparition, 2) == 1);
    CHECK(d4p::D4DepthPassOf(apparition, 3) == -1);
    // A ShaderFX's pre-pass is not the shader's own.
    apparition.passes[1].shaderEffect = 7;
    CHECK(d4p::D4DepthPassOf(apparition, 2) == -1);

    sno::d4::Shader ghost;
    ghost.passes = {pass(1, true, kLessEqual), pass(1, false, kEqual)};
    CHECK(d4p::D4DepthPassOf(ghost, 1) == -1);
}

// `sub_140C97940`: far to near, from its actor's place for a pass that says so
// (dwFlags 0x800), then by shader and pass. Two pieces of a ghost so lay both
// depths before either colour, whatever their centres' distances.
TEST_CASE("A Diablo IV ghost lays every piece's depth before any colour", "[d4-sort]") {
    namespace d4p = renderer::profiles::diablo4;
    sno::d4::ShaderPass pass;
    pass.layer = 1;
    pass.flags = 0xA00;
    CHECK(d4p::BuildD4MaterialBlock(d4p::D4Family::Vfx, {}, pass, nullptr, {}, {}).fromActor);
    pass.flags = 0x200;
    CHECK_FALSE(d4p::BuildD4MaterialBlock(d4p::D4Family::Vfx, {}, pass, nullptr, {}, {}).fromActor);

    const auto item = [](i32 geoset, u32 surface, f32 sqDist, bool fromActor, i16 order) {
        render_detail::DrawItem d;
        d.geoIdx = geoset;
        d.sqDist = sqDist;
        d.key.surface = surface;
        d.key.fromActor = fromActor;
        d.key.sortOrder = order;
        return d;
    };
    // Geosets 0 and 1 are the ghost's, their colour passes surfaces 3 and 4;
    // geoset 2 stands nearer and geoset 5 farther than its actor.
    std::vector<render_detail::DrawItem> items = {item(1, 4, 10.0f, true, 1), item(2, 2, 5.0f, false, 0),
                                                  item(0, 3, 10.0f, true, 1), item(1, 1, 10.0f, true, 0),
                                                  item(5, 5, 20.0f, false, 0), item(0, 0, 10.0f, true, 0)};
    std::sort(items.begin(), items.end(), render_detail::TransparentOrder);
    std::vector<u32> order;
    for (const render_detail::DrawItem& d : items)
        order.push_back(d.key.surface);
    CHECK(order == std::vector<u32>{5, 0, 1, 3, 4, 2});
}

// `eCullMode` 3 keeps the back faces: a two-sided cylinder draws its inside,
// then its outside. The look entry's bit draws both whatever the pass says.
TEST_CASE("A Diablo IV pass culls the side it names", "[d4-sort]") {
    namespace d4p = renderer::profiles::diablo4;
    const auto cull = [](i32 mode, bool twoSided) {
        d4p::D4GameMaterial m;
        m.cull = mode;
        gfx::GraphicsPipelineDesc desc{};
        d4p::D4GameGBuffer::FillPassStates(desc, m, false, twoSided);
        return desc.rasterizer.cull;
    };
    CHECK(cull(1, false) == gfx::CullMode::None);
    CHECK(cull(2, false) == gfx::CullMode::Back);
    CHECK(cull(3, false) == gfx::CullMode::Front);
    CHECK(cull(3, true) == gfx::CullMode::None);
}

// Layers 4 and 23 alone move the finished scene.
TEST_CASE("A Diablo IV vector layer is the distortion's or the motion blur's", "[d4-sort]") {
    namespace d4p = renderer::profiles::diablo4;
    CHECK(d4p::D4VectorLayerOf(4) == d4p::D4VectorLayer::Distortion);
    CHECK(d4p::D4VectorLayerOf(23) == d4p::D4VectorLayer::MotionBlur);
    for (const i32 layer : {0, 1, 2, 9, 14, 18, 22, 27, 34})
        CHECK(d4p::D4VectorLayerOf(layer) == d4p::D4VectorLayer::None);
}

// The forward particle and trail shaders only the module carries draw off the
// effects' records on layers 1, 27, 4 and 23, as route A's own do on 1 and 27,
// and the water's ripples on 5.
TEST_CASE("A Diablo IV module particle or trail is its shader's in layers 1, 27, 4, 23 and 5", "[d4-sort]") {
    namespace d4p = renderer::profiles::diablo4;
    const auto family = [](std::string_view name, i32 layer) {
        sno::d4::ShaderPass pass;
        pass.layer = layer;
        return d4p::D4FamilyOf(name, pass, sno::d4::Material{});
    };
    CHECK(family("vfx_particle_blend_uber_unlit_polar", 1) == d4p::D4Family::ModuleParticle);
    CHECK(family("vfx_ropeOrTrail_blend_uber_lit_pbr", 1) == d4p::D4Family::ModuleTrail);
    CHECK(family("vfx_ropeOrTrail_blend_uber_lit_pbr_pbrTex_noDOF", 27) == d4p::D4Family::ModuleTrail);
    CHECK(family("vfx_particle_post_distortion", 4) == d4p::D4Family::ModuleParticle);
    CHECK(family("vfx_particle_post_motionBlur", 23) == d4p::D4Family::ModuleParticle);
    CHECK(family("vfx_ropeOrTrail_postDistortion", 4) == d4p::D4Family::ModuleTrail);
    CHECK(family("vfx_ropeOrTrail_motionblur", 23) == d4p::D4Family::ModuleTrail);
    CHECK(family("vfx_ropeOrTrail_blend_uber_lit_pbr", 22) == d4p::D4Family::NotDrawn);
    CHECK(family("particle_water_sim", d4p::kD4RippleLayer) == d4p::D4Family::ModuleParticle);
    CHECK(family("vfx_particle_blend_uber_unlit_polar", d4p::kD4RippleLayer) == d4p::D4Family::NotDrawn);
    CHECK(d4p::D4ReadsEffectRecord(d4p::D4Family::ModuleParticle));
    CHECK(d4p::D4ReadsEffectRecord(d4p::D4Family::ModuleTrail));
}

// The field's camera puts a point where the water looks for it: the module's
// `rippleField` reads CBStatic 33 so.
TEST_CASE("A Diablo IV ripple is drawn where the water reads it", "[d4-ripples]") {
    using renderer::profiles::diablo4::D4GameRipples;
    const Vector3f focus{12.0f, -7.0f, 3.0f};
    Matrix44f view, projection;
    D4GameRipples::CameraOver(focus, view, projection);
    const Vector4f place = D4GameRipples::PlaceOf(focus);
    CHECK(place.x * D4GameRipples::kTexels == 1.0f);
    for (const Vector3f& p : {focus, Vector3f{15.0f, -2.0f, 3.5f}, Vector3f{1.0f, -18.0f, -400.0f}}) {
        const Matrix44f m = view * projection;
        const auto axis = [&](int c) {
            return p.x * m.data[0][c] + p.y * m.data[1][c] + p.z * m.data[2][c] + m.data[3][c];
        };
        const Vector4f clip{axis(0), axis(1), axis(2), axis(3)};
        CHECK(clip.w == 1.0f);
        CHECK((clip.z > 0.0f && clip.z < 1.0f));
        CHECK(std::abs(0.5f + 0.5f * clip.x - (0.5f + (p.x - place.z) * place.y)) < 1e-5f);
        CHECK(std::abs(0.5f - 0.5f * clip.y - (0.5f - (p.y - place.w) * place.y)) < 1e-5f);
    }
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

TEST_CASE("A Diablo IV target keeps its last frame's camera and poses", "[d4-motion]") {
    using renderer::profiles::diablo4::D4PoseHistory;
    const auto at = [](f32 x) { return Matrix44f::translation({x, 0.0f, 0.0f}); };
    const auto x = [](const Matrix44f& m) { return m.data[3][0]; };
    D4PoseHistory h;
    const int scene = 0, other = 0;
    const auto frame = [&](const void* of, f32 time, f32 place) {
        h.Begin(of, {at(place), Matrix44f::identity()}, time);
        const std::vector<Matrix44f> bones{at(place + 1.0f), at(place + 2.0f)};
        h.Keep(7, at(place), bones);
    };
    // A target's first frame, and an actor's, moves from nowhere.
    frame(&scene, 5.0f, 10.0f);
    CHECK(x(h.LastCamera().view) == 10.0f);
    CHECK(h.Last(7) == nullptr);

    frame(&scene, 5.0f + 1.0f / 60.0f, 20.0f);
    CHECK(x(h.LastCamera().view) == 10.0f);
    REQUIRE(h.Last(7) != nullptr);
    CHECK(x(h.Last(7)->world) == 10.0f);
    REQUIRE(h.Last(7)->offsets.size() == 2);
    CHECK(x(h.Last(7)->offsets[1]) == 12.0f);
    CHECK(h.Last(8) == nullptr);

    // Paused, the last frame is as this one.
    frame(&scene, 5.0f + 1.0f / 60.0f, 20.0f);
    CHECK(x(h.Last(7)->world) == 20.0f);

    // A seek either way, or another scene, is no movement.
    for (const auto& [of, time] : {std::pair<const void*, f32>{&scene, 9.0f}, {&scene, 1.0f}, {&other, 1.0f}}) {
        frame(of, time, 50.0f);
        CHECK(x(h.LastCamera().view) == 50.0f);
        CHECK(h.Last(7) == nullptr);
        frame(of, time, 60.0f);
        CHECK(x(h.LastCamera().view) == 50.0f);
    }

    // The shift each was drawn with comes along.
    h.Begin(&other, {at(70.0f), Matrix44f::identity(), {0.25f, -0.5f}}, 1.0f);
    h.Begin(&other, {at(70.0f), Matrix44f::identity(), {0.0f, 0.0f}}, 1.0f);
    CHECK(h.LastCamera().jitter.x == 0.25f);
    CHECK(h.LastCamera().jitter.y == -0.5f);

    // What one frame left out was not in it.
    h.Keep(7, at(70.0f), {});
    h.Begin(&other, {at(70.0f), Matrix44f::identity()}, 1.0f);
    CHECK(h.Last(7) != nullptr);
    h.Begin(&other, {at(70.0f), Matrix44f::identity()}, 1.0f);
    CHECK(h.Last(7) == nullptr);
}

namespace {

// Slot 97 scrolls up V at 0.4 a second under a scale of 2, from 0.25; slot 47
// is a flipbook of 4 frames at 10 a second; value 7 ramps 0 to 1 over the
// material's 10 seconds and 9 is a vector.
std::shared_ptr<particle::d4::MaterialAnimDesc> MovingMaterial() {
    namespace pd4 = particle::d4;
    auto desc = std::make_shared<pd4::MaterialAnimDesc>();
    desc->duration = 10.0f;
    desc->looped = true;
    pd4::TexAnim scroll;
    scroll.slot = 97;
    scroll.kind = pd4::TexAnimKind::Translation;
    scroll.vScale = 2.0f;
    scroll.vInitial = 0.25f;
    scroll.vSpeedLo = 4.0f;
    scroll.pin = 2;
    pd4::TexAnim book;
    book.slot = 47;
    book.kind = pd4::TexAnimKind::FrameByFrame;
    book.playbackMode = 2;
    book.rateLo = 10.0f;
    book.frames = {{0.0f, 0.0f, 0.5f, 0.5f}, {0.5f, 0.0f, 1.0f, 0.5f}, {0.0f, 0.5f, 0.5f, 1.0f}, {0.5f, 0.5f, 1.0f, 1.0f}};
    desc->textures = {scroll, book};
    const auto ramp = [](const Vector4f& to) {
        pd4::Path p;
        p.nodes = {{{0, 0, 0, 0}, {0, 0, 0, 0}, 0.0f}, {to, to, 1.0f}};
        return p;
    };
    desc->values = {{7, false, ramp({1, 0, 0, 0})}, {9, true, ramp({1, 2, 3, 4})}};
    return desc;
}

} // namespace

TEST_CASE("A Diablo IV material's textures scroll and its values follow their curves", "[d4-material-anim]") {
    using namespace renderer::profiles::diablo4;
    D4SurfaceTable table;
    const auto desc = MovingMaterial();
    D4Surface s, still;
    s.motion = table.AddAnimation(desc);
    CHECK(table.AddAnimation(desc) == s.motion);
    still.motion = table.AddAnimation(nullptr);
    CHECK(table.MotionOf(still) == nullptr);

    const auto v = [&] { return table.MotionOf(s)->TextureAt(97)->rows[5]; };
    const auto value = [&] { return table.MotionOf(s)->ValueOf(7)->x; };
    // The clock it is first drawn at is its start; the offset at rest is the
    // layer's own, the scale not in it.
    table.Animate(1, 100.0f);
    CHECK(table.MotionOf(s)->TextureAt(97)->rows[4] == 2.0f);
    CHECK_THAT(v(), WithinAbs(0.25, 1e-5));
    CHECK(value() == 0.0f);
    table.Animate(1, 101.0f);
    CHECK_THAT(v(), WithinAbs(0.25 + 2.0 * 0.4, 1e-4));
    CHECK_THAT(value(), WithinAbs(0.1, 1e-5));
    // Paused, or drawn in a second view of the frame.
    table.Animate(1, 101.0f);
    CHECK_THAT(v(), WithinAbs(0.25 + 2.0 * 0.4, 1e-4));
    // The curve loops over the material's duration; a scroll runs on.
    table.Animate(1, 112.0f);
    CHECK_THAT(value(), WithinAbs(0.2, 1e-4));
    CHECK_THAT(v(), WithinAbs(0.25 + 2.0 * 0.4 * 12.0, 1e-3));
    // A clock that ran back starts them over.
    table.Animate(1, 50.0f);
    CHECK_THAT(v(), WithinAbs(0.25, 1e-5));
    CHECK(value() == 0.0f);
}

TEST_CASE("A Diablo IV material's motion lands in the rows its shader reads", "[d4-material-anim]") {
    using namespace renderer::profiles::diablo4;
    particle::d4::EvalCtx c;
    c.looped = true;
    c.period = 10.0f;
    particle::d4::MaterialAnim run(MovingMaterial(), 1, &c);
    c.time = 0.25f;
    run.Step(0.25f, 0.25f, &c);
    run.Evaluate(c);

    D4GameMaterial m;
    m.uvSlots = {12, 97};
    m.flipbookSlots = {12, 47};
    m.scalarValues = {5, 7};
    m.vectorValues = {5, 9};
    D4CbCommon common{};
    D4CbMatTex matTex{};
    D4CbActor actor{};
    common[10].x = 5.0f;
    MoveD4GameMaterial(m, nullptr, common, matTex, actor);
    CHECK(matTex[5].y == 0.0f);
    MoveD4GameMaterial(m, run.Motion(), common, matTex, actor);
    // A slot or value that does not move keeps its own.
    CHECK(matTex[0].x == 0.0f);
    CHECK(common[10].x == 5.0f);
    CHECK_THAT(common[10].y, WithinAbs(0.025, 1e-6));
    CHECK_THAT(common[37].w, WithinAbs(0.1, 1e-6));
    CHECK(matTex[4].x == 1.0f);
    CHECK(matTex[5].y == 2.0f);
    CHECK_THAT(matTex[5].w, WithinAbs(0.25 + 2.0 * 0.4 * 0.25, 1e-5));
    CHECK(common[73].x == 0.5f);
    CHECK(common[73].z == 4.0f);
    CHECK(common[73].w == 1.0f);
    CHECK(common[72].z == 0.0f);
    CHECK_THAT(actor[0].z, WithinAbs(2.5, 0.51));
    CHECK(actor[0].y == 0.0f);

    // Route A's maps, by the slot each one's transform is.
    D4MaterialData data{};
    std::array<i32, kD4MapCount + 1> slots;
    slots.fill(-1);
    slots[kD4Normal] = 97;
    MoveD4Maps(data, slots, run.Motion());
    CHECK(data.uv[kD4Normal * 2 + 1].y == 2.0f);
    CHECK(data.uv[kD4Albedo * 2 + 1].y == 0.0f);
}

TEST_CASE("Diablo IV's frame constants carry the temporal phase and its jitters", "[d4-motion]") {
    using namespace renderer::profiles::diablo4;
    D4GameView v;
    v.width = 1920.0f;
    v.height = 1080.0f;
    D4CbStatic cb{};
    FillD4GameStatic(cb, v);
    CHECK(cb[10].x == 0.0f);
    CHECK(cb[52].x == 0.0f);
    v.temporal = {.on = true, .phase = 6, .jitter = {0.1f, 0.2f}, .prevJitter = {0.3f, 0.4f}};
    FillD4GameStatic(cb, v);
    CHECK(cb[10].x == 6.0f);
    CHECK(cb[10].y == 2.0f);
    CHECK(cb[52].x == 0.1f);
    CHECK(cb[52].y == 0.2f);
    CHECK(cb[52].z == 0.3f);
    CHECK(cb[52].w == 0.4f);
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

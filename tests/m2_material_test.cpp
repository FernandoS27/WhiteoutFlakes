// M2Material → GPU state, the other device-free half.
//
// Transcribed from CM2SceneRender::SetupMaterial @ 0x100f84a90 and the
// s_gxBlend / s_fogModeList tables dumped from a WoW 6.0.1 client.

#include "renderer/profiles/wow/m2_material.h"
#include "renderer/profiles/wow/m2_surface_table.h"

#include <whiteout/models/m2/m2.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace whiteout::flakes::renderer::profiles::wow;
namespace gfx = whiteout::flakes::gfx;
namespace core = whiteout::flakes::renderer::core;
using Catch::Approx;

TEST_CASE("M2 blend modes map to the EGxBlend factors", "[m2][material]") {
    // The two that disable blending outright.
    CHECK_FALSE(M2BlendDesc(M2Blend::Opaque).enable);
    CHECK_FALSE(M2BlendDesc(M2Blend::AlphaKey).enable);

    const auto alpha = M2BlendDesc(M2Blend::Alpha);
    CHECK(alpha.enable);
    CHECK(alpha.srcColor == gfx::BlendFactor::SrcAlpha);
    CHECK(alpha.dstColor == gfx::BlendFactor::InvSrcAlpha);

    // NoAlphaAdd is One/One; Add is SrcAlpha/One. Conflating them is the
    // classic M2BLEND bug — s_gxBlend sends 3 to EGxBlend 10, not 3.
    const auto noAlphaAdd = M2BlendDesc(M2Blend::NoAlphaAdd);
    CHECK(noAlphaAdd.srcColor == gfx::BlendFactor::One);
    CHECK(noAlphaAdd.dstColor == gfx::BlendFactor::One);
    const auto add = M2BlendDesc(M2Blend::Add);
    CHECK(add.srcColor == gfx::BlendFactor::SrcAlpha);
    CHECK(add.dstColor == gfx::BlendFactor::One);

    const auto mod = M2BlendDesc(M2Blend::Mod);
    CHECK(mod.srcColor == gfx::BlendFactor::DstColor);
    CHECK(mod.dstColor == gfx::BlendFactor::Zero);
    const auto mod2x = M2BlendDesc(M2Blend::Mod2x);
    CHECK(mod2x.srcColor == gfx::BlendFactor::DstColor);
    CHECK(mod2x.dstColor == gfx::BlendFactor::SrcColor);

    // BlendAdd is premultiplied "over".
    const auto blendAdd = M2BlendDesc(M2Blend::BlendAdd);
    CHECK(blendAdd.srcColor == gfx::BlendFactor::One);
    CHECK(blendAdd.dstColor == gfx::BlendFactor::InvSrcAlpha);

    // Additive modes must leave destination alpha alone.
    CHECK(add.srcAlpha == gfx::BlendFactor::Zero);
    CHECK(add.dstAlpha == gfx::BlendFactor::One);
    CHECK(noAlphaAdd.srcAlpha == gfx::BlendFactor::Zero);
    CHECK(noAlphaAdd.dstAlpha == gfx::BlendFactor::One);
}

TEST_CASE("M2 shader blend is 12.1's cb0[24].x", "[m2][material]") {
    // {1, 2, 0, 0, 0, 0, 0, 4}: only the key tests alpha (the raw combiner's,
    // whatever the item alpha), only BlendAdd premultiplies, and the blends in
    // between test nothing, not even a zero alpha.
    CHECK(M2ShaderBlend(M2Blend::Opaque) == 1);
    CHECK(M2ShaderBlend(M2Blend::AlphaKey) == 2);
    for (auto m : {M2Blend::Alpha, M2Blend::NoAlphaAdd, M2Blend::Add, M2Blend::Mod,
                   M2Blend::Mod2x})
        CHECK(M2ShaderBlend(m) == 0);
    CHECK(M2ShaderBlend(M2Blend::BlendAdd) == 4);
    CHECK(M2StateFor(M2Blend::AlphaKey, 0).shaderBlend == 2);
}

TEST_CASE("M2 fog mode neutralises rather than disables", "[m2][material]") {
    // s_fogModeList = {1, 1, 1, 2, 2, 3, 4, 2}, indexed by M2BLEND.
    CHECK(M2FogModeFor(M2Blend::Opaque) == M2FogMode::FogColor);
    CHECK(M2FogModeFor(M2Blend::AlphaKey) == M2FogMode::FogColor);
    CHECK(M2FogModeFor(M2Blend::Alpha) == M2FogMode::FogColor);
    CHECK(M2FogModeFor(M2Blend::NoAlphaAdd) == M2FogMode::Black);
    CHECK(M2FogModeFor(M2Blend::Add) == M2FogMode::Black);
    CHECK(M2FogModeFor(M2Blend::Mod) == M2FogMode::White);
    CHECK(M2FogModeFor(M2Blend::Mod2x) == M2FogMode::HalfWhite);
    CHECK(M2FogModeFor(M2Blend::BlendAdd) == M2FogMode::Black);

    // Material flag 0x02 wins over all of it.
    CHECK(M2StateFor(M2Blend::Mod, kM2Unfogged).fog == M2FogMode::Disabled);
    CHECK(M2StateFor(M2Blend::Opaque, kM2Unfogged).fog == M2FogMode::Disabled);
}

TEST_CASE("M2 lighting is off for the modulate blends", "[m2][material]") {
    CHECK(M2LightingEnabled(M2Blend::Opaque, 0));
    CHECK(M2LightingEnabled(M2Blend::Add, 0));
    CHECK_FALSE(M2LightingEnabled(M2Blend::Mod, 0));
    CHECK_FALSE(M2LightingEnabled(M2Blend::Mod2x, 0));
    // Flag 0x01 disables it regardless.
    CHECK_FALSE(M2LightingEnabled(M2Blend::Opaque, kM2Unlit));
}

TEST_CASE("M2 depth and cull flags keep their polarity", "[m2][material]") {
    // The depth bits DISABLE, despite the wiki naming them "depthTest" and
    // "depthWrite". Empirically: every opaque-blend material in the corpus has
    // flags == 0, and an opaque creature body cannot draw with depth off. Read
    // as enables, the most common material in the game renders as soup.
    const auto none = M2StateFor(M2Blend::Opaque, 0);
    CHECK(none.depth.depthTest);
    CHECK(none.depth.depthWrite);
    CHECK(none.depth.depthCompare == gfx::CompareOp::LessEqual);

    // ...but only one of them is honoured. SetupMaterial chooses between two
    // GxDSState presets on kM2NoDepthWrite alone — {3,7} and {1,7}, differing in
    // the write bit — and never reads kM2NoDepthTest. So the test stays on even
    // when both bits are set.
    const auto both = M2StateFor(M2Blend::Opaque, kM2NoDepthTest | kM2NoDepthWrite);
    CHECK(both.depth.depthTest);
    CHECK_FALSE(both.depth.depthWrite);
    CHECK(M2StateFor(M2Blend::Opaque, kM2NoDepthTest).depth.depthTest);

    // 0x10 alone — the second most common value, and what an alpha-key layer
    // that must not occlude the layers behind it carries.
    const auto testOnly = M2StateFor(M2Blend::Alpha, kM2NoDepthWrite);
    CHECK(testOnly.depth.depthTest);
    CHECK_FALSE(testOnly.depth.depthWrite);

    // Two-sided means no culling; the default is back-face culling with a
    // counter-clockwise front face.
    CHECK(M2StateFor(M2Blend::Opaque, 0).raster.cull == gfx::CullMode::Back);
    CHECK(M2StateFor(M2Blend::Opaque, kM2TwoSided).raster.cull == gfx::CullMode::None);
    CHECK(M2StateFor(M2Blend::Opaque, 0).raster.frontCCW);

    // A mirrored actor flips which face is culled — SetupMaterial picks front
    // or back off the reverse-culling bit. Two-sided still wins over both.
    CHECK(M2StateFor(M2Blend::Opaque, 0, true).raster.cull == gfx::CullMode::Front);
    CHECK(M2StateFor(M2Blend::Opaque, kM2TwoSided, true).raster.cull == gfx::CullMode::None);
}

TEST_CASE("M2 prepass takes 12.1's batches and rows", "[m2][material]") {
    // CM2Scene_BeginDraw 0x1418F7E50: layer 0 of an opaque list, writing depth.
    CHECK(M2InPrepass(M2Blend::Opaque, 1.0f, 0, 0));
    CHECK(M2InPrepass(M2Blend::AlphaKey, 1.0f, kM2Unlit | kM2ForceDepthTwin, 0));
    CHECK_FALSE(M2InPrepass(M2Blend::Alpha, 1.0f, 0, 0));
    CHECK_FALSE(M2InPrepass(M2Blend::Opaque, 0.9999f, 0, 0));
    CHECK_FALSE(M2InPrepass(M2Blend::Opaque, 1.0f, kM2NoDepthWrite, 0));
    CHECK_FALSE(M2InPrepass(M2Blend::Opaque, 1.0f, 0, 1));

    // M2SelectPipelineState 0x1418FEE98: the prepass marks; 0x10 wins over
    // 0x4000, which marks in any pass; an opaque colour draw over the prepass
    // tests Equal.
    CHECK(M2DepthRowFor(true, false, 0) == M2DepthRow::Mark);
    CHECK(M2DepthRowFor(false, true, kM2NoDepthWrite | kM2ForceDepthTwin) == M2DepthRow::NoWrite);
    CHECK(M2DepthRowFor(false, true, kM2ForceDepthTwin) == M2DepthRow::Mark);
    CHECK(M2DepthRowFor(false, true, 0) == M2DepthRow::Equal);
    CHECK(M2DepthRowFor(false, false, 0) == M2DepthRow::Write);

    const auto mark = M2DepthStencilFor(M2DepthRow::Mark);
    CHECK(mark.depthWrite);
    CHECK(mark.depthCompare == gfx::CompareOp::LessEqual);
    CHECK(mark.stencilTest);
    CHECK(mark.stencilPass == gfx::StencilOp::Replace);
    const auto equal = M2DepthStencilFor(M2DepthRow::Equal);
    CHECK(equal.depthTest);
    CHECK_FALSE(equal.depthWrite);
    CHECK(equal.depthCompare == gfx::CompareOp::Equal);
    CHECK_FALSE(equal.stencilTest);
    CHECK_FALSE(M2DepthStencilFor(M2DepthRow::NoWrite).depthWrite);
    CHECK_FALSE(M2DepthStencilFor(M2DepthRow::Write).stencilTest);
}

TEST_CASE("M2 batches take 12.1's shadow route", "[m2][material]") {
    // M2BuildBatchShaderKey: the scene's shadows, material 0x1 and 0x100 clear;
    // the mask on the light buffer's route, else the cascades.
    CHECK(M2ShadowSourceFor(true, 0, M2LightSource::LightBuffer) == M2ShadowSource::Mask);
    CHECK(M2ShadowSourceFor(true, 0, M2LightSource::None) == M2ShadowSource::Cascades);
    CHECK(M2ShadowSourceFor(true, kM2ClusterLights, M2LightSource::Clusters) ==
          M2ShadowSource::Cascades);
    CHECK(M2ShadowSourceFor(false, 0, M2LightSource::LightBuffer) == M2ShadowSource::None);
    CHECK(M2ShadowSourceFor(true, kM2Unlit, M2LightSource::LightBuffer) == M2ShadowSource::None);
    CHECK(M2ShadowSourceFor(true, kM2NoShadows, M2LightSource::None) == M2ShadowSource::None);
}

TEST_CASE("M2 modulate blends feed the combiner a constant", "[m2][material]") {
    const whiteout::Vector3f batch{0.25f, 0.5f, 0.75f};
    const whiteout::Vector3f geoset{0.5f, 0.5f, 0.5f};

    // Everything else is the batch colour track times the geoset's.
    const auto plain = M2CombinerInput(M2Blend::Alpha, batch, geoset);
    CHECK(plain.x == Approx(0.125f));
    CHECK(plain.y == Approx(0.25f));
    CHECK(plain.z == Approx(0.375f));

    // Mod and Mod2x ignore both and take SetupMaterial's emissive constant.
    const auto mod = M2CombinerInput(M2Blend::Mod, batch, geoset);
    CHECK(mod.x == Approx(1.0f));
    CHECK(mod.y == Approx(1.0f));
    CHECK(mod.z == Approx(1.0f));

    // 0.5 is the whole point: Mod2x's DstColor/SrcColor blend doubles, so 1.0
    // here renders the surface at twice the client's brightness.
    const auto mod2x = M2CombinerInput(M2Blend::Mod2x, batch, geoset);
    CHECK(mod2x.x == Approx(0.5f));
    CHECK(mod2x.y == Approx(0.5f));
    CHECK(mod2x.z == Approx(0.5f));
}

TEST_CASE("M2 pass assignment follows model alpha times element alpha",
          "[m2][material][classify]") {
    // A layer-0 batch: its own material is its base.
    auto surf = [](M2Blend b) {
        M2Surface s;
        s.blend = b;
        s.baseBlend = b;
        return s;
    };

    // At full model alpha the blend mode decides, as it always did.
    CHECK(M2ClassifySurface(surf(M2Blend::Opaque), 1.0f, 1.0f).blend == core::BlendClass::Opaque);
    CHECK(M2ClassifySurface(surf(M2Blend::AlphaKey), 1.0f, 1.0f).blend ==
          core::BlendClass::AlphaKey);
    CHECK(M2ClassifySurface(surf(M2Blend::Alpha), 1.0f, 1.0f).blend ==
          core::BlendClass::Transparent);

    // A *fading* model demotes both opaque classes into the sorted transparent
    // set — this is the delta. BeginDraw multiplies model alpha and element
    // alpha into one scalar and tests that, so a solid model carrying a
    // half-faded batch demotes just the same.
    CHECK(M2ClassifySurface(surf(M2Blend::Opaque), 0.5f, 0.5f).blend ==
          core::BlendClass::Transparent);
    CHECK(M2ClassifySurface(surf(M2Blend::AlphaKey), 0.5f, 0.5f).blend ==
          core::BlendClass::Transparent);
    CHECK(M2ClassifySurface(surf(M2Blend::Opaque), 1.0f, 0.25f).blend ==
          core::BlendClass::Transparent);

    // The threshold is 0.99999, not 1.0 — a model one ulp shy of solid is still
    // solid to the client.
    CHECK(M2ClassifySurface(surf(M2Blend::Opaque), 0.999995f, 1.0f).blend ==
          core::BlendClass::Opaque);
    CHECK(M2ClassifySurface(surf(M2Blend::Opaque), 0.99f, 1.0f).blend ==
          core::BlendClass::Transparent);

    // Culled below 1e-4 of model alpha, BlendAdd included: 12.1 exempts no
    // blend from the cull.
    CHECK_FALSE(M2ClassifySurface(surf(M2Blend::Alpha), 0.00001f, 1.0f).visible);
    CHECK(M2ClassifySurface(surf(M2Blend::Alpha), 0.001f, 1.0f).visible);
    CHECK_FALSE(M2ClassifySurface(surf(M2Blend::BlendAdd), 0.0f, 0.0f).visible);

    // Element alpha culls on the same threshold and by the same product — the
    // client has no separate "this batch never draws" gate, so a zeroed weight
    // or colour track has to reach here as alpha and nothing else.
    CHECK_FALSE(M2ClassifySurface(surf(M2Blend::Alpha), 1.0f, 0.00001f).visible);
    CHECK_FALSE(M2ClassifySurface(surf(M2Blend::BlendAdd), 1.0f, 0.0f).visible);
    CHECK(M2ClassifySurface(surf(M2Blend::BlendAdd), 1.0f, 0.001f).visible);
}

TEST_CASE("M2 pass assignment reads the base layer's blend", "[m2][material][classify]") {
    auto layer = [](M2Blend own, M2Blend base) {
        M2Surface s;
        s.blend = own;
        s.baseBlend = base;
        s.materialLayer = 1;
        return s;
    };
    // An additive layer over an opaque base draws in the opaque pass...
    CHECK(M2ClassifySurface(layer(M2Blend::Add, M2Blend::Opaque), 1.0f, 1.0f).blend ==
          core::BlendClass::Opaque);
    CHECK(M2ClassifySurface(layer(M2Blend::Mod, M2Blend::AlphaKey), 1.0f, 1.0f).blend ==
          core::BlendClass::AlphaKey);
    // ...and an opaque layer over a blended base in the transparent one.
    CHECK(M2ClassifySurface(layer(M2Blend::Opaque, M2Blend::Alpha), 1.0f, 1.0f).blend ==
          core::BlendClass::Transparent);
    // Full alpha is still required, of the batch itself.
    CHECK(M2ClassifySurface(layer(M2Blend::Add, M2Blend::Opaque), 1.0f, 0.5f).blend ==
          core::BlendClass::Transparent);
}

TEST_CASE("M2 base blend comes from materialIndex - materialLayer", "[m2][material][classify]") {
    whiteout::m2::Model model;
    model.materials.resize(3);
    model.materials[0].blendingMode = 0; // the base
    model.materials[1].blendingMode = 4;
    model.materials[2].blendingMode = 2;
    whiteout::m2::SkinProfile skin;
    whiteout::m2::Batch base;
    base.materialIndex = 0;
    whiteout::m2::Batch layer1 = base;
    layer1.materialIndex = 1;
    layer1.materialLayer = 1;
    whiteout::m2::Batch layer2 = base;
    layer2.materialIndex = 2;
    layer2.materialLayer = 2;
    skin.batches = {base, layer1, layer2};
    model.skinProfiles.push_back(skin);

    const auto table = BuildM2SurfaceTable(model, 0);
    REQUIRE(table->Count() == 3);
    for (whiteout::flakes::u32 i = 0; i < 3; ++i)
        CHECK(table->Surface(i)->baseBlend == M2Blend::Opaque);
    CHECK(table->Surface(1)->blend == M2Blend::Add);
    CHECK(table->Surface(2)->batchLayer == 2);
}

TEST_CASE("M2 material 0x1000 takes the first DBOC entry naming its batch's material",
          "[m2][material][soft]") {
    whiteout::m2::Model model;
    model.materials.resize(2);
    model.materials[0].flags = kM2SoftEdge;
    whiteout::m2::SkinProfile skin;
    whiteout::m2::Batch first;
    first.materialIndex = 0;
    whiteout::m2::Batch second;
    second.materialIndex = 1;
    skin.batches = {first, second};
    model.skinProfiles.push_back(skin);

    // No DBOC: (2/3, 1.5).
    const auto bare = BuildM2SurfaceTable(model, 0);
    REQUIRE(bare->Count() == 2);
    CHECK(bare->Surface(0)->softEdge);
    CHECK(bare->Surface(0)->softScale == Approx(2.0f / 3.0f));
    CHECK(bare->Surface(0)->softExponent == Approx(1.5f));
    CHECK_FALSE(bare->Surface(1)->softEdge);

    model.depthBasedOpacityEntries = {{0.25f, 3.0f, 1, 0, 0},
                                      {0.5f, 2.0f, 0, 0, 0},
                                      {9.0f, 9.0f, 0, 0, 0}};
    const auto table = BuildM2SurfaceTable(model, 0);
    CHECK(table->Surface(0)->softScale == Approx(0.5f));
    CHECK(table->Surface(0)->softExponent == Approx(2.0f));
    CHECK(table->Surface(1)->softScale == Approx(0.25f));
    CHECK(table->Surface(1)->softExponent == Approx(3.0f));
}

TEST_CASE("M2 depth-writing transparent batches ask for a twin", "[m2][material][classify]") {
    auto surf = [](M2Blend b, whiteout::flakes::u16 flags) {
        M2Surface s;
        s.blend = b;
        s.baseBlend = b;
        s.materialFlags = flags;
        return s;
    };

    // Transparent and still writing depth: drawn twice, and hoisted.
    const auto writes = M2ClassifySurface(surf(M2Blend::Alpha, 0), 1.0f, 1.0f);
    CHECK(writes.blend == core::BlendClass::Transparent);
    CHECK(writes.needsDepthTwin);

    // Opting out of depth writing is what turns the pair back into one draw,
    // unless 0x4000 keeps it: 12.1 tests `(flags & 0x4010) != 0x10`.
    CHECK_FALSE(M2ClassifySurface(surf(M2Blend::Alpha, kM2NoDepthWrite), 1.0f, 1.0f).needsDepthTwin);
    CHECK(M2ClassifySurface(surf(M2Blend::Alpha, kM2NoDepthWrite | kM2ForceDepthTwin), 1.0f, 1.0f)
              .needsDepthTwin);
    CHECK(M2ClassifySurface(surf(M2Blend::Alpha, kM2ForceDepthTwin), 1.0f, 1.0f).needsDepthTwin);

    // Opaque batches are not in the transparent list at all, so no twin.
    CHECK_FALSE(M2ClassifySurface(surf(M2Blend::Opaque, 0), 1.0f, 1.0f).needsDepthTwin);
    CHECK_FALSE(M2ClassifySurface(surf(M2Blend::AlphaKey, 0), 1.0f, 1.0f).needsDepthTwin);

    // ...but a fading model demotes them, and then they do get one.
    CHECK(M2ClassifySurface(surf(M2Blend::Opaque, 0), 0.5f, 1.0f).needsDepthTwin);
}

TEST_CASE("M2 raw blend values outside the enum stay in range", "[m2][material]") {
    CHECK(M2BlendFromRaw(0) == M2Blend::Opaque);
    CHECK(M2BlendFromRaw(7) == M2Blend::BlendAdd);
    // Shipped data does not carry these, but a malformed material should draw
    // something rather than index off the end of the tables.
    CHECK(M2BlendFromRaw(8) == M2Blend::Opaque);
    CHECK(M2BlendFromRaw(0xFFFF) == M2Blend::Opaque);
}

// ---------------------------------------------------------------------------
// Element alpha, as CM2Scene::BeginDraw @ 0x100f793b0 forms it:
//
//     alpha = model.alpha
//           * colors[batch.colorIndex].alpha
//           * (batch.textureCount && !(batch.flags & 0x40)
//                  ? weights[weightCombos[batch.textureWeightComboIndex]] : 1)
//
// The weight lookup has no `+ unit` — units above the first reach the shader as
// the per-unit float4 and never touch visibility.
// ---------------------------------------------------------------------------

namespace {

// One three-unit batch over two weight tracks, wired the way `earthspiritsmall`
// is: combos {0, 0, 1}, weight 0 solid and weight 1 a constant zero.
whiteout::m2::Model TwoWeightModel(whiteout::u8 batchFlags) {
    namespace wm2 = whiteout::m2;
    wm2::Model m;
    m.materials.push_back({.flags = 0, .blendingMode = 0});

    wm2::TextureWeight solid;
    solid.weight.values = {{32767}};
    wm2::TextureWeight zero;
    zero.weight.values = {{0}};
    m.textureWeights = {solid, zero};
    m.textureWeightCombos = {0, 0, 1};
    m.textureCombos = {0, 0, 0};
    m.textures.resize(1);

    wm2::Batch b;
    b.flags = batchFlags;
    b.textureCount = 3;
    b.colorIndex = -1;
    m.skinProfiles.emplace_back().batches.push_back(b);
    return m;
}

} // namespace

TEST_CASE("M2 element alpha reads only the first unit's weight", "[m2][material][classify]") {
    const auto model = TwoWeightModel(0);
    const auto table = BuildM2SurfaceTable(model, 0);
    const M2Surface* s = table->Surface(0);
    REQUIRE(s);

    // Unit 2's weight is zero and unit 0's is not, so the batch draws. Reading
    // the wrong unit here emptied `earthspiritsmall` — all seven of its batches
    // share this combo layout.
    CHECK(s->elementAlpha == Approx(1.0f));
    CHECK(s->unitWeights[2] == Approx(0.0f));
    CHECK(M2ClassifySurface(*s, 1.0f, s->elementAlpha).visible);
}

TEST_CASE("M2 batch flag 0x40 drops the weight from element alpha",
          "[m2][material][classify]") {
    namespace wm2 = whiteout::m2;
    auto model = TwoWeightModel(0);
    // Point unit 0 at the zero track, so the flag is the only thing that can
    // decide whether the batch draws.
    model.textureWeightCombos = {1, 0, 0};

    // The table has to outlive the pointer into it: `BuildM2SurfaceTable`
    // returns a `unique_ptr`, so calling `Surface(0)` on the temporary hands
    // back a dangling pointer and the reads below are freed memory.
    const auto offTable = BuildM2SurfaceTable(model, 0);
    const M2Surface* off = offTable->Surface(0);
    REQUIRE(off);
    CHECK(off->elementAlpha == Approx(0.0f));
    CHECK_FALSE(off->ignoreWeights);
    CHECK_FALSE(M2ClassifySurface(*off, 1.0f, off->elementAlpha).visible);

    model.skinProfiles[0].batches[0].flags = 0x40;
    const auto table = BuildM2SurfaceTable(model, 0);
    const M2Surface* on = table->Surface(0);
    REQUIRE(on);
    CHECK(on->ignoreWeights);
    CHECK(on->elementAlpha == Approx(1.0f));
    CHECK(M2ClassifySurface(*on, 1.0f, on->elementAlpha).visible);
    // Still handed to the shader — the flag moves the weight, it does not
    // discard it.
    CHECK(on->unitWeights[0] == Approx(0.0f));
}

TEST_CASE("M2 shader weights are the tracks only under batch flag 0x40",
          "[m2][material][classify]") {
    // 12.1's cb0[22] (`sub_1418FCFC0`): without the flag the first weight went
    // into element alpha, and the combiner sees 1 in every unit.
    const whiteout::flakes::f32 tracks[4] = {0.25f, 0.5f, 0.75f, 0.0f};
    M2Surface s;
    const auto off = M2ShaderWeights(s, tracks);
    CHECK(off.x == 1.0f);
    CHECK(off.y == 1.0f);
    CHECK(off.z == 1.0f);
    CHECK(off.w == 1.0f);
    s.ignoreWeights = true;
    const auto on = M2ShaderWeights(s, tracks);
    CHECK(on.x == 0.25f);
    CHECK(on.y == 0.5f);
    CHECK(on.z == 0.75f);
    CHECK(on.w == 0.0f);
}

TEST_CASE("M2 decal and projected batches are classified by version and flag",
          "[m2][material][decal]") {
    // The u16 at batch +6 is `flags2` only from version 0x112; before it the word is a geoset
    // index, which 12.1 zeroes on load, so a set bit 2 there is no decal.
    namespace wm2 = whiteout::m2;
    auto model = TwoWeightModel(0);
    model.skinProfiles[0].batches[0].geosetIndex = static_cast<whiteout::u16>(wm2::BatchFlags2::Decal);

    model.fileVersion = 0x112;
    const auto decal = BuildM2SurfaceTable(model, 0);
    REQUIRE(decal->Surface(0));
    CHECK(decal->Surface(0)->projection == M2Projection::Decal);

    model.fileVersion = 0x110;
    const auto old = BuildM2SurfaceTable(model, 0);
    CHECK(old->Surface(0)->projection == M2Projection::None);

    // `M2Batch.flags & 4` is the legacy projected texture, at any version.
    model.skinProfiles[0].batches[0].flags = kM2BatchProjected;
    const auto projected = BuildM2SurfaceTable(model, 0);
    CHECK(projected->Surface(0)->projection == M2Projection::Projected);
}

TEST_CASE("only 12.1's opaque lists read the light buffer", "[m2][material][light]") {
    // `CM2Scene_BeginDraw`: Opaque and AlphaKey at full alpha, not fading.
    CHECK(M2InOpaqueList(M2Blend::Opaque, 1.0f, 1.0f));
    CHECK(M2InOpaqueList(M2Blend::AlphaKey, 1.0f, 1.0f));
    CHECK_FALSE(M2InOpaqueList(M2Blend::Alpha, 1.0f, 1.0f));
    CHECK_FALSE(M2InOpaqueList(M2Blend::Opaque, 0.99f, 1.0f));
    CHECK_FALSE(M2InOpaqueList(M2Blend::Opaque, 1.0f, 0.5f));

    // The buffer while the prepass makes one; otherwise the clusters, which hold
    // lights for material 0x8000 alone.
    CHECK(M2LightSourceFor(true, 0, true) == M2LightSource::LightBuffer);
    CHECK(M2LightSourceFor(true, 0, false) == M2LightSource::None);
    CHECK(M2LightSourceFor(true, kM2ClusterLights, false) == M2LightSource::Clusters);
    CHECK(M2LightSourceFor(false, kM2ClusterLights, true) == M2LightSource::Clusters);
    CHECK(M2LightSourceFor(false, 0, true) == M2LightSource::None);
}

TEST_CASE("an M2 tabard's colours unpack as 12.1's", "[m2][material]") {
    // 0xAARRGGBB, bytes / 255 (`sub_143689290`); the model's own start is red,
    // green and blue.
    const auto c = M2UnpackColor(0x80FF4000u);
    CHECK(c.x == Approx(1.0f));
    CHECK(c.y == Approx(64.0f / 255.0f));
    CHECK(c.z == 0.0f);
    CHECK(c.w == Approx(128.0f / 255.0f));
    CHECK(M2UnpackColor(kM2DefaultTabardColors[0]).x == Approx(1.0f));
    CHECK(M2UnpackColor(kM2DefaultTabardColors[1]).y == Approx(1.0f));
    CHECK(M2UnpackColor(kM2DefaultTabardColors[2]).z == Approx(1.0f));
    CHECK(M2UnpackColor(kM2DefaultTabardColors[2]).x == 0.0f);
}

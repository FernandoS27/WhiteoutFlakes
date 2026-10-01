#include "wmo_liquid.h"

#include "m2_material.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/core/render_detail.h"
#include "renderer/debug/draw_trace_hooks.h"
#include "renderer/model/model_loader.h"
#include "renderer/model/render_model.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "wmo_shading.h"

#include "compiled_shaders.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::profiles::wow {

using whiteout::flakes::renderer::model::GPUGeoset;

namespace {

f32 ScrollAxis(f32 v, u32 timeMs) {
    if (v < -0.0000099999997f && v > -1000.0f) {
        const i32 p = static_cast<i32>(-1000.0f / v);
        return 1.0f - static_cast<f32>(static_cast<i32>(timeMs % static_cast<u32>(p))) /
                          static_cast<f32>(p);
    }
    if (v > 0.0000099999997f && v < 1000.0f) {
        const i32 p = static_cast<i32>(1000.0f / v);
        return static_cast<f32>(static_cast<i32>(timeMs % static_cast<u32>(p))) /
               static_cast<f32>(p);
    }
    return 0.0f;
}

Vector4f V4(const Vector3f& v, f32 w) {
    return {v.x, v.y, v.z, w};
}

// The liquid program's input layout: 12.1's format 13, less what a program
// does not read.
bool LiquidInputElements(const core::VertexLayoutCache& layouts, u32 layoutId,
                         std::array<gfx::InputElement, 4>& out) {
    const model::VertexAttribute* pos = nullptr;
    const model::VertexAttribute* col = nullptr;
    const model::VertexAttribute* uv[2] = {};
    for (const auto& a : layouts.Attributes(layoutId)) {
        if (a.semantic == core::VertexSemantic::Position && a.semanticIndex == 0)
            pos = &a;
        else if (a.semantic == core::VertexSemantic::Color && a.semanticIndex == 0)
            col = &a;
        else if (a.semantic == core::VertexSemantic::TexCoord && a.semanticIndex < 2)
            uv[a.semanticIndex] = &a;
    }
    if (!pos || !col || !uv[0] || !uv[1])
        return false;
    out = {{
        {"POSITION", 0, pos->format, pos->offset, 0},
        {"COLOR", 0, col->format, col->offset, 0},
        {"TEXCOORD", 0, uv[0]->format, uv[0]->offset, 0},
        {"BLENDWEIGHT", 0, uv[1]->format, uv[1]->offset, 0},
    }};
    return true;
}

} // namespace

i32 WmoLiquidFrame(u32 frames, u32 periodMs, u32 timeMs) {
    if (frames == 0)
        return -1;
    if (frames == 1)
        return 0;
    const u32 p = periodMs ? periodMs : 1u;
    const f32 f = static_cast<f32>(frames) * (static_cast<f32>(timeMs % p) / static_cast<f32>(p));
    return std::min(static_cast<i32>(std::floor(f)), static_cast<i32>(frames) - 1);
}

Vector2f WmoLiquidScroll(const Vector2f& v, u32 timeMs) {
    return {ScrollAxis(v.x, timeMs), ScrollAxis(v.y, timeMs)};
}

std::array<Vector4f, 2> WmoLiquidColors(i32 depthTexture, bool interior, const WowZoneLight& zone) {
    // waterColor: OceanClose, OceanFar, RiverClose, RiverFar; waterAlpha:
    // WaterShallow, WaterDeep, OceanShallow, OceanDeep.
    const auto& c = zone.waterColor;
    const auto& a = zone.waterAlpha;
    switch (depthTexture) {
    case 0:
        return {V4(c[0], a[2]), V4(c[1], a[3])};
    case 2:
        if (interior)
            return {Vector4f{1.0f, 1.0f, 1.0f, a[0]}, Vector4f{1.0f, 1.0f, 1.0f, a[1]}};
        return {V4(c[3], a[0]), V4(c[3], a[1])};
    default:
        return {V4(c[2], a[0]), V4(c[3], a[1])};
    }
}

Vector4f WmoLiquidReflection(const WowZoneLight& zone) {
    const Vector4f& c = MakeWowFogRecords(zone, kWowFarClip).rec[0].reg[3];
    return {c.x, c.y, c.z, 1.0f};
}

gfx::PipelineHandle WmoShading::GetOrBuildLiquidPso(const LiquidPsoKey& key) {
    if (auto it = liquidPsos_.find(key); it != liquidPsos_.end())
        return it->second;
    auto* gfxDev = rs_.Pipeline().Gfx();
    std::array<gfx::InputElement, 4> elements;
    const gfx::ShaderHandle vs =
        key.magma ? vsLiquidMagma_ : (key.medium ? vsLiquidProcWater_ : vsLiquidWater_);
    const gfx::ShaderHandle ps =
        key.magma ? psLiquidMagma_ : (key.medium ? psLiquidMediumWater_ : psLiquidWater_);
    if (!gfxDev || vs == gfx::ShaderHandle::Invalid || ps == gfx::ShaderHandle::Invalid ||
        !LiquidInputElements(rs_.Pipeline().VertexLayouts(), key.layoutId, elements))
        return gfx::PipelineHandle::Invalid;

    // EGxBlend 2 both ways, no culling; water writes no depth, magma does
    // (WMO_RENDER_RE.md part 7 §3.4).
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vs;
    desc.ps = ps;
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = key.stride;
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = WmoBlendDesc(2);
    desc.depthStencil = M2DepthStencilFor(key.magma ? M2DepthRow::Write : M2DepthRow::NoWrite);
    desc.rasterizer = M2StateFor(M2Blend::Opaque, kM2TwoSided, false).raster;
    desc.rtvFormat = key.rtv;
    desc.dsvFormat = key.dsv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraRtvCount;
    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    liquidPsos_.emplace(key, pso);
    return pso;
}

void WmoShading::DrawLiquid(const render_detail::DrawItem& item, const core::PassContext& ctx,
                            const WmoSurface& surf, const GPUGeoset& geo) {
    // Liquids draw after the prepass in their own stages; the prepass never
    // holds one.
    if (ctx.pass == core::PassSlot::Normals)
        return;
    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    const io::wow::LiquidTypeRow* row =
        rs_.Loader().WowLightTables().FindLiquidType(surf.liquidType);
    if (!cmd || !row || liquidCb_ == gfx::BufferHandle::Invalid)
        return;
    const bool magma = surf.liquidMaterial == 2 || surf.liquidMaterial == 4;
    // Water and magma alone so far: 12.1's other materials have their own programs.
    if (!magma && surf.liquidMaterial != 1 && surf.liquidMaterial != 3)
        return;
    // `waterDetail` 1 draws water with `procwater` + `mediumwater`. Magma's
    // `procmagma` is not built, so it keeps its detail-0 program.
    const bool medium = !magma && rs_.Settings().WowWaterDetail() >= 1;

    LiquidPsoKey key;
    key.rtv = rs_.Pipeline().SceneTargetFormat();
    key.dsv = rs_.Pipeline().DepthStencilFormat();
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    key.extraRtvCount = rs_.Pipeline().SceneExtraRtvFormats(extra);
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    key.layoutId = geo.layoutId;
    key.stride = geo.baseStride;
    key.magma = magma;
    key.medium = medium;
    const gfx::PipelineHandle pso = GetOrBuildLiquidPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    const u32 timeMs = static_cast<u32>(std::max(rs_.Scene().GetAnimationTime(), 0));
    const WowZoneLight& zone = rs_.Scene().WowZoneLight();
    const auto& F = row->floats;
    if (auto* c = static_cast<LiquidCb*>(gfxDev->MapBuffer(liquidCb_))) {
        *c = LiquidCb{};
        c->world = item.view->worldTransform.transpose();
        if (magma) {
            // scale(F4) then the flow's scroll; a WMO's object has no flow, so
            // the velocity is F0, doubled (`Liquid_Magma_SetupRender`).
            const Vector2f t = WmoLiquidScroll({2.0f * F[0], 0.0f}, timeMs);
            c->uvRows[0] = {F[4], 0.0f, 0.0f, 0.0f};
            c->uvRows[1] = {0.0f, F[4], 0.0f, 0.0f};
            c->uvRows[2] = {t.x, t.y, 0.0f, 0.0f};
        } else if (medium) {
            // `Liquid_CMaterialWater_SetupRender` past detail 0: scale(F3) and
            // scale(F4) on the bump sets, diag(1, F2) on the depth, and the
            // flow of a WMO's liquid object, which has neither direction nor
            // speed: (cos 0, sin 0)·(0 + 0.015).
            c->uvRows[0] = {F[3], 0.0f, 0.0f, 0.0f};
            c->uvRows[1] = {0.0f, F[3], 0.0f, 0.0f};
            c->bumpRows[0] = {F[4], 0.0f, 0.0f, 0.0f};
            c->bumpRows[1] = {0.0f, F[4], 0.0f, 0.0f};
            c->depthRows[0] = {1.0f, 0.0f, 0.0f, 0.0f};
            c->depthRows[1] = {0.0f, F[2], 0.0f, 0.0f};
            const Vector2f t = WmoLiquidScroll({0.015f, 0.0f}, timeMs);
            c->flowRows[0] = {1.0f, 0.0f, 0.0f, 0.0f};
            c->flowRows[1] = {0.0f, 1.0f, 0.0f, 0.0f};
            c->flowRows[2] = {t.x, t.y, 0.0f, 0.0f};
            // The bump sets' scrolls stay 0 while F16 is, as on every WMO water.
            c->anim = {static_cast<f32>(timeMs % 10000u) * 0.00031415926f, 0.0f, 0.0f, F[8]};
            c->reflection = WmoLiquidReflection(zone);
            c->bump = {F[13], F[14], F[15], F[6]};
            c->gains = {F[12], F[11], F[9], F[10]};
        } else {
            c->uvRows[0] = {F[0], 0.0f, 0.0f, 0.0f};
            c->uvRows[1] = {0.0f, F[0], 0.0f, 0.0f};
            c->depthRows[0] = {1.0f, 0.0f, 0.0f, 0.0f};
            c->depthRows[1] = {0.0f, F[2], 0.0f, 0.0f};
        }
        const auto colors = WmoLiquidColors(row->depthTexture, !surf.liquidExterior, zone);
        c->colorA = colors[0];
        c->colorB = colors[1];
        // An interior liquid lights by a fixed white light from above
        // (`CClientLiquidEnvironment_QueryLighting`); the rest by the zone's
        // sun, its sky ambient and SunColor at exponent 50.
        if (!surf.liquidExterior) {
            c->sunToward = {0.0f, 0.0f, 1.0f, -1.0f};
            c->sunPos = {0.0f, 0.0f, 0.0f, 1.0f};
            c->direct = {1.0f, 1.0f, 1.0f, 1.0f};
            c->specular = {0.0f, 0.0f, 0.0f, 50.0f};
        } else {
            const Vector3f& d = zone.sunDirection;
            const f32 len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            const f32 inv = len > 0.0f ? -1.0f / len : 0.0f;
            c->sunToward = {d.x * inv, d.y * inv, d.z * inv, -1.0f};
            c->sunPos = V4(passSun_.position, 1.0f);
            c->sunFalloff = passSun_.attenuation;
            c->ambient = V4(zone.ambient, 1.0f);
            c->direct = V4(zone.direct, 1.0f);
            c->specular = V4(zone.sunColor, 50.0f);
        }
        // Fog id 1, the zone's list (7 under water, the underwater light's).
        c->params = {1.0f, 0.0f, 0.0f, 0.0f};
        gfxDev->UnmapBuffer(liquidCb_);
    }

    // The frame: water's Texture[0] over Int[1] ms, magma's over 1250 ms; at
    // detail 1, Texture[2]'s first, the bump.
    const auto& frames = surf.liquidTextures[medium ? 2 : 0];
    const i32 frame = medium ? (frames.empty() ? -1 : 0)
                             : WmoLiquidFrame(static_cast<u32>(frames.size()),
                                              magma ? 1250u : row->ints[1], timeMs);
    gfx::TextureHandle tex = rs_.Textures().GetDefaults().Grey;
    if (frame >= 0 && item.view->textures) {
        const gfx::TextureHandle h = item.view->textures->Get(frames[static_cast<usize>(frame)]);
        if (h != gfx::TextureHandle::Invalid)
            tex = h;
    }

    cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
    cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, passCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, passCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, liquidCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 2, liquidCb_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, tex);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0,
                     rs_.Samplers().WrapVariant(assets::kSamplerWrapBitsMask));
    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::WmoUber);
        d.blendClass = static_cast<u8>(item.key.blend);
        d.streamMask = debug::kStreamBase;
        d.surface = static_cast<i32>(item.key.surface);
        d.filterMode = 2;
        d.psoKey = debug::TracePsoKey({.psPermute = magma ? 1u : (medium ? 2u : 0u),
                                       .vertexLayout = key.layoutId,
                                       .extraRtvCount = key.extraRtvCount});
        if (frame >= 0)
            d.texIds[0] = frames[static_cast<usize>(frame)];
        debug::RecordUnlitDraw(d, *item.view, geo, ctx);
    }
    cmd->DrawIndexed(geo.indexCount);
}

} // namespace whiteout::flakes::renderer::profiles::wow

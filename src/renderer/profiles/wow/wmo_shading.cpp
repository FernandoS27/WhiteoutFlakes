#include "wmo_shading.h"

#include "m2_material.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/core/render_detail.h"
#include "renderer/core/render_profile.h"
#include "renderer/debug/draw_trace_hooks.h"
#include "renderer/depth_copy/depth_copy_service.h"
#include "renderer/mesh_overlay/mesh_overlay_renderer.h"
#include "renderer/model/render_model.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"

#include <whiteout/models/wow/wmo/runtime.h>

#include "compiled_shaders.h"

#include <algorithm>
#include <cfloat>
#include <cstddef>
#include <set>

namespace whiteout::flakes::renderer::profiles::wow {

using whiteout::flakes::renderer::model::GPUGeoset;
namespace wmo = ::whiteout::models::wow::wmo;

namespace {

// The vertex the adapter emits (io::WmoVertex): position, normal, UV sets 0–3
// and three colours. Bound at semantic index 0 throughout — the UV pairs as two
// float4s — in WmoVSInput's order, which Vulkan, WebGPU and Metal take
// locations from. False for a buffer not laid out that way.
bool WmoInputElements(const core::VertexLayoutCache& layouts, u32 layoutId,
                      std::array<gfx::InputElement, 7>& out) {
    const model::VertexAttribute* pos = nullptr;
    const model::VertexAttribute* nrm = nullptr;
    const model::VertexAttribute* uv[4] = {};
    const model::VertexAttribute* col[3] = {};
    for (const auto& a : layouts.Attributes(layoutId)) {
        if (a.semantic == core::VertexSemantic::Position && a.semanticIndex == 0)
            pos = &a;
        else if (a.semantic == core::VertexSemantic::Normal && a.semanticIndex == 0)
            nrm = &a;
        else if (a.semantic == core::VertexSemantic::TexCoord && a.semanticIndex < 4)
            uv[a.semanticIndex] = &a;
        else if (a.semantic == core::VertexSemantic::Color && a.semanticIndex < 3)
            col[a.semanticIndex] = &a;
    }
    if (!pos || !nrm || !uv[0] || !uv[1] || !uv[2] || !uv[3] || !col[0] || !col[1] || !col[2])
        return false;
    if (uv[1]->offset != uv[0]->offset + 8 || uv[3]->offset != uv[2]->offset + 8)
        return false;
    out = {{
        {"POSITION", 0, pos->format, pos->offset, 0},
        {"NORMAL", 0, nrm->format, nrm->offset, 0},
        {"TEXCOORD", 0, gfx::Format::R32G32B32A32_FLOAT, uv[0]->offset, 0},
        {"TANGENT", 0, gfx::Format::R32G32B32A32_FLOAT, uv[2]->offset, 0},
        {"COLOR", 0, gfx::Format::R8G8B8A8_UNORM, col[0]->offset, 0},
        {"BLENDWEIGHT", 0, gfx::Format::R8G8B8A8_UNORM, col[1]->offset, 0},
        {"BLENDINDICES", 0, gfx::Format::R8G8B8A8_UNORM, col[2]->offset, 0},
    }};
    return true;
}

Vector4f V4(const Vector3f& v, f32 w = 0.0f) {
    return {v.x, v.y, v.z, w};
}

bool IsBlack(const Vector3f& c) {
    return c.x == 0.0f && c.y == 0.0f && c.z == 0.0f;
}

Vector3f Mid(const Vector3f& a, const Vector3f& b) {
    return {(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f};
}

} // namespace

void WmoShading::Init() {
    if (initTried_)
        return;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    initTried_ = true;

    using namespace whiteout::flakes::Shaders;
    const gfx::GfxApi api = gfxDev->GetApi();
    auto mk = [&](gfx::ShaderStage stage, const u8* dxbc, usize dxbcN, const u8* spv, usize spvN,
                  const u8* wgsl, usize wgslN, const u8* mtl, usize mtlN) {
        switch (api) {
        case gfx::GfxApi::Vulkan:
            return gfxDev->CreateShader(stage, spv, spvN);
        case gfx::GfxApi::WebGPU:
            return gfxDev->CreateShader(stage, wgsl, wgslN);
        case gfx::GfxApi::Metal:
            return gfxDev->CreateShader(stage, mtl, mtlN);
        default:
            return gfxDev->CreateShader(stage, dxbc, dxbcN);
        }
    };
#define WDX_WMO_BLOB(name)                                                                         \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_WMO_BLOB(WmoVs));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_WMO_BLOB(WmoPs));
    psPrepass_ = mk(gfx::ShaderStage::Pixel, WDX_WMO_BLOB(WmoPsPrepass));
    psPrepassOpaque_ = mk(gfx::ShaderStage::Pixel, WDX_WMO_BLOB(WmoPsPrepassOpaque));
    psDebug_ = mk(gfx::ShaderStage::Pixel, WDX_WMO_BLOB(WmoPsDebug));
    vsOverlay_ = mk(gfx::ShaderStage::Vertex, WDX_WMO_BLOB(WmoOverlayVS));
    vsShadow_ = mk(gfx::ShaderStage::Vertex, WDX_WMO_BLOB(WmoShadowVs));
    psShadow_ = mk(gfx::ShaderStage::Pixel, WDX_WMO_BLOB(WmoShadowPs));
    vsLiquidWater_ = mk(gfx::ShaderStage::Vertex, WDX_WMO_BLOB(LiquidWaterVs));
    psLiquidWater_ = mk(gfx::ShaderStage::Pixel, WDX_WMO_BLOB(LiquidWaterPs));
    vsLiquidMagma_ = mk(gfx::ShaderStage::Vertex, WDX_WMO_BLOB(LiquidMagmaVs));
    psLiquidMagma_ = mk(gfx::ShaderStage::Pixel, WDX_WMO_BLOB(LiquidMagmaPs));
    vsLiquidProcWater_ = mk(gfx::ShaderStage::Vertex, WDX_WMO_BLOB(LiquidProcWaterVs));
    psLiquidMediumWater_ = mk(gfx::ShaderStage::Pixel, WDX_WMO_BLOB(LiquidMediumWaterPs));
    vsDetail_ = mk(gfx::ShaderStage::Vertex, WDX_WMO_BLOB(DetailDoodadVs));
    psDetail_ = mk(gfx::ShaderStage::Pixel, WDX_WMO_BLOB(DetailDoodadPs));
#undef WDX_WMO_BLOB

    constexpr u32 kCbRingSlots = 4096;
    drawCb_ = gfxDev->CreateBuffer({
        .size = sizeof(DrawCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    passCb_ = gfxDev->CreateBuffer({
        .size = sizeof(PassCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    liquidCb_ = gfxDev->CreateBuffer({
        .size = sizeof(LiquidCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 256,
    });
    detailCb_ = gfxDev->CreateBuffer({
        .size = sizeof(DetailCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 1024,
    });
    shadowPassCb_ = gfxDev->CreateBuffer({
        .size = sizeof(PassCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 8,
    });
    debugCb_ = gfxDev->CreateBuffer({
        .size = sizeof(core::DebugViewCbData),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
}

void WmoShading::ReleaseGpu() {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    for (auto& [key, pso] : psos_) {
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    }
    psos_.clear();
    for (auto& [key, pso] : shadowPsos_) {
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    }
    shadowPsos_.clear();
    for (auto& [key, pso] : liquidPsos_) {
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    }
    liquidPsos_.clear();
    for (auto& [key, pso] : detailPsos_) {
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    }
    detailPsos_.clear();
    for (gfx::BufferHandle* b :
         {&passCb_, &drawCb_, &debugCb_, &shadowPassCb_, &liquidCb_, &detailCb_}) {
        if (*b != gfx::BufferHandle::Invalid)
            gfxDev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    vs_ = gfx::ShaderHandle::Invalid;
    ps_ = gfx::ShaderHandle::Invalid;
    psPrepass_ = gfx::ShaderHandle::Invalid;
    psPrepassOpaque_ = gfx::ShaderHandle::Invalid;
    psDebug_ = gfx::ShaderHandle::Invalid;
    vsOverlay_ = gfx::ShaderHandle::Invalid;
    vsShadow_ = gfx::ShaderHandle::Invalid;
    psShadow_ = gfx::ShaderHandle::Invalid;
    for (gfx::ShaderHandle* s : {&vsLiquidWater_, &psLiquidWater_, &vsLiquidMagma_, &psLiquidMagma_,
                                 &vsLiquidProcWater_, &psLiquidMediumWater_, &vsDetail_, &psDetail_})
        *s = gfx::ShaderHandle::Invalid;
    initTried_ = false;
}

bool WmoShading::IsAvailable() const {
    return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid &&
           passCb_ != gfx::BufferHandle::Invalid && drawCb_ != gfx::BufferHandle::Invalid;
}

const WmoSurfaceTable* WmoShading::TableOf(const render_detail::RenderableView& view) {
    if (!view.surfaceTable || view.surfaceTable->Product() != core::ProductId::Wow)
        return nullptr;
    return static_cast<const WmoSurfaceTable*>(view.surfaceTable);
}

gfx::PipelineHandle WmoShading::GetOrBuildPso(const PsoKey& key) {
    if (auto it = psos_.find(key); it != psos_.end())
        return it->second;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return gfx::PipelineHandle::Invalid;

    std::array<gfx::InputElement, 7> elements;
    if (!WmoInputElements(rs_.Pipeline().VertexLayouts(), key.layoutId, elements))
        return gfx::PipelineHandle::Invalid;

    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vs_;
    switch (key.program) {
    case Program::Prepass:
        desc.ps = psPrepass_;
        break;
    case Program::PrepassOpaque:
        desc.ps = psPrepassOpaque_;
        break;
    default:
        desc.ps = key.debug ? psDebug_ : ps_;
        break;
    }
    if (desc.ps == gfx::ShaderHandle::Invalid)
        return gfx::PipelineHandle::Invalid;
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = key.stride;
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = key.program == Program::Forward ? WmoBlendDesc(key.blend) : gfx::BlendDesc{};
    desc.depthStencil = M2DepthStencilFor(key.depthWrite ? M2DepthRow::Write : M2DepthRow::NoWrite);
    // The `.m2` path's raster for the same cull choice: two-sided culls
    // nothing, and a mirrored placement culls the other faces.
    desc.rasterizer = M2StateFor(M2Blend::Opaque, key.cull ? 0 : kM2TwoSided, key.mirrored).raster;
    desc.rtvFormat = key.rtv;
    desc.dsvFormat = key.dsv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraRtvCount;

    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    psos_.emplace(key, pso);
    return pso;
}

gfx::PipelineHandle WmoShading::GetOrBuildShadowPso(u32 layoutId, u32 stride) {
    const std::pair<u32, u32> key{layoutId, stride};
    if (auto it = shadowPsos_.find(key); it != shadowPsos_.end())
        return it->second;
    auto* gfxDev = rs_.Pipeline().Gfx();
    std::array<gfx::InputElement, 7> elements;
    if (!gfxDev || vsShadow_ == gfx::ShaderHandle::Invalid ||
        psShadow_ == gfx::ShaderHandle::Invalid ||
        !WmoInputElements(rs_.Pipeline().VertexLayouts(), layoutId, elements))
        return gfx::PipelineHandle::Invalid;

    // The `.m2` caster's state, culling nothing: depth alone, LEQUAL with
    // write and unclipped, no bias (WMO_RENDER_RE.md part 2 §2.2).
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vsShadow_;
    desc.ps = psShadow_;
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = stride;
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend.colorWrite = false;
    desc.blend.alphaWrite = false;
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = true;
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    desc.rasterizer.cull = gfx::CullMode::None;
    desc.rasterizer.depthClip = false;
    desc.rtvFormat = gfx::Format::Unknown;
    desc.dsvFormat = gfx::Format::D32_FLOAT;

    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    shadowPsos_.emplace(key, pso);
    return pso;
}

void WmoShading::DrawShadowCasters(const render_detail::CollectedDrawLists& lists,
                                   const Matrix44f& lightView, const WowCascade& cascade) {
    Init();
    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!cmd || !IsAvailable() || shadowPassCb_ == gfx::BufferHandle::Invalid)
        return;

    // Each `.wmo` view the frame draws, once.
    std::set<const render_detail::RenderableView*> views;
    for (const auto* list : {&lists.lists.opaque, &lists.lists.transparent}) {
        for (const auto& item : *list) {
            if (item.key.model == core::ShadingModelId::WmoUber && item.view)
                views.insert(item.view);
        }
    }
    if (views.empty())
        return;
    if (auto* c = static_cast<PassCb*>(gfxDev->MapBuffer(shadowPassCb_))) {
        *c = PassCb{};
        c->view = lightView.transpose();
        c->projection = cascade.projection.transpose();
        gfxDev->UnmapBuffer(shadowPassCb_);
    }

    const auto& defaults = rs_.Textures().GetDefaults();
    for (const render_detail::RenderableView* view : views) {
        const WmoSurfaceTable* table = TableOf(*view);
        if (!table || !view->geosets)
            continue;
        const auto& boxes = table->GroupWorldBoxes();
        for (const GPUGeoset& geo : *view->geosets) {
            const WmoSurface* surf = geo.surfaceCount ? table->Surface(geo.surfaceBegin) : nullptr;
            if (!surf || !surf->caster || !table->LodVisible(*surf))
                continue;
            if (surf->group < boxes.size() &&
                !WowCascadeTouches(cascade, boxes[surf->group].minimum, boxes[surf->group].maximum))
                continue;
            const gfx::PipelineHandle pso = GetOrBuildShadowPso(geo.layoutId, geo.baseStride);
            if (pso == gfx::PipelineHandle::Invalid)
                continue;
            // A placement here never fades, so no caster dithers.
            if (auto* c = static_cast<DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
                *c = DrawCb{};
                c->world = view->worldTransform.transpose();
                c->params = {1.0f, surf->alphaTest ? 1.0f : 0.0f, 0.0f, 0.0f};
                gfxDev->UnmapBuffer(drawCb_);
            }
            cmd->BindPipeline(pso);
            cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
            cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
            cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, shadowPassCb_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, shadowPassCb_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, drawCb_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, drawCb_);
            // The material's first texture through its own sampler, which
            // ignores MOMT's clamp flags: wrap both ways.
            gfx::TextureHandle tex = defaults.White;
            if (surf->textureId[0] >= 0 && view->textures) {
                const gfx::TextureHandle h = view->textures->Get(surf->textureId[0]);
                if (h != gfx::TextureHandle::Invalid)
                    tex = h;
            }
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, tex);
            cmd->BindSampler(gfx::ShaderStage::Pixel, 0,
                             rs_.Samplers().WrapVariant(assets::kSamplerWrapBitsMask));
            cmd->DrawIndexed(geo.indexCount);
        }
    }
}

f32 WmoShading::UnitsPerYard() const {
    return rs_.Pipeline().ActiveProfile().WorldScale();
}

WmoShading::FogCb WmoShading::FogFor(const core::PassContext& ctx, bool interior) const {
    FogCb f;
    WowFogRecords records = MakeWowFogRecords(rs_.Scene().WowZoneLight(), kWowFarClip);
    if (interior) {
        records.count = 1;
        records.rec[0] = MakeWowInteriorFogRecord(rs_.Scene().WowZoneLight(), kWowFarClip);
    }
    for (u32 r = 0; r < records.count; ++r)
        for (u32 i = 0; i < 14; ++i)
            f.reg[r * 14 + i] = records.rec[r].reg[i];
    f.count = {static_cast<f32>(records.count), 0.0f, 0.0f, 0.0f};
    f.frame = {ctx.cameraPos.x, ctx.cameraPos.y, ctx.cameraPos.z, 1.0f / UnitsPerYard()};
    return f;
}

WmoShading::ModeColors WmoShading::ColorsFor(WmoLightMode mode,
                                             const WmoSurfaceTable& table) const {
    const WowZoneLight& zone = rs_.Scene().WowZoneLight();
    ModeColors c;
    switch (mode) {
    case WmoLightMode::Exterior:
        c.direct = zone.direct;
        c.sky = zone.ambient;
        c.horizon = IsBlack(zone.horizon) ? zone.ambient : zone.horizon;
        c.ground = IsBlack(zone.ground) ? zone.ambient : zone.ground;
        break;
    case WmoLightMode::Interior: {
        // The camera's blend while it stands in this WMO, else the placement's.
        const auto& amb = table.CameraAmbient() ? *table.CameraAmbient() : table.Ambient();
        c.sky = amb[0];
        c.horizon = amb[1];
        c.ground = amb[2];
        break;
    }
    case WmoLightMode::Window: {
        // DayNight's window colours: the sun and the ambient met halfway, the
        // ambient side lifted by 16/255.
        c.direct = Mid(zone.direct, zone.ambient);
        const Vector3f m = Mid(zone.ambient, zone.direct);
        const f32 lift = 16.0f / 255.0f;
        c.sky = {std::min(m.x + lift, 1.0f), std::min(m.y + lift, 1.0f),
                 std::min(m.z + lift, 1.0f)};
        c.horizon = c.sky;
        c.ground = c.sky;
        break;
    }
    default:
        break;
    }
    return c;
}

bool WmoShading::BeginPass(const core::PassContext& ctx,
                           const render_detail::CollectedDrawLists& lists) {
    (void)lists;
    Init();
    if (!IsAvailable())
        return false;
    passNormals_ = ctx.normals;
    passLightBuffer_ = ctx.lightBuffer;
    passShadowMask_ = ctx.shadowMask;
    passShadowCascades_ = ctx.shadowCascades;
    passShadows_ = ctx.shadowRows != nullptr;
    passDebug_ = ctx.debug;
    passDebugTarget_ = ctx.debugTarget;
    // The sun's direction, position and falloff, which every batch's light
    // block carries whatever its mode (the effect's staging, cb8[3..5]).
    passSun_ = M2WorldLighting(rs_.Scene().WowZoneLight(), UnitsPerYard());

    auto* gfxDev = rs_.Pipeline().Gfx();
    if (auto* c = static_cast<PassCb*>(gfxDev->MapBuffer(passCb_))) {
        *c = PassCb{};
        c->view = ctx.view.transpose();
        c->projection = ctx.projection.transpose();
        c->cameraPosWS = V4(ctx.cameraPos);
        c->fog = FogFor(ctx);
        c->interiorFog = FogFor(ctx, true);
        c->viewAxis = DepthCopyViewAxis(ctx.view, ctx.projection, ctx.cameraPos);
        std::vector<WowPointLight> lights;
        if (rs_.Settings().M2ModelLights())
            lights = CollectWowPointLights(rs_.Scene().Actors().All());
        const usize n = std::min<usize>(lights.size(), kWowClusterLights);
        c->clusterCount = {static_cast<f32>(n), 0.0f, 0.0f, 0.0f};
        for (usize i = 0; i < n; ++i) {
            const WowLightRows r = WowLightRowsOf(lights[i]);
            c->clusterPos[i] = r.posStart;
            c->clusterColor[i] = r.colorInv;
            c->clusterOuter[i] = r.outer;
            c->clusterShape[i] = r.shape;
            c->clusterAxis[i] = r.axis;
            c->clusterCone[i] = r.cone;
        }
        for (usize r = 0; r < 47; ++r)
            c->shadowRows[r] =
                ctx.shadowRows ? ctx.shadowRows[r] : Vector4f{0.0f, 0.0f, 0.0f, 0.0f};
        c->aoParams = {rs_.Scene().WowZoneLight().ssaoK, 0.0f, 0.0f, 0.0f};
        gfxDev->UnmapBuffer(passCb_);
    }
    return true;
}

void WmoShading::Draw(const render_detail::DrawItem& item, const core::PassContext& ctx) {
    if (!item.view || item.geoIdx < 0 || !item.view->geosets)
        return;
    const auto& geosets = *item.view->geosets;
    if (static_cast<usize>(item.geoIdx) >= geosets.size())
        return;
    const GPUGeoset& geo = geosets[static_cast<usize>(item.geoIdx)];
    const WmoSurfaceTable* table = TableOf(*item.view);
    const WmoSurface* surf = table ? table->Surface(item.key.surface) : nullptr;
    if (!surf)
        return;
    if (surf->liquid) {
        DrawLiquid(item, ctx, *surf, geo);
        return;
    }
    if (surf->detail) {
        DrawDetailDoodads(item, ctx, *surf, geo);
        return;
    }
    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!cmd)
        return;

    // Slot 0, the interior-fog variant, for an interior group while the eye
    // stands in an interior of this WMO (`MapObjRender_AddVisGroupInst`).
    const u32 state =
        table->InteriorFogSlot() && surf->interiorGroup ? surf->stateInteriorFog : surf->state;
    const u32 blend = WmoStateBlend(state);
    const u32 shader = WmoStateShader(state);
    const bool transparent = WmoStateClass(state) == 2;
    const bool prepass = ctx.pass == core::PassSlot::Normals;
    // 12.1's prepass holds the opaque batches (MOPB): blend 0 through
    // `prepassmapobj`, the alpha key through uber's PREPASS.
    if (prepass && transparent)
        return;

    PsoKey key;
    key.rtv = prepass ? RenderPipeline::kNormalBufferFormat : rs_.Pipeline().SceneTargetFormat();
    key.dsv = rs_.Pipeline().DepthStencilFormat();
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    key.extraRtvCount = prepass ? 0 : rs_.Pipeline().SceneExtraRtvFormats(extra);
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    key.layoutId = geo.layoutId;
    key.stride = geo.baseStride;
    key.blend = static_cast<u8>(blend);
    key.cull = WmoStateCull(state);
    key.mirrored = item.view->mirrored;
    key.depthWrite = !transparent;
    key.program =
        !prepass ? Program::Forward : (blend == 0 ? Program::PrepassOpaque : Program::Prepass);
    key.debug = !prepass && passDebug_.debugSurfaces && psDebug_ != gfx::ShaderHandle::Invalid;
    const gfx::PipelineHandle pso = GetOrBuildPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    const auto& defaults = rs_.Textures().GetDefaults();
    // The opaque list reads the light buffer and the shadow mask the prepass
    // fed; the transparent list sums the clusters and filters the cascades.
    const bool lightBuffer = !transparent && passLightBuffer_ != gfx::TextureHandle::Invalid;
    const f32 lightSource = lightBuffer ? 1.0f : (transparent ? 2.0f : 0.0f);
    f32 shadowSource = 0.0f;
    if (passShadows_)
        shadowSource =
            transparent ? 2.0f : (passShadowMask_ != gfx::TextureHandle::Invalid ? 1.0f : 0.0f);

    if (auto* c = static_cast<DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        *c = DrawCb{};
        c->world = item.view->worldTransform.transpose();

        // Texture matrices: identity; on the second, shader 11's ten-second
        // scroll or shader 8's view-to-world in yards (`sub_1419CA620`), the
        // planar UVs' world; then a moving MOUV replaces both whole
        // (`MapObjRender_DrawBatchRun`), shader 8's planar included.
        c->texRows[0] = {1.0f, 0.0f, 0.0f, 0.0f};
        c->texRows[1] = {0.0f, 1.0f, 0.0f, 0.0f};
        c->texRows[2] = {1.0f, 0.0f, 0.0f, 0.0f};
        c->texRows[3] = {0.0f, 1.0f, 0.0f, 0.0f};
        const u32 timeMs = static_cast<u32>(std::max(rs_.Scene().GetAnimationTime(), 0));
        if (shader == 11) {
            c->texRows[2].w = static_cast<f32>(timeMs % 10000u) * 0.0001f;
        } else if (shader == 8) {
            // 12.1's view is ours with z flipped.
            const auto& v = ctx.view.data;
            const f32 yards = 1.0f / UnitsPerYard();
            c->texRows[2] = {v[0][0], v[0][1], -v[0][2], ctx.cameraPos.x * yards};
            c->texRows[3] = {v[1][0], v[1][1], -v[1][2], ctx.cameraPos.y * yards};
        }
        if (surf->uvAnimated) {
            const wmo::UvScroll s = wmo::uvScroll(surf->uvAnimation, timeMs);
            if (s.animated) {
                c->texRows[0] = {1.0f, 0.0f, 0.0f, s.layer0.x};
                c->texRows[1] = {0.0f, 1.0f, 0.0f, s.layer0.y};
                c->texRows[2] = {1.0f, 0.0f, 0.0f, s.layer1.x};
                c->texRows[3] = {0.0f, 1.0f, 0.0f, s.layer1.y};
            }
        }

        // cb8: the primary mode's colours, SIDN on the ambients, the sun.
        const WmoLightMode mode = WmoStateLight(state);
        ModeColors primary = ColorsFor(mode, *table);
        if (surf->sidn) {
            const f32 night =
                WmoSidnWeight(static_cast<f32>(rs_.Settings().WowTimeOfDayMinutes()) / 1440.0f);
            const Vector3f add = {surf->sidnColor.x * night, surf->sidnColor.y * night,
                                  surf->sidnColor.z * night};
            for (Vector3f* v : {&primary.sky, &primary.horizon, &primary.ground})
                *v = {v->x + add.x, v->y + add.y, v->z + add.z};
        }
        c->light.sky = V4(primary.sky);
        c->light.horizon = V4(primary.horizon);
        c->light.ground = V4(primary.ground);
        c->light.direction = V4(passSun_.direction);
        c->light.position = V4(passSun_.position);
        c->light.attenuation = passSun_.attenuation;
        c->light.diffuse = V4(primary.direct);
        const ModeColors second = ColorsFor(WmoStateLight2(state), *table);
        c->light2Sky = V4(second.sky);
        c->light2Ground = V4(second.ground);
        c->light2Horizon = V4(second.horizon);
        c->light2Direct = V4(second.direct);

        c->material[0] = static_cast<i32>(shader);
        c->material[1] = static_cast<i32>(mode);
        c->material[2] = WmoAlphaMode(blend);
        c->material[3] = static_cast<i32>(WmoPixelLightMode(mode));
        const WmoUvGenerators gens = WmoUvGeneratorsFor(shader);
        c->uvGen[0] = gens.uv[0];
        c->uvGen[1] = gens.uv[1];
        c->uvGen[2] = gens.uv[2];
        c->uvGen[3] = WmoStateDual(state) ? 1 : 0;
        // The emissive fade by the group fade distance, the LOD's first
        // threshold (0xFFFF without LOD).
        const Vector2f fade = wmo::emissiveFade(table->Lod().sdfd);
        c->params = {WmoEnvUvMode(shader), surf->exteriorAmbient ? 1.0f : 0.0f, fade.x, fade.y};
        c->extensionColor = surf->extensionColor;
        // The fog bits alone decide fog: without them 12.1 binds its no-fog
        // record. Both sides of a transition only where the second record is
        // the interior one (state bit 26 clear).
        const u32 fog = WmoStateFog(state);
        const bool fogOn = fog != 0;
        const bool dualFog = fogOn && WmoStateDual(state) && (WmoStateFog2(state) & 0x2u) == 0;
        const f32 fogSource = !fogOn ? 0.0f : dualFog ? 2.0f : (fog & 0x2u) ? 1.0f : 3.0f;
        c->source = {lightSource, shadowSource, fogSource, 1.0f};
        gfxDev->UnmapBuffer(drawCb_);
    }

    // Not in a view that leaves the surfaces to the overlay: See-Through's face
    // pass draws into a target of its own (MeshOverlayRenderer::BeginFacePass).
    if (passDebug_.drawSurfaces)
        cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
    cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, passCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, passCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, drawCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, drawCb_);
    if (key.debug) {
        if (auto* c = static_cast<core::DebugViewCbData*>(gfxDev->MapBuffer(debugCb_))) {
            *c = core::MakeDebugViewCb(passDebug_, passDebugTarget_, 0, shader, 4.0f);
            gfxDev->UnmapBuffer(debugCb_);
        }
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 3, debugCb_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 3, debugCb_);
    }

    // The mesh overlay, after the surface it outlines.
    auto emitOverlay = [&] {
        auto& overlay = rs_.Pipeline().MeshOverlay();
        if (prepass || !overlay.WantsGeoset(ctx.pass, *item.view, item.geoIdx, false))
            return;
        mesh_overlay::OverlayDraw d;
        d.view = item.view;
        d.geoIdx = item.geoIdx;
        d.vs = vsOverlay_;
        d.cbSlot = 3;
        d.target.rtv = key.rtv;
        d.target.extra[0] = key.extra0;
        d.target.extra[1] = key.extra1;
        d.target.extra[2] = key.extra2;
        d.target.extraCount = key.extraRtvCount;
        d.target.dsv = key.dsv;
        overlay.Emit(cmd, d);
    };
    if (!passDebug_.drawSurfaces) {
        emitOverlay();
        return;
    }

    // Every slot, every draw: a slot 12.1 leaves empty binds its 1×1
    // transparent black, and a descriptor the shader kept but nothing wrote
    // loses the device on Vulkan. The first five take the material's wrap.
    const u32 clampMask =
        (surf->materialFlags & 0x40u ? 1u : 0u) | (surf->materialFlags & 0x80u ? 2u : 0u);
    const u32 wrap = assets::kSamplerWrapBitsMask & ~clampMask;
    for (u32 t = 0; t < kWmoTextureSlots; ++t) {
        gfx::TextureHandle tex = defaults.Black;
        if (surf->textureId[t] >= 0 && item.view->textures) {
            const gfx::TextureHandle h = item.view->textures->Get(surf->textureId[t]);
            if (h != gfx::TextureHandle::Invalid)
                tex = h;
        }
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, t, tex);
    }
    for (u32 s = 0; s < 5; ++s) {
        // Shader 22 forces wrap on all five.
        cmd->BindSampler(
            gfx::ShaderStage::Pixel, s,
            rs_.Samplers().WrapVariant(shader == 22 ? assets::kSamplerWrapBitsMask : wrap));
    }
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 9,
                            passLightBuffer_ != gfx::TextureHandle::Invalid ? passLightBuffer_
                                                                            : defaults.Black);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 10,
                            passShadowMask_ != gfx::TextureHandle::Invalid ? passShadowMask_
                                                                           : defaults.White);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 11, passShadowCascades_);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 5, rs_.Samplers().ShadowComparison());

    if (!prepass && debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::WmoUber);
        d.blendClass = static_cast<u8>(item.key.blend);
        d.streamMask = debug::kStreamBase;
        d.surface = static_cast<i32>(item.key.surface);
        d.matFlags = surf->materialFlags;
        d.filterMode = static_cast<i32>(blend);
        d.psoKey = debug::TracePsoKey({
            .vsPermute = static_cast<u32>(WmoStateLight(state)),
            .psPermute = shader,
            .matAlpha = blend,
            .disables = surf->materialFlags,
            .vertexLayout = key.layoutId,
            .extraRtvCount = key.extraRtvCount,
        });
        for (u32 u = 0; u < 4 && u < debug::kTraceTexSlots; ++u)
            d.texIds[u] = surf->textureId[u];
        debug::RecordUnlitDraw(d, *item.view, geo, ctx);
    }
    cmd->DrawIndexed(geo.indexCount);
    emitOverlay();
}

core::SurfaceClass WmoShading::Classify(const render_detail::RenderableView& view,
                                        const GPUGeoset& geo) const {
    (void)view;
    (void)geo;
    return {.visible = true, .blend = core::BlendClass::Opaque, .needsDepthFill = false};
}

core::SurfaceClass WmoShading::ClassifySurface(const render_detail::RenderableView& view,
                                               const GPUGeoset& geo, u32 surface) const {
    (void)geo;
    const WmoSurfaceTable* table = TableOf(view);
    const WmoSurface* s = table ? table->Surface(surface) : nullptr;
    if (!s || s->caster || view.parentVisibility <= 0.0f || !table->LodVisible(*s))
        return {.visible = false};
    // Detail doodads draw in the transparent pass, forward-lit, never in the
    // prepass (RE_DETAIL_DOODAD_DRAW §1).
    if (s->detail)
        return {.visible = true, .blend = core::BlendClass::Transparent};
    // A liquid's list is its LiquidMaterial's (`Liquid_CRenderer_Draw`).
    if (s->liquid)
        return {.visible = true,
                .blend = s->liquidTransparent ? core::BlendClass::Transparent
                                              : core::BlendClass::Opaque};
    // Blend 0 and 1 go to the opaque list, the rest to the transparent one.
    const bool transparent = WmoStateClass(s->state) == 2;
    return {.visible = true,
            .blend = transparent ? core::BlendClass::Transparent : core::BlendClass::Opaque};
}

void WmoShading::M2SortKeys(const render_detail::RenderableView& view, const GPUGeoset& geo,
                            u32 surface, const render_detail::M2SortInputs& in,
                            render_detail::M2SortKey& key) const {
    (void)geo;
    (void)in;
    // 12.1 draws its WMO transparent list as one block ahead of the models'
    // sorted list (camera above water), and does not depth-sort it: it orders
    // it by the batch's material, then by batch. FLT_MAX leads the list.
    const WmoSurfaceTable* table = TableOf(view);
    const WmoSurface* s = table ? table->Surface(surface) : nullptr;
    key.key1 = FLT_MAX;
    // The water surfaces after the whole WMO list (`WorldRender_LiquidStage1`).
    key.key2 = s && s->liquid ? -1.0f : 0.0f;
    key.kind = render_detail::M2SortKey::Batch;
    key.textureCount = 1;
    key.texture[0] = s ? static_cast<i32>(s->material) : 0;
    key.index = surface;
    // The detail doodads between the two (`WorldRender_DetailDoodads`), a
    // group at a time, then by mode, ramp and kind (`sub_141B554F0`).
    if (s && s->detail) {
        key.key2 = -0.5f;
        key.textureCount = 3;
        key.texture[0] = static_cast<i32>(s->group);
        key.texture[1] = s->detailMode * 2 + (s->detailRamp[0] >= 0 ? 1 : 0);
        key.texture[2] = static_cast<i32>(s->detailDoodad);
    }
}

core::VertexNeeds WmoShading::Needs(u32 surface) const {
    (void)surface;
    return core::VertexNeeds{.position = true, .normal = true, .uvSets = 4, .colors = true};
}

i32 WmoShading::SelectLights(bls::FrameInputs& frame, const bls::LightingContext& lighting,
                             const Matrix44f& viewMat, const Vector3f& surfaceWS) const {
    (void)frame;
    (void)lighting;
    (void)viewMat;
    (void)surfaceWS;
    return 0;
}

core::EmitMask WmoShading::Emits(u32 surface, core::PassSlot pass) const {
    (void)surface;
    (void)pass;
    return core::EmitMask::DefaultColor;
}

} // namespace whiteout::flakes::renderer::profiles::wow

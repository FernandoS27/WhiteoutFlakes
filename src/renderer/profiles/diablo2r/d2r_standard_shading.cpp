#include "renderer/profiles/diablo2r/d2r_standard_shading.h"

#include "core/render_detail.h"
#include "core/render_profile.h"
#include "core/surface_table.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/camera.h"
#include "renderer/debug/draw_trace_hooks.h"
#include "renderer/depth_copy/depth_copy_service.h"
#include "renderer/model/render_model.h"
#include "renderer/profiles/diablo2r/d2r_light_rig.h"
#include "renderer/profiles/diablo2r/d2r_surface_table.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/types.h" // BoneVertex

#include "compiled_shaders.h"

#include <cstddef>

namespace whiteout::flakes::renderer::profiles::diablo2r {

using model::GPUGeoset;

namespace {

using BF = gfx::BlendFactor;

constexpr gfx::BlendDesc kOpaque = {.enable = false};
constexpr gfx::BlendDesc kAlphaBlend = {.enable = true,
                                        .srcColor = BF::SrcAlpha,
                                        .dstColor = BF::InvSrcAlpha,
                                        .srcAlpha = BF::One,
                                        .dstAlpha = BF::InvSrcAlpha};

Vector4f Xyz0(const Vector3f& v) {
    return {v.x, v.y, v.z, 0.0f};
}

} // namespace

D2rStandardShading::~D2rStandardShading() {
    // Empty on purpose: every handle belongs to a device RenderPipeline
    // destroys first. ReleaseGpu is the ordered teardown.
}

void D2rStandardShading::Init() {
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
#define WDX_D2R_BLOB(name)                                                                         \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_D2R_BLOB(D2rStandardVS));
    vsSkinned_ = mk(gfx::ShaderStage::Vertex, WDX_D2R_BLOB(D2rStandardSkinnedVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_BLOB(D2rStandardPS));
    psMrt_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_BLOB(D2rStandardMrtPS));
#undef WDX_D2R_BLOB

    // One map per draw, so the CB ring needs room for a busy frame.
    constexpr u32 kCbRingSlots = 2048;
    drawCb_ = gfxDev->CreateBuffer({
        .size = sizeof(D2rDrawCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    // Written once per pass; no ring.
    passCb_ = gfxDev->CreateBuffer({
        .size = sizeof(D2rPassCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
}

void D2rStandardShading::ReleaseGpu() {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    for (auto& [key, pso] : psos_)
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    psos_.clear();
    for (gfx::BufferHandle* b : {&drawCb_, &passCb_}) {
        if (*b != gfx::BufferHandle::Invalid)
            gfxDev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    vs_ = vsSkinned_ = ps_ = psMrt_ = gfx::ShaderHandle::Invalid;
    initTried_ = false;
}

bool D2rStandardShading::IsAvailable() const {
    return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid &&
           drawCb_ != gfx::BufferHandle::Invalid && passCb_ != gfx::BufferHandle::Invalid;
}

const D2rSurfaceTable* D2rStandardShading::TableOf(const render_detail::RenderableView& view) {
    return core::SurfaceTableCast<D2rSurfaceTable>(view.surfaceTable);
}

gfx::PipelineHandle D2rStandardShading::GetOrBuildPso(const PsoKey& key) {
    if (auto it = psos_.find(key); it != psos_.end())
        return it->second;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return gfx::PipelineHandle::Invalid;

    // By hand, in the VS input struct's field order: Vulkan, WebGPU and Metal
    // derive a location from the position in this array.
    const auto attrs = rs_.Pipeline().VertexLayouts().Attributes(key.layoutId);
    auto find = [&](core::VertexSemantic s) -> const core::VertexAttribute* {
        for (const auto& a : attrs)
            if (a.semantic == s && a.semanticIndex == 0)
                return &a;
        return nullptr;
    };
    const auto* pos = find(core::VertexSemantic::Position);
    const auto* nrm = find(core::VertexSemantic::Normal);
    const auto* uv = find(core::VertexSemantic::TexCoord);
    const auto* tan = find(core::VertexSemantic::Tangent);
    if (!pos || !nrm || !uv || !tan)
        return gfx::PipelineHandle::Invalid;
    std::vector<gfx::InputElement> elements{
        {"POSITION", 0, pos->format, pos->offset, 0},
        {"NORMAL", 0, nrm->format, nrm->offset, 0},
        {"TEXCOORD", 0, uv->format, uv->offset, 0},
        {"TANGENT", 0, tan->format, tan->offset, 0},
    };
    if (key.skinned) {
        // Slot 1: the BoneVertex stream the loader builds off GetSkinWeights.
        elements.push_back(
            {"BLENDWEIGHT", 0, gfx::Format::R8G8B8A8_UNORM, offsetof(BoneVertex, weights), 1});
        elements.push_back(
            {"BLENDINDICES", 0, gfx::Format::R8G8B8A8_UINT, offsetof(BoneVertex, indices), 1});
    }

    gfx::GraphicsPipelineDesc desc{};
    desc.vs = key.skinned ? vsSkinned_ : vs_;
    desc.ps = key.mrt ? psMrt_ : ps_;
    if (desc.vs == gfx::ShaderHandle::Invalid || desc.ps == gfx::ShaderHandle::Invalid)
        return gfx::PipelineHandle::Invalid;
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = key.stride;
    desc.inputSlotStrides[1] = sizeof(BoneVertex);
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = key.blended ? kAlphaBlend : kOpaque;
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = !key.blended;
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    // Counter-clockwise is the front: every shipped triangle's winding agrees
    // with its vertex normals (measured on the gate's three files).
    desc.rasterizer.cull = key.twoSided ? gfx::CullMode::None : gfx::CullMode::Back;
    desc.rasterizer.frontCCW = true;
    desc.rtvFormat = key.rtv;
    desc.dsvFormat = key.dsv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraRtvCount;
    // The MRT entry writes the attachments; a blended draw declares them only
    // to satisfy the pass and must leave the G-buffer alone.
    desc.extraColorWrite = key.mrt;

    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    psos_.emplace(key, pso);
    return pso;
}

bool D2rStandardShading::ResolveSkinned(const render_detail::RenderableView& view,
                                        const GPUGeoset& geo, gfx::BufferHandle& outPalette) const {
    outPalette = gfx::BufferHandle::Invalid;
    if (geo.deformActive || !geo.hasSkinning || geo.boneVb == gfx::BufferHandle::Invalid)
        return false;
    if (view.skinning && view.skinning->UsesPerActorPalette())
        outPalette = view.skinning->ActorPaletteCb();
    else
        outPalette = geo.bonePaletteCb;
    return outPalette != gfx::BufferHandle::Invalid;
}

bool D2rStandardShading::BeginPass(const core::PassContext& ctx,
                                   const render_detail::CollectedDrawLists& lists) {
    (void)lists; // the rig is pass-global
    Init();
    if (!IsAvailable())
        return false;
    passDrawsSurfaces_ = ctx.debug.drawSurfaces;

    const Vector3f eye = ctx.cameraPos;
    const D2rLightRig rig = D2rViewerLightRig(eye, rs_.Pipeline().FrameCamera().GetTarget());
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (auto* c = static_cast<D2rPassCb*>(gfxDev->MapBuffer(passCb_))) {
        c->view = ctx.view.transpose();
        c->projection = ctx.projection.transpose();
        c->cameraPosWS = {eye.x, eye.y, eye.z, 1.0f};
        c->depthAxis = DepthCopyViewAxis(ctx.view, ctx.projection, eye);
        c->keyDir = Xyz0(rig.keyDir);
        c->keyColor = Xyz0(rig.keyColor);
        c->fillDir = Xyz0(rig.fillDir);
        c->fillColor = Xyz0(rig.fillColor);
        c->skyColor = Xyz0(rig.skyColor);
        c->groundColor = Xyz0(rig.groundColor);
        gfxDev->UnmapBuffer(passCb_);
    }
    return true;
}

void D2rStandardShading::Draw(const render_detail::DrawItem& item, const core::PassContext& ctx) {
    if (!item.view || item.geoIdx < 0 || !item.view->geosets)
        return;
    if (ctx.pass != core::PassSlot::OpaqueColor && ctx.pass != core::PassSlot::GBuffer &&
        ctx.pass != core::PassSlot::TransparentScene)
        return;
    // A view that leaves the surfaces to the overlay draws none here.
    if (!passDrawsSurfaces_)
        return;
    const auto& geosets = *item.view->geosets;
    if (static_cast<usize>(item.geoIdx) >= geosets.size())
        return;
    const GPUGeoset& geo = geosets[static_cast<usize>(item.geoIdx)];
    const D2rSurfaceTable* table = TableOf(*item.view);
    const D2rSurface* surf = table ? table->Surface(item.key.surface) : nullptr;
    if (!surf)
        return;

    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!cmd)
        return;

    PsoKey key;
    key.rtv = rs_.Pipeline().SceneTargetFormat();
    key.dsv = rs_.Pipeline().DepthStencilFormat();
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    key.extraRtvCount = rs_.Pipeline().SceneExtraRtvFormats(extra);
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    key.layoutId = geo.layoutId;
    key.stride = geo.baseStride;
    key.blended = surf->blend == core::BlendClass::Transparent;
    key.twoSided = surf->twoSided;
    // Not keyed on ctx.pass: the scene block dispatches its opaque bucket as
    // OpaqueColor even under a G-buffer profile (M3StandardShading's note).
    key.mrt = !key.blended && key.extraRtvCount >= 2;
    gfx::BufferHandle paletteCb = gfx::BufferHandle::Invalid;
    key.skinned = ResolveSkinned(*item.view, geo, paletteCb);
    const gfx::PipelineHandle pso = GetOrBuildPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    const auto bound = [&](i32 id) {
        return id >= 0 && item.view->textures &&
               item.view->textures->Get(id) != gfx::TextureHandle::Invalid;
    };
    // A map that has not landed (or is not shipped) stays off rather than
    // sampling a default: a white normal map would tilt every normal.
    const bool albedo = bound(surf->albedo);
    const bool normal = bound(surf->normal);
    const bool orm = bound(surf->orm);
    if (auto* c = static_cast<D2rDrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        c->world = item.view->worldTransform.transpose();
        c->params0 = {surf->alphaThreshold, surf->alphaScale * geo.geosetAlpha * item.view->parentVisibility,
                      surf->twoSided ? 1.0f : 0.0f, surf->emissive};
        c->params1 = {albedo ? 1.0f : 0.0f, normal ? 1.0f : 0.0f, orm ? 1.0f : 0.0f,
                      key.blended ? 1.0f : 0.0f};
        gfxDev->UnmapBuffer(drawCb_);
    }

    cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
    if (key.skinned) {
        cmd->BindVertexBuffer(1, geo.boneVb, sizeof(BoneVertex));
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, paletteCb);
    }
    cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
    // Both CBs in both stages: Vulkan and WebGPU build one descriptor set per
    // stage from the shared layout, and an unbound declared binding is an error.
    for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel}) {
        cmd->BindConstantBuffer(stage, 0, passCb_);
        cmd->BindConstantBuffer(stage, 1, drawCb_);
    }
    // Every slot every draw: binding fewer than the compiled PS kept is a
    // descriptor nothing writes.
    const auto& defaults = rs_.Textures().GetDefaults();
    const i32 ids[3] = {surf->albedo, surf->normal, surf->orm};
    const bool on[3] = {albedo, normal, orm};
    for (u32 slot = 0; slot < 3; ++slot)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot,
                                on[slot] ? item.view->textures->Get(ids[slot]) : defaults.White);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0,
                     rs_.Samplers().WrapVariant(0x3u, rs_.Settings().TextureAnisotropy()));

    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::D2rStandard);
        d.blendClass = static_cast<u8>(item.key.blend);
        d.streamMask = debug::kStreamBase;
        d.surface = static_cast<i32>(item.key.surface);
        d.texIds[0] = surf->albedo;
        d.texIds[1] = surf->normal;
        d.texIds[2] = surf->orm;
        d.psoKey = debug::TracePsoKey({
            .psPermute = (key.blended ? 1u : 0u) | (key.mrt ? 0x100u : 0u) |
                         (key.skinned ? 0x200u : 0u) | (key.twoSided ? 0x400u : 0u),
            .vertexLayout = key.layoutId,
            .extraRtvCount = key.extraRtvCount,
        });
        d.palettePath = key.skinned ? 2 : 0;
        d.paletteSlots = (key.skinned && item.view->skinning)
                             ? item.view->skinning->GeosetPaletteSize(geo.geosetId)
                             : 0;
        debug::RecordUnlitDraw(d, *item.view, geo, ctx);
    }
    cmd->DrawIndexed(geo.indexCount);
}

core::SurfaceClass D2rStandardShading::Classify(const render_detail::RenderableView& view,
                                                const GPUGeoset& geo) const {
    (void)view;
    (void)geo;
    // Only reached for a geoset with no surface range (no table was built).
    return {.visible = true, .blend = core::BlendClass::Opaque};
}

core::SurfaceClass D2rStandardShading::ClassifySurface(const render_detail::RenderableView& view,
                                                       const GPUGeoset& geo, u32 surface) const {
    const D2rSurfaceTable* table = TableOf(view);
    const D2rSurface* s = table ? table->Surface(surface) : nullptr;
    if (!s)
        return {.visible = false};
    const f32 alpha = geo.geosetAlpha * view.parentVisibility;
    if (alpha <= 0.0f)
        return {.visible = false};
    // A fade blends whatever the material is; nothing in D2R animates one yet.
    return {.visible = true, .blend = alpha < 1.0f ? core::BlendClass::Transparent : s->blend};
}

core::VertexNeeds D2rStandardShading::Needs(u32 surface) const {
    (void)surface;
    return core::VertexNeeds{
        .position = true, .normal = true, .tangent = true, .uvSets = 1, .boneWeights = true};
}

i32 D2rStandardShading::SelectLights(bls::FrameInputs& frame, const bls::LightingContext& lighting,
                                     const Matrix44f& viewMat, const Vector3f& surfaceWS) const {
    (void)frame;
    (void)lighting;
    (void)viewMat;
    (void)surfaceWS;
    return 0; // the rig is pass-global
}

core::EmitMask D2rStandardShading::Emits(u32 surface, core::PassSlot pass) const {
    (void)surface;
    if (pass == core::PassSlot::ShadowMap || pass == core::PassSlot::DepthPrepass)
        return core::EmitMask::Depth;
    if (pass == core::PassSlot::GBuffer)
        return core::EmitMask::DefaultColor | core::EmitMask::LinearDepth | core::EmitMask::Normal;
    return core::EmitMask::DefaultColor;
}

} // namespace whiteout::flakes::renderer::profiles::diablo2r

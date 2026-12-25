#include "renderer/profiles/diablo2r/d2r_standard_shading.h"

#include "core/render_detail.h"
#include "core/render_profile.h"
#include "core/surface_table.h"
#include "io/d2r/d2r_hair_table.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/camera.h"
#include "renderer/corn_effects/corn_effects_service.h"
#include "renderer/debug/draw_trace_hooks.h"
#include "renderer/depth_copy/depth_copy_service.h"
#include "renderer/model/render_model.h"
#include "renderer/profiles/diablo2r/d2r_light_rig.h"
#include "renderer/profiles/diablo2r/d2r_surface_table.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/types.h" // BoneVertex

#include "compiled_shaders.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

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

gfx::TextureHandle MakeDepth(gfx::IGFXDevice& gfx, i32 size) {
    gfx::TextureDesc td{};
    td.width = size;
    td.height = size;
    td.arraySize = 1;
    td.format = gfx::Format::D32_FLOAT;
    td.usage = gfx::TextureUsage::DepthStencil | gfx::TextureUsage::ShaderResource;
    return gfx.CreateTexture(td, nullptr);
}

// d2r_fx.slang's output modes: the program premultiplies where it should.
gfx::BlendDesc FxBlend(u8 mode) {
    switch (mode) {
    case 0:
    case 1:
        return {.enable = true, .srcColor = BF::One, .dstColor = BF::One, .srcAlpha = BF::Zero, .dstAlpha = BF::One};
    case 2:
    case 3:
        return {.enable = true,
                .srcColor = BF::One,
                .dstColor = BF::InvSrcAlpha,
                .srcAlpha = BF::Zero,
                .dstAlpha = BF::One};
    case 5:
        return {.enable = true, .srcColor = BF::DstColor, .dstColor = BF::Zero, .srcAlpha = BF::Zero, .dstAlpha = BF::One};
    default:
        return kOpaque;
    }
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
    vsFx_ = mk(gfx::ShaderStage::Vertex, WDX_D2R_BLOB(D2rFxTrackedVS));
    vsFxSkinned_ = mk(gfx::ShaderStage::Vertex, WDX_D2R_BLOB(D2rFxTrackedSkinnedVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_BLOB(D2rStandardPS));
    psMrt_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_BLOB(D2rStandardMrtPS));
    psFx_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_BLOB(D2rFxMeshPS));
    psHair_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_BLOB(D2rHairPS));
    psHairMrt_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_BLOB(D2rHairMrtPS));
    psCaster_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_BLOB(D2rShadowCasterPS));
#undef WDX_D2R_BLOB

    // One map per draw, so the CB ring needs room for a busy frame.
    constexpr u32 kCbRingSlots = 2048;
    drawCb_ = gfxDev->CreateBuffer({
        .size = sizeof(D2rDrawCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    fxCb_ = gfxDev->CreateBuffer({
        .size = sizeof(D2rFxMeshCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 256,
    });
    // Written once per pass; no ring.
    passCb_ = gfxDev->CreateBuffer({
        .size = sizeof(D2rPassCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    casterPassCb_ = gfxDev->CreateBuffer({
        .size = sizeof(D2rPassCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    shadowFallback_ = MakeDepth(*gfxDev, 1);
}

gfx::TextureHandle D2rStandardShading::ShadowMap() {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (shadowMap_ == gfx::TextureHandle::Invalid && gfxDev)
        shadowMap_ = MakeDepth(*gfxDev, kShadowResolution);
    return shadowMap_;
}

void D2rStandardShading::ReleaseGpu() {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    for (auto& [key, pso] : psos_)
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    psos_.clear();
    for (auto& [key, gpu] : hairTables_)
        if (gpu.texture != gfx::TextureHandle::Invalid)
            gfxDev->Destroy(gpu.texture);
    hairTables_.clear();
    for (gfx::BufferHandle* b : {&drawCb_, &passCb_, &casterPassCb_, &fxCb_}) {
        if (*b != gfx::BufferHandle::Invalid)
            gfxDev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    for (gfx::TextureHandle* t : {&shadowMap_, &shadowFallback_}) {
        if (*t != gfx::TextureHandle::Invalid)
            gfxDev->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    boundPassCb_ = gfx::BufferHandle::Invalid;
    passShadow_ = gfx::TextureHandle::Invalid;
    vs_ = vsSkinned_ = vsFx_ = vsFxSkinned_ = ps_ = psMrt_ = psFx_ = psHair_ = psHairMrt_ = psCaster_ =
        gfx::ShaderHandle::Invalid;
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
    desc.vs = key.fxDisplaced ? (key.skinned ? vsFxSkinned_ : vsFx_) : (key.skinned ? vsSkinned_ : vs_);
    desc.ps = key.caster           ? psCaster_
              : key.fxMode != 0xFF ? psFx_
              : key.hair           ? (key.mrt ? psHairMrt_ : psHair_)
              : key.mrt            ? psMrt_
                                   : ps_;
    if (desc.vs == gfx::ShaderHandle::Invalid || desc.ps == gfx::ShaderHandle::Invalid)
        return gfx::PipelineHandle::Invalid;
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = key.stride;
    desc.inputSlotStrides[1] = sizeof(BoneVertex);
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = key.blended ? kAlphaBlend : kOpaque;
    if (key.fxMode != 0xFF)
        desc.blend = FxBlend(key.fxMode);
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = !key.blended || key.fxMode == 4;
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
    if (key.caster) {
        // Both faces, as a card or an open shell casts from either side; the
        // slope bias and the receiver's normal offset keep a lit face off its
        // own depth. Unclipped, so a caster before the near plane still lays.
        desc.blend = {};
        desc.blend.colorWrite = false;
        desc.blend.alphaWrite = false;
        desc.depthStencil.depthWrite = true;
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.rasterizer.depthClip = false;
        desc.rasterizer.slopeScaledDepthBias = 2.0f;
    }

    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    psos_.emplace(key, pso);
    return pso;
}

gfx::TextureHandle D2rStandardShading::HairTableTexture(const std::shared_ptr<const io::D2rHairTable>& table) {
    if (!table)
        return gfx::TextureHandle::Invalid;
    if (auto it = hairTables_.find(table.get()); it != hairTables_.end())
        return it->second.texture;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return gfx::TextureHandle::Invalid;
    const std::vector<u16> layers = io::D2rHairTableLayers(*table);
    gfx::TextureDesc desc;
    desc.width = static_cast<i32>(io::D2rHairTable::kSize);
    desc.height = static_cast<i32>(io::D2rHairTable::kSize);
    desc.mipLevels = static_cast<i32>(io::D2rHairTable::kMips);
    desc.arraySize = static_cast<i32>(io::D2rHairTable::kSize);
    desc.format = gfx::Format::R16G16B16A16_FLOAT;
    desc.usage = gfx::TextureUsage::ShaderResource;
    // A failed upload is remembered too: the surface then draws as a plain one.
    const gfx::TextureHandle texture = gfxDev->CreateTexture(desc, layers.data());
    hairTables_[table.get()] = {table, texture};
    return texture;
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
    // A table only this cache still holds belongs to nothing loaded.
    std::erase_if(hairTables_, [&](const auto& entry) {
        if (entry.second.table.use_count() > 1)
            return false;
        if (entry.second.texture != gfx::TextureHandle::Invalid)
            rs_.Pipeline().Gfx()->Destroy(entry.second.texture);
        return true;
    });

    const Vector3f eye = ctx.cameraPos;
    const D2rLightRig rig = D2rViewerLightRig(eye, rs_.Pipeline().FrameCamera().GetTarget());
    auto* gfxDev = rs_.Pipeline().Gfx();
    // The casters see from the light, and never sample the map they lay.
    const bool caster = ctx.pass == core::PassSlot::ShadowMap;
    boundPassCb_ = caster ? casterPassCb_ : passCb_;
    const RenderPipeline::KeyShadowCascade key =
        caster ? RenderPipeline::KeyShadowCascade{} : rs_.Pipeline().FrameKeyShadow();
    const bool shadowed = key.map != gfx::TextureHandle::Invalid;
    passShadow_ = shadowed ? key.map : shadowFallback_;
    if (auto* c = static_cast<D2rPassCb*>(gfxDev->MapBuffer(boundPassCb_))) {
        c->view = ctx.view.transpose();
        c->projection = ctx.projection.transpose();
        c->cameraPosWS = {eye.x, eye.y, eye.z, 1.0f};
        c->depthAxis = DepthCopyViewAxis(ctx.view, ctx.projection, eye);
        c->keyDir = Xyz0(rig.keyDir);
        c->keyColor = Xyz0(rig.keyColor);
        c->fillDir = Xyz0(rig.fillDir);
        c->fillColor = Xyz0(rig.fillColor);
        c->backDir = Xyz0(rig.backDir);
        c->backColor = Xyz0(rig.backColor);
        c->skyColor = Xyz0(rig.skyColor);
        c->groundColor = Xyz0(rig.groundColor);
        // The effects' lights, as the effects' own lit programs take them.
        corn_effects::D2rFxLights lights;
        rs_.CornEffects().D2rLights(rig.keyColor.x, lights);
        static_assert(kMaxEffectLights == corn_effects::D2rFxLights::kMax);
        c->effectLightInfo = lights.info;
        std::memcpy(c->effectLightPos, lights.pos, sizeof(c->effectLightPos));
        std::memcpy(c->effectLightColor, lights.color, sizeof(c->effectLightColor));
        std::memcpy(c->effectLightFalloff, lights.falloff, sizeof(c->effectLightFalloff));
        // The game's taps lie two texels out, its normal offset 0.05 ft.
        const f32 worldScale = ctx.profile ? ctx.profile->WorldScale() : 1.0f;
        c->shadowMatrix = key.worldToShadow.transpose();
        c->shadowParams = {shadowed ? 1.0f : 0.0f, 2.0f / static_cast<f32>(kShadowResolution),
                           0.05f * worldScale, 0.0f};
        gfxDev->UnmapBuffer(boundPassCb_);
    }
    return true;
}

void D2rStandardShading::Draw(const render_detail::DrawItem& item, const core::PassContext& ctx) {
    if (!item.view || item.geoIdx < 0 || !item.view->geosets)
        return;
    if (ctx.pass != core::PassSlot::OpaqueColor && ctx.pass != core::PassSlot::GBuffer &&
        ctx.pass != core::PassSlot::TransparentScene && ctx.pass != core::PassSlot::ShadowMap)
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
    if (ctx.pass == core::PassSlot::ShadowMap) {
        DrawCaster(item, geo, *surf);
        return;
    }
    if (surf->fxEffect >= 0) {
        if (ctx.pass == core::PassSlot::TransparentScene || ctx.pass == core::PassSlot::OpaqueColor)
            DrawFx(item, geo, surf->fxEffect);
        return;
    }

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
    const gfx::TextureHandle hairTable = HairTableTexture(surf->hair.table);
    key.hair = hairTable != gfx::TextureHandle::Invalid && psHair_ != gfx::ShaderHandle::Invalid &&
               psHairMrt_ != gfx::ShaderHandle::Invalid;
    // The blended twin is the hair program's alone.
    if (surf->hairFringe && !key.hair)
        return;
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
    const D2rHairSurface& hair = surf->hair;
    const bool hrt = key.hair && bound(hair.hrt);
    const bool flow = key.hair && bound(hair.flow);
    const bool tinted = surf->tint && bound(surf->mask);
    if (auto* c = static_cast<D2rDrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        c->world = item.view->worldTransform.transpose();
        c->params0 = {surf->alphaThreshold, surf->alphaScale * geo.geosetAlpha * item.view->parentVisibility,
                      surf->twoSided ? 1.0f : 0.0f, surf->emissive};
        c->params1 = {albedo ? 1.0f : 0.0f, normal ? 1.0f : 0.0f, orm ? 1.0f : 0.0f,
                      key.blended ? 1.0f : 0.0f};
        c->params2 = {hair.rootInfluence, hair.heightInfluence, hair.thickness, hair.diffuse};
        c->params3 = {hair.specular, hrt ? 1.0f : 0.0f, flow ? 1.0f : 0.0f, surf->hairFringe ? 1.0f : 0.0f};
        c->params4 = {tinted ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
        static_assert(sizeof(c->tint) == sizeof(*surf->tint));
        if (tinted)
            std::memcpy(c->tint, &*surf->tint, sizeof(c->tint));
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
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 11,
                            passShadow_ != gfx::TextureHandle::Invalid ? passShadow_ : shadowFallback_);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 3, rs_.Samplers().ShadowComparison());
    // Every slot every draw: binding fewer than the compiled PS kept is a
    // descriptor nothing writes.
    const auto& defaults = rs_.Textures().GetDefaults();
    const i32 ids[4] = {surf->albedo, surf->normal, surf->orm, surf->mask};
    const bool on[4] = {albedo, normal, orm, tinted};
    for (u32 slot = 0; slot < 4; ++slot)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot,
                                on[slot] ? item.view->textures->Get(ids[slot]) : defaults.White);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0,
                     rs_.Samplers().WrapVariant(0x3u, rs_.Settings().TextureAnisotropy()));
    if (key.hair) {
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 13,
                                hrt ? item.view->textures->Get(hair.hrt) : defaults.White);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 14,
                                flow ? item.view->textures->Get(hair.flow) : defaults.White);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 15, hairTable);
        // The game's s5 wraps; the program blends layers and mips itself.
        cmd->BindSampler(gfx::ShaderStage::Pixel, 2, rs_.Samplers().WrapVariant(assets::WrapMode::WrapWrap));
    }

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
                         (key.skinned ? 0x200u : 0u) | (key.twoSided ? 0x400u : 0u) |
                         (key.hair ? 0x800u : 0u),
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

void D2rStandardShading::DrawCaster(const render_detail::DrawItem& item, const GPUGeoset& geo,
                                    const D2rSurface& surf) {
    // What lays depth casts: an effect's copy, a decal and the hair's blended
    // twin do not.
    if (surf.fxEffect >= 0 || surf.hairFringe || surf.blend == core::BlendClass::Transparent ||
        psCaster_ == gfx::ShaderHandle::Invalid)
        return;
    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!cmd)
        return;
    PsoKey key;
    key.dsv = gfx::Format::D32_FLOAT;
    key.layoutId = geo.layoutId;
    key.stride = geo.baseStride;
    key.caster = true;
    gfx::BufferHandle paletteCb = gfx::BufferHandle::Invalid;
    key.skinned = ResolveSkinned(*item.view, geo, paletteCb);
    const gfx::PipelineHandle pso = GetOrBuildPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    const bool albedo = surf.albedo >= 0 && item.view->textures &&
                        item.view->textures->Get(surf.albedo) != gfx::TextureHandle::Invalid;
    if (auto* c = static_cast<D2rDrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        c->world = item.view->worldTransform.transpose();
        c->params0 = {surf.alphaThreshold, 1.0f, surf.twoSided ? 1.0f : 0.0f, 0.0f};
        c->params1 = {albedo ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
        c->params2 = {};
        c->params3 = {};
        c->params4 = {};
        gfxDev->UnmapBuffer(drawCb_);
    }
    cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
    if (key.skinned) {
        cmd->BindVertexBuffer(1, geo.boneVb, sizeof(BoneVertex));
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, paletteCb);
    }
    cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
    for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel}) {
        cmd->BindConstantBuffer(stage, 0, casterPassCb_);
        cmd->BindConstantBuffer(stage, 1, drawCb_);
    }
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0,
                            albedo ? item.view->textures->Get(surf.albedo) : rs_.Textures().GetDefaults().White);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0,
                     rs_.Samplers().WrapVariant(0x3u, rs_.Settings().TextureAnisotropy()));
    cmd->DrawIndexed(geo.indexCount);
}

void D2rStandardShading::DrawFx(const render_detail::DrawItem& item, const GPUGeoset& geo, i32 fxEffect) {
    corn_effects::CornEffectsService::TrackedMeshDraw fx;
    if (!rs_.CornEffects().TrackedMesh(item.view->handle, fxEffect, fx) || psFx_ == gfx::ShaderHandle::Invalid)
        return;
    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!cmd)
        return;
    const corn_effects::D2rFxMaterial& m = fx.material;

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
    key.blended = m.mode != 4;
    key.twoSided = !m.backfaceCulling;
    key.fxMode = static_cast<u8>(m.mode);
    const gfx::TextureHandle displacement = fx.maps[corn_effects::D2rFxMaterial::Displacement];
    key.fxDisplaced = m.displacement && displacement != gfx::TextureHandle::Invalid;
    gfx::BufferHandle paletteCb = gfx::BufferHandle::Invalid;
    key.skinned = ResolveSkinned(*item.view, geo, paletteCb);
    const gfx::PipelineHandle pso = GetOrBuildPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    if (auto* c = static_cast<D2rDrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        c->world = item.view->worldTransform.transpose();
        c->params0 = {0.0f, 1.0f, 1.0f, 0.0f};
        c->params1 = {0.0f, 0.0f, 0.0f, 1.0f};
        c->params2 = {};
        c->params3 = {};
        c->params4 = {};
        gfxDev->UnmapBuffer(drawCb_);
    }
    if (auto* c = static_cast<D2rFxMeshCb*>(gfxDev->MapBuffer(fxCb_))) {
        const corn_effects::D2rFxVertex& x = fx.inputs;
        c->baseST = x.baseST;
        c->blendST = x.blendST;
        c->bmaskST = x.blendMaskST;
        c->amaskST = x.alphaMaskST;
        c->contrib = x.contrib;
        c->distBST = x.distortBlendST;
        c->distMST = x.distortMaskST;
        c->cursors = x.cursors;
        c->dissolveST = x.dissolveST;
        c->color = {fx.color.x, fx.color.y, fx.color.z, fx.color.w * geo.geosetAlpha * item.view->parentVisibility};
        c->misc = {x.misc.x, x.misc.z, m.mipBias, m.opaqueCutoff};
        const i32 modes[4] = {static_cast<i32>(m.mode), static_cast<i32>(m.blendOp), static_cast<i32>(m.blendMaskOp),
                              static_cast<i32>(m.alphaMaskOp)};
        const i32 flags[4] = {m.alphaOnly, m.atlasAlphaOnly, m.blendMaskInvert, m.alphaMaskInvert};
        const i32 features[4] = {m.blend, m.blendMask, m.uvDistortion, m.alphaRemap};
        const i32 features2[4] = {m.dissolve, m.gradient, m.fresnel, m.diffuse};
        const i32 fresnel[4] = {static_cast<i32>(m.fresnelOp), m.fresnelToColor, m.fresnelToAlpha, m.fresnelDoubleSided};
        for (int i = 0; i < 4; ++i) {
            c->modes[i] = modes[i];
            c->maskFlags[i] = flags[i];
            c->features[i] = features[i];
            c->features2[i] = features2[i];
            c->fresnel[i] = fresnel[i];
        }
        // The push in sim units, to the world, to the mesh (its transform's scale).
        const Matrix44f& w = item.view->worldTransform;
        const f32 scale = std::sqrt(w.data[0][0] * w.data[0][0] + w.data[0][1] * w.data[0][1] +
                                    w.data[0][2] * w.data[0][2]);
        c->displaceST = fx.displaceST;
        c->displace = {scale > 0.0f ? fx.displaceDistance * fx.worldPerSim / scale : 0.0f,
                       key.fxDisplaced ? 1.0f : 0.0f, 0.0f, 0.0f};
        gfxDev->UnmapBuffer(fxCb_);
    }

    cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
    if (key.skinned) {
        cmd->BindVertexBuffer(1, geo.boneVb, sizeof(BoneVertex));
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, paletteCb);
    }
    cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
    for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel}) {
        cmd->BindConstantBuffer(stage, 0, passCb_);
        cmd->BindConstantBuffer(stage, 1, drawCb_);
        cmd->BindConstantBuffer(stage, 3, fxCb_);
    }
    const auto& defaults = rs_.Textures().GetDefaults();
    for (u32 slot = 0; slot < 3; ++slot)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot, defaults.White);
    // The billboard's maps from t3, the fresnel gradient at t12 (t11 is the
    // vertex stage's displacement map).
    using M = corn_effects::D2rFxMaterial;
    for (u32 map = 0; map <= M::Fresnel; ++map)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, map == M::Fresnel ? 12 : 3 + map,
                                fx.maps[map] != gfx::TextureHandle::Invalid ? fx.maps[map] : defaults.White);
    cmd->BindShaderResource(gfx::ShaderStage::Vertex, 11, key.fxDisplaced ? displacement : defaults.Black);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, rs_.Samplers().WrapVariant(0x3u, rs_.Settings().TextureAnisotropy()));
    cmd->BindSampler(gfx::ShaderStage::Pixel, 1, rs_.Samplers().WrapVariant(assets::WrapMode::ClampClamp));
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
    if (s->fxEffect >= 0) {
        // Only while its effect draws it, and as the effect's material blends.
        corn_effects::CornEffectsService::TrackedMeshDraw fx;
        if (!rs_.CornEffects().TrackedMesh(view.handle, s->fxEffect, fx) || fx.color.w <= 0.0f)
            return {.visible = false};
        return {.visible = true,
                .blend = fx.material.mode == 4 ? core::BlendClass::Opaque : core::BlendClass::Transparent};
    }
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

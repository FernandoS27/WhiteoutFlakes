#include "renderer/profiles/overwatch/ow_standard_shading.h"

#include "core/render_detail.h"
#include "core/render_profile.h"
#include "core/surface_table.h"
#include "io/ow/ow_asset_cache.h"
#include "renderer/assets/asset_manager.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/camera.h"
#include "renderer/debug/draw_trace_hooks.h"
#include "renderer/depth_copy/depth_copy_service.h"
#include "renderer/mesh_overlay/mesh_overlay_renderer.h"
#include "renderer/model/model_loader.h"
#include "renderer/model/render_model.h"
#include "renderer/profiles/diablo2r/d2r_light_rig.h"
#include "renderer/profiles/overwatch/ow_surface_table.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/types.h" // BoneVertex

#include "compiled_shaders.h"

#include <cstddef>
#include <vector>

namespace whiteout::flakes::renderer::profiles::overwatch {

using model::GPUGeoset;

namespace {

using BF = gfx::BlendFactor;

constexpr gfx::BlendDesc kOpaque = {.enable = false};
// The program multiplies by the opacity itself: a reflection on glass is not
// as faint as the glass is.
constexpr gfx::BlendDesc kPremultiplied = {.enable = true,
                                           .srcColor = BF::One,
                                           .dstColor = BF::InvSrcAlpha,
                                           .srcAlpha = BF::One,
                                           .dstAlpha = BF::InvSrcAlpha};

/// The back light, of the sun's own power.
constexpr Vector3f kBackShare{0.2f, 0.24f, 0.32f};

/// The maps a draw binds, from t0: the six every kind has and OwSurface::extra.
constexpr u32 kMapSlots = 9;
constexpr u32 kReflectionsSlot = 9;

/// How far off a surface its shadow is looked up, in metres.
constexpr f32 kShadowNormalOffset = 0.01f;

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

} // namespace

OwLightRig OwViewerLightRig(const Vector3f& eye, const Vector3f& target, const Vector3f& sun) {
    const diablo2r::D2rLightRig placed = diablo2r::D2rViewerLightRig(eye, target);
    return {placed.keyDir, sun, placed.backDir,
            {sun.x * kBackShare.x, sun.y * kBackShare.y, sun.z * kBackShare.z}};
}

OwStandardShading::~OwStandardShading() {
    // Empty on purpose: every handle belongs to a device RenderPipeline
    // destroys first. ReleaseGpu is the ordered teardown.
}

void OwStandardShading::Init() {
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
#define WDX_OW_BLOB(name)                                                                          \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_OW_BLOB(OwStandardVS));
    vsSkinned_ = mk(gfx::ShaderStage::Vertex, WDX_OW_BLOB(OwStandardSkinnedVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_OW_BLOB(OwStandardPS));
    psMrt_ = mk(gfx::ShaderStage::Pixel, WDX_OW_BLOB(OwStandardMrtPS));
    psCaster_ = mk(gfx::ShaderStage::Pixel, WDX_OW_BLOB(OwShadowCasterPS));
    psDebug_ = mk(gfx::ShaderStage::Pixel, WDX_OW_BLOB(OwStandardDebugPS));
    vsOverlay_ = mk(gfx::ShaderStage::Vertex, WDX_OW_BLOB(OwOverlayVS));
    vsOverlaySkinned_ = mk(gfx::ShaderStage::Vertex, WDX_OW_BLOB(OwOverlaySkinnedVS));
#undef WDX_OW_BLOB

    const auto constants = [&](usize size, u32 ringSlots) {
        gfx::BufferDesc desc{};
        desc.size = static_cast<u32>(size);
        desc.usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable;
        if (ringSlots != 0)
            desc.ringSlotsHint = ringSlots;
        return gfxDev->CreateBuffer(desc);
    };
    // One map per draw, so the ring needs room for a busy frame.
    drawCb_ = constants(sizeof(DrawCb), 2048);
    debugCb_ = constants(sizeof(core::DebugViewCbData), 2048);
    passCb_ = constants(sizeof(PassCb), 0);
    casterPassCb_ = constants(sizeof(PassCb), 0);
    shadowFallback_ = MakeDepth(*gfxDev, 1);
}

gfx::TextureHandle OwStandardShading::ShadowMap() {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (shadowMap_ == gfx::TextureHandle::Invalid && gfxDev)
        shadowMap_ = MakeDepth(*gfxDev, kShadowResolution);
    return shadowMap_;
}

void OwStandardShading::ReleaseGpu() {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    for (auto& [key, pso] : psos_)
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    psos_.clear();
    for (gfx::BufferHandle* b : {&drawCb_, &debugCb_, &passCb_, &casterPassCb_}) {
        if (*b != gfx::BufferHandle::Invalid)
            gfxDev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    for (gfx::TextureHandle* t : {&shadowMap_, &shadowFallback_}) {
        if (*t != gfx::TextureHandle::Invalid)
            gfxDev->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    passShadow_ = passReflections_ = gfx::TextureHandle::Invalid;
    vs_ = vsSkinned_ = ps_ = psMrt_ = psCaster_ = psDebug_ = gfx::ShaderHandle::Invalid;
    vsOverlay_ = vsOverlaySkinned_ = gfx::ShaderHandle::Invalid;
    initTried_ = false;
}

gfx::TextureHandle OwStandardShading::Reflections(const std::string& path) {
    if (path.empty())
        return gfx::TextureHandle::Invalid;
    if (path != reflectionsPath_) {
        // The loader took it with the model, so this finds it there.
        reflectionsSlot_ = rs_.Assets().Acquire(assets::AssetKind::Texture,
                                                assets::kTextureCubeSubKind,
                                                ContentRef::FromPath(path));
        reflectionsPath_ = path;
    }
    return rs_.Assets().TextureOf(reflectionsSlot_);
}

bool OwStandardShading::IsAvailable() const {
    return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid &&
           drawCb_ != gfx::BufferHandle::Invalid && passCb_ != gfx::BufferHandle::Invalid;
}

const OwSurfaceTable* OwStandardShading::TableOf(const render_detail::RenderableView& view) {
    return core::SurfaceTableCast<OwSurfaceTable>(view.surfaceTable);
}

gfx::PipelineHandle OwStandardShading::GetOrBuildPso(const PsoKey& key) {
    if (auto it = psos_.find(key); it != psos_.end())
        return it->second;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return gfx::PipelineHandle::Invalid;

    // By hand, in the VS input struct's field order: Vulkan, WebGPU and Metal
    // derive a location from the position in this array.
    const auto attrs = rs_.Pipeline().VertexLayouts().Attributes(key.layoutId);
    auto find = [&](core::VertexSemantic s, u32 index = 0) -> const core::VertexAttribute* {
        for (const auto& a : attrs)
            if (a.semantic == s && a.semanticIndex == index)
                return &a;
        return nullptr;
    };
    const auto* pos = find(core::VertexSemantic::Position);
    const auto* nrm = find(core::VertexSemantic::Normal);
    const auto* uv = find(core::VertexSemantic::TexCoord);
    const auto* tan = find(core::VertexSemantic::Tangent);
    const auto* moreUvs = find(core::VertexSemantic::TexCoord, 1);
    if (!pos || !nrm || !uv || !tan || !moreUvs)
        return gfx::PipelineHandle::Invalid;
    std::vector<gfx::InputElement> elements{
        {"POSITION", 0, pos->format, pos->offset, 0},
        {"NORMAL", 0, nrm->format, nrm->offset, 0},
        {"TEXCOORD", 0, uv->format, uv->offset, 0},
        {"TANGENT", 0, tan->format, tan->offset, 0},
        {"UVMORE", 0, moreUvs->format, moreUvs->offset, 0},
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
    desc.ps = key.caster ? psCaster_ : key.debug ? psDebug_ : key.mrt ? psMrt_ : ps_;
    if (desc.vs == gfx::ShaderHandle::Invalid || desc.ps == gfx::ShaderHandle::Invalid)
        return gfx::PipelineHandle::Invalid;
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = key.stride;
    desc.inputSlotStrides[1] = sizeof(BoneVertex);
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = key.blended ? kPremultiplied : kOpaque;
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = !key.blended;
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    desc.rasterizer.cull = key.twoSided ? gfx::CullMode::None : gfx::CullMode::Back;
    desc.rasterizer.frontCCW = true;
    desc.rtvFormat = key.rtv;
    desc.dsvFormat = key.dsv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraRtvCount;
    // The MRT entry writes the attachments; the others declare them only to
    // satisfy the pass and must leave the G-buffer alone.
    desc.extraColorWrite = key.mrt;
    if (key.caster) {
        // Both faces, as a card or an open shell casts from either side; the
        // slope bias and the receiver's normal offset keep a lit face off its
        // own depth. Unclipped, so a caster before the near plane still lays.
        desc.blend = {};
        desc.blend.colorWrite = false;
        desc.blend.alphaWrite = false;
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.rasterizer.depthClip = false;
        desc.rasterizer.slopeScaledDepthBias = 2.0f;
    }

    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    psos_.emplace(key, pso);
    return pso;
}

bool OwStandardShading::ResolveSkinned(const render_detail::RenderableView& view,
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

bool OwStandardShading::BeginPass(const core::PassContext& ctx,
                                  const render_detail::CollectedDrawLists& lists) {
    (void)lists; // the rig is pass-global
    Init();
    if (!IsAvailable())
        return false;
    passDebug_ = ctx.debug;
    passDebugTarget_ = ctx.debugTarget;

    const Vector3f eye = ctx.cameraPos;
    const io::OwEnvironment& around = rs_.Loader().OwCache().Environment();
    const OwLightRig rig =
        OwViewerLightRig(eye, rs_.Pipeline().FrameCamera().GetTarget(), around.sun);
    auto* gfxDev = rs_.Pipeline().Gfx();
    // The casters see from the light, and never sample the map they lay.
    const bool caster = ctx.pass == core::PassSlot::ShadowMap;
    const RenderPipeline::KeyShadowCascade key =
        caster ? RenderPipeline::KeyShadowCascade{} : rs_.Pipeline().FrameKeyShadow();
    const bool shadowed = key.map != gfx::TextureHandle::Invalid;
    passShadow_ = shadowed ? key.map : shadowFallback_;
    passReflections_ = Reflections(around.reflections);
    const bool reflects = passReflections_ != gfx::TextureHandle::Invalid;
    if (!reflects)
        passReflections_ = rs_.Textures().GetDefaults().BlackCube;
    const gfx::BufferHandle cb = caster ? casterPassCb_ : passCb_;
    if (auto* c = static_cast<PassCb*>(gfxDev->MapBuffer(cb))) {
        c->view = ctx.view.transpose();
        c->projection = ctx.projection.transpose();
        c->cameraPosWS = {eye.x, eye.y, eye.z, 1.0f};
        c->depthAxis = DepthCopyViewAxis(ctx.view, ctx.projection, eye);
        c->keyDir = Xyz0(rig.keyDir);
        c->keyColor = Xyz0(rig.keyColor);
        c->backDir = Xyz0(rig.backDir);
        c->backColor = Xyz0(rig.backColor);
        const Vector3f& mean = around.irradiance[0];
        c->surroundings = {reflects ? 1.0f : 0.0f, around.roughestMip,
                           mean.x * 0.299f + mean.y * 0.587f + mean.z * 0.114f, 0.0f};
        for (usize i = 0; i < around.irradiance.size(); ++i)
            c->irradiance[i] = Xyz0(around.irradiance[i]);
        c->shadowMatrix = key.worldToShadow.transpose();
        c->shadowParams = {shadowed ? 1.0f : 0.0f, 1.0f / static_cast<f32>(kShadowResolution),
                           kShadowNormalOffset * (ctx.profile ? ctx.profile->WorldScale() : 1.0f),
                           0.0f};
        gfxDev->UnmapBuffer(cb);
    }
    return true;
}

void OwStandardShading::FillKind(DrawCb& c, const io::OwSurfaceDesc& desc) {
    using Desc = io::OwSurfaceDesc;
    const auto with = [](const Vector3f& v, f32 w) { return Vector4f{v.x, v.y, v.z, w}; };
    for (Vector4f& v : c.kindValues)
        v = {0.0f, 0.0f, 0.0f, 0.0f};
    if (desc.kind == Desc::Kind::Standard) {
        for (usize i = 0; i < desc.rim.size(); ++i)
            c.kindValues[i] = with(desc.rim[i].color, desc.rim[i].exponent);
    } else if (desc.kind == Desc::Kind::Skin) {
        c.extra.w = desc.curvatureFromColor ? 1.0f : 0.0f;
    } else if (desc.kind == Desc::Kind::Hair) {
        const io::OwHairDesc& hair = desc.hair;
        c.kindValues[0] = hair.highlights;
        c.kindValues[1] = {hair.surroundings, hair.surroundingsFalloff, hair.noise, 0.0f};
        c.kindValues[2] = with(hair.highlightColor[0], 0.0f);
        c.kindValues[3] = with(hair.highlightColor[1], 0.0f);
        c.kindValues[4] = hair.scatter;
        using Dyeing = io::OwHairDesc::Dyeing;
        // By a mask that has not landed, no dye yet.
        c.extra.w = hair.dyeing == Dyeing::Whole ? 1.0f
                    : hair.dyeing == Dyeing::Mask ? 2.0f * c.extra.z
                                                  : 0.0f;
        c.dyeKinks = {hair.dyes[0].kink, hair.dyes[1].kink, hair.dyes[2].kink, 0.0f};
        for (usize i = 0; i < hair.dyes.size(); ++i) {
            const io::OwHairDesc::Dye& dye = hair.dyes[i];
            for (usize side = 0; side < 2; ++side) {
                c.dyes[side * 3 + i] = dye.ramps[side].offset;
                c.dyes[6 + side * 3 + i] = dye.ramps[side].slope;
                c.dyes[12 + side * 3 + i] = with(dye.highlightColor[side], 0.0f);
            }
            c.dyes[18 + i] = dye.scatter;
            c.dyes[21 + i] = dye.weights;
        }
    }
}

void OwStandardShading::Draw(const render_detail::DrawItem& item, const core::PassContext& ctx) {
    if (!item.view || item.geoIdx < 0 || !item.view->geosets)
        return;
    if (ctx.pass != core::PassSlot::OpaqueColor && ctx.pass != core::PassSlot::GBuffer &&
        ctx.pass != core::PassSlot::TransparentScene && ctx.pass != core::PassSlot::ShadowMap)
        return;
    // A view that leaves the surfaces to the overlay draws none here, and
    // nothing drawn casts nothing.
    if (!passDebug_.drawSurfaces && ctx.pass == core::PassSlot::ShadowMap)
        return;
    const auto& geosets = *item.view->geosets;
    if (static_cast<usize>(item.geoIdx) >= geosets.size())
        return;
    const GPUGeoset& geo = geosets[static_cast<usize>(item.geoIdx)];
    const OwSurfaceTable* table = TableOf(*item.view);
    const OwSurface* surface = table ? table->Surface(item.key.surface) : nullptr;
    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!surface || !cmd)
        return;
    const io::OwSurfaceDesc& desc = surface->desc;

    PsoKey key;
    key.caster = ctx.pass == core::PassSlot::ShadowMap;
    // What lays depth casts.
    if (key.caster && surface->blend == core::BlendClass::Transparent)
        return;
    key.layoutId = geo.layoutId;
    key.stride = geo.baseStride;
    key.twoSided = desc.twoSided;
    if (key.caster) {
        key.dsv = gfx::Format::D32_FLOAT;
    } else {
        key.rtv = rs_.Pipeline().SceneTargetFormat();
        key.dsv = rs_.Pipeline().DepthStencilFormat();
        gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
        key.extraRtvCount = rs_.Pipeline().SceneExtraRtvFormats(extra);
        key.extra0 = extra[0];
        key.extra1 = extra[1];
        key.extra2 = extra[2];
        // The bucket it was classified into, not the material: a fading
        // actor's solid surfaces blend too.
        key.blended = ctx.pass == core::PassSlot::TransparentScene;
        key.debug = passDebug_.debugSurfaces && psDebug_ != gfx::ShaderHandle::Invalid;
        // Not keyed on ctx.pass: the scene block dispatches its opaque bucket as
        // OpaqueColor even under a G-buffer profile (M3StandardShading's note).
        key.mrt = !key.blended && !key.debug && key.extraRtvCount >= 2;
    }
    // A debug view and a view without surfaces show strands once, cut out.
    if (surface->soft && (key.debug || !passDebug_.drawSurfaces))
        return;
    f32 cut = 0.0f;
    if (desc.alpha == io::OwSurfaceDesc::Alpha::Strands && !key.caster && !key.debug)
        cut = surface->soft ? -io::OwSurfaceDesc::kSolid : io::OwSurfaceDesc::kSolid;
    else if (desc.alpha == io::OwSurfaceDesc::Alpha::Strands || desc.alpha == io::OwSurfaceDesc::Alpha::Cutout)
        cut = io::OwSurfaceDesc::kCutOff;
    gfx::BufferHandle paletteCb = gfx::BufferHandle::Invalid;
    key.skinned = ResolveSkinned(*item.view, geo, paletteCb);
    const gfx::PipelineHandle pso =
        passDebug_.drawSurfaces ? GetOrBuildPso(key) : gfx::PipelineHandle::Invalid;
    if (passDebug_.drawSurfaces && pso == gfx::PipelineHandle::Invalid)
        return;

    // A map that has not landed (or is not shipped) stays off rather than
    // sampling a default: a white normal map would tilt every normal.
    const i32 ids[kMapSlots] = {surface->baseColor, surface->normal,   surface->packed,
                                surface->occlusion, surface->emission, surface->opacity,
                                surface->extra[0],  surface->extra[1], surface->extra[2]};
    gfx::TextureHandle maps[kMapSlots];
    f32 bound[kMapSlots];
    for (u32 slot = 0; slot < kMapSlots; ++slot) {
        maps[slot] = ids[slot] >= 0 && item.view->textures ? item.view->textures->Get(ids[slot])
                                                           : gfx::TextureHandle::Invalid;
        bound[slot] = maps[slot] != gfx::TextureHandle::Invalid ? 1.0f : 0.0f;
        if (bound[slot] == 0.0f)
            maps[slot] = rs_.Textures().GetDefaults().White;
    }
    using Desc = io::OwSurfaceDesc;
    const f32 opacitySource = (desc.opacityFrom == Desc::Opacity::Map         ? bound[5]
                               : desc.opacityFrom == Desc::Opacity::BaseAlpha ? -bound[0]
                                                                              : 0.0f) *
                              (1.0f + static_cast<f32>(desc.opacityUvSet));
    if (auto* c = static_cast<DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        c->world = item.view->worldTransform.transpose();
        const f32 occlusionSet = 1.0f + static_cast<f32>(desc.occlusionUvSet);
        c->maps0 = {bound[0], bound[1], bound[2], bound[3] * occlusionSet};
        c->maps1 = {bound[4] == 0.0f      ? 0.0f
                    : desc.emissionIsMask ? 1.0f
                                          : 2.0f,
                    desc.emissionScale, opacitySource,
                    desc.baseAlphaIsOcclusion ? bound[0] * occlusionSet : 0.0f};
        c->alpha = {cut, geo.geosetAlpha * item.view->parentVisibility, key.blended ? 1.0f : 0.0f,
                    static_cast<f32>(desc.kind)};
        c->values = {desc.uvScale.x, desc.uvScale.y, desc.glassReflectance,
                     1.0f + static_cast<f32>(desc.emissionUvSet)};
        c->extra = {bound[6], bound[7], bound[8], 0.0f};
        FillKind(*c, desc);
        gfxDev->UnmapBuffer(drawCb_);
    }

    if (passDebug_.drawSurfaces)
        cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
    if (key.skinned) {
        cmd->BindVertexBuffer(1, geo.boneVb, sizeof(BoneVertex));
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, paletteCb);
    }
    cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
    if (key.debug) {
        if (auto* c = static_cast<core::DebugViewCbData*>(gfxDev->MapBuffer(debugCb_))) {
            *c = core::MakeDebugViewCb(passDebug_, passDebugTarget_, 0, 0);
            gfxDev->UnmapBuffer(debugCb_);
        }
    }
    // The CBs in both stages: Vulkan and WebGPU build one descriptor set per
    // stage from the shared layout, and an unbound declared binding is an error.
    for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel}) {
        cmd->BindConstantBuffer(stage, 0, key.caster ? casterPassCb_ : passCb_);
        cmd->BindConstantBuffer(stage, 1, drawCb_);
        if (key.debug)
            cmd->BindConstantBuffer(stage, 3, debugCb_);
    }

    // After the surface, against the streams, palette and constants above.
    const auto emitOverlay = [&] {
        auto& overlay = rs_.Pipeline().MeshOverlay();
        if (key.caster || surface->soft || !overlay.WantsGeoset(ctx.pass, *item.view, item.geoIdx, false))
            return;
        mesh_overlay::OverlayDraw d;
        d.view = item.view;
        d.geoIdx = item.geoIdx;
        d.vs = key.skinned ? vsOverlaySkinned_ : vsOverlay_;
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
    // Every slot every draw: binding fewer than the compiled PS kept is a
    // descriptor nothing writes.
    for (u32 slot = 0; slot < kMapSlots; ++slot)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot, maps[slot]);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0,
                     rs_.Samplers().WrapVariant(0x3u, rs_.Settings().TextureAnisotropy()));
    if (!key.caster) {
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, kReflectionsSlot, passReflections_);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 1, rs_.Samplers().WrapVariant(0u));
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 11, passShadow_);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 3, rs_.Samplers().ShadowComparison());
    }

    if (!key.caster && debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::OwStandard);
        d.blendClass = static_cast<u8>(item.key.blend);
        d.streamMask = debug::kStreamBase;
        d.surface = static_cast<i32>(item.key.surface);
        for (u32 slot = 0; slot < kMapSlots && slot < static_cast<u32>(debug::kTraceTexSlots); ++slot)
            d.texIds[slot] = ids[slot];
        d.psoKey = debug::TracePsoKey({
            .psPermute = (key.blended ? 1u : 0u) | (key.mrt ? 0x100u : 0u) |
                         (key.skinned ? 0x200u : 0u) | (key.twoSided ? 0x400u : 0u) |
                         (key.debug ? 0x800u : 0u),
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
    emitOverlay();
}

core::SurfaceClass OwStandardShading::Classify(const render_detail::RenderableView& view,
                                               const GPUGeoset& geo) const {
    (void)view;
    (void)geo;
    // Only reached for a geoset with no surface range (no table was built).
    return {.visible = true, .blend = core::BlendClass::Opaque};
}

core::SurfaceClass OwStandardShading::ClassifySurface(const render_detail::RenderableView& view,
                                                      const GPUGeoset& geo, u32 surface) const {
    const OwSurfaceTable* table = TableOf(view);
    const OwSurface* s = table ? table->Surface(surface) : nullptr;
    const f32 alpha = geo.geosetAlpha * view.parentVisibility;
    if (!s || alpha <= 0.0f)
        return {.visible = false};
    // A fade blends whatever the material is.
    return {.visible = true, .blend = alpha < 1.0f ? core::BlendClass::Transparent : s->blend};
}

core::VertexNeeds OwStandardShading::Needs(u32 surface) const {
    (void)surface;
    return core::VertexNeeds{
        .position = true, .normal = true, .tangent = true, .uvSets = 1, .boneWeights = true};
}

i32 OwStandardShading::SelectLights(bls::FrameInputs& frame, const bls::LightingContext& lighting,
                                    const Matrix44f& viewMat, const Vector3f& surfaceWS) const {
    (void)frame;
    (void)lighting;
    (void)viewMat;
    (void)surfaceWS;
    return 0; // the rig is pass-global
}

core::EmitMask OwStandardShading::Emits(u32 surface, core::PassSlot pass) const {
    (void)surface;
    if (pass == core::PassSlot::ShadowMap || pass == core::PassSlot::DepthPrepass)
        return core::EmitMask::Depth;
    if (pass == core::PassSlot::GBuffer)
        return core::EmitMask::DefaultColor | core::EmitMask::LinearDepth | core::EmitMask::Normal;
    return core::EmitMask::DefaultColor;
}

} // namespace whiteout::flakes::renderer::profiles::overwatch

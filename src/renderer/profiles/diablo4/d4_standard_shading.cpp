#include "renderer/profiles/diablo4/d4_standard_shading.h"

#include "core/render_detail.h"
#include "core/surface_table.h"
#include "core/tonemap_math.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "core/render_profile.h"
#include "renderer/camera.h"
#include "renderer/debug/draw_trace_hooks.h"
#include "renderer/depth_copy/depth_copy_service.h"
#include "renderer/effects/d4_actor_effects.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/model/render_model.h"
#include "renderer/profiles/diablo4/d4_game_display.h"
#include "renderer/profiles/diablo4/d4_game_forward.h"
#include "renderer/profiles/diablo4/d4_game_gbuffer.h"
#include "renderer/profiles/diablo4/d4_game_lights.h"
#include "renderer/profiles/diablo4/d4_game_ripples.h"
#include "renderer/profiles/diablo4/d4_game_screen_vectors.h"
#include "renderer/profiles/diablo4/d4_light_rig.h"
#include "renderer/profiles/diablo4/d4_surface_table.h"
#include "renderer/profiles/diablo4/d4_weather_light.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/types.h" // BoneVertex

#include "compiled_shaders.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer::profiles::diablo4 {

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

// The game's blend factor (D4Blend); @p alpha reads a colour factor as its
// alpha twin, as D3D12 does without separate alpha blending.
BF Factor(u8 f, bool alpha) {
    switch (f) {
    case 2: return BF::One;
    case 3: return alpha ? BF::SrcAlpha : BF::SrcColor;
    case 4: return alpha ? BF::InvSrcAlpha : BF::InvSrcColor;
    case 5: return BF::SrcAlpha;
    case 6: return BF::InvSrcAlpha;
    case 7: return alpha ? BF::DstAlpha : BF::DstColor;
    case 8: return alpha ? BF::InvDstAlpha : BF::InvDstColor;
    case 9: return BF::DstAlpha;
    case 10: return BF::InvDstAlpha;
    case 11: return BF::One; // BLEND_FACTOR [inferred: white]
    default: return BF::Zero;
    }
}

// The effects' lights into D4LocalLight's rows; returns how many.
u32 PackLocalLights(std::span<const effects::D4WorldLight> lights, Vector4f* rows) {
    u32 n = 0;
    for (const effects::D4WorldLight& l : lights) {
        const effects::D4LightParams& p = l.params;
        Vector4f* r = rows + n * D4StandardShading::kLocalLightRows;
        r[0] = {l.position.x, l.position.y, l.position.z, 1.0f / p.radius};
        r[1] = {p.color.x, p.color.y, p.color.z, static_cast<f32>(p.type)};
        r[2] = {l.axis.x, l.axis.y, l.axis.z, p.falloffBias};
        r[3] = {p.sourceRadius, p.softRadius, p.cosOuter, p.cosInner};
        r[4] = {p.halfWidth, p.exponent, 1.0f / l.unitsPerMetre, 0.0f};
        ++n;
    }
    return n;
}

} // namespace

gfx::BlendDesc D4PassBlend(const D4Blend& b) {
    gfx::BlendDesc d;
    d.enable = b.enable;
    d.srcColor = Factor(b.src, false);
    d.dstColor = Factor(b.dst, false);
    d.opColor = b.op == 2 ? gfx::BlendOp::Subtract : gfx::BlendOp::Add;
    d.srcAlpha = Factor(b.srcAlpha, true);
    d.dstAlpha = Factor(b.dstAlpha, true);
    d.opAlpha = b.opAlpha == 2 ? gfx::BlendOp::Subtract : gfx::BlendOp::Add;
    d.colorWrite = (b.writeMask & 0x7u) != 0;
    d.alphaWrite = (b.writeMask & 0x8u) != 0;
    d.channels = b.writeMask;
    return d;
}

D4StandardShading::D4StandardShading(RenderService& rs)
    : rs_(rs), game_(std::make_unique<D4GameGBuffer>([&rs] { return rs.Pipeline().Gfx(); },
                                                     [&rs] { return rs.Pipeline().ShaderCache(); })),
      gameLights_(std::make_unique<D4GameLights>([&rs] { return rs.Pipeline().Gfx(); })),
      gameDisplay_(std::make_unique<D4GameDisplay>([&rs] { return rs.Pipeline().Gfx(); })),
      gameForward_(std::make_unique<D4GameForward>([&rs] { return rs.Pipeline().Gfx(); }, game_->Module(),
                                                   *gameLights_, *gameDisplay_)),
      ripples_(std::make_unique<D4GameRipples>([&rs] { return rs.Pipeline().Gfx(); })),
      screenVectors_(std::make_unique<D4GameScreenVectors>([&rs] { return rs.Pipeline().Gfx(); }, game_->Module())) {}

std::vector<effects::D4WorldLight> D4StandardShading::LocalLights() const {
    std::vector<const model::Actor*> order;
    const model::Actor* player = nullptr;
    for (const auto& [handle, actor] : rs_.Scene().Actors().All()) {
        if (!actor)
            continue;
        if (actor->d4Effects && !actor->d4Effects->Lights().empty())
            order.push_back(actor.get());
        const auto* table = core::SurfaceTableCast<D4SurfaceTable>(actor->render.surfaceTable.get());
        if (table && table->PlayerLight() && (!player || actor->handle < player->handle))
            player = actor.get();
    }
    std::sort(order.begin(), order.end(), [](const model::Actor* a, const model::Actor* b) { return a->handle < b->handle; });
    std::vector<effects::D4WorldLight> out;
    const D4WeatherLight& weather = rs_.Loader().D4WeatherLightNow();
    const Vector3f& glow = weather.pointColor;
    if (player && weather.pointRadius > 0.0f && (glow.x > 0.0f || glow.y > 0.0f || glow.z > 0.0f)) {
        const auto* table = core::SurfaceTableCast<D4SurfaceTable>(player->render.surfaceTable.get());
        effects::D4WorldLight l;
        l.params.color = glow;
        l.params.radius = weather.pointRadius;
        l.params.falloffBias = weather.pointFalloffBias;
        l.position = whiteout::transform_point(*table->PlayerLight(), player->ScaledWorldTransform());
        l.unitsPerMetre = rs_.Pipeline().ActiveProfile().WorldScale();
        out.push_back(l);
    }
    for (const model::Actor* actor : order) {
        for (const effects::D4WorldLight& l : actor->d4Effects->Lights()) {
            const effects::D4LightParams& p = l.params;
            if (out.size() == kLocalLights)
                return out;
            if (p.radius > 0.0f && (p.color.x > 0.0f || p.color.y > 0.0f || p.color.z > 0.0f))
                out.push_back(l);
        }
    }
    return out;
}

D4StandardShading::~D4StandardShading() {
    // Empty on purpose: every handle belongs to a device RenderPipeline
    // destroys first. ReleaseGpu is the ordered teardown.
}

void D4StandardShading::Init() {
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
#define WDX_D4_BLOB(name)                                                                          \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_D4_BLOB(D4StandardVS));
    vsSkinned_ = mk(gfx::ShaderStage::Vertex, WDX_D4_BLOB(D4StandardSkinnedVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_D4_BLOB(D4StandardPS));
    psMrt_ = mk(gfx::ShaderStage::Pixel, WDX_D4_BLOB(D4StandardMrtPS));
    psLayered_ = mk(gfx::ShaderStage::Pixel, WDX_D4_BLOB(D4LayeredPS));
    psLayeredMrt_ = mk(gfx::ShaderStage::Pixel, WDX_D4_BLOB(D4LayeredMrtPS));
    vsVfx_ = mk(gfx::ShaderStage::Vertex, WDX_D4_BLOB(D4VfxVS));
    vsVfxSkinned_ = mk(gfx::ShaderStage::Vertex, WDX_D4_BLOB(D4VfxSkinnedVS));
    psVfx_ = mk(gfx::ShaderStage::Pixel, WDX_D4_BLOB(D4VfxPS));
    psCaster_ = mk(gfx::ShaderStage::Pixel, WDX_D4_BLOB(D4ShadowCasterPS));
#undef WDX_D4_BLOB

    // One map per draw, so the CB rings need room for a busy frame.
    constexpr u32 kCbRingSlots = 2048;
    drawCb_ = gfxDev->CreateBuffer({
        .size = sizeof(D4DrawCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    materialCb_ = gfxDev->CreateBuffer({
        .size = sizeof(D4MaterialData),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    // Written once per pass; no ring.
    passCb_ = gfxDev->CreateBuffer({
        .size = sizeof(D4PassCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    casterPassCb_ = gfxDev->CreateBuffer({
        .size = sizeof(D4PassCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    shadowFallback_ = MakeDepth(*gfxDev, 1);
}

gfx::TextureHandle D4StandardShading::ShadowMap() {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (shadowMap_ == gfx::TextureHandle::Invalid && gfxDev)
        shadowMap_ = MakeDepth(*gfxDev, kShadowResolution);
    return shadowMap_;
}

void D4StandardShading::ReleaseGpu() {
    screenVectors_->ReleaseGpu();
    ripples_->ReleaseGpu();
    gameForward_->ReleaseGpu();
    gameDisplay_->ReleaseGpu();
    gameLights_->ReleaseGpu();
    game_->ReleaseGpu();
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    for (auto& [key, pso] : psos_)
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    psos_.clear();
    for (gfx::BufferHandle* b : {&drawCb_, &passCb_, &casterPassCb_, &materialCb_}) {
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
    vs_ = vsSkinned_ = ps_ = psMrt_ = psLayered_ = psLayeredMrt_ = gfx::ShaderHandle::Invalid;
    vsVfx_ = vsVfxSkinned_ = psVfx_ = psCaster_ = gfx::ShaderHandle::Invalid;
    initTried_ = false;
}

bool D4StandardShading::IsAvailable() const {
    return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid &&
           drawCb_ != gfx::BufferHandle::Invalid && passCb_ != gfx::BufferHandle::Invalid &&
           materialCb_ != gfx::BufferHandle::Invalid;
}

const D4SurfaceTable* D4StandardShading::TableOf(const render_detail::RenderableView& view) {
    return core::SurfaceTableCast<D4SurfaceTable>(view.surfaceTable);
}

const D4Surface* D4StandardShading::SurfaceOf(const render_detail::DrawItem& item) {
    const D4SurfaceTable* table = item.view ? TableOf(*item.view) : nullptr;
    return table ? table->Surface(item.key.surface) : nullptr;
}

gfx::PipelineHandle D4StandardShading::GetOrBuildPso(const PsoKey& key) {
    if (auto it = psos_.find(key); it != psos_.end())
        return it->second;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return gfx::PipelineHandle::Invalid;

    // By hand, in the VS input struct's field order: Vulkan, WebGPU and Metal
    // derive a location from the position in this array.
    const auto attrs = rs_.Pipeline().VertexLayouts().Attributes(key.layoutId);
    auto find = [&](core::VertexSemantic s, u32 index) -> const core::VertexAttribute* {
        for (const auto& a : attrs)
            if (a.semantic == s && a.semanticIndex == index)
                return &a;
        return nullptr;
    };
    const auto* pos = find(core::VertexSemantic::Position, 0);
    const auto* nrm = find(core::VertexSemantic::Normal, 0);
    const auto* uv = find(core::VertexSemantic::TexCoord, 0);
    const auto* tan = find(core::VertexSemantic::Tangent, 0);
    const auto* uv1 = find(core::VertexSemantic::TexCoord, 1);
    if (!pos || !nrm || !uv || !tan)
        return gfx::PipelineHandle::Invalid;
    if (!uv1)
        uv1 = uv;
    std::vector<gfx::InputElement> elements{
        {"POSITION", 0, pos->format, pos->offset, 0},
        {"NORMAL", 0, nrm->format, nrm->offset, 0},
        {"TEXCOORD", 0, uv->format, uv->offset, 0},
        {"TANGENT", 0, tan->format, tan->offset, 0},
        {"TEXCOORDB", 0, uv1->format, uv1->offset, 0},
    };
    if (key.vfx) {
        const auto* color = find(core::VertexSemantic::Color, 0);
        if (!color)
            return gfx::PipelineHandle::Invalid;
        elements.push_back({"COLOR", 0, color->format, color->offset, 0});
    }
    if (key.skinned) {
        // Slot 1: the BoneVertex stream the loader builds off GetSkinWeights.
        elements.push_back(
            {"BLENDWEIGHT", 0, gfx::Format::R8G8B8A8_UNORM, offsetof(BoneVertex, weights), 1});
        elements.push_back(
            {"BLENDINDICES", 0, gfx::Format::R8G8B8A8_UINT, offsetof(BoneVertex, indices), 1});
    }

    gfx::GraphicsPipelineDesc desc{};
    desc.vs = key.vfx ? (key.skinned ? vsVfxSkinned_ : vsVfx_) : (key.skinned ? vsSkinned_ : vs_);
    desc.ps = key.caster    ? psCaster_
              : key.vfx     ? psVfx_
              : key.layered ? (key.mrt ? psLayeredMrt_ : psLayered_)
                            : (key.mrt ? psMrt_ : ps_);
    if (desc.vs == gfx::ShaderHandle::Invalid || desc.ps == gfx::ShaderHandle::Invalid)
        return gfx::PipelineHandle::Invalid;
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = key.stride;
    desc.inputSlotStrides[1] = sizeof(BoneVertex);
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = key.vfx ? D4PassBlend(key.passBlend) : (key.blended ? kAlphaBlend : kOpaque);
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = key.vfx ? key.depthWrite : !key.blended;
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    // Counter-clockwise is the front: 99.8% of the gate files' triangles wind
    // with their vertex normals (P3.3).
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
        // D2R's casters: both faces, unclipped, and a slope bias that with the
        // receiver's normal offset keeps a lit face off its own depth [inferred].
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

bool D4StandardShading::ResolveSkinned(const render_detail::RenderableView& view,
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

bool D4StandardShading::BeginPass(const core::PassContext& ctx,
                                  const render_detail::CollectedDrawLists& lists) {
    (void)lists; // the rig is pass-global
    Init();
    if (!IsAvailable())
        return false;
    passDrawsSurfaces_ = ctx.debug.drawSurfaces;

    const Vector3f eye = ctx.cameraPos;
    // The rig follows the viewer's camera, also while the casters see from the light.
    const Camera& camera = rs_.Pipeline().FrameCamera();
    const D4LightRig rig = D4ViewerLightRig(camera.GetSource(), camera.GetTarget(), rs_.Loader().D4WeatherLightNow());
    auto* gfxDev = rs_.Pipeline().Gfx();
    // The casters never sample the map they lay.
    const bool caster = ctx.pass == core::PassSlot::ShadowMap;
    boundPassCb_ = caster ? casterPassCb_ : passCb_;
    const RenderPipeline::KeyShadowCascade key =
        caster ? RenderPipeline::KeyShadowCascade{} : rs_.Pipeline().FrameKeyShadow();
    const bool shadowed = key.map != gfx::TextureHandle::Invalid;
    passShadow_ = shadowed ? key.map : shadowFallback_;
    if (auto* c = static_cast<D4PassCb*>(gfxDev->MapBuffer(boundPassCb_))) {
        c->view = ctx.view.transpose();
        c->projection = ctx.projection.transpose();
        c->cameraPosWS = {eye.x, eye.y, eye.z, 1.0f};
        c->depthAxis = DepthCopyViewAxis(ctx.view, ctx.projection, eye);
        c->sunDir = Xyz0(rig.sunDir);
        c->sunColor = Xyz0(rig.sunColor);
        Vector4f* light = c->actorLights;
        for (const auto* pair : {&rig.hero, &rig.monster})
            for (const D4LightRig::Direct& d : *pair) {
                *light++ = Xyz0(d.dir);
                *light++ = Xyz0(d.color);
            }
        std::copy(rig.ambient.begin(), rig.ambient.end(), c->ambient);
        const std::vector<u32>& splitSum = D4SplitSumTable();
        std::copy(splitSum.begin(), splitSum.end(), c->splitSum);
        // The tone map's: the G-buffer's emission and the VFX colour are
        // stored divided by it, as the game's are.
        c->exposure = {rs_.Pipeline().FrameDisplayCurve().exposure, 0.0f, 0.0f, 0.0f};
        // A texel and a half along the normal [inferred: the game biases its casters].
        c->shadowMatrix = key.worldToShadow.transpose();
        c->shadowParams = {shadowed ? 1.0f : 0.0f, 1.0f / static_cast<f32>(kShadowResolution),
                           3.0f * key.halfExtent / static_cast<f32>(kShadowResolution), 0.0f};
        // The casters shade nothing.
        const u32 locals = caster ? 0u : PackLocalLights(LocalLights(), c->locals);
        c->localInfo = {static_cast<f32>(locals), 0.0f, 0.0f, 0.0f};
        gfxDev->UnmapBuffer(boundPassCb_);
    }
    return true;
}

void D4StandardShading::Draw(const render_detail::DrawItem& item, const core::PassContext& ctx) {
    if (!item.view || item.geoIdx < 0 || !item.view->geosets)
        return;
    if (ctx.pass != core::PassSlot::OpaqueColor && ctx.pass != core::PassSlot::GBuffer &&
        ctx.pass != core::PassSlot::TransparentScene && ctx.pass != core::PassSlot::ShadowMap &&
        ctx.pass != core::PassSlot::Distortion)
        return;
    const bool caster = ctx.pass == core::PassSlot::ShadowMap;
    // A view that leaves the surfaces to the overlay draws none here.
    if (!passDrawsSurfaces_)
        return;
    // Route B laid it this frame; its shadow is still route A's.
    if (!caster && game_->Drew(item.view->handle, item.key.surface))
        return;
    const auto& geosets = *item.view->geosets;
    if (static_cast<usize>(item.geoIdx) >= geosets.size())
        return;
    const GPUGeoset& geo = geosets[static_cast<usize>(item.geoIdx)];
    const D4SurfaceTable* table = TableOf(*item.view);
    const D4Surface* surf = table ? table->Surface(item.key.surface) : nullptr;
    // Layers 22 and 18 lay over the G-buffer through route B alone (D4GameGBuffer::DrawBlends);
    // one whose shader casts (layer 22's) casts here, as a surface route B laid does.
    if (!surf || surf->family == D4Family::NotDrawn ||
        (surf->family == D4Family::GBufferBlend && !(caster && surf->castsShadow)))
        return;
    // What lays depth casts, a fading draw too; a blended material and a VFX
    // mesh do not.
    if (caster && (surf->family == D4Family::Vfx || surf->blend == core::BlendClass::Transparent ||
                   psCaster_ == gfx::ShaderHandle::Invalid))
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
    key.blended = item.key.blend == core::BlendClass::Transparent;
    key.twoSided = surf->twoSided;
    key.layered = surf->family == D4Family::Layered;
    key.vfx = surf->family == D4Family::Vfx;
    if (key.vfx) {
        key.passBlend = surf->passBlend;
        key.depthWrite = surf->depthWrite;
    }
    // Not keyed on ctx.pass: the scene block dispatches its opaque bucket as
    // OpaqueColor even under a G-buffer profile (M3StandardShading's note).
    key.mrt = !key.blended && key.extraRtvCount >= 2;
    if (caster) {
        // Depth alone, into the map's D32; cut as the colour pass cuts.
        key.caster = true;
        key.rtv = gfx::Format::Unknown;
        key.dsv = gfx::Format::D32_FLOAT;
        key.extra0 = key.extra1 = key.extra2 = gfx::Format::Unknown;
        key.extraRtvCount = 0;
        key.blended = key.layered = key.mrt = false;
    }
    gfx::BufferHandle paletteCb = gfx::BufferHandle::Invalid;
    key.skinned = ResolveSkinned(*item.view, geo, paletteCb);

    // The trace records what draws and in which state, whichever arm shades it.
    const auto trace = [&] {
        if (!debug::DrawTraceEnabled())
            return;
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::D4Standard);
        d.blendClass = static_cast<u8>(item.key.blend);
        d.streamMask = debug::kStreamBase;
        d.surface = static_cast<i32>(item.key.surface);
        d.texIds[0] = surf->textures[0];
        d.texIds[1] = surf->textures[1];
        d.texIds[2] = surf->textures[2];
        d.psoKey = debug::TracePsoKey({
            .psPermute = (key.blended ? 1u : 0u) | (key.mrt ? 0x100u : 0u) |
                         (key.skinned ? 0x200u : 0u) | (key.twoSided ? 0x400u : 0u) |
                         (key.layered ? 0x800u : 0u) | (key.vfx ? 0x1000u : 0u),
            .vertexLayout = key.layoutId,
            .extraRtvCount = key.extraRtvCount,
        });
        d.palettePath = key.skinned ? 2 : 0;
        d.paletteSlots = (key.skinned && item.view->skinning)
                             ? item.view->skinning->GeosetPaletteSize(geo.geosetId)
                             : 0;
        debug::RecordUnlitDraw(d, *item.view, geo, ctx);
    };
    // A VFX mesh through the module's forward slots, as the game draws it; one
    // off layer 1 so or not at all.
    if (key.vfx) {
        const bool vectors = ctx.pass == core::PassSlot::Distortion;
        if ((vectors || ctx.pass == core::PassSlot::TransparentScene) && rs_.Settings().D4Module()) {
            D4ParticleTargets t;
            if (vectors) {
                t = screenVectors_->Targets();
            } else {
                t.rtv = key.rtv;
                t.dsv = key.dsv;
                t.extraCount = key.extraRtvCount;
                std::copy(std::begin(extra), std::end(extra), t.extra);
            }
            if (gameForward_->DrawModel(cmd, *game_, item, t, ctx.softDepth)) {
                trace();
                return;
            }
        }
        if (surf->moduleOnly)
            return;
    }

    const gfx::PipelineHandle pso = GetOrBuildPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    // A binding whose texture has not landed (or is not shipped) reads its
    // maps' constants rather than a default: a white normal map would tilt
    // every normal.
    std::array<gfx::TextureHandle, kD4Bindings> handles;
    handles.fill(gfx::TextureHandle::Invalid);
    for (u32 b = 0; b < kD4Bindings; ++b)
        if (surf->textures[b] >= 0 && item.view->textures)
            handles[b] = item.view->textures->Get(surf->textures[b]);
    if (auto* c = static_cast<D4MaterialData*>(gfxDev->MapBuffer(materialCb_))) {
        *c = surf->data;
        MoveD4Maps(*c, surf->uvSlots, table->MotionOf(*surf));
        for (auto& row : c->binding)
            for (i32& b : row)
                if (b >= 0 && handles[static_cast<u32>(b)] == gfx::TextureHandle::Invalid)
                    b = -1;
        gfxDev->UnmapBuffer(materialCb_);
    }
    if (auto* c = static_cast<D4DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        *c = D4DrawCb{};
        const D4ActorAppearance& look = table->AppearanceOf(*surf);
        std::copy(look.dye.begin(), look.dye.end(), c->dye);
        std::copy(look.roughness.begin(), look.roughness.end(), c->roughness);
        c->world = item.view->worldTransform.transpose();
        c->params0 = {table->HeroLights() ? 1.0f : table->MonsterLights() ? 2.0f : 0.0f, geo.geosetAlpha * item.view->parentVisibility, 0.0f,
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
        cmd->BindConstantBuffer(stage, 0, boundPassCb_);
        cmd->BindConstantBuffer(stage, 1, drawCb_);
        cmd->BindConstantBuffer(stage, 3, materialCb_);
    }
    // The casters draw into the map this slot reads.
    if (!caster) {
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, kShadowSlot,
                                passShadow_ != gfx::TextureHandle::Invalid ? passShadow_ : shadowFallback_);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 4, rs_.Samplers().ShadowComparison());
    }
    // Every slot every draw: binding fewer than the compiled PS kept is a
    // descriptor nothing writes.
    const auto& defaults = rs_.Textures().GetDefaults();
    for (u32 b = 0; b < kD4Bindings; ++b)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, b,
                                handles[b] != gfx::TextureHandle::Invalid ? handles[b] : defaults.White);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0,
                     rs_.Samplers().WrapVariant(0x3u, rs_.Settings().TextureAnisotropy()));
    if (key.vfx) {
        // The game's trilinear wrap and clamp and anisotropic clamp (d4_vfx.slang).
        cmd->BindSampler(gfx::ShaderStage::Pixel, 1, rs_.Samplers().WrapVariant(0x3u));
        cmd->BindSampler(gfx::ShaderStage::Pixel, 2, rs_.Samplers().WrapVariant(0x0u));
        cmd->BindSampler(gfx::ShaderStage::Pixel, 3,
                         rs_.Samplers().WrapVariant(0x0u, rs_.Settings().TextureAnisotropy()));
    }

    trace();
    cmd->DrawIndexed(geo.indexCount);
}

core::SurfaceClass D4StandardShading::Classify(const render_detail::RenderableView& view,
                                               const GPUGeoset& geo) const {
    (void)view;
    (void)geo;
    // Only reached for a geoset with no surface range (no table was built).
    return {.visible = true, .blend = core::BlendClass::Opaque};
}

core::SurfaceClass D4StandardShading::ClassifySurface(const render_detail::RenderableView& view,
                                                      const GPUGeoset& geo, u32 surface) const {
    const D4SurfaceTable* table = TableOf(view);
    const D4Surface* s = table ? table->Surface(surface) : nullptr;
    if (!s || s->family == D4Family::NotDrawn)
        return {.visible = false};
    const f32 alpha = geo.geosetAlpha * view.parentVisibility;
    if (alpha <= 0.0f)
        return {.visible = false};
    // It moves the scene once that is finished, and draws nothing in it.
    if (s->vectors != D4VectorLayer::None)
        return {.visible = false, .needsDistortion = true};
    // A fade blends whatever the material is.
    return {.visible = true, .blend = alpha < 1.0f ? core::BlendClass::Transparent : s->blend};
}

core::VertexNeeds D4StandardShading::Needs(u32 surface) const {
    (void)surface;
    return core::VertexNeeds{
        .position = true, .normal = true, .tangent = true, .uvSets = 2, .colors = true, .boneWeights = true};
}

i32 D4StandardShading::SelectLights(bls::FrameInputs& frame, const bls::LightingContext& lighting,
                                    const Matrix44f& viewMat, const Vector3f& surfaceWS) const {
    (void)frame;
    (void)lighting;
    (void)viewMat;
    (void)surfaceWS;
    return 0; // the rig is pass-global
}

core::EmitMask D4StandardShading::Emits(u32 surface, core::PassSlot pass) const {
    (void)surface;
    if (pass == core::PassSlot::ShadowMap || pass == core::PassSlot::DepthPrepass)
        return core::EmitMask::Depth;
    if (pass == core::PassSlot::GBuffer)
        return core::EmitMask::DefaultColor | core::EmitMask::LinearDepth | core::EmitMask::Normal;
    return core::EmitMask::DefaultColor;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

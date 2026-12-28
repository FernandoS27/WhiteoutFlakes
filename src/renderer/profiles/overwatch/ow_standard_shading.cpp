#include "renderer/profiles/overwatch/ow_standard_shading.h"

#include "core/render_detail.h"
#include "core/render_profile.h"
#include "core/surface_table.h"
#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_graphs.h"
#include "io/ow/ow_space.h"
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
// as faint as the glass is. Light alone goes over with an alpha of 0.
constexpr gfx::BlendDesc kPremultiplied = {.enable = true,
                                           .srcColor = BF::One,
                                           .dstColor = BF::InvSrcAlpha,
                                           .srcAlpha = BF::One,
                                           .dstAlpha = BF::InvSrcAlpha};
constexpr gfx::BlendDesc kMultiply = {.enable = true,
                                      .srcColor = BF::DstColor,
                                      .dstColor = BF::Zero,
                                      .srcAlpha = BF::Zero,
                                      .dstAlpha = BF::One};

constexpr u32 kReflectionsSlot = 14;
constexpr u32 kShadowSlot = OwStandardShading::kShadowSlot;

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

Vector3f OwViewerSunDirection(const Vector3f& eye, const Vector3f& target) {
    return diablo2r::D2rViewerLightRig(eye, target).keyDir;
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
    psGBuffer_ = mk(gfx::ShaderStage::Pixel, WDX_OW_BLOB(OwGBufferPS));
    psDecal_ = mk(gfx::ShaderStage::Pixel, WDX_OW_BLOB(OwGBufferDecalPS));
    psCaster_ = mk(gfx::ShaderStage::Pixel, WDX_OW_BLOB(OwShadowCasterPS));
    psDebug_ = mk(gfx::ShaderStage::Pixel, WDX_OW_BLOB(OwStandardDebugPS));
    vsOverlay_ = mk(gfx::ShaderStage::Vertex, WDX_OW_BLOB(OwOverlayVS));
    vsOverlaySkinned_ = mk(gfx::ShaderStage::Vertex, WDX_OW_BLOB(OwOverlaySkinnedVS));
    vsLights_ = mk(gfx::ShaderStage::Vertex, WDX_OW_BLOB(OwLightsVS));
    psLights_ = mk(gfx::ShaderStage::Pixel, WDX_OW_BLOB(OwLightsPS));
    gbuffer_.Init(vsLights_, psLights_);
    if (OwGameGBuffer::Runs(*gfxDev))
        game_.Init(mk(gfx::ShaderStage::Vertex, WDX_OW_BLOB(OwGameScreenVS)),
                   mk(gfx::ShaderStage::Pixel, WDX_OW_BLOB(OwGameDecalsPS)),
                   mk(gfx::ShaderStage::Pixel, WDX_OW_BLOB(OwGameResolvePS)));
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
    materialCb_ = constants(sizeof(OwMaterialConstants), 2048);
    debugCb_ = constants(sizeof(core::DebugViewCbData), 2048);
    passCb_ = constants(sizeof(PassCb), 0);
    casterPassCb_ = constants(sizeof(PassCb), 0);
    shadowFallback_ = MakeDepth(*gfxDev, 1);
    gfx::TextureDesc patterns{};
    patterns.width = patterns.height = 1;
    patterns.arraySize = 2;
    patterns.format = gfx::Format::R8G8B8A8_UNORM;
    patterns.usage = gfx::TextureUsage::ShaderResource;
    constexpr u8 kGrey[8] = {128, 128, 255, 128, 128, 128, 255, 128};
    noPatterns_ = gfxDev->CreateTexture(patterns, kGrey);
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
    gbuffer_.ReleaseGpu(*gfxDev);
    game_.ReleaseGpu(*gfxDev);
    passSceneDepth_ = gfx::TextureHandle::Invalid;
    ForgetGBuffer();
    for (gfx::BufferHandle* b : {&drawCb_, &materialCb_, &debugCb_, &passCb_, &casterPassCb_}) {
        if (*b != gfx::BufferHandle::Invalid)
            gfxDev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    for (gfx::TextureHandle* t : {&shadowMap_, &shadowFallback_, &noPatterns_}) {
        if (*t != gfx::TextureHandle::Invalid)
            gfxDev->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    passShadow_ = passReflections_ = gfx::TextureHandle::Invalid;
    vs_ = vsSkinned_ = ps_ = psMrt_ = psGBuffer_ = psDecal_ = psCaster_ = psDebug_ = gfx::ShaderHandle::Invalid;
    vsOverlay_ = vsOverlaySkinned_ = vsLights_ = psLights_ = gfx::ShaderHandle::Invalid;
    initTried_ = false;
}

gfx::TextureHandle OwStandardShading::Reflections(const std::string& path) {
    if (path.empty())
        return gfx::TextureHandle::Invalid;
    if (path != reflectionsPath_) {
        // The loader took it with the model, so this finds it there.
        reflections_ = rs_.Assets().Acquire(assets::AssetKind::Texture, assets::kTextureCubeSubKind,
                                            ContentRef::FromPath(path));
        reflectionsPath_ = path;
    }
    return rs_.Assets().TextureOf(reflections_.Slot());
}

bool OwStandardShading::IsAvailable() const {
    return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid &&
           drawCb_ != gfx::BufferHandle::Invalid && passCb_ != gfx::BufferHandle::Invalid;
}

const OwSurfaceTable* OwStandardShading::TableOf(const render_detail::RenderableView& view) {
    return core::SurfaceTableCast<OwSurfaceTable>(view.surfaceTable);
}

gfx::ShaderHandle OwStandardShading::GraphShader(const io::OwGraph& graph, OwGraphShaders::Entry entry) const {
    return graphs_.Get(rs_.Pipeline().ShaderCache(), graph, entry);
}

const OwSurface* OwStandardShading::SurfaceOf(const render_detail::RenderableView& view, u32 i) const {
    const OwSurfaceTable* table = TableOf(view);
    const OwSurface* s = table ? table->Surface(i) : nullptr;
    // Asked before the first pass begins, so before Init.
    if (!s || !s->graph || GraphShader(*s->graph, OwGraphShaders::Entry::Draw) != gfx::ShaderHandle::Invalid)
        return s;
    // Some have nothing to show for it.
    return s->standIn->desc.kind == io::OwSurfaceDesc::Kind::Effect ? nullptr : s->standIn.get();
}

bool OwStandardShading::SceneWantsDepth() const {
    return std::ranges::any_of(rs_.Scene().Actors().All(), [](const auto& entry) {
        const auto& actor = entry.second;
        const auto* table =
            actor ? core::SurfaceTableCast<OwSurfaceTable>(actor->render.surfaceTable.get()) : nullptr;
        return table && table->ReadsDepth();
    });
}

namespace {

/// What a decal of @p changes does to OwGBuffer's targets, each by its own alpha.
void SetDecalBlend(gfx::GraphicsPipelineDesc& desc, u32 changes) {
    using Group = models::ow::ShaderGroup;
    using Factor = gfx::BlendFactor;
    const auto on = [&](u32 bit, u32 channels) { return (changes & bit) != 0 ? channels : 0u; };
    const auto over = [](u32 channels) { return OwBlend(Factor::SrcAlpha, Factor::InvSrcAlpha, channels); };
    desc.independentBlend = true;
    // Twice the product: a grey of a half leaves the colour as it is.
    desc.blend = (changes & Group::kDecalMultiplies) != 0 ? OwBlend(Factor::DstColor, Factor::SrcColor, 7)
                                                          : over(on(Group::kDecalColor, 7));
    desc.extraBlend[0] = over(on(Group::kDecalReflectance, 1) | on(Group::kDecalEmission, 2) |
                              on(Group::kDecalRoughness, 4));
    desc.extraBlend[1] = over(on(Group::kDecalNormal, 3));
    desc.extraBlend[2] = (changes & Group::kDecalBlendsOcclusion) != 0
                             ? over(on(Group::kDecalOcclusion, 1))
                             : OwBlend(Factor::DstColor, Factor::Zero, on(Group::kDecalOcclusion, 1));
}

} // namespace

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
    const auto* color = find(core::VertexSemantic::Color);
    if (!pos || !nrm || !uv || !tan || !moreUvs || !color)
        return gfx::PipelineHandle::Invalid;
    std::vector<gfx::InputElement> elements{
        {"POSITION", 0, pos->format, pos->offset, 0},
        {"NORMAL", 0, nrm->format, nrm->offset, 0},
        {"TEXCOORD", 0, uv->format, uv->offset, 0},
        {"TANGENT", 0, tan->format, tan->offset, 0},
        {"UVMORE", 0, moreUvs->format, moreUvs->offset, 0},
        {"COLOR", 0, color->format, color->offset, 0},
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
    using Entry = OwGraphShaders::Entry;
    desc.ps = key.graph     ? GraphShader(*key.graph, key.caster    ? Entry::Caster
                                                      : key.gbuffer ? Entry::Fill
                                                      : key.debug   ? Entry::Debug
                                                                    : Entry::Draw)
              : key.caster  ? psCaster_
              : key.gbuffer ? (key.decal != 0 ? psDecal_ : psGBuffer_)
              : key.debug   ? psDebug_
              : key.mrt     ? psMrt_
                            : ps_;
    if (desc.vs == gfx::ShaderHandle::Invalid || desc.ps == gfx::ShaderHandle::Invalid)
        return gfx::PipelineHandle::Invalid;
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = key.stride;
    desc.inputSlotStrides[1] = sizeof(BoneVertex);
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = key.blend == Blend::Solid  ? kOpaque
                 : key.blend == Blend::Tint ? kMultiply
                                            : kPremultiplied;
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = key.blend == Blend::Solid && key.decal == 0;
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    desc.rasterizer.cull = key.backFaces  ? gfx::CullMode::Front
                           : key.twoSided ? gfx::CullMode::None
                                          : gfx::CullMode::Back;
    desc.rasterizer.frontCCW = true;
    desc.rtvFormat = key.rtv;
    desc.dsvFormat = key.dsv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraRtvCount;
    // The entries that write the attachments; the others declare them only to
    // satisfy the pass and must leave them alone.
    desc.extraColorWrite = key.mrt || key.gbuffer;
    if (key.decal != 0)
        SetDecalBlend(desc, key.decal);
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
    passSceneDepth_ = ctx.softDepth;

    const Vector3f eye = ctx.cameraPos;
    const io::OwEnvironment& around = rs_.Loader().OwCache().Environment();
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
    const Vector3f toSun = OwViewerSunDirection(eye, rs_.Pipeline().FrameCamera().GetTarget());
    const gfx::BufferHandle cb = caster ? casterPassCb_ : passCb_;
    if (auto* c = static_cast<PassCb*>(gfxDev->MapBuffer(cb))) {
        c->view = ctx.view.transpose();
        c->projection = ctx.projection.transpose();
        c->invViewProj = Matrix44f::inverse(ctx.view * ctx.projection).transpose();
        c->cameraPosWS = {eye.x, eye.y, eye.z, 1.0f};
        c->depthAxis = DepthCopyViewAxis(ctx.view, ctx.projection, eye);
        c->keyDir = Xyz0(toSun);
        c->keyColor = Xyz0(around.sun);
        c->surroundings = {reflects ? 1.0f : 0.0f, around.roughestMip, around.ambient,
                           rs_.Scene().GetAnimationTime() * 0.001f};
        for (usize i = 0; i < around.irradiance.channels.size(); ++i)
            c->irradiance[i] = around.irradiance.channels[i];
        c->shadowMatrix = key.worldToShadow.transpose();
        c->shadowParams = {shadowed ? 1.0f : 0.0f, 1.0f / static_cast<f32>(kShadowResolution),
                           kShadowNormalOffset * (ctx.profile ? ctx.profile->WorldScale() : 1.0f),
                           0.0f};
        gfxDev->UnmapBuffer(cb);
    }
    if (gameFills_ && !caster)
        game_.SetView(*gfxDev, {.view = ctx.view,
                                .projection = ctx.projection,
                                .unitsPerMetre = ctx.profile ? ctx.profile->WorldScale() : 1.0f,
                                .seconds = rs_.Scene().GetAnimationTime() * 0.001f,
                                .toSun = toSun,
                                .sun = around.sun});
    return true;
}

bool OwStandardShading::PrepareGBuffer(i32 width, i32 height, bool game) {
    ForgetGBuffer();
    Init();
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev || !IsAvailable() || psGBuffer_ == gfx::ShaderHandle::Invalid ||
        !gbuffer_.Prepare(*gfxDev, width, height))
        return false;
    gameFills_ = game && game_.Prepare(*gfxDev, width, height, rs_.Settings().TextureAnisotropy());
    return true;
}

bool OwStandardShading::BeginGBuffer(Fill fill) {
    auto& gfxDev = *rs_.Pipeline().Gfx();
    fill_ = fill;
    if (fill == Fill::OurSolids) {
        gbuffer_.Begin(gfxDev, gameFills_);
        if (gameFills_)
            game_.Resolve(gfxDev);
        return true;
    }
    if (fill == Fill::OurDecals) {
        gbuffer_.Begin(gfxDev, true);
        return true;
    }
    if (!gameFills_)
        return false;
    if (fill == Fill::GameSolids)
        game_.BeginSolids(gfxDev, gbuffer_.Depth());
    else
        game_.BeginDecals(gfxDev, gbuffer_.Depth());
    return true;
}

void OwStandardShading::EndGBuffer() {
    rs_.Pipeline().Gfx()->GetImmediateContext()->EndRenderPass();
}

void OwStandardShading::ForgetGBuffer() {
    deferred_.clear();
    skinTable_ = gfx::TextureHandle::Invalid;
    gameFills_ = false;
}

bool OwStandardShading::TakeSkinTable(gfx::TextureHandle table) {
    if (table == gfx::TextureHandle::Invalid)
        return true;
    if (skinTable_ == gfx::TextureHandle::Invalid)
        skinTable_ = table;
    return skinTable_ == table;
}

void OwStandardShading::LightGBuffer() {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev || deferred_.empty())
        return;
    // The G-buffer's draws wrote passCb_, with the camera the scene pass has.
    const bool skins = skinTable_ != gfx::TextureHandle::Invalid;
    gbuffer_.Light(*gfxDev, SceneTarget(),
                   {.pass = passCb_,
                    .skinTable = skins ? skinTable_ : rs_.Textures().GetDefaults().White,
                    .reflections = passReflections_,
                    .shadow = passShadow_,
                    .clamp = rs_.Samplers().WrapVariant(0u),
                    .shadowCompare = rs_.Samplers().ShadowComparison()});
}

OwGBuffer::SceneTarget OwStandardShading::SceneTarget() const {
    OwGBuffer::SceneTarget scene;
    scene.color = rs_.Pipeline().SceneTargetFormat();
    scene.extraCount = rs_.Pipeline().SceneExtraRtvFormats(scene.extra);
    scene.depth = rs_.Pipeline().DepthStencilFormat();
    return scene;
}

bool OwStandardShading::GameDrawsOver(const OwSurface& surface) const {
    if (!surface.game || !rs_.Settings().OwRouteB())
        return false;
    // The lit ones ask for the frame's lists of lights and its shadows, which are
    // not ours to give yet.
    const io::OwGameProgram& program = *surface.game->program;
    auto* gfxDev = rs_.Pipeline().Gfx();
    return program.pass() == io::OwGameProgram::Pass::Forward && !program.lit() && gfxDev &&
           OwGameGBuffer::Runs(*gfxDev);
}

OwStandardShading::Blend OwStandardShading::BlendOf(const OwSurface& surface) {
    using Over = io::OwSurfaceDesc::Over;
    // What is solid but for a fade goes over by it.
    if (surface.blend != core::BlendClass::Transparent)
        return Blend::Alpha;
    switch (surface.desc.over) {
    case Over::Add:
        return Blend::Add;
    case Over::Premultiplied:
        return Blend::Premultiplied;
    case Over::Tint:
        return Blend::Tint;
    default:
        return Blend::Alpha;
    }
}

bool OwStandardShading::GroundIsDeferred(const render_detail::DrawItem& item, const OwSurface& decal) const {
    const auto& geosets = *item.view->geosets;
    if (geosets[static_cast<usize>(item.geoIdx)].geosetAlpha * item.view->parentVisibility < 1.0f)
        return false;
    if (decal.ground < 0 || static_cast<usize>(decal.ground) >= geosets.size())
        return decal.ground != OwSurface::kNoGround;
    const GPUGeoset& ground = geosets[static_cast<usize>(decal.ground)];
    return ground.geosetAlpha <= 0.0f || deferred_.contains({&ground, static_cast<u32>(decal.ground)});
}

void OwStandardShading::Draw(const render_detail::DrawItem& item, const core::PassContext& ctx) {
    if (!item.view || item.geoIdx < 0 || !item.view->geosets)
        return;
    if (ctx.pass != core::PassSlot::OpaqueColor && ctx.pass != core::PassSlot::GBuffer &&
        ctx.pass != core::PassSlot::TransparentScene && ctx.pass != core::PassSlot::ShadowMap &&
        ctx.pass != core::PassSlot::OwGBuffer)
        return;
    // A view that leaves the surfaces to the overlay draws none here, and
    // nothing drawn casts nothing.
    if (!passDebug_.drawSurfaces && ctx.pass == core::PassSlot::ShadowMap)
        return;
    const auto& geosets = *item.view->geosets;
    if (static_cast<usize>(item.geoIdx) >= geosets.size())
        return;
    const GPUGeoset& geo = geosets[static_cast<usize>(item.geoIdx)];
    const OwSurface* surface = SurfaceOf(*item.view, item.key.surface);
    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!surface || !cmd)
        return;
    using Desc = io::OwSurfaceDesc;
    const Desc& desc = surface->desc;

    PsoKey key;
    key.caster = ctx.pass == core::PassSlot::ShadowMap;
    key.gbuffer = ctx.pass == core::PassSlot::OwGBuffer;
    if (key.gbuffer && (fill_ == Fill::GameSolids || fill_ == Fill::GameDecals)) {
        if ((desc.kind != Desc::Kind::Decal || surface->ground != OwSurface::kNoGround) &&
            DrawGame(item, *surface, false))
            deferred_.insert({&geo, item.key.surface});
        return;
    }
    // What the game draws over the scene lays no depth, and so casts none.
    if (GameDrawsOver(*surface) &&
        (key.caster || (!key.gbuffer && !passDebug_.debugSurfaces && passDebug_.drawSurfaces && gameFills_ &&
                        DrawGame(item, *surface, true))))
        return;
    const bool decal = desc.kind == Desc::Kind::Decal;
    if (key.gbuffer) {
        if (decal != (fill_ == Fill::OurDecals) || deferred_.contains({&geo, item.key.surface}) ||
            !(decal ? GroundIsDeferred(item, *surface) : surface->deferrable()))
            return;
        key.decal = decal ? desc.decal.changes : 0;
    }
    // The light pass drew it: its overlay is still to come.
    const bool lit = !key.gbuffer && !key.caster && deferred_.contains({&geo, item.key.surface});
    // What lays depth casts.
    if (key.caster && (surface->blend == core::BlendClass::Transparent || !desc.castsShadow))
        return;
    key.layoutId = geo.layoutId;
    key.stride = geo.baseStride;
    key.twoSided = desc.twoSided;
    if (key.caster) {
        key.dsv = gfx::Format::D32_FLOAT;
    } else if (key.gbuffer) {
        key.rtv = OwGBuffer::kFormats[0];
        key.extra0 = OwGBuffer::kFormats[1];
        key.extra1 = OwGBuffer::kFormats[2];
        key.extra2 = OwGBuffer::kFormats[3];
        key.extraRtvCount = OwGBuffer::kTargets - 1;
        key.dsv = OwGBuffer::kDepthFormat;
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
        if (ctx.pass == core::PassSlot::TransparentScene)
            key.blend = BlendOf(*surface);
        key.debug = passDebug_.debugSurfaces && psDebug_ != gfx::ShaderHandle::Invalid;
        // Not keyed on ctx.pass: the scene block dispatches its opaque bucket as
        // OpaqueColor even under a G-buffer profile (M3StandardShading's note).
        key.mrt = key.blend == Blend::Solid && !key.debug && key.extraRtvCount >= 2 && !surface->graph;
    }
    // One without holes casts as any surface does.
    if (!key.caster || (surface->graph && surface->graph->cuts()))
        key.graph = surface->graph;
    // A debug view shows a decal's own maps, which there are none of without a colour.
    if (decal && key.debug && !desc.decal.covers())
        return;
    // A debug view and a view without surfaces show strands once, cut out.
    if (surface->soft && (key.debug || !passDebug_.drawSurfaces))
        return;
    // Strands blend in two draws, the far side of the head before the near one.
    const bool twice = surface->soft && !key.caster;
    if (twice) {
        key.twoSided = false;
        key.backFaces = true;
    }
    f32 cut = 0.0f;
    if (desc.alpha == Desc::Alpha::Strands && !key.caster && !key.debug)
        cut = surface->soft ? -Desc::kSolid : Desc::kSolid;
    else if (desc.alpha == Desc::Alpha::Strands)
        cut = Desc::kStrandCutOff;
    else if (desc.alpha == Desc::Alpha::Cutout && !surface->graph) // A graph cuts itself.
        cut = Desc::kCutOff;
    gfx::BufferHandle paletteCb = gfx::BufferHandle::Invalid;
    key.skinned = ResolveSkinned(*item.view, geo, paletteCb);
    const auto textureOf = [&](i32 texture) {
        return texture >= 0 && item.view->textures ? item.view->textures->Get(texture)
                                                   : gfx::TextureHandle::Invalid;
    };
    const gfx::TextureHandle ownCube = textureOf(surface->cube);
    const bool mirrorsOwn =
        ownCube != gfx::TextureHandle::Invalid && ownCube != rs_.Textures().GetDefaults().BlackCube;
    // What crystals mirror goes on top of what the light pass made of them.
    const bool glints = lit && mirrorsOwn && !key.debug && desc.ownLight.of == io::OwOwnLightDesc::Of::Glints;
    if (glints) {
        key.blend = Blend::TintLight;
        key.mrt = false;
    }
    const bool draws = passDebug_.drawSurfaces && (!lit || glints);
    const gfx::PipelineHandle pso = draws ? GetOrBuildPso(key) : gfx::PipelineHandle::Invalid;
    if (draws && pso == gfx::PipelineHandle::Invalid)
        return;

    // A map that has not landed (or is not shipped) stays off rather than
    // sampling a default: a white normal map would tilt every normal, and a
    // white packed one is a mirror. The manager's white stands for both.
    const gfx::TextureHandle white = rs_.Textures().GetDefaults().White;
    // A graph samples what its material leaves out all the same, and there the
    // game reads nothing.
    const gfx::TextureHandle none = surface->graph ? rs_.Textures().GetDefaults().Black : white;
    gfx::TextureHandle maps[kOwMapSlots];
    u32 bound = 0;
    for (u32 slot = 0; slot < kOwMapSlots; ++slot) {
        maps[slot] = textureOf(surface->maps[slot]);
        if (maps[slot] != gfx::TextureHandle::Invalid && maps[slot] != white)
            bound |= 1u << slot;
        else
            maps[slot] = slot == Desc::kDetail ? noPatterns_ : none;
    }
    if (surface->graph && surface->graph->readsDepth() && passSceneDepth_ != gfx::TextureHandle::Invalid) {
        constexpr u32 kSceneDepthSlot = 12; // ow_graph.slang's OwBehind.
        maps[kSceneDepthSlot] = passSceneDepth_;
        bound |= 1u << kSceneDepthSlot;
    }
    if (key.gbuffer) {
        const gfx::TextureHandle table = textureOf(surface->skin);
        if (!TakeSkinTable(table != white ? table : gfx::TextureHandle::Invalid))
            return;
        deferred_.insert({&geo, item.key.surface});
    }
    const auto writeDraw = [&](Blend blend) {
        auto* c = static_cast<DrawCb*>(gfxDev->MapBuffer(drawCb_));
        if (!c)
            return;
        c->world = item.view->worldTransform.transpose();
        c->how = {cut, geo.geosetAlpha * item.view->parentVisibility, static_cast<f32>(blend),
                  surface->desc.kind == Desc::Kind::Eye ? 1.0f : 0.0f};
        c->bound[0] = bound;
        c->bound[1] = mirrorsOwn ? 1u : 0u;
        c->bound[2] = c->bound[3] = 0;
        for (usize i = 0; i < 4; ++i) {
            const io::OwEyeDesc::Frame& frame = surface->desc.eye.frames[i / 2];
            const Vector3f axis = io::OwToRenderer(i % 2 == 0 ? frame.right : frame.up);
            c->eyes[i] = {axis.x, axis.y, axis.z, 0.0f};
        }
        gfxDev->UnmapBuffer(drawCb_);
    };
    writeDraw(key.blend);

    if (draws)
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
    if (draws) {
        if (auto* c = static_cast<OwMaterialConstants*>(gfxDev->MapBuffer(materialCb_))) {
            *c = surface->constants;
            gfxDev->UnmapBuffer(materialCb_);
        }
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 2, materialCb_);
    }

    // After the surface, against the streams, palette and constants above.
    const auto emitOverlay = [&] {
        auto& overlay = rs_.Pipeline().MeshOverlay();
        if (key.caster || key.gbuffer || surface->soft ||
            !overlay.WantsGeoset(ctx.pass, *item.view, item.geoIdx, false))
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
    if (!draws) {
        emitOverlay();
        return;
    }
    // Every slot every draw: binding fewer than the compiled PS kept is a
    // descriptor nothing writes.
    for (u32 slot = 0; slot < kOwMapSlots; ++slot)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot, maps[slot]);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0,
                     rs_.Samplers().WrapVariant(0x3u, rs_.Settings().TextureAnisotropy()));
    if (!key.caster && !key.gbuffer) {
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, kReflectionsSlot, mirrorsOwn ? ownCube : passReflections_);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 1, rs_.Samplers().WrapVariant(0u));
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, kShadowSlot, passShadow_);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 3, rs_.Samplers().ShadowComparison());
    }

    if (!key.caster && debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::OwStandard);
        d.blendClass = static_cast<u8>(item.key.blend);
        d.streamMask = debug::kStreamBase;
        d.surface = static_cast<i32>(item.key.surface);
        for (u32 slot = 0; slot < kOwMapSlots && slot < static_cast<u32>(debug::kTraceTexSlots); ++slot)
            d.texIds[slot] = surface->maps[slot];
        d.psoKey = debug::TracePsoKey({
            .psPermute = static_cast<u32>(key.blend) | (key.mrt ? 0x100u : 0u) | (key.gbuffer ? 0x1000u : 0u) |
                         (key.skinned ? 0x200u : 0u) | (key.twoSided ? 0x400u : 0u) |
                         (key.debug ? 0x800u : 0u) | (key.backFaces ? 0x2000u : 0u) |
                         (key.decal != 0 ? 0x4000u | key.decal << 8 : 0u),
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
    if (twice) {
        key.backFaces = false;
        if (const gfx::PipelineHandle near = GetOrBuildPso(key); near != gfx::PipelineHandle::Invalid) {
            cmd->BindPipeline(near);
            cmd->DrawIndexed(geo.indexCount);
        }
    }
    // One blend cannot both tint what is behind by three weights and add to it.
    if (key.blend == Blend::Tint && !decal) {
        key.blend = Blend::TintLight;
        if (const gfx::PipelineHandle light = GetOrBuildPso(key); light != gfx::PipelineHandle::Invalid) {
            writeDraw(key.blend);
            cmd->BindPipeline(light);
            for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel})
                cmd->BindConstantBuffer(stage, 1, drawCb_);
            cmd->DrawIndexed(geo.indexCount);
        }
    }
    emitOverlay();
}

bool OwStandardShading::DrawGame(const render_detail::DrawItem& item, const OwSurface& surface, bool scene) {
    const render_detail::RenderableView& view = *item.view;
    const GPUGeoset& geo = (*view.geosets)[static_cast<usize>(item.geoIdx)];
    using Pass = io::OwGameProgram::Pass;
    // One that fades goes over what is behind it, which no G-buffer has.
    const Pass pass = scene ? Pass::Forward : fill_ == Fill::GameDecals ? Pass::Decal : Pass::Solid;
    if (!surface.game || geo.geosetAlpha * view.parentVisibility < 1.0f || surface.game->program->pass() != pass ||
        surface.game->program->lit())
        return false;
    // As for our own draws, a map that has not landed is none.
    const gfx::TextureHandle white = rs_.Textures().GetDefaults().White;
    const auto landed = [&](i32 texture) {
        const gfx::TextureHandle t =
            texture >= 0 && view.textures ? view.textures->Get(texture) : gfx::TextureHandle::Invalid;
        return t != white ? t : gfx::TextureHandle::Invalid;
    };
    if (!scene && !TakeSkinTable(landed(surface.skin)))
        return false;
    std::vector<std::pair<u32, gfx::TextureHandle>> textures;
    textures.reserve(surface.gameMaps.size());
    for (const auto& [reg, texture] : surface.gameMaps)
        textures.emplace_back(reg, landed(texture));

    OwGameGBuffer::Surface s;
    s.game = &surface.game;
    s.textures = textures;
    s.attributes = rs_.Pipeline().VertexLayouts().Attributes(geo.layoutId);
    s.vb = geo.Stream(core::StreamId::Base);
    s.stride = geo.baseStride;
    s.ib = geo.ib;
    s.indexCount = geo.indexCount;
    s.layoutId = geo.layoutId;
    s.twoSided = surface.desc.twoSided;
    s.world = view.worldTransform;
    std::array<Matrix44f, 256> palette;
    gfx::BufferHandle paletteCb = gfx::BufferHandle::Invalid;
    if (view.skinning && ResolveSkinned(view, geo, paletteCb)) {
        s.boneVb = geo.boneVb;
        if (view.skinning->UsesPerActorPalette())
            s.palette = {view.skinning->OffsetMatrices(), static_cast<usize>(view.skinning->NodeCount())};
        else
            s.palette = std::span(palette).first(static_cast<usize>(view.skinning->ComputeGeosetPalette(
                geo.geosetId, palette.data(), static_cast<i32>(palette.size()))));
        // What hangs on one node has no bones in the game, and its group often no program for them.
        const usize only = view.skinning->UsesPerActorPalette() ? static_cast<usize>(std::max(surface.node, 0)) : 0;
        if (surface.node >= 0 && !surface.game->program->skinned && only < s.palette.size()) {
            s.world = s.palette[only] * s.world;
            s.boneVb = gfx::BufferHandle::Invalid;
        }
    }
    auto& gfxDev = *rs_.Pipeline().Gfx();
    return scene ? game_.DrawOver(gfxDev, s, SceneTarget()) : game_.Draw(gfxDev, s);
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
    const OwSurface* s = SurfaceOf(view, surface);
    const f32 alpha = geo.geosetAlpha * view.parentVisibility;
    if (!s || alpha <= 0.0f)
        return {.visible = false};
    // A fade blends whatever the material is, and the game knows best what does.
    const bool over = GameDrawsOver(*s) && (s->game->program->flags & models::ow::ShaderGroup::kOver) != 0;
    return {.visible = true, .blend = alpha < 1.0f || over ? core::BlendClass::Transparent : s->blend};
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

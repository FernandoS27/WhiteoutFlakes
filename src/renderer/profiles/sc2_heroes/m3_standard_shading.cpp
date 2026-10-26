#include "m3_standard_shading.h"

#include "core/render_detail.h"
#include "core/render_profile.h"
#include "core/surface_table.h"
#include "m3_surface_table.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/bls/bls_frame.h"
#include "renderer/camera.h"
#include "renderer/depth_copy/depth_copy_service.h"
#include "renderer/distortion/distortion_service.h"
#include "renderer/debug/draw_trace_hooks.h"
#include "renderer/mesh_overlay/mesh_overlay_renderer.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/model/render_model.h"
#include "renderer/physics/ground_plane.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/sc2/sc2_world_vertex.h"
#include "renderer/types.h"
#include "sc2_light_rig.h"
#include "sc2_team_colors.h"

#include "compiled_shaders.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

using model::GPUGeoset;
using ::whiteout::m3::BlendMode;
using ::whiteout::m3::MaterialFlag;

namespace {

Vector3f Cross(const Vector3f& a, const Vector3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vector3f Normalized(const Vector3f& v, const Vector3f& fallback) {
    const f32 l2 = v.x * v.x + v.y * v.y + v.z * v.z;
    if (l2 < 1e-12f)
        return fallback;
    const f32 inv = 1.0f / std::sqrt(l2);
    return {v.x * inv, v.y * inv, v.z * inv};
}
f32 SrgbToLinear(f32 c) {
    return (c <= 0.04045f) ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

using BF = gfx::BlendFactor;

// m3::BlendMode → blend state (M3_SIMPLE_MATERIAL_DESIGN.md §3). Separate
// alpha factors for the same reason M2's table keeps them: an additive draw
// must not erase the destination alpha a later blend reads.
constexpr gfx::BlendDesc kM3BlendTable[] = {
    // Opaque
    {.enable = false},
    // AlphaBlend
    {.enable = true,
     .srcColor = BF::SrcAlpha,
     .dstColor = BF::InvSrcAlpha,
     .srcAlpha = BF::One,
     .dstAlpha = BF::InvSrcAlpha},
    // Add — colour already carries its intensity.
    {.enable = true,
     .srcColor = BF::One,
     .dstColor = BF::One,
     .srcAlpha = BF::Zero,
     .dstAlpha = BF::One},
    // AlphaAdd
    {.enable = true,
     .srcColor = BF::SrcAlpha,
     .dstColor = BF::One,
     .srcAlpha = BF::Zero,
     .dstAlpha = BF::One},
    // Mod
    {.enable = true,
     .srcColor = BF::DstColor,
     .dstColor = BF::Zero,
     .srcAlpha = BF::DstAlpha,
     .dstAlpha = BF::Zero},
    // Mod2x
    {.enable = true,
     .srcColor = BF::DstColor,
     .dstColor = BF::SrcColor,
     .srcAlpha = BF::DstAlpha,
     .dstAlpha = BF::SrcAlpha},
    // 6: Mod's state; the shader fades the colour (b_iModAlpha). The game's
    // material-to-state map is {0,1,2,3,5,6,5,4} (0x103C2AEA0).
    {.enable = true,
     .srcColor = BF::DstColor,
     .dstColor = BF::Zero,
     .srcAlpha = BF::DstAlpha,
     .dstAlpha = BF::Zero},
    // 7: premultiplied alpha (b_useBlendAdd + b_iModAlpha in the shader).
    {.enable = true,
     .srcColor = BF::One,
     .dstColor = BF::InvSrcAlpha,
     .srcAlpha = BF::One,
     .dstAlpha = BF::InvSrcAlpha},
};

gfx::BlendDesc M3BlendDesc(u8 mode) {
    return mode < std::size(kM3BlendTable) ? kM3BlendTable[mode] : kM3BlendTable[0];
}

bool M3BlendWritesDepth(u8 mode) {
    return static_cast<BlendMode>(mode) == BlendMode::Opaque;
}

// The map alpha a layer draws with this frame: the sample when a track drives
// it (io::M3UvTransformId keys this palette as it does the UV one), its
// surface-table rest otherwise.
f32 LayerMapAlpha(const M3Layer& l, const std::vector<f32>* palette) {
    if (l.uvTransformId >= 0 && palette &&
        static_cast<usize>(l.uvTransformId) < palette->size()) {
        const f32 sampled = (*palette)[static_cast<usize>(l.uvTransformId)];
        if (sampled >= 0.0f)
            return sampled;
    }
    return l.mapAlpha;
}

// params0.w's flag bits, as m3_standard.slang reads them. @p vertexColors says
// the vertices carry a colour at all (a geoset's buffer may not).
u32 SurfaceFlagBits(const M3Surface& surf, bool twoSided, bool vertexColors) {
    const bool dblLambert = (surf.materialFlags & static_cast<u32>(MaterialFlag::DoubleLambert)) != 0;
    const bool clampOutput = (surf.materialFlags & static_cast<u32>(MaterialFlag::ClampOutput)) != 0;
    const u32 blend = static_cast<u32>(surf.blendMode);
    // b_iModAlpha = (blend | 1) == 7, b_useBlendAdd = blend 7 (0x102B362F0).
    const bool modAlpha = (blend | 1u) == 7u;
    const bool blendAdd = blend == 7u;
    const bool receives = (surf.materialFlags & static_cast<u32>(MaterialFlag::NoShadowsReceive)) == 0;
    return (dblLambert ? 1u : 0u) | (twoSided ? 2u : 0u) | (surf.dimPerPixel ? 4u : 0u) |
           (surf.envReflect ? 8u : 0u) | (surf.envBlur ? 16u : 0u) | (clampOutput ? 32u : 0u) |
           (modAlpha ? 64u : 0u) | (blendAdd ? 128u : 0u) | (surf.vertexColor ? 256u : 0u) |
           (surf.vertexAlpha ? 512u : 0u) | (vertexColors ? 1024u : 0u) | (receives ? 4096u : 0u);
}

// params0.w bit 2048: the vertex carries its own tangent and binormal (an
// sc2::M3WorldVertex) rather than a geoset's tangent and handedness.
constexpr u32 kExplicitFrame = 2048u;

// Every layer's constants, the one way for geosets and world vertices. A
// template so the draw CB, a private member type, can be passed without being
// named.
template <class DrawCb>
void WriteLayerConstants(DrawCb& c, const M3Surface& surf,
                         assets::TextureAssetManager::ModelScope* textures,
                         const std::vector<model::RenderModel::TexAnimPaletteEntry>* texAnim,
                         const std::vector<f32>* mapAlphas,
                         const std::vector<model::RenderModel::LayerColorEntry>* colors) {
    for (u32 i = 0; i < kM3LayerCount; ++i) {
        const M3Layer& l = surf.layers[i];
        u32 mode = l.mode;
        // Every other slot degrades gracefully to the white default, but a
        // white texel through the DXT5nm decode is a garbage normal — so a
        // normal layer whose texture has not resolved (still loading, or a
        // corpus with no assets beside it) switches off instead. Flips on by
        // itself the frame the texture lands.
        if (i == kM3LayerNormal && mode == 1) {
            const bool resolved = l.textureId >= 0 && textures &&
                                  textures->Get(l.textureId) != gfx::TextureHandle::Invalid;
            if (!resolved)
                mode = 0;
        }
        // A driven colour, multiply or add replaces the rest this frame.
        Vector4f tint = l.tint;
        f32 add = l.add;
        if (l.uvTransformId >= 0 && colors && static_cast<usize>(l.uvTransformId) < colors->size()) {
            const auto& e = (*colors)[static_cast<usize>(l.uvTransformId)];
            if (e.driven) {
                tint = M3LayerTint(mode == 2, {e.color[0], e.color[1], e.color[2], e.color[3]},
                                   e.multiply);
                add = e.add;
            }
        }
        c.layerTint[i] = tint;
        // The environment slot's .y is the blur's mip range: the bound cube's
        // last level, which is what the engine-set p_vEnvioTextureSize.z has
        // to be for the guide's "sharp at 0, very blurry at 4" to hold for its
        // 1024 cubes.
        f32 addY = 0.0f;
        if (i == kM3LayerEnvironment && surf.envBlur && l.textureId >= 0 && textures)
            addY = static_cast<f32>(std::max(0, textures->MipLevels(l.textureId) - 1));
        c.layerAdd[i] = {add, addY, LayerMapAlpha(l, mapAlphas), l.postScale};
        // Low nibble = UV set; bits 4-5 = which of the four wrap-variant
        // samplers this layer reads through; bit 6 invert, bit 7 clamp.
        // Bits 8-11: the layer's place in the register pool.
        c.layerCtl[i][0] = l.uvSource | ((l.wrapFlags & assets::kSamplerWrapBitsMask) << 4) |
                           ((l.reg != kM3NoRegister ? (l.reg & 0xFu) : 0u) << 8) |
                           (l.invert ? 0x40u : 0u) | (l.clampColor ? 0x80u : 0u);
        c.layerCtl[i][1] = l.channels;
        c.layerCtl[i][2] = mode;
        // The diffuse slot's .w is its team mode; the decal and emissive slots
        // carry their LayerBlendOp.
        c.layerCtl[i][3] = (i == 0) ? l.teamColorMode : l.blendOp;

        // The layer's UV transform, out of the per-frame palette the source
        // fills (io::M3UvTransformId). A layer whose transform never moves has
        // no entry — that is the common case, and the identity below is what
        // it means.
        c.layerUvRow0[i] = {1.0f, 0.0f, 0.0f, 0.0f};
        c.layerUvRow1[i] = {0.0f, 1.0f, 0.0f, 0.0f};
        if (l.uvTransformId >= 0 && texAnim && static_cast<usize>(l.uvTransformId) < texAnim->size()) {
            const auto& e = (*texAnim)[static_cast<usize>(l.uvTransformId)];
            c.layerUvRow0[i] = {e.row0[0], e.row0[1], e.row0[3], 0.0f};
            c.layerUvRow1[i] = {e.row1[0], e.row1[1], e.row1[3], 0.0f};
        }

        // Fresnel. `.w` carries the mode (bit 2 the saturate arm) on the first
        // and the two transform flags on the other two, which is what keeps the
        // shader to one compare per layer for the 99% that have none.
        const Vector3f& fbs = l.fresnelExponentBiasScale;
        c.layerFresnel[i] = {fbs.x, fbs.y, fbs.z,
                             static_cast<f32>(l.fresnelMode | (l.fresnelSaturate ? 4u : 0u))};
        c.layerFresnelMask[i] = {l.fresnelMask.x, l.fresnelMask.y, l.fresnelMask.z,
                                 (l.fresnelFlags & 0x1u) ? 1.0f : 0.0f};
        c.layerFresnelTrans[i] = {l.fresnelTranslation.x, l.fresnelTranslation.y,
                                  l.fresnelTranslation.z, (l.fresnelFlags & 0x2u) ? 1.0f : 0.0f};
    }
    c.normalBlend[0] = surf.normalBlendFactors[0];
    c.normalBlend[1] = surf.normalBlendFactors[1];
}

// CDisplacementMaterial_ApplyForDraw (0x1028B89F8): p_vStrength2D is the DIS_
// strength x the fade x 0.1 over the camera's +596/+600, the view's width and
// height at unit depth (2 tan(fov/2), `0x1027F5ED0`), so the pull is strength x
// 0.1 game units at the surface's depth. Orthographic, they are the view's
// width and height in game units (`0x1027F5750`).
Vector4f DisplaceParams(f32 strength, f32 fade, const Matrix44f& proj, f32 worldScale) {
    const f32 units = proj.data[3][3] != 0.0f ? worldScale : 1.0f;
    return {strength * fade * 0.1f, 0.5f * proj.data[0][0] * units, 0.5f * proj.data[1][1] * units,
            1.0f / M3StandardShading::kDistortionGain};
}

// The frame's strength of the DIS_ @p surf draws: every shipped one is keyed.
f32 DisplaceStrength(const M3Surface& surf, const model::RenderModel* render) {
    const auto at = static_cast<usize>(surf.displaceIndex);
    if (render && surf.displaceIndex >= 0 && at < render->displaceStrengths.size())
        return render->displaceStrengths[at];
    return surf.displaceStrength;
}

// The format the frame's distortion buffer has.
gfx::Format DistortionFormat(const distortion::DistortionService* ds) {
    return ds ? ds->BufferFormat() : distortion::DistortionService::kBufferFormat;
}

// M3PassData::ground. The scene's copy leaves the grid out, or a model's own
// plane laid at it (a lava or water doodad) would fade against itself; what
// @p counted meets it in the shader, while it shows and the camera is above.
Vector4f SoftGround(RenderService& rs, bool counted) {
    const f32 groundZ = physics::kGroundZ * rs.Pipeline().ActiveProfile().WorldScale();
    const bool shown =
        counted && rs.Settings().ShowGrid() && rs.Pipeline().FrameCamera().GetSource().z > groundZ;
    return {groundZ, shown ? 1.0f : 0.0f, 0.0f, 0.0f};
}

// Every pool register, every draw — which of them survive into the compiled PS
// is Slang's dead-code decision, and binding fewer than it kept is a descriptor
// the runtime never writes (m2_shading.cpp's lesson): white where no layer sits.
void BindLayerTextures(gfx::IGFXCommandList* cmd, const M3Surface& surf,
                       assets::TextureAssetManager::ModelScope* textures,
                       const assets::TextureAssetManager::Defaults& defaults) {
    gfx::TextureHandle pool[kM3RegisterPoolSize];
    for (gfx::TextureHandle& t : pool)
        t = defaults.White;
    gfx::TextureHandle env = defaults.BlackCube;
    for (u32 u = 0; u < kM3LayerCount; ++u) {
        const M3Layer& l = surf.layers[u];
        gfx::TextureHandle tex = gfx::TextureHandle::Invalid;
        if (l.textureId >= 0 && textures)
            tex = textures->Get(l.textureId);
        if (tex == gfx::TextureHandle::Invalid)
            continue;
        if (u == kM3LayerEnvironment)
            env = tex;
        else if (l.reg < kM3RegisterPoolSize)
            pool[l.reg] = tex;
    }
    for (u32 r = 0; r < kM3RegisterPoolSize; ++r)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, kM3RegisterPool[r], pool[r]);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 13, env);
}

} // namespace

M3StandardShading::~M3StandardShading() {
    // Empty on purpose: every handle belongs to a device RenderPipeline
    // destroys first. ReleaseGpu is the ordered teardown.
}

void M3StandardShading::Init() {
    static_assert(kLayerCount == kM3LayerCount);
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
#define WDX_M3_BLOB(name)                                                                          \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_M3_BLOB(M3StandardVS));
    vsSkinned_ = mk(gfx::ShaderStage::Vertex, WDX_M3_BLOB(M3StandardSkinnedVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3StandardPS));
    psMrt_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3StandardMrtPS));
    psDebug_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3StandardDebugPS));
    psDebugMrt_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3StandardDebugMrtPS));
    psPrepass_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3PrepassPS));
    psCaster_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3CasterPS));
    psDisplace_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3DisplaceOffsetPS));
    psVolumeThickness_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3VolumeThicknessPS));
    psVolumeFog_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3VolumeFogPS));
    vsFlare_ = mk(gfx::ShaderStage::Vertex, WDX_M3_BLOB(Sc2LensFlareVS));
    psFlare_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(Sc2LensFlarePS));
    vsWorld_ = mk(gfx::ShaderStage::Vertex, WDX_M3_BLOB(M3WorldVS));
    vsOverlay_ = mk(gfx::ShaderStage::Vertex, WDX_M3_BLOB(M3OverlayVS));
    vsOverlaySkinned_ = mk(gfx::ShaderStage::Vertex, WDX_M3_BLOB(M3OverlaySkinnedVS));
#undef WDX_M3_BLOB

    // One map per draw → the Vulkan CB ring needs room for a busy frame.
    constexpr u32 kCbRingSlots = 4096;
    drawCb_ = gfxDev->CreateBuffer({
        .size = sizeof(M3DrawCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    debugCb_ = gfxDev->CreateBuffer({
        .size = sizeof(core::DebugViewCbData),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    // Written once per pass; no ring.
    passCb_ = gfxDev->CreateBuffer({
        .size = sizeof(M3PassCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    // One draw per ribbon or particle emitter per frame — a small ring covers
    // a scene of effect actors without churning the buffer.
    worldPassCb_ = gfxDev->CreateBuffer({
        .size = sizeof(M3PassCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 256,
    });
    // One write per lens flare drawn.
    flareCb_ = gfxDev->CreateBuffer({
        .size = 2 * sizeof(Vector4f),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
}

void M3StandardShading::ReleaseGpu() {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    for (auto& [key, pso] : psos_) {
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    }
    psos_.clear();
    for (auto& [key, pso] : worldVertexPsos_) {
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    }
    worldVertexPsos_.clear();
    if (drawCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(drawCb_);
    if (passCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(passCb_);
    if (worldPassCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(worldPassCb_);
    if (debugCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(debugCb_);
    debugCb_ = gfx::BufferHandle::Invalid;
    psDebug_ = gfx::ShaderHandle::Invalid;
    psDebugMrt_ = gfx::ShaderHandle::Invalid;
    psPrepass_ = gfx::ShaderHandle::Invalid;
    psCaster_ = gfx::ShaderHandle::Invalid;
    psDisplace_ = gfx::ShaderHandle::Invalid;
    psVolumeThickness_ = gfx::ShaderHandle::Invalid;
    psVolumeFog_ = gfx::ShaderHandle::Invalid;
    vsFlare_ = gfx::ShaderHandle::Invalid;
    psFlare_ = gfx::ShaderHandle::Invalid;
    if (flarePso_ != gfx::PipelineHandle::Invalid)
        gfxDev->Destroy(flarePso_);
    flarePso_ = gfx::PipelineHandle::Invalid;
    if (flareCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(flareCb_);
    flareCb_ = gfx::BufferHandle::Invalid;
    if (flareVb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(flareVb_);
    flareVb_ = gfx::BufferHandle::Invalid;
    flareVbCapacity_ = 0;
    for (gfx::TextureHandle t : volumeTargets_)
        if (t != gfx::TextureHandle::Invalid)
            gfxDev->Destroy(t);
    volumeTargets_.clear();
    volumeSlots_.clear();
    volumeWidth_ = volumeHeight_ = 0;
    drawCb_ = gfx::BufferHandle::Invalid;
    passCb_ = gfx::BufferHandle::Invalid;
    worldPassCb_ = gfx::BufferHandle::Invalid;
    vs_ = gfx::ShaderHandle::Invalid;
    vsSkinned_ = gfx::ShaderHandle::Invalid;
    ps_ = gfx::ShaderHandle::Invalid;
    psMrt_ = gfx::ShaderHandle::Invalid;
    vsWorld_ = gfx::ShaderHandle::Invalid;
    initTried_ = false;
}

bool M3StandardShading::IsAvailable() const {
    return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid &&
           drawCb_ != gfx::BufferHandle::Invalid && passCb_ != gfx::BufferHandle::Invalid;
}

bool M3StandardShading::SceneWantsSoftDepth() const {
    for (const auto& [handle, actor] : rs_.Scene().Actors().All()) {
        if (!actor)
            continue;
        if (const auto* t = core::SurfaceTableCast<M3SurfaceTable>(actor->render.surfaceTable.get());
            t && t->AnySoft())
            return true;
    }
    return false;
}

f32 M3StandardShading::VolumeDensity(const M3Surface& surf, const model::RenderModel& render) {
    if (surf.volumeIndex >= 0 && static_cast<usize>(surf.volumeIndex) < render.volumeDensities.size())
        return render.volumeDensities[static_cast<usize>(surf.volumeIndex)];
    return surf.volumeDensity;
}

void M3StandardShading::RenderVolumeThickness(gfx::IGFXCommandList* cmd, gfx::TextureHandle sceneDepth,
                                              const Matrix44f& view, const Matrix44f& proj,
                                              const Vector3f& cameraPos, u32 width, u32 height) {
    volumeSlots_.clear();
    Init();
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!cmd || !gfxDev || !IsAvailable() || psVolumeThickness_ == gfx::ShaderHandle::Invalid ||
        sceneDepth == gfx::TextureHandle::Invalid || width == 0 || height == 0)
        return;
    if (width != volumeWidth_ || height != volumeHeight_) {
        for (gfx::TextureHandle t : volumeTargets_)
            if (t != gfx::TextureHandle::Invalid)
                gfxDev->Destroy(t);
        volumeTargets_.clear();
        volumeWidth_ = width;
        volumeHeight_ = height;
    }

    const auto& actors = rs_.Scene().Actors().All();
    const auto& defaults = rs_.Textures().GetDefaults();
    const f32 worldScale = rs_.Pipeline().ActiveProfile().WorldScale();
    bool passWritten = false;
    for (const auto& [handle, actor] : actors) {
        const auto* table =
            actor ? core::SurfaceTableCast<M3SurfaceTable>(actor->render.surfaceTable.get()) : nullptr;
        if (!table || !table->AnyVolume())
            continue;
        render_detail::RenderableView rv;
        render_detail::FillRenderableView(rv, *actor, actors);
        const auto& geosets = actor->render.gpuGeosets;
        for (usize g = 0; g < geosets.size(); ++g) {
            const GPUGeoset& geo = geosets[g];
            if (geo.Hidden() || geo.ib == gfx::BufferHandle::Invalid || geo.indexCount == 0 ||
                geo.geosetAlpha <= 0.0f)
                continue;
            const auto& keys = actor->render.surfaces;
            const u32 surface = geo.surfaceCount > 0 && geo.surfaceBegin < keys.size()
                                    ? keys[geo.surfaceBegin].surface
                                    : static_cast<u32>(g);
            const M3Surface* surf = table->Surface(surface);
            if (!surf || !surf->valid || surf->kind != M3SurfaceKind::Volume)
                continue;

            const usize slot = volumeSlots_.size();
            if (slot == volumeTargets_.size()) {
                gfx::TextureDesc d{};
                d.width = static_cast<i32>(width);
                d.height = static_cast<i32>(height);
                d.format = kVolumeThicknessFormat;
                d.usage = gfx::TextureUsage::RenderTarget | gfx::TextureUsage::ShaderResource;
                volumeTargets_.push_back(gfxDev->CreateTexture(d));
            }
            if (volumeTargets_[slot] == gfx::TextureHandle::Invalid)
                return;
            PsoKey key;
            key.rtv = kVolumeThicknessFormat;
            key.layoutId = geo.layoutId;
            key.stride = geo.baseStride;
            key.skinned = ResolveSkinned(rv, geo);
            key.twoSided = true;
            key.pass = 4;
            const gfx::PipelineHandle pso = GetOrBuildPso(key);
            if (pso == gfx::PipelineHandle::Invalid)
                continue;
            if (!passWritten) {
                if (auto* c = static_cast<M3PassCb*>(gfxDev->MapBuffer(passCb_))) {
                    WritePassCb(*c, view, proj, cameraPos,
                                core::ShadesLinearLight(rs_.Pipeline().ActiveProfile()));
                    // Fog the grid cuts, as the terrain would.
                    c->ground = SoftGround(rs_, true);
                    gfxDev->UnmapBuffer(passCb_);
                }
                passWritten = true;
            }

            constexpr f32 kClear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            cmd->BeginRenderPass(volumeTargets_[slot], gfx::TextureHandle::Invalid, kClear, 1.0f, 0);
            cmd->SetViewport({0, 0, static_cast<f32>(width), static_cast<f32>(height), 0, 1});
            if (auto* c = static_cast<M3DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
                *c = M3DrawCb{};
                c->world = rv.worldTransform.transpose();
                c->uvTransform = {32767.0f * surf->uvMultiply, surf->uvOffset, 1.0f, 1.0f};
                c->worldParams = {worldScale > 0.0f ? 1.0f / worldScale : 1.0f, 0.0f, 0.0f, 0.0f};
                gfxDev->UnmapBuffer(drawCb_);
            }
            cmd->BindPipeline(pso);
            cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
            cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
            cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, passCb_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, passCb_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, drawCb_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, drawCb_);
            if (key.skinned)
                cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, geo.bonePaletteCb);
            BindLayerTextures(cmd, *surf, rv.textures, defaults);
            for (u32 w = 0; w <= assets::kSamplerWrapBitsMask; ++w)
                cmd->BindSampler(gfx::ShaderStage::Pixel, w, rs_.Samplers().WrapVariant(w));
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, kSceneDepthRegister, sceneDepth);
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, kScreenMaskRegister, defaults.White);
            cmd->DrawIndexed(geo.indexCount);
            cmd->EndRenderPass();
            volumeSlots_.push_back({&actor->render, static_cast<i32>(g)});
        }
    }
}

void M3StandardShading::DrawLensFlares(gfx::IGFXCommandList* cmd, const Matrix44f& view,
                                       const Matrix44f& proj, const Vector3f& cameraPos, u32 width,
                                       u32 height, gfx::TextureHandle sceneDepth) {
    Init();
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!cmd || !gfxDev || vsFlare_ == gfx::ShaderHandle::Invalid ||
        psFlare_ == gfx::ShaderHandle::Invalid || flareCb_ == gfx::BufferHandle::Invalid || width == 0 ||
        height == 0)
        return;

    // Lay every flare out first, so the frame uploads one buffer.
    struct Batch {
        u32 first = 0;
        u32 count = 0;
        gfx::TextureHandle atlas = gfx::TextureHandle::Invalid;
        gfx::TextureHandle mask = gfx::TextureHandle::Invalid;
        Vector4f light{0, 0, 0, 0};
    };
    std::vector<sc2::Sc2FlareVertex> verts;
    std::vector<Batch> batches;
    const Vector4f axis = DepthCopyViewAxis(view, proj, cameraPos);
    const f32 worldScale = rs_.Pipeline().ActiveProfile().WorldScale();
    const Matrix44f viewProj = view * proj;
    for (const auto& [handle, actor] : rs_.Scene().Actors().All()) {
        const auto* table =
            actor ? core::SurfaceTableCast<M3SurfaceTable>(actor->render.surfaceTable.get()) : nullptr;
        if (!table || table->LensFlares().empty() || actor->render.activeLensFlares.empty())
            continue;
        for (const auto& st : actor->render.activeLensFlares) {
            if (st.record >= table->LensFlares().size())
                continue;
            const M3SurfaceTable::LensFlare& flare = table->LensFlares()[st.record];
            const auto& p = st.position;
            const auto& m = viewProj.data;
            const f32 cx = p.x * m[0][0] + p.y * m[1][0] + p.z * m[2][0] + m[3][0];
            const f32 cy = p.x * m[0][1] + p.y * m[1][1] + p.z * m[2][1] + m[3][1];
            const f32 cw = p.x * m[0][3] + p.y * m[1][3] + p.z * m[2][3] + m[3][3];
            if (cw <= 0.0f)
                continue; // behind the camera
            sc2::Sc2LensFlareFrame frame;
            frame.ndcX = cx / cw;
            frame.ndcY = cy / cw;
            frame.viewDepth = cw / (worldScale > 0.0f ? worldScale : 1.0f);
            frame.aspect = static_cast<f32>(width) / static_cast<f32>(height);
            frame.intensity = st.intensity * actor->parentVisibility;
            frame.hdr = st.hdr;
            frame.size = st.size;
            frame.color = st.color;
            Batch b;
            b.first = static_cast<u32>(verts.size());
            b.count = sc2::BuildSc2LensFlare(flare.desc, frame, verts);
            if (b.count == 0)
                continue;
            if (flare.atlas >= 0 && actor->render.textures)
                b.atlas = actor->render.textures->Get(flare.atlas);
            if (flare.mask >= 0 && actor->render.textures)
                b.mask = actor->render.textures->Get(flare.mask);
            b.light = {frame.ndcX, frame.ndcY, p.x * axis.x + p.y * axis.y + p.z * axis.z + axis.w,
                       sceneDepth != gfx::TextureHandle::Invalid ? 1.0f : 0.0f};
            batches.push_back(b);
        }
    }
    if (batches.empty())
        return;

    const u32 stride = sizeof(sc2::Sc2FlareVertex);
    if (flareVb_ == gfx::BufferHandle::Invalid || verts.size() > flareVbCapacity_) {
        if (flareVb_ != gfx::BufferHandle::Invalid)
            gfxDev->Destroy(flareVb_);
        flareVbCapacity_ = std::max<u32>(static_cast<u32>(verts.size()), 1024u);
        gfx::BufferDesc bd;
        bd.size = stride * flareVbCapacity_;
        bd.usage = gfx::BufferUsage::Vertex | gfx::BufferUsage::CpuWritable;
        bd.ringSlotsHint = 4;
        flareVb_ = gfxDev->CreateBuffer(bd);
    }
    if (void* mapped = gfxDev->MapBuffer(flareVb_)) {
        std::memcpy(mapped, verts.data(), stride * verts.size());
        gfxDev->UnmapBuffer(flareVb_);
    }

    // The pipeline follows the scene pass's attachments, as a transparent's
    // does: alpha-add, no depth, both sides.
    PsoKey key;
    key.rtv = rs_.Pipeline().SceneTargetFormat();
    key.dsv = rs_.Pipeline().DepthStencilFormat();
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    key.extraRtvCount = rs_.Pipeline().SceneExtraRtvFormats(extra);
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    if (flarePso_ == gfx::PipelineHandle::Invalid || !(key == flarePsoKey_)) {
        if (flarePso_ != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(flarePso_);
        const gfx::InputElement elements[] = {
            {"POSITION", 0, gfx::Format::R32G32_FLOAT, offsetof(sc2::Sc2FlareVertex, x), 0},
            {"TEXCOORD", 0, gfx::Format::R32G32_FLOAT, offsetof(sc2::Sc2FlareVertex, u), 0},
            {"COLOR", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(sc2::Sc2FlareVertex, r), 0},
        };
        gfx::GraphicsPipelineDesc desc{};
        desc.vs = vsFlare_;
        desc.ps = psFlare_;
        desc.inputLayout = std::span<const gfx::InputElement>(elements);
        desc.inputSlotStrides[0] = stride;
        desc.topology = gfx::PrimitiveTopology::TriangleList;
        desc.blend = M3BlendDesc(static_cast<u8>(BlendMode::AlphaAdd));
        desc.depthStencil.depthTest = false;
        desc.depthStencil.depthWrite = false;
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.rtvFormat = key.rtv;
        desc.dsvFormat = key.dsv;
        desc.extraRtvFormats[0] = key.extra0;
        desc.extraRtvFormats[1] = key.extra1;
        desc.extraRtvFormats[2] = key.extra2;
        desc.extraRtvCount = key.extraRtvCount;
        desc.extraColorWrite = false;
        flarePso_ = gfxDev->CreateGraphicsPipeline(desc);
        flarePsoKey_ = key;
    }
    if (flarePso_ == gfx::PipelineHandle::Invalid)
        return;

    const auto& defaults = rs_.Textures().GetDefaults();
    cmd->BindPipeline(flarePso_);
    cmd->BindVertexBuffer(0, flareVb_, stride);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, rs_.Samplers().WrapVariant(0));
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 2,
                            sceneDepth != gfx::TextureHandle::Invalid ? sceneDepth : defaults.White);
    for (const Batch& b : batches) {
        if (auto* c = static_cast<Vector4f*>(gfxDev->MapBuffer(flareCb_))) {
            c[0] = b.light;
            c[1] = {b.mask != gfx::TextureHandle::Invalid ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
            gfxDev->UnmapBuffer(flareCb_);
        }
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, flareCb_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, flareCb_);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0,
                                b.atlas != gfx::TextureHandle::Invalid ? b.atlas : defaults.White);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1,
                                b.mask != gfx::TextureHandle::Invalid ? b.mask : defaults.White);
        cmd->Draw(b.count, b.first);
    }
}

const M3SurfaceTable* M3StandardShading::TableOf(const render_detail::RenderableView& view) {
    return core::SurfaceTableCast<M3SurfaceTable>(view.surfaceTable);
}

gfx::PipelineHandle M3StandardShading::GetOrBuildPso(const PsoKey& key) {
    if (auto it = psos_.find(key); it != psos_.end())
        return it->second;

    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return gfx::PipelineHandle::Invalid;

    // Elements by hand rather than VertexLayoutCache::Subset, because the two
    // UV sets have to arrive as ONE float4 TEXCOORD0 — declaring TEXCOORD1
    // trips the slangc TEXCOORD10 semantic trap m2_combiners.slang documents.
    // The `.m3` UV layers are contiguous 4-byte records, so a 4-channel SNORM
    // element at set 0's offset covers set 1 for free; a one-set model gets a
    // 2-channel element and the shader's .zw defaults to (0, 1).
    //
    // Order is load-bearing: Vulkan, WebGPU and Metal derive shader locations
    // from array position, so each variant's array matches its VS input
    // struct's field order exactly.
    const auto& layouts = rs_.Pipeline().VertexLayouts();
    const auto attrs = layouts.Attributes(key.layoutId);
    auto find = [&](core::VertexSemantic s, u8 idx) -> const core::VertexAttribute* {
        for (const auto& a : attrs)
            if (a.semantic == s && a.semanticIndex == idx)
                return &a;
        return nullptr;
    };
    const auto* pos = find(core::VertexSemantic::Position, 0);
    const auto* nrm = find(core::VertexSemantic::Normal, 0);
    const auto* tan = find(core::VertexSemantic::Tangent, 0);
    const auto* uv0 = find(core::VertexSemantic::TexCoord, 0);
    const auto* wgt = find(core::VertexSemantic::BoneWeights, 0);
    const auto* idx = find(core::VertexSemantic::BoneIndices, 0);
    if (!pos || !nrm || !tan)
        return gfx::PipelineHandle::Invalid;
    if (key.skinned && (!wgt || !idx))
        return gfx::PipelineHandle::Invalid;

    const gfx::Format uvFormat = find(core::VertexSemantic::TexCoord, 1)
                                     ? gfx::Format::R16G16B16A16_SNORM
                                     : gfx::Format::R16G16_SNORM;
    // A UV-less model still has to feed TEXCOORD0 or the input layout is
    // rejected; offset 0 reads position bytes nothing samples.
    const u16 uvOffset = uv0 ? uv0->offset : u16{0};
    // COLOR always, for the same reason: a buffer without colours feeds it the
    // normal's bytes, and the draw's flag bit 1024 says nothing reads them.
    const auto* col = find(core::VertexSemantic::Color, 0);
    const u16 colorOffset = col ? col->offset : nrm->offset;
    // UV sets 2/3 the same way: contiguous after set 1 when present, set 0's
    // bytes (no layer's source reads them) when not.
    const auto* uv2 = find(core::VertexSemantic::TexCoord, 2);
    const gfx::Format uv23Format = find(core::VertexSemantic::TexCoord, 3)
                                       ? gfx::Format::R16G16B16A16_SNORM
                                       : gfx::Format::R16G16_SNORM;
    const u16 uv23Offset = uv2 ? uv2->offset : uvOffset;

    std::vector<gfx::InputElement> elements;
    elements.push_back({"POSITION", 0, pos->format, pos->offset, 0});
    if (key.skinned) {
        elements.push_back({"BLENDWEIGHT", 0, wgt->format, wgt->offset, 0});
        elements.push_back({"BLENDINDICES", 0, idx->format, idx->offset, 0});
    }
    elements.push_back({"NORMAL", 0, nrm->format, nrm->offset, 0});
    elements.push_back({"TEXCOORD", 0, uvFormat, uvOffset, 0});
    elements.push_back({"TANGENT", 0, tan->format, tan->offset, 0});
    elements.push_back({"COLOR", 0, gfx::Format::R8G8B8A8_UNORM, colorOffset, 0});
    elements.push_back({"UVTWO", 0, uv2 ? uv23Format : uvFormat, uv23Offset, 0});

    gfx::GraphicsPipelineDesc desc{};
    desc.vs = key.skinned ? vsSkinned_ : vs_;
    desc.ps = key.debug ? (key.mrt ? psDebugMrt_ : psDebug_) : (key.mrt ? psMrt_ : ps_);
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = key.stride;
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = M3BlendDesc(key.blend);
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = M3BlendWritesDepth(key.blend);
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    if (key.depthOnly || key.pass == 2) {
        desc.blend = {};
        desc.blend.colorWrite = false;
        desc.blend.alphaWrite = false;
        desc.depthStencil.depthWrite = true;
    }
    if (key.pass == 1) {
        desc.ps = psPrepass_;
        desc.blend = {};
        desc.depthStencil.depthWrite = true;
    } else if (key.pass == 2) {
        desc.ps = psCaster_;
    } else if (key.pass == 3) {
        desc.ps = psDisplace_;
        desc.blend = M3BlendDesc(static_cast<u8>(BlendMode::AlphaBlend));
        desc.depthStencil.depthWrite = false;
    } else if (key.pass == 4 || key.pass == 5) {
        // A VOL_: its signed depths summed into the thickness target, then the
        // fog; neither tests depth (the scene's rides the thickness instead).
        desc.ps = key.pass == 4 ? psVolumeThickness_ : psVolumeFog_;
        if (key.pass == 4)
            desc.blend = {.enable = true,
                          .srcColor = gfx::BlendFactor::One,
                          .dstColor = gfx::BlendFactor::One,
                          .srcAlpha = gfx::BlendFactor::One,
                          .dstAlpha = gfx::BlendFactor::One};
        desc.depthStencil.depthTest = false;
        desc.depthStencil.depthWrite = false;
    }
    // Backface culling except where the material asks for both sides, which is
    // what retail does. Safe to tighten now that the winding is measured rather
    // than assumed: SV_IsFrontFace reports the exterior shell as front-facing
    // for 79-99.7% of a model's pixels under frontCCW, the remainder being the
    // genuinely two-sided thin geometry this flag exists for.
    desc.rasterizer.cull = key.twoSided ? gfx::CullMode::None : gfx::CullMode::Back;
    // A caster lays its far side down, so a lit face never compares against
    // itself.
    if (key.pass == 2 && !key.twoSided)
        desc.rasterizer.cull = gfx::CullMode::Front;
    desc.rasterizer.frontCCW = true;
    desc.rtvFormat = key.rtv;
    desc.dsvFormat = key.dsv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraRtvCount;
    // The MRT entry really writes SV_Target1..3, and the prepass its normal;
    // everything else declares the attachments only to satisfy the pass and
    // must leave the cleared G-buffer data alone.
    desc.extraColorWrite = key.mrt || key.pass == 1;

    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    psos_.emplace(key, pso);
    return pso;
}

bool M3StandardShading::ResolveSkinned(const render_detail::RenderableView& view,
                                       const GPUGeoset& geo) const {
    if (geo.bonePaletteCb == gfx::BufferHandle::Invalid)
        return false;
    // A host deform's positions are posed already (the editor's soft bodies).
    if (geo.deformActive)
        return false;
    if (geo.layoutId == core::VertexLayoutCache::kWc3Interleaved)
        return false;
    const auto& layouts = rs_.Pipeline().VertexLayouts();
    if (!layouts.Has(geo.layoutId, core::VertexSemantic::BoneWeights) ||
        !layouts.Has(geo.layoutId, core::VertexSemantic::BoneIndices))
        return false;
    if (view.skinning && view.skinning->UsesPerActorPalette())
        return false;
    return true;
}

bool M3StandardShading::BeginPass(const core::PassContext& ctx,
                                  const render_detail::CollectedDrawLists& lists) {
    (void)lists; // the key light is pass-global; local lights are the deferred pass's job
    Init();
    if (!IsAvailable())
        return false;
    passView_ = ctx.view;
    passProj_ = ctx.projection;
    passCameraPos_ = ctx.cameraPos;
    passSlot_ = ctx.pass;
    passDebug_ = ctx.debug;
    passDebugTarget_ = ctx.debugTarget;

    auto* gfxDev = rs_.Pipeline().Gfx();
    if (auto* c = static_cast<M3PassCb*>(gfxDev->MapBuffer(passCb_))) {
        WritePassCb(*c, passView_, passProj_, passCameraPos_,
                    !ctx.profile || core::ShadesLinearLight(*ctx.profile));
        gfxDev->UnmapBuffer(passCb_);
    }
    return true;
}

void M3StandardShading::WritePassCb(M3PassCb& c, const Matrix44f& view, const Matrix44f& proj,
                                    const Vector3f& camPos, bool linearShading) {
    c = M3PassCb{};
    c.view = view.transpose();
    c.projection = proj.transpose();
    c.cameraPosWS = {camPos.x, camPos.y, camPos.z, 0.0f};
    c.depthAxis = DepthCopyViewAxis(view, proj, camPos);

    // Authored in display space, and de-gamma'd only for a profile that shades
    // linear light — the same discipline (and budget) as UnlitShading's
    // constants. StarCraft II's game uses them as written. The multiplier
    // applies after: the engine multiplies in shader-constant space, and >1
    // intensities must survive the transfer.
    auto lin = [&](f32 r, f32 g, f32 b, f32 mul) -> Vector4f {
        if (linearShading) {
            r = SrgbToLinear(r);
            g = SrgbToLinear(g);
            b = SrgbToLinear(b);
        }
        return {r * mul, g * mul, b * mul, 0.0f};
    };
    c.teamParams = {1.0f, 1.0f, 0.0f, 0.0f};

    const LightingMode mode = rs_.Settings().GetLightingMode();
    if (mode == LightingMode::Dynamic) {
        // The camera-relative three-quarter key UnlitShading builds, for the
        // same reason: a model being inspected must not go black from half the
        // orbit. Deterministic — the gate poses the camera identically every
        // run. Fills off.
        const Vector3f eye = camPos;
        const Vector3f at = rs_.Pipeline().FrameCamera().GetTarget();
        const Vector3f fwd =
            Normalized({at.x - eye.x, at.y - eye.y, at.z - eye.z}, {0.0f, 1.0f, 0.0f});
        const Vector3f right = Normalized(Cross(fwd, {0.0f, 0.0f, 1.0f}), {1.0f, 0.0f, 0.0f});
        const Vector3f up = Cross(right, fwd);
        // keyLightDir is the direction the light TRAVELS.
        const Vector3f l = Normalized({fwd.x + 0.45f * right.x - 0.35f * up.x,
                                       fwd.y + 0.45f * right.y - 0.35f * up.y,
                                       fwd.z + 0.45f * right.z - 0.35f * up.z},
                                      {0.0f, 1.0f, 0.0f});
        c.keyLightDir = {l.x, l.y, l.z, 0.0f};
        c.keyLightDiffuse = lin(0.62f, 0.62f, 0.62f, 1.0f);
        c.keyLightSpecular = lin(0.28f, 0.28f, 0.28f, 1.0f);
        c.ambient = lin(0.22f, 0.22f, 0.26f, 1.0f);
        c.ambient.w = 1.0f;
        c.fillLightDir = {0.0f, 0.0f, -1.0f, 0.0f};
        c.fillLightDiffuse = {0.0f, 0.0f, 0.0f, 0.0f};
        c.backLightDir = {0.0f, 0.0f, -1.0f, 0.0f};
        c.backLightDiffuse = {0.0f, 0.0f, 0.0f, 0.0f};
    } else {
        // The game's rigs (sc2_light_rig.h): a tileset's look for InGame, the
        // menu / portrait look for Glue. World-fixed directions, exactly as a
        // unit on a map is lit.
        const Sc2LightRig& rig = rs_.Loader().Sc2LightRigs().Rig(rs_.Settings());
        const f32 diffuse = rig.hdrDiffuseMul;
        c.keyLightDir = {rig.keyDir.x, rig.keyDir.y, rig.keyDir.z, 0.0f};
        c.keyLightDiffuse = lin(rig.keyColor.x, rig.keyColor.y, rig.keyColor.z, rig.keyMul * diffuse);
        c.keyLightSpecular = lin(rig.keySpecColor.x, rig.keySpecColor.y, rig.keySpecColor.z,
                                 rig.keySpecMul * rig.hdrSpecMul);
        c.ambient = lin(rig.ambient.x, rig.ambient.y, rig.ambient.z, rig.hdrAmbientMul);
        c.ambient.w = rig.hdrEmisMul;
        c.fillLightDir = {rig.fillDir.x, rig.fillDir.y, rig.fillDir.z, 0.0f};
        c.fillLightDiffuse =
            lin(rig.fillColor.x, rig.fillColor.y, rig.fillColor.z, rig.fillMul * diffuse);
        c.backLightDir = {rig.backDir.x, rig.backDir.y, rig.backDir.z, 0.0f};
        c.backLightDiffuse =
            lin(rig.backColor.x, rig.backColor.y, rig.backColor.z, rig.backMul * diffuse);
    }
}

void M3StandardShading::Draw(const render_detail::DrawItem& item, const core::PassContext& ctx) {
    if (!item.view || item.geoIdx < 0 || !item.view->geosets)
        return;
    const auto& geosets = *item.view->geosets;
    if (static_cast<usize>(item.geoIdx) >= geosets.size())
        return;
    const GPUGeoset& geo = geosets[static_cast<usize>(item.geoIdx)];

    const M3SurfaceTable* table = TableOf(*item.view);
    const M3Surface* surf = table ? table->Surface(item.key.surface) : nullptr;
    if (!surf || !surf->valid)
        return;

    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!cmd)
        return;

    // The AlphaFactor: the geoset's alpha (a composite section's multiplier
    // rides it) times the parent's visibility. Below one it promotes the blend.
    const f32 modelAlpha = geo.geosetAlpha * item.view->parentVisibility;
    // The distortion pass takes the DIS_ surfaces, and only that pass does.
    const bool displace = ctx.pass == core::PassSlot::Distortion;
    if (displace != (surf->kind == M3SurfaceKind::Displacement))
        return;
    // The prepass and the casters (D7) take the surfaces that lay depth.
    const bool prepass = ctx.pass == core::PassSlot::Normals;
    const bool caster = ctx.pass == core::PassSlot::ShadowMap;
    if ((prepass || caster) && !M3BlendWritesDepth(M3EffectiveBlend(*surf, modelAlpha)))
        return;
    if (caster && (surf->materialFlags & static_cast<u32>(MaterialFlag::NoShadowsCast)) != 0)
        return;
    // A VOL_ draws its fog in the transparent pass, over the thickness its own
    // pass laid down this frame, and nothing else of it draws.
    const bool volume = surf->kind == M3SurfaceKind::Volume;
    gfx::TextureHandle thickness = gfx::TextureHandle::Invalid;
    if (volume) {
        if (ctx.pass != core::PassSlot::TransparentScene)
            return;
        for (usize k = 0; k < volumeSlots_.size(); ++k)
            if (volumeSlots_[k].model == item.view->model && volumeSlots_[k].geoIdx == item.geoIdx)
                thickness = volumeTargets_[k];
        if (thickness == gfx::TextureHandle::Invalid)
            return;
    }

    PsoKey key;
    key.rtv = rs_.Pipeline().SceneTargetFormat();
    key.dsv = rs_.Pipeline().DepthStencilFormat();
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    key.extraRtvCount = rs_.Pipeline().SceneExtraRtvFormats(extra);
    if (prepass) {
        key.rtv = RenderPipeline::kLinearDepthFormat;
        extra[0] = RenderPipeline::kNormalBufferFormat;
        extra[1] = extra[2] = gfx::Format::Unknown;
        key.extraRtvCount = 1;
        key.pass = 1;
    } else if (caster) {
        key.rtv = gfx::Format::Unknown;
        key.dsv = gfx::Format::D32_FLOAT;
        extra[0] = extra[1] = extra[2] = gfx::Format::Unknown;
        key.extraRtvCount = 0;
        key.pass = 2;
    } else if (displace) {
        key.rtv = DistortionFormat(rs_.GetDistortionService());
        extra[0] = extra[1] = extra[2] = gfx::Format::Unknown;
        key.extraRtvCount = 0;
        key.pass = 3;
    } else if (volume) {
        key.pass = 5;
    }
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    key.layoutId = geo.layoutId;
    key.stride = geo.baseStride;
    key.blend = M3EffectiveBlend(*surf, modelAlpha);
    key.skinned = ResolveSkinned(*item.view, geo);
    key.twoSided = surf->twoSided;
    // The depth half of a DepthPrepass pair: the same shader and alpha test,
    // depth written, no colour.
    key.depthOnly = item.depthFill == bls::DepthFill::Depth;
    // The sidecar entry whenever the sidecar attachment is bound and the
    // surface is opaque. NOT keyed on ctx.pass: the pipeline dispatches the
    // scene block's opaque bucket as OpaqueColor even under a G-buffer
    // profile, and extraRtvCount == 3 already means "the sc2 scene pass" —
    // no other frame binds the fourth attachment. A transparent draw in the
    // same pass stays on the forward entry and writes SV_Target0 alone.
    key.mrt = key.pass == 0 && key.extraRtvCount == 3 && M3BlendWritesDepth(key.blend);
    // A debug view swaps the pixel entry. Only the lighting views keep the
    // sidecar: the deferred lights read it, and the channel views skip them.
    key.debug = !key.depthOnly && key.pass == 0 && passDebug_.debugSurfaces &&
                psDebug_ != gfx::ShaderHandle::Invalid &&
                psDebugMrt_ != gfx::ShaderHandle::Invalid;
    if (key.debug && core::KindOf(passDebug_.surfaceView) != core::DebugViewKind::Lighting)
        key.mrt = false;
    const gfx::PipelineHandle pso = GetOrBuildPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    const bool unshaded =
        (surf->materialFlags & static_cast<u32>(MaterialFlag::Unshaded)) != 0;

    const bool vertexColors =
        rs_.Pipeline().VertexLayouts().Has(geo.layoutId, core::VertexSemantic::Color);
    if (auto* c = static_cast<M3DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        c->world = item.view->worldTransform.transpose();
        c->params0 = {M3AlphaRef(*surf, modelAlpha), unshaded ? 1.0f : 0.0f,
                      surf->specularExponent,
                      static_cast<f32>(SurfaceFlagBits(*surf, key.twoSided, vertexColors))};
        // The shader samples SNORM (raw/32767); fold the decode back so the
        // authored `uv = i16 * mul + add` comes out. .z rides the material's
        // emissive multiplier (see M3Surface::emissiveMultiplier), .w retail's
        // AlphaFactor (psmaterial.fx:358) — the per-draw coverage scale the
        // alpha-mask layers multiply into. It carries the composite section's
        // multiplier, which the source samples into FrameState::geosetAlphas.
        c->uvTransform = {32767.0f * surf->uvMultiply, surf->uvOffset,
                          surf->emissiveMultiplier, modelAlpha};
        // The instance's palette pair, de-gamma'd like every other authored
        // colour when the profile shades linear light.
        {
            const Sc2TeamColor& tc = ResolveSc2TeamColor(item.view->teamColor);
            const bool linear = !ctx.profile || core::ShadesLinearLight(*ctx.profile);
            auto enc = [&](const Vector3f& v) -> Vector4f {
                if (!linear)
                    return {v.x, v.y, v.z, 0.0f};
                return {SrgbToLinear(v.x), SrgbToLinear(v.y), SrgbToLinear(v.z), 0.0f};
            };
            c->teamDiffuse = enc(tc.diffuse);
            c->teamEmissive = enc(tc.emissive);
        }
        WriteLayerConstants(*c, *surf, item.view->textures, item.view->texAnimPalette,
                            item.view->layerMapAlphaPalette, item.view->layerColorPalette);
        // The geoset's colour: white from a file, a host's tint in the editor
        // (a fracture's pieces, a frozen mesh's dimming).
        c->modelTint = {item.view->materialTint.x * geo.geosetColor.x, item.view->materialTint.y * geo.geosetColor.y,
                        item.view->materialTint.z * geo.geosetColor.z, 1.0f};
        const f32 worldScale = ctx.profile ? ctx.profile->WorldScale() : 1.0f;
        const bool soft = surf->depthBlend && ctx.softDepth != gfx::TextureHandle::Invalid;
        c->worldParams = {worldScale > 0.0f ? 1.0f / worldScale : 1.0f,
                          soft ? surf->depthBlendFalloff * worldScale : 0.0f, surf->parallaxHeight, 0.0f};
        if (displace) {
            // worldParams.y: the depth fix (the copy is bound).
            c->worldParams.y = ctx.softDepth != gfx::TextureHandle::Invalid ? 1.0f : 0.0f;
            c->displaceParams =
                DisplaceParams(DisplaceStrength(*surf, item.view->model), modelAlpha, ctx.projection, worldScale);
        }
        if (volume)
            c->displaceParams = {item.view->model ? VolumeDensity(*surf, *item.view->model) : surf->volumeDensity,
                                 surf->volumeExponential ? 1.0f : 0.0f, 0.0f, 0.0f};
        gfxDev->UnmapBuffer(drawCb_);
    }

    // Not in a view that leaves the surfaces to the overlay: See-Through's face
    // pass draws into a target of its own (MeshOverlayRenderer::BeginFacePass).
    if (passDebug_.drawSurfaces)
        cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
    cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
    // Both CBs in both stages — Vulkan and WebGPU build one descriptor set per
    // stage from the shared layout, and a declared binding left unbound is a
    // validation error rather than a harmless omission.
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, passCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, passCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, drawCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, drawCb_);
    if (key.skinned)
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, geo.bonePaletteCb);
    if (key.debug) {
        if (auto* c = static_cast<core::DebugViewCbData*>(gfxDev->MapBuffer(debugCb_))) {
            *c = core::MakeDebugViewCb(passDebug_, passDebugTarget_, 0, 0, 3.0f);
            gfxDev->UnmapBuffer(debugCb_);
        }
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 3, debugCb_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 3, debugCb_);
    }

    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kSceneDepthRegister,
                            ctx.softDepth != gfx::TextureHandle::Invalid
                                ? ctx.softDepth
                                : rs_.Textures().GetDefaults().White);
    // The mask on the surfaces that lay depth; a transparent one reads 1.
    const bool masked = key.pass == 0 && M3BlendWritesDepth(key.blend) &&
                        ctx.shadowMask != gfx::TextureHandle::Invalid;
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kScreenMaskRegister,
                            volume ? thickness : masked ? ctx.shadowMask : rs_.Textures().GetDefaults().White);
    if (passDebug_.drawSurfaces)
        DrawSurface(item, ctx, *surf, geo, key);
    if (!key.depthOnly && key.pass == 0)
        EmitOverlay(item, ctx, key);
}

void M3StandardShading::EmitOverlay(const render_detail::DrawItem& item,
                                    const core::PassContext& ctx, const PsoKey& key) {
    auto& overlay = rs_.Pipeline().MeshOverlay();
    if (!overlay.WantsGeoset(ctx.pass, *item.view, item.geoIdx, false))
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
    overlay.Emit(rs_.Pipeline().Gfx()->GetImmediateContext(), d);
}

void M3StandardShading::DrawSurface(const render_detail::DrawItem& item,
                                    const core::PassContext& ctx, const M3Surface& surface,
                                    const GPUGeoset& geo, const PsoKey& key) {
    const M3Surface* surf = &surface;
    auto* cmd = rs_.Pipeline().Gfx()->GetImmediateContext();
    // Every texture slot, every draw — which of them survive into the
    // compiled PS is Slang's dead-code decision, and binding fewer than it
    // kept is a descriptor the runtime never writes (m2_shading.cpp's
    // lesson). Samplers are the four wrap VARIANTS, not one per layer: the
    // D3D12 root signature budgets four per stage, and four states is all
    // that exists — the layer picks its slot in the CB.
    BindLayerTextures(cmd, *surf, item.view->textures, rs_.Textures().GetDefaults());
    for (u32 w = 0; w <= assets::kSamplerWrapBitsMask; ++w)
        cmd->BindSampler(gfx::ShaderStage::Pixel, w, rs_.Samplers().WrapVariant(w));

    // G1 hook, after the PSO resolved and the CB was written.
    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::M3Standard);
        d.blendClass = static_cast<u8>(item.key.blend);
        d.streamMask = debug::kStreamBase;
        d.surface = static_cast<i32>(item.key.surface);
        d.matFlags = static_cast<i32>(surf->materialFlags);
        d.filterMode = static_cast<i32>(surf->blendMode);
        // Clamped to the trace record's width, which is a cross-profile file
        // format — widening it would invalidate every recorded baseline, and
        // the slots past it (gloss, the second alpha mask) are not what a
        // draw-order diff is looking at.
        for (u32 u = 0; u < kLayerCount && u < static_cast<u32>(debug::kTraceTexSlots); ++u)
            d.texIds[u] = surf->layers[u].textureId;
        d.psoKey = debug::TracePsoKey({
            .psPermute = static_cast<u32>(key.blend) | (key.mrt ? 0x100u : 0u) |
                         (key.skinned ? 0x200u : 0u),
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

gfx::PipelineHandle M3StandardShading::GetOrBuildWorldVertexPso(const WorldVertexPsoKey& key) {
    if (auto it = worldVertexPsos_.find(key); it != worldVertexPsos_.end())
        return it->second;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return gfx::PipelineHandle::Invalid;

    // sc2::M3WorldVertex, in vsM3World's field order (Vulkan, WebGPU and Metal
    // take locations from array position). The whole shading frame rides
    // along, so a lit, normal-mapped or fresnel particle shades against its
    // own frame rather than the eye vector. One TEXCOORD, never TEXCOORD1 (the
    // slangc semantic trap m2_combiners.slang documents).
    using sc2::M3WorldVertex;
    const gfx::InputElement elements[] = {
        {"POSITION", 0, gfx::Format::R32G32B32_FLOAT, offsetof(M3WorldVertex, position), 0},
        {"NORMAL", 0, gfx::Format::R32G32B32_FLOAT, offsetof(M3WorldVertex, normal), 0},
        {"TANGENT", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(M3WorldVertex, tangent), 0},
        {"BINORMAL", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(M3WorldVertex, binormal), 0},
        {"COLOR", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(M3WorldVertex, color), 0},
        {"TEXCOORD", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(M3WorldVertex, uv), 0},
    };

    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vsWorld_;
    desc.ps = key.displace ? psDisplace_ : ps_; // the full material PS — same layer stack a geoset gets
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = sizeof(M3WorldVertex);
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = M3BlendDesc(key.displace ? static_cast<u8>(BlendMode::AlphaBlend) : key.blend);
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = !key.displace && M3BlendWritesDepth(key.blend);
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    desc.rasterizer.cull = key.twoSided ? gfx::CullMode::None : gfx::CullMode::Back;
    desc.rasterizer.frontCCW = true;
    desc.rtvFormat = key.rtv;
    desc.dsvFormat = key.dsv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraRtvCount;
    // Declared only to satisfy the scene pass' attachment set; the forward
    // PS writes SV_Target0 alone and must leave the G-buffer cleared,
    // exactly as a transparent geoset draw does (Draw's key.mrt == false arm).
    desc.extraColorWrite = false;

    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    worldVertexPsos_.emplace(key, pso);
    return pso;
}

void M3StandardShading::DrawWorldVertices(model::Actor& actor, i32 surfaceIndex,
                                          gfx::BufferHandle vb, i32 vertexOffset, i32 vertexCount,
                                          const bls::FrameInputs& frame, M3WorldVertexKind kind,
                                          i32 emitterId, bool forceUnshaded, bool distortion) {
    Init();
    if (vsWorld_ == gfx::ShaderHandle::Invalid || ps_ == gfx::ShaderHandle::Invalid ||
        vertexCount <= 0 || vb == gfx::BufferHandle::Invalid)
        return;

    const auto* table = core::SurfaceTableCast<M3SurfaceTable>(actor.render.surfaceTable.get());
    const M3Surface* surf = table ? table->Surface(static_cast<u32>(surfaceIndex)) : nullptr;
    if (!surf || !surf->valid)
        return;
    if (distortion != (surf->kind == M3SurfaceKind::Displacement))
        return;

    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!cmd)
        return;

    WorldVertexPsoKey key;
    key.rtv = rs_.Pipeline().SceneTargetFormat();
    key.dsv = rs_.Pipeline().DepthStencilFormat();
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    key.extraRtvCount = rs_.Pipeline().SceneExtraRtvFormats(extra);
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    // A composite section's row fades by its multiplier, and is not drawn at zero.
    f32 modelAlpha = actor.parentVisibility;
    if (surf->weightSlot >= 0 && static_cast<usize>(surf->weightSlot) < actor.render.compositeWeights.size()) {
        const f32 weight = actor.render.compositeWeights[static_cast<usize>(surf->weightSlot)];
        if (weight <= 0.0f)
            return;
        modelAlpha *= weight;
    }
    key.blend = M3EffectiveBlend(*surf, modelAlpha);
    // Dual-sided regardless of the material's TwoSided flag, and for both
    // producers: a camera-facing billboard flips winding as the camera orbits,
    // and a ribbon tube's far wall faces away, so a single-sided cull drops
    // half of it (the "wrong winding" look). Draw cull-none, as the WC3 paths
    // already do — `FromParticleDesc` sets kDisableCull on EVERY particle and
    // the ribbon takes dl.twoSided; the shader's back-face normal flip
    // (params0.w bit 2, keyed on this) then lights both walls. Ribbon.fx:532
    // calls planar ribbons dual-sided.
    key.twoSided = true;
    if (distortion) {
        key.rtv = DistortionFormat(rs_.GetDistortionService());
        key.extra0 = key.extra1 = key.extra2 = gfx::Format::Unknown;
        key.extraRtvCount = 0;
        key.displace = true;
    }
    const gfx::PipelineHandle pso = GetOrBuildWorldVertexPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    // Its own pass CB, so the interleaved draw never disturbs passCb_ that a
    // later geoset transparent draw still reads. It carries the SAME lighting
    // rig — a lit strip or particle must light, not shade against zero and go
    // black (which is exactly what an empty CB did).
    if (auto* c = static_cast<M3PassCb*>(gfxDev->MapBuffer(worldPassCb_))) {
        WritePassCb(*c, frame.view, frame.projection, rs_.Pipeline().FrameCamera().GetSource(),
                    core::ShadesLinearLight(rs_.Pipeline().ActiveProfile()));
        // A ribbon or a particle meets the grid as it would the terrain; a
        // splat is laid on it.
        c->ground = SoftGround(rs_, kind != M3WorldVertexKind::Splat);
        gfxDev->UnmapBuffer(worldPassCb_);
    }

    const bool unshaded =
        forceUnshaded || (surf->materialFlags & static_cast<u32>(MaterialFlag::Unshaded)) != 0;
    const gfx::TextureHandle sceneDepth = rs_.Pipeline().FrameSoftDepth();

    if (auto* c = static_cast<M3DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        *c = M3DrawCb{};
        c->world = Matrix44f::identity(); // the stream is world-space already
        // The material decides shading, exactly as a geoset, unless the caller
        // forced it off — Unshaded and the flag bits ride through so a lit ribbon
        // lights and an emissive one glows.
        // The back-face flip is the material's TwoSided; the cull stays off.
        c->params0 = {M3AlphaRef(*surf, modelAlpha), unshaded ? 1.0f : 0.0f,
                      surf->specularExponent,
                      static_cast<f32>(SurfaceFlagBits(*surf, surf->twoSided, true) | kExplicitFrame)};
        // No SNORM fold for the uv (.x/.y unused by this VS); .z the
        // emissive multiplier, .w the AlphaFactor coverage (parent visibility).
        c->uvTransform = {1.0f, 0.0f, surf->emissiveMultiplier, modelAlpha};
        {
            const bool linear = core::ShadesLinearLight(rs_.Pipeline().ActiveProfile());
            const Sc2TeamColor& tc = ResolveSc2TeamColor(actor.teamColor);
            auto enc = [&](const Vector3f& v) -> Vector4f {
                if (!linear)
                    return {v.x, v.y, v.z, 0.0f};
                return {SrgbToLinear(v.x), SrgbToLinear(v.y), SrgbToLinear(v.z), 0.0f};
            };
            c->teamDiffuse = enc(tc.diffuse);
            c->teamEmissive = enc(tc.emissive);
        }
        // The full material layer stack, exactly as the geoset path: a strip
        // takes the same UV TRS every other layer does, so the wings' -90° and
        // its animated scroll land where the artist authored them.
        WriteLayerConstants(*c, *surf, actor.render.textures.get(), &actor.render.texAnimPalette,
                            &actor.render.layerMapAlphaPalette, &actor.render.layerColorPalette);
        c->modelTint = {actor.materialTint.x, actor.materialTint.y, actor.materialTint.z, 1.0f};
        const f32 worldScale = rs_.Pipeline().ActiveProfile().WorldScale();
        const bool soft = surf->depthBlend && sceneDepth != gfx::TextureHandle::Invalid;
        c->worldParams = {worldScale > 0.0f ? 1.0f / worldScale : 1.0f,
                          soft ? surf->depthBlendFalloff * worldScale : 0.0f, 0.0f, 0.0f};
        if (distortion) {
            c->worldParams.y = sceneDepth != gfx::TextureHandle::Invalid ? 1.0f : 0.0f;
            c->displaceParams =
                DisplaceParams(DisplaceStrength(*surf, &actor.render), modelAlpha, frame.projection, worldScale);
        }
        gfxDev->UnmapBuffer(drawCb_);
    }

    cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, vb, sizeof(sc2::M3WorldVertex));
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, worldPassCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, worldPassCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, drawCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, drawCb_);

    const auto& defaults = rs_.Textures().GetDefaults();
    BindLayerTextures(cmd, *surf, actor.render.textures.get(), defaults);
    for (u32 w = 0; w <= assets::kSamplerWrapBitsMask; ++w)
        cmd->BindSampler(gfx::ShaderStage::Pixel, w, rs_.Samplers().WrapVariant(w));
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kSceneDepthRegister,
                            sceneDepth != gfx::TextureHandle::Invalid ? sceneDepth : defaults.White);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kScreenMaskRegister, defaults.White);

    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::M3Standard);
        d.blendClass = static_cast<u8>(M3ClassifySurface(*surf, modelAlpha).blend);
        d.streamMask = debug::kStreamBase;
        d.surface = surfaceIndex;
        d.matFlags = static_cast<i32>(surf->materialFlags);
        d.filterMode = static_cast<i32>(surf->blendMode);
        d.vertexCount = vertexCount;
        d.actor.rootActor = debug::TraceRootOrdinal(rs_.Scene().Actors().All(), actor.handle);
        d.actor.role = static_cast<u8>(actor.role);
        d.actor.treeDepth = static_cast<u8>(actor.treeDepth);
        d.actor.emitterId = emitterId;
        for (u32 u = 0; u < kLayerCount && u < static_cast<u32>(debug::kTraceTexSlots); ++u)
            d.texIds[u] = surf->layers[u].textureId;
        // 0x400 is the ribbon marker the baselines were recorded with, so it
        // stays put and the particle takes the next bit up. Without one the
        // two producers hash identically whenever they share a blend mode.
        const u32 kindBit = kind == M3WorldVertexKind::Ribbon     ? 0x400u
                            : kind == M3WorldVertexKind::Particle ? 0x800u
                                                                  : 0x1000u;
        d.psoKey = debug::TracePsoKey({
            .psPermute = static_cast<u32>(key.blend) | kindBit,
            .extraRtvCount = key.extraRtvCount,
        });
        debug::RecordProducerDraw(d);
    }

    cmd->Draw(vertexCount, vertexOffset);
}

core::SurfaceClass M3StandardShading::Classify(const render_detail::RenderableView& view,
                                               const GPUGeoset& geo) const {
    (void)view;
    (void)geo;
    // Only reached for a geoset with no surface range (table build failed).
    return {.visible = true, .blend = core::BlendClass::Opaque, .needsDepthFill = false};
}

core::SurfaceClass M3StandardShading::ClassifySurface(const render_detail::RenderableView& view,
                                                      const GPUGeoset& geo, u32 surface) const {
    const M3SurfaceTable* table = TableOf(view);
    const M3Surface* s = table ? table->Surface(surface) : nullptr;
    if (!s)
        return {.visible = false};
    // The same alpha Draw promotes the blend by, so a fading opaque surface
    // sorts with the transparents it now is.
    core::SurfaceClass c = M3ClassifySurface(*s, geo.geosetAlpha * view.parentVisibility);
    // A later composite section rides its first section's opaque bucket while
    // that one draws opaque, at full alpha. It keeps its own blend, so it is
    // drawn after the first in geoset order and writes no depth.
    if (c.visible && c.blend == core::BlendClass::Transparent && s->opaqueBucket) {
        f32 leadAlpha = view.parentVisibility;
        if (s->compositeLead >= 0 && view.geosets &&
            static_cast<usize>(s->compositeLead) < view.geosets->size())
            leadAlpha *= (*view.geosets)[static_cast<usize>(s->compositeLead)].geosetAlpha;
        if (leadAlpha >= 1.0f) {
            c.blend = core::BlendClass::Opaque;
            c.needsDepthTwin = false;
        }
    }
    return c;
}

core::VertexNeeds M3StandardShading::Needs(u32 surface) const {
    (void)surface;
    // Four UV sets: a layer may map UV 2 or 3 (M3UvSourceFor); a mesh with
    // fewer simply has fewer.
    return core::VertexNeeds{.position = true,
                             .normal = true,
                             .tangent = true,
                             .uvSets = 4,
                             .boneWeights = true};
}

i32 M3StandardShading::SelectLights(bls::FrameInputs& frame, const bls::LightingContext& lighting,
                                    const Matrix44f& viewMat, const Vector3f& surfaceWS) const {
    (void)frame;
    (void)lighting;
    (void)viewMat;
    (void)surfaceWS;
    // The key light is pass-global (BeginPass writes it); local lights reach
    // pixels through the deferred pass, never the WC3 palette.
    return 0;
}

core::EmitMask M3StandardShading::Emits(u32 surface, core::PassSlot pass) const {
    (void)surface;
    if (pass == core::PassSlot::ShadowMap || pass == core::PassSlot::DepthPrepass)
        return core::EmitMask::Depth;
    if (pass == core::PassSlot::GBuffer) {
        return core::EmitMask::Color | core::EmitMask::Depth | core::EmitMask::LinearDepth |
               core::EmitMask::Normal | core::EmitMask::Diffuse | core::EmitMask::Specular |
               core::EmitMask::SpecPower;
    }
    return core::EmitMask::DefaultColor;
}

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes

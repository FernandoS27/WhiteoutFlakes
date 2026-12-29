#pragma once

#include "core/render_detail.h"
#include "core/render_profile.h"
#include "core/vertex_layout.h"
#include "camera.h"
#include "frame_capture.h"
#include "render_pipeline.h"
#include "renderer/assao/assao_service.h"
#include "renderer/corn_effects/corn_effects_gfx_backend.h"
#include "renderer/depth_copy/depth_copy_service.h"
#include "renderer/particle/output/multitex_particle_service.h"
#include "renderer/ribbon/wow_ribbon_service.h"
#include "renderer/particle/particle_service.h"
#include "shading/shading_registry.h"
#include "shading/unlit_shading.h"
#include "profiles/wc3/wc3_debug_programs.h"
#include "renderer/mesh_overlay/mesh_overlay_renderer.h"
#if WDX_ENABLE_M2
#include "renderer/post_process/cmaa_service.h"
#include "renderer/profiles/wc3/wc3_fog_service.h"
#include "renderer/profiles/wow/m2_shading.h"
#include "renderer/profiles/wow/wmo_shading.h"
#include "renderer/profiles/wow/wow_light_buffer.h"
#include "renderer/profiles/wow/wow_assao.h"
#include "renderer/profiles/wow/wow_shadow_mask.h"
#include "renderer/profiles/wow/wow_shadow_service.h"
#include "renderer/profiles/wow/wow_sun_query.h"
#endif
#if WDX_ENABLE_M3
#include "renderer/profiles/sc2_heroes/m3_standard_shading.h"
#include "renderer/profiles/sc2_heroes/sc2_ground.h"
#include "renderer/profiles/sc2_heroes/sc2_shadow.h"
#include "renderer/sc2/sc2_dof_service.h"
#include "renderer/sc2/sc2_fxaa_service.h"
#include "renderer/sc2/sc2_ssao_service.h"
#endif
#if WDX_ENABLE_D3
#include "renderer/profiles/diablo3/d3_particle_shading.h"
#include "renderer/profiles/diablo3/d3_projected_layer.h"
#include "renderer/profiles/diablo3/d3_standard_shading.h"
#endif
#if WDX_ENABLE_D2R
#include "renderer/profiles/diablo2r/d2r_antialiasing.h"
#include "renderer/profiles/diablo2r/d2r_light_rig.h"
#include "renderer/profiles/diablo2r/d2r_standard_shading.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "renderer/profiles/overwatch/ow_standard_shading.h"
#endif
#include "renderer/shadow/key_shadow_frame.h"
#if WDX_ENABLE_D4
#include "renderer/profiles/diablo4/d4_antialiasing.h"
#include "renderer/profiles/diablo4/d4_game_constants.h"
#include "renderer/profiles/diablo4/d4_particle_shading.h"
#include "renderer/profiles/diablo4/d4_standard_shading.h"
#endif

#include <array>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whiteout::flakes::renderer::bls {
class BlsShaderCache;
class BlsProgramCatalog;
class BlsPsoBuilder;
class BlsPsoTrace;
struct BlsProgram;
struct BlsShader;
} // namespace whiteout::flakes::renderer::bls

namespace whiteout::flakes::renderer::profiles::diablo4 {
struct D4Grading;
}

namespace whiteout::flakes::renderer {

class Camera;

// The gamma (SD) twins of a line pipeline, one per (RTV format, alpha masked).
// Built lazily against the format the pass really has (Metal / WebGPU swap
// chains are BGRA8), and kept: viewports of two profiles share a frame, and a
// cache of one would rebuild it at every switch.
struct SdLinePsoCache {
    struct Entry {
        gfx::Format format = gfx::Format::Unknown;
        bool maskAlpha = false;
        gfx::PipelineHandle pso = gfx::PipelineHandle::Invalid;
    };
    std::vector<Entry> entries;
};

struct RenderPipeline::Impl {
    // ---- GFX device + targets ----
    std::unique_ptr<gfx::IGFXDevice> gfx_;
    std::unordered_map<RenderTargetId, RenderTarget> targets_;
    RenderTargetId nextTargetId_ = 1;
    RenderTargetId primaryTargetId_ = 0;

    // ---- Display surface size ----
    // Fallback dimensions used outside a frame (host queries before the first
    // RenderFrame, resize bookkeeping). During a frame, Width()/Height() resolve
    // against activeTarget_ instead so every pass sizes to the target actually
    // being rendered rather than the primary swap-chain.
    i32 width_ = 800;
    i32 height_ = 600;

    // The render target currently being rendered by RenderFrame/RenderViewport,
    // or nullptr outside a frame. Set at the top of RenderFrame, cleared at the
    // end. Multi-viewport renders sequentially, so a single active pointer is
    // sufficient: Width()/Height()/SceneTargetFormat() read it to stay
    // per-viewport-correct without threading the target through every pass.
    const RenderTarget* activeTarget_ = nullptr;

    // The camera the in-flight frame renders from. Published alongside
    // activeTarget_ at the top of RenderFrame and read by every pass through
    // RenderPipeline::FrameCamera(). Today it always points at the scene's
    // single camera; once viewports own a camera (Phase 3) RenderViewport sets
    // it to the viewport's active camera so each viewport renders from its own.
    const Camera* activeCamera_ = nullptr;
    // A frame that draws jittered (Diablo II Resurrected's SMAA T2x, Diablo IV's
    // temporal anti-aliasing) renders from this copy of the camera, shifted;
    // activeCamera_ points at it and frameBaseCamera_ at the camera it copied.
    // Null on any other frame.
    Camera jitterCamera_;
    const Camera* frameBaseCamera_ = nullptr;

    // Whether the in-flight viewport composites the host ImGui draw data.
    // Published from Viewport::drawImGui at the top of RenderViewport; the
    // scene-pass / tonemap ImGui blocks gate on it so off-screen viewports
    // (thumbnails) don't redraw the UI on top of their scene.
    bool frameDrawImGui_ = true;
    /// RenderPipeline::SetCaptureUiAside.
    bool captureUiAside_ = false;
    /// Viewport::edgedFaces and vertexDots of the viewport being rendered.
    bool frameEdgedFaces_ = false;
    bool frameVertexDots_ = false;
    bool frameAntialias_ = false; ///< Viewport::antialias
    std::vector<gfx::Viewport> lineRepeats_;

    RenderMode frameRenderMode_ = RenderMode::SD;
    // The profile the in-flight frame is running, latched beside the mode and
    // for the same reason. After P5 the profile — not the mode — is what says
    // whether the scene pass is MRT, what format it lands in, and what colour
    // space it shades in; RenderMode only picks *which* WC3 profile. A frame
    // that asked the mode instead would get the right answer for WC3 and the
    // wrong one for any profile selected by product.
    //
    // Null until the first RenderViewport latches it. Queries that can run
    // before any frame (PSO warm-up) fall back to the mode, which is what they
    // read before this existed.
    const core::IRenderProfile* frameProfile_ = nullptr;
    // The frame's debug view, latched beside the profile and handed to every
    // model through PassContext.
    core::DebugFrame frameDebug_;
    core::DebugTargetInfo frameDebugTarget_;
    // The WC3 debug pixel programs; created lazily on the first debug draw.
    std::unique_ptr<profiles::wc3::Wc3DebugPrograms> wc3DebugPrograms_;
    std::unique_ptr<mesh_overlay::MeshOverlayRenderer> meshOverlay_;

    // Shading models, long-lived so they can hold per-model caches and so
    // P8/P9/P10 have somewhere to register their ids. Held by base pointer to
    // keep the WC3 profile headers out of this one.
    shading::ShadingRegistry shadingModels_;
    std::unique_ptr<shading::IShadingModel> wc3SdShading_;
    std::unique_ptr<shading::IShadingModel> wc3HdShading_;
    // Product-neutral, so it is held by concrete type: CleanupGFX calls its
    // ReleaseGpu, which is not on the interface (nothing else owns GPU objects
    // outside the BLS caches).
    std::unique_ptr<shading::UnlitShading> unlitShading_;
#if WDX_ENABLE_M2
    // Concrete for the same reason: CleanupGFX calls its ReleaseGpu, which is
    // not on IShadingModel.
    std::unique_ptr<profiles::wow::M2CombinerShading> m2Shading_;
    std::unique_ptr<profiles::wow::WmoShading> wmoShading_;
#endif
#if WDX_ENABLE_M3
    // Concrete for the same reason again.
    std::unique_ptr<profiles::sc2_heroes::M3StandardShading> m3Shading_;
#endif
#if WDX_ENABLE_D3
    std::unique_ptr<profiles::diablo3::D3StandardShading> d3Shading_;
    // Not an IShadingModel: a particle is not a surface and never enters the
    // draw-item pipeline. It owns its shaders for the same reason d3Shading_
    // does and is driven straight from DrawParticleEmitter.
    std::unique_ptr<profiles::diablo3::D3ParticleShading> d3Particles_;
    // Render phase 15, and how this frame draws it: through the layer onto the
    // grid, nowhere while the grid is hidden (it is the one receiver), or in
    // place, which is every frame but a Diablo III one with effects shown.
    std::unique_ptr<profiles::diablo3::D3ProjectedLayer> d3Projected_;
    enum class D3Phase15 : u8 { Direct, Projected, Hidden };
    D3Phase15 frameD3Phase15_ = D3Phase15::Direct;
    profiles::diablo3::D3Projector frameD3Projector_;
    // Set while the layer's pass draws, so a particle takes its size and no
    // scene depth.
    bool inD3Layer_ = false;
    // The scene pass's attachments, for RenderTransparentScene to resume it
    // after drawing the layer.
    std::array<gfx::TextureHandle, 4> frameSceneColors_{};
    u32 frameSceneColorCount_ = 0;
    gfx::TextureHandle frameSceneDepth_ = gfx::TextureHandle::Invalid;
#endif
#if WDX_ENABLE_D2R
    // Concrete for m3Shading_'s reason: CleanupGFX calls its ReleaseGpu.
    std::unique_ptr<profiles::diablo2r::D2rStandardShading> d2rShading_;
    // The frame's Antialias pass: the game's SMAA.
    std::unique_ptr<profiles::diablo2r::D2rAntialiasing> d2rAntialiasing_;
#endif
#if WDX_ENABLE_OVERWATCH
    std::unique_ptr<profiles::overwatch::OwStandardShading> owShading_;
#endif
#if WDX_ENABLE_D4
    // Concrete for m3Shading_'s reason: CleanupGFX calls its ReleaseGpu.
    std::unique_ptr<profiles::diablo4::D4StandardShading> d4Shading_;
    // A particle's own program, driven from DrawParticleEmitter as d3Particles_ is.
    std::unique_ptr<profiles::diablo4::D4ParticleShading> d4Particles_;
    // The frame's Antialias pass, and what it has this frame drawn with.
    std::unique_ptr<profiles::diablo4::D4Antialiasing> d4Antialiasing_;
    profiles::diablo4::D4TemporalFrame frameD4Temporal_;
#endif

    // The two WC3 frames, declared. ValidateProfile runs once when they are
    // built, so a declaration that contradicts itself fails at init rather
    // than at whichever frame first reads a target nobody wrote.
    std::unique_ptr<core::IRenderProfile> wc3SdProfile_;
    std::unique_ptr<core::IRenderProfile> wc3HdProfile_;
#if WDX_ENABLE_M2
    // Selected by the scene's ProductId rather than by RenderMode — see
    // ActiveProfile. Null in a build without the format.
    std::unique_ptr<core::IRenderProfile> wowProfile_;
#endif
#if WDX_ENABLE_M3
    std::unique_ptr<core::IRenderProfile> sc2HeroesProfile_;
#endif
#if WDX_ENABLE_D3
    std::unique_ptr<core::IRenderProfile> d3Profile_;
#endif
#if WDX_ENABLE_D2R
    std::unique_ptr<core::IRenderProfile> d2rProfile_;
#endif
#if WDX_ENABLE_OVERWATCH
    std::unique_ptr<core::IRenderProfile> owProfile_;
#endif
#if WDX_ENABLE_D4
    std::unique_ptr<core::IRenderProfile> d4Profile_;
#endif

    // Interned MeshBuffer layouts. Holds no GPU objects, so it outlives
    // CleanupGFX and needs no teardown hook.
    core::VertexLayoutCache vertexLayouts_;

    // Cached at InitDevice time via Gfx()->PreferredDepthStencilFormat().
    // Renderer-wide source of truth for the depth-target format and
    // every PSO's dsvFormat — see RenderPipeline::DepthStencilFormat().
    gfx::Format depthStencilFormat_ = gfx::Format::D24_UNORM_S8_UINT;

    // ---- Line / debug pipelines ----
    gfx::ShaderHandle lineVS_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle linePS_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle linePSOHdr_ = gfx::PipelineHandle::Invalid;
    // Sc2Heroes binds a fourth scene attachment (the M3 albedo/spec sidecar)
    // that linePSOHdr_'s two extras do not cover. Built on first use, since no
    // other profile declares the slot — see LinePSO.
    gfx::PipelineHandle linePSOGbuf_ = gfx::PipelineHandle::Invalid;
    // Keyed by the RTV format (macOS Metal / WebGPU-Dawn surfaces only expose
    // BGRA8, and a pipeline that disagrees with its pass invalidates the whole
    // command buffer) and by whether alpha writes are off: a scene whose alpha
    // is the bloom mask (BloomRule::D3) must not have the grid and the markers
    // glow. linePSOHdr_ needs neither: the HDR scene target is a fixed format.
    SdLinePsoCache linePSOSd_;
    // Same two pipelines with the depth test off, for markers that have to be
    // visible through the model they annotate — see CurrentOverlayLinePSO.
    gfx::PipelineHandle overlayLinePSOHdr_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle overlayLinePSOGbuf_ = gfx::PipelineHandle::Invalid;
    SdLinePsoCache overlayLinePSOSd_;
    // The inverted-depth twin of the pair above (`CurrentBehindLinePSO`).
    gfx::PipelineHandle behindLinePSOHdr_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle behindLinePSOGbuf_ = gfx::PipelineHandle::Invalid;
    SdLinePsoCache behindLinePSOSd_;
    // The three again with TriangleList, for `SceneOverlay::AddStroke`: a line
    // with a width, which the hardware line cannot have
    // (EDIT_MODE_READABILITY_DESIGN.md §7). Same shaders, same depth states.
    gfx::PipelineHandle strokePSOHdr_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle strokePSOGbuf_ = gfx::PipelineHandle::Invalid;
    SdLinePsoCache strokePSOSd_;
    gfx::PipelineHandle overlayStrokePSOHdr_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle overlayStrokePSOGbuf_ = gfx::PipelineHandle::Invalid;
    SdLinePsoCache overlayStrokePSOSd_;
    gfx::PipelineHandle behindStrokePSOHdr_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle behindStrokePSOGbuf_ = gfx::PipelineHandle::Invalid;
    SdLinePsoCache behindStrokePSOSd_;
    // One tonemap PSO per destination RTV format. Kept per format rather than
    // rebuilt on change because a host that renders thumbnails alternates
    // formats WITHIN a frame — an offscreen cell then the sRGB swap chain —
    // and destroying the PSO the previous viewport is still using is a
    // use-after-free the driver crashes on. Formats seen per run: two.
    std::vector<std::pair<gfx::Format, gfx::PipelineHandle>> tonemapPSOs_;
    // What stands in for the tonemap under a debug channel view: a straight
    // copy, so the channel reaches the screen as computed. Per format for the
    // tonemap's reason.
    gfx::ShaderHandle debugCopyVs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle debugCopyPs_ = gfx::ShaderHandle::Invalid;
    std::vector<std::pair<gfx::Format, gfx::PipelineHandle>> debugCopyPSOs_;
    gfx::BufferHandle cbPerFrame_ = gfx::BufferHandle::Invalid;

    // ---- Particle / splat VBs ----
    gfx::BufferHandle particleServiceVB_ = gfx::BufferHandle::Invalid;
    i32 particleServiceVBSize_ = 0;
    // The StarCraft II emitters' quads, in the M3 material's own vertex
    // (sc2::M3WorldVertex), grown the same way.
    gfx::BufferHandle particleSc2VB_ = gfx::BufferHandle::Invalid;
    i32 particleSc2VBSize_ = 0;
    // This frame's refraction emitters. Built where every other particle's
    // geometry is built — inside the transparent scene — but drawn later, by
    // the Refraction pass, into a buffer of its own. Cleared at the top of
    // every viewport so a frame that skips the transparent scene cannot draw
    // the previous frame's distortion.
    particle::MultiTexGeometry refractionGeo_;
    // This frame's multi-texture emitters. Same three-UV stream as refraction,
    // but drawn where every other particle is — the emitter is ordinary colour,
    // it just takes three layers to make it. Cleared alongside the above.
    particle::MultiTexGeometry multiTexGeo_;
    // This frame's Diablo III texcoords, index-parallel with the ORDINARY
    // particle stream rather than a stream of its own — a D3 quad is an ordinary
    // billboard everywhere but its four texture coordinates. Interleaved into
    // the D3 program's own vertex by D3ParticleShading::BeginFrame.
    particle::D3VertexStream d3UvGeo_;
    std::unique_ptr<particle::MultiTexParticleService> multiTexParticles_;
    std::unique_ptr<ribbon::WowRibbonService> wowRibbons_;
    // WoW's depth copy, and this frame's copy: Invalid when the profile took
    // none, which is what makes everything that reads it hard-edged.
    std::unique_ptr<DepthCopyService> depthCopy_;
    gfx::TextureHandle frameDepthCopy_ = gfx::TextureHandle::Invalid;
    // WoW's and Warcraft III's ambient occlusion.
    std::unique_ptr<assao::AssaoService> assao_;
    // The same copy without the grid's ground, which the soft fades read.
    gfx::TextureHandle frameSoftDepth_ = gfx::TextureHandle::Invalid;
    // The `.m3` local lights ran inside the scene pass's break this frame, so
    // the DeferredLights slot has nothing left to add.
    bool frameM3LightsInScene_ = false;
    // And a frame's AO that landed there, before its transparents.
    bool frameAoInScene_ = false;
    // Warcraft III HD's fog comes in that break: the opaques draw without it.
    std::unique_ptr<profiles::wc3::Wc3FogService> wc3Fog_;
    // The frame's Antialias pass, made when it is first asked for.
    std::unique_ptr<post_process::CmaaService> cmaa_;
    bool frameFogLater_ = false;
    // A frame without that copy makes one for the corn soft fade, mid-scene.
    gfx::TextureHandle frameCornDepth_ = gfx::TextureHandle::Invalid;
    // Warcraft III's lighting as this frame's HD pass bound it, for corn's
    // `Lit` renderers; invalid until that pass ran.
    corn_effects::CornLighting cornLighting_;
    // Whether this frame's prepass laid the depth, and its normals for the decals
    // and the light buffer; Invalid without them.
    bool framePrepass_ = false;
    gfx::TextureHandle frameNormals_ = gfx::TextureHandle::Invalid;
#if WDX_ENABLE_M2
    // WoW's light buffer, and this frame's: Invalid until it holds a light.
    std::unique_ptr<profiles::wow::WowLightBufferService> wowLightBuffer_;
    // WoW's shadow map: the frame's cascades and their depth array.
    std::unique_ptr<profiles::wow::WowShadowService> wowShadow_;
    std::unique_ptr<profiles::wow::WowShadowMaskService> wowShadowMask_;
    std::unique_ptr<profiles::wow::WowSunQueryService> wowSunQuery_;
#endif
    gfx::TextureHandle frameLightBuffer_ = gfx::TextureHandle::Invalid;
    // This frame's shadow mask: Invalid until the mask pass writes it.
    gfx::TextureHandle frameShadowMask_ = gfx::TextureHandle::Invalid;
#if WDX_ENABLE_M3
    // StarCraft II's screen mask and key cascade (D7), and this frame's halves.
    std::unique_ptr<profiles::sc2_heroes::Sc2ScreenMaskService> sc2ScreenMask_;
    std::unique_ptr<renderer::sc2::Sc2SsaoService> sc2Ssao_;
    std::unique_ptr<renderer::sc2::Sc2DofService> sc2Dof_;
    // Made when it is first asked for.
    std::unique_ptr<renderer::sc2::Sc2FxaaService> sc2Fxaa_;
    std::unique_ptr<profiles::sc2_heroes::Sc2Ground> sc2Ground_;
    profiles::sc2_heroes::Sc2ShadowFrame frameSc2Shadow_;
    f32 frameSc2ShadowRadius_ = 0.0f;
    f32 frameSc2ShadowBias_ = 0.0f;
    // The particles and ribbons that cast, built facing the light: a stream a
    // shadow map, so more ring slots than a frame's own streams.
    gfx::BufferHandle sc2CasterVB_ = gfx::BufferHandle::Invalid;
    i32 sc2CasterVBSize_ = 0;
    bool frameSc2Prepass_ = false;
    bool frameSc2ShadowOn_ = false;
    bool frameSc2TransparentShadow_ = false;
    bool frameSc2Ao_ = false;
    // The REF_ mirrors' targets, one per mirror a frame renders, kept.
    std::vector<RenderTargetId> sc2MirrorTargets_;
#endif
#if WDX_ENABLE_D2R
    // Diablo II Resurrected's key-light map, as this frame drew it.
    KeyShadowFrame frameD2rShadow_;
    bool frameD2rShadowOn_ = false;
#endif
#if WDX_ENABLE_OVERWATCH
    KeyShadowFrame frameOwShadow_;
    bool frameOwShadowOn_ = false;
#endif
#if WDX_ENABLE_D4
    profiles::diablo4::D4KeyShadow frameD4Shadow_;
    bool frameD4ShadowOn_ = false;
#endif
    // A REF_ mirror's view is being rendered (RenderSc2Mirrors): its own frame,
    // which renders no mirrors, no post and nothing of the host's.
    bool mirrorPass_ = false;
    // This frame's WoW AO: Invalid until the ASSAO pass writes it.
    gfx::TextureHandle frameWowAo_ = gfx::TextureHandle::Invalid;
    // This frame's cascade rows (12.1's cb9), once its shadow map exists, and a
    // cleared 1x1 array bound in the cascades' slot while it does not.
    std::array<Vector4f, 50> frameShadowRows_{};
    bool frameShadows_ = false;
    gfx::TextureHandle wowShadowFallback_ = gfx::TextureHandle::Invalid;
    bool wowShadowFallbackCleared_ = false;
    Matrix44f refractionView_ = Matrix44f::identity();
    Matrix44f refractionProjection_ = Matrix44f::identity();
    // Set for a frame whose scene was redirected into the refraction service's
    // own texture because the real destination — a swap-chain back buffer —
    // cannot be sampled. Holds that destination, which the Refraction pass then
    // writes; Invalid means the scene went where it always goes.
    gfx::TextureHandle refractionMirrorDst_ = gfx::TextureHandle::Invalid;
    gfx::Format refractionMirrorFmt_ = gfx::Format::Unknown;
    // The same redirect for Diablo III's distortion resolve, which has the same
    // problem: it samples the finished scene and a back buffer cannot be
    // sampled. Never both — one scene, one profile, one owner.
    gfx::TextureHandle distortionMirrorDst_ = gfx::TextureHandle::Invalid;
    gfx::Format distortionMirrorFmt_ = gfx::Format::Unknown;
    // This frame's transparent-scene draw lists, kept past the function that
    // builds them: the Distortion pass runs after the scene render pass closes
    // and re-submits `lists.distortion` into another target, so the `views`
    // these DrawItems point at have to outlive RenderTransparentScene.
    render_detail::CollectedDrawLists transparentLists_;
    // This frame's Diablo III distortion emitters, held back from the
    // transparent queue. Their vertices are already in the shared particle VB,
    // so only the draw list has to survive to the Distortion pass.
    std::vector<particle::EmitterDrawList> distortionParticles_;
#if WDX_ENABLE_D4
    // This frame's Diablo IV decals over the lit scene, whose records
    // RenderD4GameGBuffer wrote.
    std::vector<particle::EmitterDrawList> d4SceneDecals_;
#endif
    // The frame inputs those draws were prepared with — the same `partFrame`
    // the transparent queue used, since the geometry is the same geometry.
    bls::FrameInputs distortionParticleFrame_{};
    // This frame's StarCraft II DIS_ strips, held back likewise, and their frame.
    std::vector<RibbonDrawUnit> distortionRibbons_;
    bls::FrameInputs distortionRibbonFrame_{};
    // The corn slices with a distortion renderer, in the order the transparent
    // queue drew them, which their other renderers draw into.
    std::vector<u32> distortionCorn_;
    // The scene pass's attachments as the transparent scene opens, for a pass
    // that leaves it and resumes it (StarCraft II's screen-space particles).
    struct ScenePassTargets {
        gfx::TextureHandle colors[4] = {gfx::TextureHandle::Invalid, gfx::TextureHandle::Invalid,
                                        gfx::TextureHandle::Invalid, gfx::TextureHandle::Invalid};
        u32 colorCount = 0;
        gfx::TextureHandle depth = gfx::TextureHandle::Invalid;
        u32 width = 0;
        u32 height = 0;
    };
    ScenePassTargets frameScenePass_;
    gfx::BufferHandle splatServiceVB_ = gfx::BufferHandle::Invalid;
    i32 splatServiceVBSize_ = 0;

    // ---- BLS pipeline ----
    std::unique_ptr<bls::BlsShaderCache> blsShaderCache_;
    std::unique_ptr<bls::BlsProgramCatalog> blsPrograms_;
    std::unique_ptr<bls::BlsPsoBuilder> blsPsoBuilder_;
    // Pre-warm trace: records PsoRequest keys built this run, replays
    // them on the next run before the first draw. Sits behind the
    // builder; ctor of the trace loads any saved keys from disk, the
    // renderer calls Replay() once all BLS programs are loaded, and
    // the builder forwards every cache miss into Record(). See
    // RenderPipeline::InitBlsShaders.
    std::unique_ptr<bls::BlsPsoTrace> blsPsoTrace_;
    const bls::BlsProgram* blsSdProgram_ = nullptr;
    const bls::BlsProgram* blsSdOnHdProgram_ = nullptr;
    const bls::BlsProgram* blsHdProgram_ = nullptr;
    const bls::BlsProgram* blsCrystalProgram_ = nullptr;
    const bls::BlsProgram* blsCornFxProgram_ = nullptr;

    gfx::BufferHandle blsSdVsCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle blsSdPsCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle blsHdVsCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle blsHdPsCb_ = gfx::BufferHandle::Invalid;
    // 3.0.0 HD pass banks: VS b1 (blight rect) and PS b1 (cascades + cluster
    // grid), written once per pass.
    gfx::BufferHandle blsHdVsBlightCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle blsHdClusteredCb_ = gfx::BufferHandle::Invalid;
    // The clustered light set, PS t16 / t17 / t18. Grown on demand; the
    // capacities are element counts.
    gfx::BufferHandle blsHdLightsSb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle blsHdLightIndicesSb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle blsHdClustersSb_ = gfx::BufferHandle::Invalid;
    u32 blsHdLightsCapacity_ = 0;
    u32 blsHdLightIndicesCapacity_ = 0;
    u32 blsHdClustersCapacity_ = 0;

    // ---- Shadow ----
    // One caster PSO set per RenderPipeline::ShadowCull.
    std::array<RenderPipeline::ShadowPsos,
               static_cast<usize>(RenderPipeline::ShadowCull::Count)>
        shadowPsos_{};
    bool shadowPsosBuilt_ = false; ///< by the first Shadow(), not at init
    // Scene clock (ms) at the last point-shadow allocation, -1 before the first.
    i32 pointShadowClockMs_ = -1;
    gfx::BufferHandle shadowVsCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle shadowPsCb_ = gfx::BufferHandle::Invalid;

    // ---- IBL probe state (mip counts + load state; mode lives in settings_) ----
    // Full-chain mip COUNT of each probe, log2(max(w,h)) + 1 — what the engine
    // uploads to PS cb2[25] (CGxTex+0x48), not the last mip index.
    f32 iblProbeMipCount_ = 0.0f;
    f32 iblDayMipCount_ = 0.0f;
    f32 iblNightMipCount_ = 0.0f;
    bool iblDayNightLoaded_ = false;
    // The single probe came out of the content, not CreateDebugFacesEnvProbe.
    bool iblProbeFromContent_ = false;
    // The host is still fetching the probes (SetIblProbesPending): a miss
    // leaves the probe unbound rather than making the debug cube.
    bool iblProbesPending_ = false;
    // ApplyIblMode has run: this session wants the probes.
    bool iblApplied_ = false;
    // And with the dungeon's tileset shown, whose day and night probe is its own.
    bool iblOfDungeon_ = false;

    // ---- Tonemap GPU resources (exposure lives in settings_) ----
    bls::BlsShader* blsSpriteVs_ = nullptr;
    bls::BlsShader* blsTonemapPs_ = nullptr;
    bls::BlsShader* blsDistortionPs_ = nullptr;
    gfx::BufferHandle tonemapVB_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle tonemapPsCb_ = gfx::BufferHandle::Invalid;
    // A profile's own tonemap program (sc2_tonemap.slang, d2r_tonemap.slang,
    // d4_tonemap.slang, ow_tonemap.slang, wc3_present.slang), by its rule and
    // built on first use. Each stays: tabs and thumbnails of two games can
    // take turns within one frame.
    struct ProfileTonemap {
        gfx::ShaderHandle vs = gfx::ShaderHandle::Invalid;
        gfx::ShaderHandle ps = gfx::ShaderHandle::Invalid;
        bool fromCache = false; ///< The shaders are the shader cache's.
        std::vector<std::pair<gfx::Format, gfx::PipelineHandle>> psos;
    };
    std::array<ProfileTonemap, static_cast<usize>(core::TonemapRule::Linear) + 1> profileTonemaps_;
    gfx::BufferHandle profileTonemapCb_ = gfx::BufferHandle::Invalid;
    // Diablo IV's display table (core/d4_display.h), one layer per blue step.
    gfx::TextureHandle d4Clut_ = gfx::TextureHandle::Invalid;
    /// The weather's grading it was made for; null for the identity.
    std::shared_ptr<const profiles::diablo4::D4Grading> d4ClutOf_;
    // StarCraft II's colour maps (core/sc2_display.h), the lately used first:
    // two tabs and a thumbnail can each have a light of their own.
    struct Sc2GradeMap {
        std::unique_ptr<core::Sc2GradeTable> table;
        gfx::TextureHandle texture = gfx::TextureHandle::Invalid;
    };
    std::vector<Sc2GradeMap> sc2Grades_;
    Sc2GradeMap& Sc2GradeFor(const core::Sc2Grade& grade);
    gfx::SamplerHandle tonemapSampler_ = gfx::SamplerHandle::Invalid;

    // ---- Optional frame capture (PNG / GIF export) ----
    // Self-contained; off and zero-cost unless enabled. See frame_capture.h.
    FrameCapture capture_;
};

} // namespace whiteout::flakes::renderer

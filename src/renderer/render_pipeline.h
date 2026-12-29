#pragma once

// ============================================================================
// RenderPipeline — GPU device + render-target + frame-loop subsystem extracted
// from RenderService.
//
// RenderService owns scene-side state (actors, particles, splats, settings,
// asset managers) and forwards GPU work to RenderPipeline. Tools use
// service.Pipeline().X(...) for the device lifecycle, render targets,
// per-frame submission, and stats. Other in-tree subsystems read pipeline
// state through public accessors (Gfx, Width, Height, CbPerFrame,
// PrimaryTarget, ComputeSelectedLod, Shadow, CurrentLinePSO,
// SceneTargetFormat). The only remaining friends — GeosetPassBls /
// GeosetPassHd, defined inside render_pipeline.cpp — reach BLS-specific
// internals (programs, CBs, PSO builder, IBL probe state) that don't merit
// individual public getters.
// ============================================================================

#include "gfx/gfx.h"
#include "render_target.h"
#include "types.h"
#include "viewport.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer {

class RenderService;
class GeosetPassBls;
class GeosetPassHd;
class Camera;
enum class GeosetBucket : u8;

namespace shading {
class IShadingModel;
}
namespace bls {
class BlsShaderCache;
}
namespace profiles::diablo4 {
class D4PoseHistory;
struct D4LightRig;
}
namespace profiles::wc3 {
class Wc3DebugPrograms;
}
namespace mesh_overlay {
class MeshOverlayRenderer;
struct OverlayTarget;
}
namespace core {
struct DisplayCurve;
class IRenderProfile;
class VertexLayoutCache;
enum class ShadingModelId : u8;
}

namespace particle {
struct EmitterDrawList;
}
namespace render_detail {
struct DrawItem;
struct CollectedDrawLists;
}
namespace bls {
struct FogParams;
struct FrameInputs;
}
namespace model {
struct Actor;
}
struct SdLinePsoCache;

// One ribbon emitter's strip, surfaced for the unified transparent queue. Holds
// the owning actor (for its per-actor ribbon VB + textures) and the resolved
// material bits so DrawRibbonStrip can run it interleaved with other producers.
struct RibbonDrawUnit {
    model::Actor* actor = nullptr;
    i32 filterMode = 0;
    i32 matFlags = 0;
    i32 textureId = -1;
    /// World of Warcraft: `gpuribbon`'s inputs, and `uv · scale − offset`.
    effects::WowRibbonMaterial wow;
    Vector2f uvScale[3] = {{1, 1}, {1, 1}, {1, 1}};
    Vector2f uvOffset[3] = {{0, 0}, {0, 0}, {0, 0}};
    i32 count = 0;
    i32 offset = 0;
    Vector3f origin = {0, 0, 0};
    i32 priorityPlane = 0;
    i32 emitterId = 0;
    /// SC2: surface index into the actor's M3SurfaceTable; >= 0 routes the draw
    /// through the M3 material (DrawRibbon) instead of the BLS SD path.
    i32 m3Surface = -1;
    /// The offsets index the actor's SC2 strip buffer (`render.ribbonSc2VB`).
    bool sc2Stream = false;
};

// One `.m3` projector's splat on the ground, for the same queue: its triangles
// in the actor's `render.splatSc2VB`, drawn with one of its surface rows.
struct SplatDrawUnit {
    model::Actor* actor = nullptr;
    i32 m3Surface = -1;
    i32 offset = 0;
    i32 count = 0;
    Vector3f origin = {0, 0, 0};
    i32 priorityPlane = 0;
    i32 projector = 0;
    /// A splat laid on a model rather than the ground: the geoset that
    /// accepts it (MAT_ AcceptSplats), renderer space to the box's unit cube,
    /// the splat's alpha and its depth fade (Sc2SplatFadeScale). Null for the
    /// ground's cut.
    model::Actor* receiver = nullptr;
    i32 receiverGeoset = -1;
    Matrix44f toBox = Matrix44f::identity();
    f32 alpha = 1.0f;
    f32 fadeScale = 0.0f;
};

class RenderPipeline {
public:
    explicit RenderPipeline(RenderService& rs);
    ~RenderPipeline();

    // ---- Device lifecycle ----
    /// False leaves nothing behind, so a host may try another backend.
    /// @p software: the platform's software renderer (gfx::CreateDevice).
    bool InitDevice(gfx::GfxApi api = gfx::GfxApi::D3D12, bool software = false);
    bool IsDeviceReady() const;
    void Shutdown(); // was RenderService::ShutdownDevice
    // Loads the shader programs whose bundles the content provider lacked,
    // now that it holds them; a web host hands HD's, crystal's and the
    // effects' over after boot. True once every program needed for both
    // modes is loaded.
    bool LoadMissingShaders();

    // ---- Render targets ----
    RenderTargetId CreateSwapChainTarget(void* nativeWindowHandle, i32 width, i32 height);
    // Headless sibling of CreateSwapChainTarget: a render target with no
    // swap-chain. RenderViewport draws into it like any other target; Present
    // no-ops on it. The composited image lands in RenderTarget::color (in
    // `colorFormat`); read it back via the frame-capture ring
    // (EnableFrameCapture + RenderViewport + DownloadCaptureSlot), which
    // works on headless targets because its swap-chain mirror blit no-ops.
    RenderTargetId CreateOffscreenTarget(i32 width, i32 height,
                                         gfx::Format colorFormat = kSdSceneFormat);
    void DestroyTarget(RenderTargetId id);
    void SetPrimaryTarget(RenderTargetId id);
    void ResizePrimaryTarget(i32 width, i32 height);

    // ---- Frame loop ----
    // RenderViewport is the real entry point: it renders the scene seen
    // through vp.camera into vp.target. RenderFrame is the legacy shim — it
    // renders the scene's single camera into targetId and is what current
    // single-viewport hosts call. Multi-viewport hosts build a Viewport per
    // surface and call RenderViewport for each, then Present the windowed ones.
    void RenderViewport(const Viewport& vp);
    void RenderFrame(RenderTargetId targetId);
    void Present(RenderTargetId targetId);
    /// gfx::IGFXDevice::IsShown of a windowed target; true for any other.
    bool IsShown(RenderTargetId targetId) const;

    // ---- Optional frame capture (for PNG / GIF export) ----
    // Off by default and zero-cost on the normal render path. When enabled,
    // each frame's final composited image is redirected to an off-screen
    // target, mirrored to the back buffer for display, and copied into a
    // ring of CPU-readable buffers by a compute shader. Enabling allocates a
    // capture target + the readback ring sized to the primary surface;
    // disabling frees them. Keep it off except while actually exporting.
    void EnableFrameCapture(bool enable);
    // While capturing into a window: the host's ImGui goes over the mirrored
    // picture on the swap chain and stays out of the captured one, so an
    // export can show how far it is. Off, the capture holds both.
    void SetCaptureUiAside(bool aside);
    bool IsFrameCaptureEnabled() const;
    // Capture-ring depth — the exporter submits this many frames, calls
    // Gfx()->WaitIdle() once, then drains every slot.
    i32 FrameCaptureRingSize() const;
    // Ring slot the most recent RenderFrame wrote its capture into, or -1 if
    // capture is off or that frame produced no capture.
    i32 LastCapturedSlot() const;
    // Copy a capture ring slot out as tightly-packed RGBA8 (row pitch =
    // width*4). The slot's GPU work must have completed first — call
    // Gfx()->WaitIdle() before draining a batch. Returns false on an
    // out-of-range slot or when capture is disabled.
    bool DownloadCaptureSlot(i32 slot, std::vector<u8>& outRgba, i32& width, i32& height);

    // Direct render-target readback as tightly-packed RGBA8 — a portable
    // alternative to the frame-capture ring for off-screen / headless targets.
    // Synchronous (submits + WaitIdle internally). Backed by
    // IGFXDevice::ReadbackTexture; returns false on backends that don't
    // implement it (use the capture ring there). Reads the target's composited
    // color.
    bool ReadbackTarget(RenderTargetId id, std::vector<u8>& outRgba, i32& width, i32& height);

    // The target's composited color texture (the same image RenderViewport
    // produced). Hosts displaying an offscreen target in ImGui pass this as an
    // ImTextureID: ImGui::Image((ImTextureID)(u64)GetTargetColorTexture(id), …).
    // Returns Invalid for an unknown id. The gfx layer auto-transitions a
    // render-target texture to a sampleable state when it's bound as a shader
    // resource, so no explicit barrier is needed before the ImGui pass samples
    // it. Valid only until the target is resized/destroyed.
    gfx::TextureHandle GetTargetColorTexture(RenderTargetId id) const;

    // ---- Stats ----
    void GetFrameStats(i32& geosets, i32& textures, i32& nodes, i32& particles,
                       i32& segments) const;

    // ---- Promoted from RenderService private — used by friend subsystems ----
    gfx::IGFXDevice* Gfx();
    const gfx::IGFXDevice* Gfx() const;
    gfx::PipelineHandle CurrentLinePSO() const;
    /// @brief `CurrentLinePSO` with the depth test off.
    ///
    /// For markers that annotate geometry rather than sit in the scene with it:
    /// a `.phys` collider lives *inside* the silhouette it belongs to, so a
    /// depth-tested wireframe of one is drawn correctly and then hidden by the
    /// character wrapped around it — which looks exactly like drawing nothing.
    gfx::PipelineHandle CurrentOverlayLinePSO() const;
    /// @brief `CurrentLinePSO` with the depth test INVERTED and no depth write.
    ///
    /// Passes only where the scene already stands in front, so a host can hand
    /// the same lines twice — once here at a dimmer colour — and get the half
    /// hidden by the model instead of nothing. It cannot double-draw what
    /// `CurrentLinePSO` drew: `Greater` is false at the depth that pass wrote.
    gfx::PipelineHandle CurrentBehindLinePSO() const;
    /// @brief The three above with `TriangleList`: what draws a
    ///        `SceneOverlay` stroke, under the matching depth test.
    gfx::PipelineHandle CurrentStrokePSO() const;
    gfx::PipelineHandle CurrentOverlayStrokePSO() const;
    gfx::PipelineHandle CurrentBehindStrokePSO() const;
    gfx::Format SceneTargetFormat() const;
    /// @brief Whether this frame's scene lands in the HDR target with the
    ///        tonemap after it: what a display colour drawn into the scene has
    ///        to be mapped for (core/tonemap_math.h).
    bool SceneIsTonemapped() const;
    /// @brief The curve this frame's tonemap applies, for a display colour
    ///        that has to come out of it as itself (core/tonemap_math.h).
    core::DisplayCurve FrameDisplayCurve();
    /// @brief This frame's copy of the scene's depth for the soft fades, or
    ///        Invalid before it is made or when nothing asked for one.
    gfx::TextureHandle FrameSoftDepth() const;
    /// @brief This frame's StarCraft II key-light cascade, for a surface that
    ///        samples it itself rather than through the screen mask: its depth
    ///        map (Invalid when none was drawn), world space to its clip space
    ///        (row vectors, depth 0..1), and its orthographic half extent.
    struct KeyShadowCascade {
        gfx::TextureHandle map = gfx::TextureHandle::Invalid;
        Matrix44f worldToShadow = Matrix44f::identity();
        f32 halfExtent = 0.0f;
        // StarCraft II's soft kernel, as a radius in the map's UV, and its bias
        // in the map's depth.
        f32 radius = 0.0f;
        f32 bias = 0.0f;
    };
    KeyShadowCascade FrameKeyShadow() const;
    /// @brief The `.bls` bundle cache, or null while there is no device.
    bls::BlsShaderCache* ShaderCache();

    /// @brief The colour format a target must have to be the destination of
    ///        the frame this pipeline would render into it next.
    ///
    /// A frame whose scene lands in the HDR target composites through the
    /// tonemap, and the tonemap writes LINEAR — the linear->sRGB encode is the
    /// RTV's job, so that destination has to be an _SRGB view. A gamma frame
    /// writes display bytes straight out and must not be encoded a second
    /// time. Which of the two a scene is, is a property of its profile and not
    /// of the render mode: World of Warcraft composites in gamma whatever the
    /// mode, StarCraft II and Reforged HD always tonemap, and the Warcraft III
    /// SD and Diablo III frames follow SceneHdrInSd. Read off LoadTimeProfile,
    /// so it answers for the frame about to be built rather than the last one
    /// latched.
    gfx::Format CompositeColorFormat();

    /// @brief Whether the IBL probes are loaded from content — not the debug
    ///        procedural stand-in SetEnvProbe registers when the read fails.
    ///
    /// Asked before marking the mode dirty: applying it is a destroy and
    /// reload of both cube maps, so anything that re-realises the lighting
    /// (every Warcraft III model load, which with a grid of thumbnails is once
    /// per cell) must skip it once they are actually in hand.
    bool HasIblProbes() const;

    /// @brief The host is still fetching the probes. While set, a probe the
    ///        provider cannot read is left unbound (the shaders' no-probe case)
    ///        instead of becoming the debug cube; clearing it applies the mode
    ///        again if it ran without them.
    void SetIblProbesPending(bool pending);

    // Depth-stencil format picked at InitDevice time. AMD's Vulkan
    // driver doesn't expose D24_UNORM_S8_UINT, so the gfx layer
    // queries each device for the best supported format
    // (D24_UNORM_S8_UINT preferred → D32_FLOAT_S8_UINT fallback) and
    // we cache the answer here. Every CreateDepthTarget call and
    // every PSO `dsvFormat` field in the renderer should plumb this
    // value through; hard-coding D24_UNORM_S8_UINT will crash on AMD
    // d3d12 and fail validation on AMD Vulkan.
    gfx::Format DepthStencilFormat() const;

    // The frame this scene runs: pass order, conditions, target set, colour
    // space, world scale. Selected by the scene's ProductId, falling back to
    // RenderMode's choice between the two WC3 profiles. Built alongside the
    // shading models and validated once.
    //
    // Public because the profile is the answer to "what does this product's
    // frame look like", and ModelLoader has to ask it for WorldScale at spawn.
    // Keeping it private would mean a one-off forwarder per question.
    core::IRenderProfile& ActiveProfile();
    /// Everything of a target but its colour, at the scene's size.
    void CreateSceneTextures(RenderTarget& target, i32 width, i32 height);
    void DestroySceneTextures(RenderTarget& target);
    /// The scene's textures at @p percent of the output's size, made anew when
    /// they are at another.
    void FitScene(RenderTarget& target, i32 percent);
    /// The fog this draw applies: the host's, but none for the opaques of a
    /// frame that fogs them in one pass afterwards.
    bls::FogParams DrawFog() const;

    // The same frame, selected for work that runs BETWEEN frames — asset loads.
    //
    // ActiveProfile answers off the frame's latched render mode, which is what
    // keeps every decision inside one frame consistent. A load is not inside a
    // frame: the host sets the render mode for the model it is about to spawn
    // and only the next frame latches it, so during the load the latch still
    // holds the previous model's mode. Anything a load decides and caches (a
    // texture's colour space) must read the live mode instead, or an HD model
    // loaded after an SD one bakes SD's answer.
    core::IRenderProfile& LoadTimeProfile();

    // Interned MeshBuffer vertex layouts. One per pipeline because a layout
    // id has to mean the same thing in a shading model's PSO key as it did
    // at upload; per-model caches would collide on id 1.
    core::VertexLayoutCache& VertexLayouts();

    // Extra colour attachments the in-flight frame's scene pass binds, written
    // into @p out. Returns 0 for a single-attachment frame, 2 for an MRT one
    // (slot 1 = linear depth, slot 2 = view normal), 3 when the frame profile
    // additionally declares TargetSlot::GBufferDiffuse (the M3 sidecar).
    //
    // Every PSO submitted into the scene pass has to declare the same
    // attachment count or Vulkan and WebGPU reject the bind — including
    // shaders that write SV_Target0 alone, which is most of them. Ask this
    // rather than the render mode: the two agree for WC3 and stop agreeing for
    // a profile selected by product.
    u32 SceneExtraRtvFormats(gfx::Format out[3]) const;

    // There is deliberately no FrameRenderMode() accessor. It existed so
    // per-frame code could branch on HD vs SD, and every one of those branches
    // was really asking about the frame's shape — scene format, colour space,
    // attachment count, world scale. All of those live on IRenderProfile now,
    // and a profile selected by the scene's ProductId makes the mode's answer
    // wrong. `Impl::frameRenderMode_` survives as the host's input to
    // ActiveProfile / ActiveShadingModel and nothing else.

    // ---- Surface size + per-frame CB exposed for non-friend consumers
    //      (DebugRenderer, BLS pass templates, etc.) ----
    i32 Width() const;
    /// Where a hardware line is drawn to be a window's pixel wide: again, a
    /// scene's pixel apart, and last under the pass's own viewport. Empty when
    /// the two pixels are one.
    std::span<const gfx::Viewport> LineRepeats() const;
    i32 Height() const;
    // The camera the in-flight frame is rendering from. Valid only while a
    // RenderFrame/RenderViewport call is on the stack; outside a frame it
    // falls back to the scene's camera. Passes and DebugRenderer read this
    // instead of Scene().Camera() so each viewport renders from its own
    // camera (Phase 3) without every call site knowing about viewports.
    const Camera& FrameCamera() const;
    gfx::BufferHandle CbPerFrame() const;
    RenderTarget* PrimaryTarget();
    i32 ComputeSelectedLod() const;
    // The WC3 debug pixel programs, created on first ask (debug views only).
    profiles::wc3::Wc3DebugPrograms& Wc3DebugPrograms();
    // The wireframe views' edges, vertices and flat faces. Shading models emit
    // into it from their draws; it allocates nothing until one does.
    mesh_overlay::MeshOverlayRenderer& MeshOverlay();

    // ---- Shadow PSO/CB handles read by shadow::ShadowPass.
    //      Bundled rather than friended so the pass class doesn't need
    //      access to the rest of RenderPipeline::Impl. ----
    // Which faces a caster culls, which Warcraft III decides per layer
    // (CGxDevice::GetPipelineFromCurrentState, 3.0.0): with the shadow pass's
    // master enable 22 off, the cull is the lit pass's back-face cull unless
    // the layer's BackFacesForShadows bit clears enable 5, which flips it to a
    // front-face cull; TwoSided turns culling off in both passes. Back is 0 so
    // an ordinary caster's trace psoKey is the one it always recorded.
    enum class ShadowCull : u8 { Back = 0, Front = 1, None = 2, Count = 3 };
    struct ShadowPsos {
        gfx::PipelineHandle skinned = gfx::PipelineHandle::Invalid;
        gfx::PipelineHandle rigid = gfx::PipelineHandle::Invalid;
        // The same two, on the HD depth-prepass permutation that runs the
        // material's alpha test. A cut-out layer has to punch its real
        // silhouette into the cascade or the shadow is the bounding quad —
        // see ps/ps_depth_prepass.slang, which exists for exactly this.
        gfx::PipelineHandle skinnedAlphaTest = gfx::PipelineHandle::Invalid;
        gfx::PipelineHandle rigidAlphaTest = gfx::PipelineHandle::Invalid;
    };
    struct ShadowResources {
        // Indexed by ShadowCull.
        std::array<ShadowPsos, static_cast<usize>(ShadowCull::Count)> psos;
        gfx::BufferHandle vsCb;
        gfx::BufferHandle psCb;
    };
    ShadowResources Shadow() const;

    // ---- Scene-target formats (HD vs SD pipeline). Public so DebugRenderer
    //      and other consumers can build PSOs that match either path. ----
    static constexpr gfx::Format kHdrSceneFormat = gfx::Format::R11G11B10_FLOAT;
    // SD (classic WC3) renders gamma-space straight to an LDR target: textures
    // sample raw, geoset/light colours are gamma, and the result is written
    // WITHOUT a linear→sRGB encode (a plain UNORM RTV). Matches WC3's gamma
    // pipeline. (Was _SRGB, which linearised on write and desaturated tints.)
    static constexpr gfx::Format kSdSceneFormat = gfx::Format::R8G8B8A8_UNORM;
    // G-buffer slot-1 / slot-2 formats for the HD opaque MRT pass.
    // Match the engine's `s_worldFBHD` layout: linear view-space depth in
    // a full-precision float and an 8-bit packed world-space normal.
    static constexpr gfx::Format kLinearDepthFormat = gfx::Format::R32_FLOAT;
    static constexpr gfx::Format kNormalBufferFormat = gfx::Format::R8G8B8A8_UNORM;
    static constexpr gfx::Format kLightBufferFormat = gfx::Format::R16G16B16A16_FLOAT;
    static constexpr gfx::Format kShadowMaskFormat = gfx::Format::R8G8B8A8_UNORM;
    static constexpr gfx::Format kWowAoFormat = gfx::Format::R16_UNORM;
    // The M3 G-buffer sidecar's fourth attachment: the albedo and the coloured
    // specular map, packed 24 bits to a float (m3_sidecar.slang). Bound only
    // when the frame profile declares TargetSlot::GBufferDiffuse.
    static constexpr gfx::Format kGBufferDiffuseFormat = gfx::Format::R32G32_FLOAT;
    // GTAO output buffer: scalar visibility in [0, 1]. R8_UNORM is plenty
    // for the post-tonemap modulation budget — the noise floor of GTAO at
    // 4×4 sampling is already several LSBs above 8-bit precision.
    static constexpr gfx::Format kAoBufferFormat = gfx::Format::R8_UNORM;
    // Bent-normal G-buffer slot. xyz packs the view-space bent normal as
    // n*0.5+0.5; w carries the visibility factor so consumers don't need
    // to sample aoBuffer separately to weight the indirect term.
    static constexpr gfx::Format kBentNormalBufferFormat = gfx::Format::R8G8B8A8_UNORM;

private:
    // ---- Friends ----
    // GeosetPassBls / GeosetPassHd are defined inside render_pipeline.cpp
    // and reach BLS-specific internals (programs, CBs, PSO builder, IBL mip
    // extents). Everyone else uses the public accessors above.
    friend class GeosetPassBls;
    friend class GeosetPassHd;

    // Shared body of the three CurrentXLinePSO getters, and of the three
    // stroke ones, which differ only in @p topology.
    gfx::PipelineHandle LinePSO(bool depthTest, gfx::PipelineHandle hdrPso,
                                gfx::PipelineHandle& gbufPso, SdLinePsoCache& sdPsos,
                                gfx::CompareOp compare = gfx::CompareOp::LessEqual,
                                bool depthWrite = true,
                                gfx::PrimitiveTopology topology =
                                    gfx::PrimitiveTopology::LineList) const;

    // Lazily builds every profile, then picks: the scene's product first, and
    // only the WC3 pair reads @p mode. ActiveProfile and LoadTimeProfile differ
    // solely in where that mode comes from.
    core::IRenderProfile& ProfileForMode(RenderMode mode);

    // ---- All formerly-RenderService private methods that touch GPU state ----
    void CleanupGFX();
    bool CreateShaders();
    bool CreatePipelines();
    bool CreateDefaultResources();
    void ReleaseModelGPU();
    // The format the frame writes @p dstColor, its last target, with.
    gfx::Format DisplayFormat(const RenderTarget& target, gfx::TextureHandle dstColor) const;
    // `copyOnly` replaces the tonemap with a straight copy (debug channel views).
    // `aside` is @p dstColor's format where it is not the frame's last target;
    // the UI then waits for the pass that writes that one.
    void RunTonemapPass(const RenderTarget& target, gfx::TextureHandle dstColor,
                        bool copyOnly = false, gfx::Format aside = gfx::Format::Unknown);
    // The frame profile's own tonemap (StarCraft II's, Diablo II
    // Resurrected's) for @p dstFormat; Invalid when it runs Reforged's.
    gfx::PipelineHandle ProfileTonemapPso(gfx::Format dstFormat);
    void ReleaseProfileTonemap();
    bool InitBlsShaders(gfx::GfxApi api);
    void ShutdownBlsShaders();
    bool RenderSplatsBls();
    // The shading model the active RenderMode selects, building the registry's
    // WC3 entries on first use. One model is live at a time; per-surface
    // selection is the mixed-shading work.
    shading::IShadingModel& ActiveShadingModel();
    void RenderGeosets(GeosetBucket bucket);
    // See-Through's face pass: every surface walked twice, the overlay drawing
    // its faces' depth and then their colour (MeshOverlayRenderer::BeginFacePass).
    void RenderFacePass(const mesh_overlay::OverlayTarget& target);
    // World of Warcraft's prepass: the opaque `.m2` surfaces' depth, marks and normals.
    void RenderPrepass();
    // StarCraft II's prepass (D7): the M3 opaque surfaces' linear depth and
    // normal, through the left-handed camera GTAO reads.
    void RenderSc2Prepass();
    // A light's casters into its @p map, the models', the particles' and the
    // ribbons', then where @p colored the transparent ones into their depth and
    // colour maps (the Ultra preset's transparent shadows). Returns whether the
    // transparent maps were drawn; @p drawn whether the main map was (false
    // when the backend cannot begin a pass).
    bool RenderSc2ShadowCasters(const Matrix44f& view, const Matrix44f& proj, gfx::TextureHandle map,
                                bool orthographic, bool colored, bool& drawn);
    // @p model's surfaces into a key light's @p map, @p resolution texels a
    // side (Diablo II Resurrected's and Diablo IV's), with @p shadowSlot, where
    // the model's colour draws read the map, emptied first. False when nothing
    // could be drawn.
    bool RenderKeyShadowCasters(core::ShadingModelId model, u32 shadowSlot, i32 resolution,
                                const Matrix44f& view, const Matrix44f& proj, gfx::TextureHandle map);
    // Diablo IV's weather placed for the frame's camera.
    profiles::diablo4::D4LightRig D4Rig();
    // @p target's last Diablo IV frame, this one's camera and poses kept for the next.
    const profiles::diablo4::D4PoseHistory& KeepD4Poses(RenderTarget& target);
    // Diablo IV's route B: the view's opaque D4 surfaces through the game's own
    // programs into their @p width x @p height targets. False when it did not run.
    bool RenderD4GameGBuffer(i32 width, i32 height);
    /// Overwatch's solid surfaces into their G-buffer (PassSlot::OwGBuffer).
    void RenderOwGBuffer(i32 width, i32 height);
    // Diablo IV's temporal anti-aliasing over @p target's scene; @p gameLit when the
    // module's G-buffer, lit, is in it.
    void RenderD4Antialiasing(RenderTarget& target, bool gameLit);
    // Diablo IV's unlit decals (d4SceneDecals_), over the lit scene's @p color
    // where the G-buffer's stencil lets them, in a pass of their own.
    void RenderD4SceneDecals(gfx::TextureHandle color, i32 width, i32 height);
    // Diablo IV's motion blur and distortion: the transparent scene's surfaces
    // and emitters of those layers into their targets over @p depth, then
    // @p color moved by them.
    void RenderD4ScreenVectors(gfx::TextureHandle color, gfx::TextureHandle depth, i32 width, i32 height);
    // StarCraft II's REF_ mirrors for @p vp, whose target is @p width x
    // @p height: each visible reflective actor's scene seen through its plane,
    // rendered as a viewport of its own ahead of @p vp's (sc2/sc2_mirror.h),
    // then blurred where the record blurs, and handed to the M3 shading.
    void RenderSc2Mirrors(const Viewport& vp, i32 width, i32 height);
    // World of Warcraft's shadow map: every layer cleared, the casters drawn into
    // the view cascades.
    void RenderWowShadowMap();
    // The frame's cascades and their rows, or the stand-in, into @p ctx.
    void SetShadowInputs(core::PassContext& ctx) const;
    // World of Warcraft's M2 box decals, on the depth copy the frame just made.
    void RenderDecals();
    // Unified back-to-front transparent pass: interleaves transparent geosets,
    // PE2 particles, ribbons and corn by camera distance (WC3's
    // IModelRenderSceneTransparent). Geoset draws go through SurfacePass, which
    // opens the naming model's pass on the first entry it dispatches.
    void RenderTransparentScene();
    /// @p distortionTarget routes the draw into Diablo III's distortion buffer
    /// instead of the scene — the same geometry and the same program, one
    /// render-target format apart.
    void DrawParticleEmitter(const particle::EmitterDrawList& dl, const bls::FrameInputs& frame,
                             bool distortionTarget = false);
    /// StarCraft II's screen-space emitters (`PAR_` bits 29/30), in display
    /// lists 14 then 15 as the game draws them at Ultra post-processing: each
    /// run into an off-screen target, composited over the scene. Leaves the
    /// scene pass and resumes it (sc2/sc2_screen_particles.h).
    void RenderSc2ScreenParticles(const std::vector<particle::EmitterDrawList>& draws,
                                  const bls::FrameInputs& frame);
    /// The scene pass again with everything it had (Impl::frameScenePass_),
    /// after a pass the transparent scene ran in its middle.
    void ResumeScenePass();
    /// What StarCraft II's lens has to see of the transparents, the hair and
    /// what asks for TransparencyDepthEffects, into the frame's linear depth
    /// (the game's list 22).
    void RenderSc2LateDepth(gfx::TextureHandle linearDepth, gfx::TextureHandle normals, gfx::TextureHandle depth);
    /// Diablo III's phase 15 into the projected layer, the scene pass paused
    /// around it (profiles/diablo3/d3_projected_layer.h). True when the layer
    /// was drawn and has to be composited.
    bool DrawD3ProjectedLayer(const std::vector<render_detail::DrawItem>& layerGeo,
                              const render_detail::CollectedDrawLists& lists,
                              const std::vector<particle::EmitterDrawList>& partDraws,
                              const std::vector<u32>& layerParticles,
                              const bls::FrameInputs& partFrame);
    void DrawMultiTexParticleEmitter(const particle::EmitterDrawList& dl);
    // Build every actor's ribbon strips into their per-actor VBs and surface one
    // RibbonDrawUnit per emitter (with a world sort origin); `outFrame` is the
    // shared effect frame. DrawRibbonStrip renders one unit interleaved.
    /// @brief Rewrite every geoset a pose stage rebuilt this frame into its
    ///        own CPU-writable vertex buffer, and mark it unskinned.
    void UploadGeosetDeforms();
    void PrepareRibbons(std::vector<RibbonDrawUnit>& out, bls::FrameInputs& outFrame);
    void DrawRibbonStrip(const RibbonDrawUnit& u, const bls::FrameInputs& frame,
                         bool distortionTarget = false);
    // A World of Warcraft strip through its own program.
    void DrawWowRibbon(const RibbonDrawUnit& u, const bls::FrameInputs& frame);
    // `.m3` projectors on the models in their boxes, and while @p ground,
    // cut by the grid's plane into each actor's splat VB.
    void PrepareSplats(std::vector<SplatDrawUnit>& out, bls::FrameInputs& outFrame, f32 groundZ, bool ground);
    void DrawSplat(const SplatDrawUnit& u, const bls::FrameInputs& frame);
    void ApplyIblMode(IblMode mode);
    void SetEnvProbe(const std::string& relPath);
    void SetDayNightProbes(const std::string& dayPath, const std::string& nightPath);

    static constexpr const char* kIblSplitSumLutName = "ibl.splitSumLut";
    static constexpr const char* kIblFromProbeName = "ibl.fromProbe";
    static constexpr const char* kIblToProbeName = "ibl.toProbe";
    static constexpr const char* kIblDayProbeName = "ibl.dayProbe";
    static constexpr const char* kIblNightProbeName = "ibl.nightProbe";

    RenderService& rs_;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace whiteout::flakes::renderer

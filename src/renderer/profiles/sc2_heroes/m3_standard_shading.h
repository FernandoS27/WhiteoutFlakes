#pragma once

// ============================================================================
// M3StandardShading — the simple M3 material system's IShadingModel.
//
// The host half of m3_standard.slang (M3_SIMPLE_MATERIAL_DESIGN.md §5): six
// resolved layers out of M3SurfaceTable, Blinn-Phong against one key light in
// the forward pass, and the packed G-buffer sidecar when the pass binds it.
// Shaped on UnlitShading (own engine shaders, own CBs, own PSO cache, the
// per-geoset palette path) plus M2CombinerShading's surface-table use.
//
// Like both of those, deliberately NOT a BLS program: engine shaders never
// enter a `.bls` container, and producing a bundle needs WDX_BUILD_WC3_SHADERS
// — mutually exclusive with the WDX_USE_PREBUILT_SHADERS CI builds with.
// ============================================================================

#include "core/surface_vocabulary.h"
#include "core/vertex_layout.h"
#include "gfx/gfx.h"
#include "renderer/sc2/sc2_mirror.h"
#include "shading/shading_model.h"
#include "whiteout/flakes/types.h"

#include <map>

namespace whiteout::flakes::renderer {
class RenderService;
}
namespace whiteout::flakes::model {
struct Actor;
}
namespace whiteout::flakes::renderer::bls {
struct FrameInputs;
}
namespace whiteout::flakes::renderer::model {
struct RenderModel;
}

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

struct M3Surface;
class M3SurfaceTable;

/// Which producer a @ref M3StandardShading::DrawWorldVertices call is drawing.
///
/// Nothing about the pipeline state, the constant buffers or the layer stack
/// depends on it — a ribbon strip and a particle batch are the same geometry
/// by the time they reach here, world-space `sc2::M3WorldVertex` triangles the
/// CPU has already billboarded — so this exists ONLY so the draw trace can
/// tell the two apart. The producer field of the trace comes from the submit
/// context; this is the marker inside the PSO key hash.
enum class M3WorldVertexKind : u8 { Ribbon, Particle, Splat };

/// The blend state an `m3::BlendMode` draws with (M3_SIMPLE_MATERIAL_DESIGN.md §3).
/// Modes 6 and 7 are the game's Mod-with-alpha and premultiplied alpha; the
/// shader does the rest of each.
gfx::BlendDesc M3BlendDesc(u8 mode);

class M3StandardShading final : public shading::IShadingModel {
public:
    explicit M3StandardShading(RenderService& rs) : rs_(rs) {}
    ~M3StandardShading() override;

    M3StandardShading(const M3StandardShading&) = delete;
    M3StandardShading& operator=(const M3StandardShading&) = delete;

    /// @brief Create the shaders and constant buffers. Idempotent; safe to
    ///        call before the device exists (no-ops, IsAvailable stays false).
    void Init();

    /// @brief Destroy every GPU object while the device is still alive —
    ///        called from RenderPipeline::CleanupGFX, never the destructor.
    void ReleaseGpu();

    core::ShadingModelId Id() const override {
        return core::ShadingModelId::M3Standard;
    }
    bool IsAvailable() const override;

    bool BeginPass(const core::PassContext& ctx,
                   const render_detail::CollectedDrawLists& lists) override;
    void Draw(const render_detail::DrawItem& item, const core::PassContext& ctx) override;

    /// @brief Draw one world-space vertex range through the M3 material at
    ///        `surfaceIndex`.
    ///
    /// Two producers reach it. A ribbon strip (RIBBON_SERVICE.md §7) lives in
    /// the actor's `render.ribbonSc2VB`; an SC2 `PAR_` batch lives in the
    /// shared SC2 particle VB. Both hand over the same thing — an
    /// `sc2::M3WorldVertex` range already in world space, already billboarded
    /// on the CPU, with its frame — so both
    /// take the same VS, the same full material PS and the same cull-none
    /// state, and `vb` is what separates them.
    ///
    /// Interleaved in the transparent pass by RenderPipeline, not by the
    /// draw-item loop, so it writes its own pass CB rather than leaning on
    /// BeginPass. `emitterId` is the trace's, −1 for a ribbon.
    ///
    /// `forceUnshaded` draws the surface unlit whatever its material says: an
    /// SC2 particle without `LitParts` clears `b_useLighting` (SC2_PARTICLE_RE
    /// §8.3). A ribbon takes the material alone.
    ///
    /// `screenList` 14 or 15 draws a screen-space emitter into its off-screen
    /// target (sc2/sc2_screen_particles.h): that target alone, the game's blend
    /// factors for alpha too, no depth written, and list 15 writes alpha only.
    ///
    /// `localLights` false keeps the scene's `.m3` lights off a surface that
    /// asks for them (`RotationBit::NoLocalLights`).
    ///
    /// `caster` draws into the shadow map of the stage SetShadowStage has, seen
    /// by `frame`, where the surface casts into it.
    void DrawWorldVertices(model::Actor& actor, i32 surfaceIndex, gfx::BufferHandle vb,
                           i32 vertexOffset, i32 vertexCount, const bls::FrameInputs& frame,
                           M3WorldVertexKind kind, i32 emitterId = -1,
                           bool forceUnshaded = false, bool distortion = false, u8 screenList = 0,
                           bool localLights = true, bool caster = false);

    /// @brief The off-screen target a screen-space run draws into, @p width by
    ///        @p height in the scene's format; kept across frames.
    gfx::TextureHandle ScreenParticleTarget(u32 width, u32 height);
    /// @brief The texture a list-15 emitter's composite samples: its surface's
    ///        first layer's, or Invalid.
    gfx::TextureHandle ScreenParticleTexture(model::Actor& actor, i32 surfaceIndex) const;
    /// @brief Lay one run's off-screen @p source over the open pass's single
    ///        target, as PostProcessQuad mode 9 does: alpha cut at @p threshold,
    ///        alpha-blended. @p textured (list 15) colours it from @p texture
    ///        through @p transform, wrapping when @p wrap, black where there is
    ///        none; otherwise the source's colour takes the frame's ambient when
    ///        @p lit.
    void CompositeScreenParticles(gfx::IGFXCommandList* cmd, gfx::TextureHandle source, f32 threshold,
                                  bool lit, bool textured, gfx::TextureHandle texture, bool wrap,
                                  const f32 transform[2][4], gfx::Format sceneFormat);

    /// @brief @p actor's projector splat (its surface @p surfaceIndex) laid on
    ///        @p receiver's geoset @p geoIdx, whose material accepts splats:
    ///        the geoset drawn again with the splat's material, UV 0 and 1
    ///        projected through the box (model.fx b_splatTextureProjectorEnabled)
    ///        by @p toBox, renderer space to its unit cube, and clipped to it.
    ///        At @p alpha, faded by the box depth by @p fadeScale
    ///        (Sc2SplatFadeScale), depth-tested against the geoset's own depth.
    void DrawSplatOnGeoset(model::Actor& actor, i32 surfaceIndex, model::Actor& receiver, i32 geoIdx,
                           const Matrix44f& toBox, f32 alpha, f32 fadeScale, const bls::FrameInputs& frame);

    /// The gain a DIS_ writes its offset at, in viewport UV, into the frame's
    /// wide buffer; the resolve reads it back at this gain.
    static constexpr f32 kDistortionGain = 0.05f;

    /// Whether any SC2 actor in the scene has a surface that blends against
    /// the scene's depth: the frame's scene pass then stops after the opaques
    /// for a copy (D5).
    bool SceneWantsSoftDepth() const;

    /// @brief The thickness passes of every visible VOL_ geoset
    ///        (CVolumeMaterialUniform passes 0-4), each into its own float
    ///        target, against @p sceneDepth. Run between render passes, after
    ///        the depth copy and before the transparent pass, whose fog draws
    ///        read them. Forgets the last frame's first.
    void RenderVolumeThickness(gfx::IGFXCommandList* cmd, gfx::TextureHandle sceneDepth,
                               const Matrix44f& view, const Matrix44f& proj,
                               const Vector3f& cameraPos, u32 width, u32 height);
    /// @brief Every SC2 actor's lens flares (FrameState::lensFlares), laid out
    ///        on the CPU and drawn alpha-add over the finished scene, inside
    ///        the scene pass after the transparents. @p sceneDepth, the depth
    ///        copy, hides a flare whose light is behind the scene; without one
    ///        every flare shows.
    ///        Inside a pass of its own (@p ownPass) it has the scene's colour alone.
    void DrawLensFlares(gfx::IGFXCommandList* cmd, const Matrix44f& view, const Matrix44f& proj,
                        const Vector3f& cameraPos, u32 width, u32 height, gfx::TextureHandle sceneDepth,
                        bool ownPass = false);
    /// @brief Whether any SC2 actor has a flare lit this frame.
    bool AnyLensFlares() const;

    /// @brief Drop the last frame's thickness slots, so a frame that runs no
    ///        thickness pass draws no fog. CPU only.
    void ForgetVolumes() {
        volumeSlots_.clear();
    }

    /// @brief One planar mirror a REF_ draws (sc2/sc2_mirror.h): which actor's
    ///        record, its plane, and what the frame made of it, the image
    ///        (the mirror view's scene colour) and its blur where the record
    ///        blurs.
    struct Mirror {
        const model::RenderModel* model = nullptr;
        i32 record = -1;
        Matrix44f world = Matrix44f::identity(); ///< The actor's, whose XY plane mirrors
        f32 offset = 0.0f;                       ///< reflectionOffset, renderer units
        f32 blurAngle = 0.0f;                    ///< Degrees; 0 no blur
        f32 blurDistance = 0.0f;                 ///< Tap spacing, texels
        sc2::Sc2MirrorPlane plane;
        gfx::TextureHandle image = gfx::TextureHandle::Invalid;
        gfx::TextureHandle blurred = gfx::TextureHandle::Invalid;
    };
    /// @brief The mirrors the visible REF_ geosets of the scene need this
    ///        frame, one per actor and record, as the game renders one per
    ///        reflective draw (4.8 `sub_102970F90`), at most @p limit.
    std::vector<Mirror> CollectMirrors(usize limit) const;
    /// @brief The frame's mirrors, which the REF_ draws read; empty draws none.
    void SetMirrors(std::vector<Mirror> mirrors) {
        mirrors_ = std::move(mirrors);
    }
    /// @brief While the frame renders a mirror's view, which draws no REF_,
    ///        and is lit from the camera @p eye and @p target it mirrors.
    void SetMirrorPass(bool on, const Vector3f& eye = {}, const Vector3f& target = {}) {
        mirrorPass_ = on;
        mirrorEye_ = eye;
        mirrorTarget_ = target;
    }
    bool InMirrorPass() const {
        return mirrorPass_;
    }
    /// @brief The game's depth-scaled Gaussian over @p mirror's image
    ///        (`sub_10282E590`, GaussianBlur with b_iDepthScaledBlur): across
    ///        the mirror's width in its own texels, then down in @p screenHeight's,
    ///        each tap pushed as far as the reflected point stands off the plane.
    ///        @p linearDepth is the mirror view's, @p viewLH / @p projLH its
    ///        matrices. Fills `mirror.blurred`; @p slot picks its targets.
    void BlurMirror(gfx::IGFXCommandList* cmd, Mirror& mirror, usize slot, gfx::TextureHandle linearDepth,
                    u32 width, u32 height, u32 screenHeight, const Matrix44f& viewLH, const Matrix44f& projLH);

    /// @brief Which map a ShadowMap pass is drawing (the Ultra preset's
    ///        transparent shadows, 4.8 `sub_10297DDF0`): the main one, the
    ///        coloured casters' depth, or their colour over white, which the
    ///        main map depth-tests.
    enum class ShadowStage : u8 { Main, TransparentDepth, TransparentColor };
    void SetShadowStage(ShadowStage stage) {
        shadowStage_ = stage;
    }
    /// @brief Whether @p surf at @p modelAlpha casts into @p stage. The main
    ///        map takes what lays depth, and a blended surface with MAT_
    ///        0x4000 as solid, unless NoShadowsCast. The transparent maps take
    ///        every other blended surface but the additive ones, NoShadowsCast
    ///        or not (the loader's 0x200, `0x102a6c8ec`).
    static bool CastsShadow(const M3Surface& surf, f32 modelAlpha, ShadowStage stage);

    core::SurfaceClass Classify(const render_detail::RenderableView& view,
                                const model::GPUGeoset& geo) const override;
    core::SurfaceClass ClassifySurface(const render_detail::RenderableView& view,
                                       const model::GPUGeoset& geo, u32 surface) const override;

    core::VertexNeeds Needs(u32 surface) const override;

    i32 SelectLights(bls::FrameInputs& frame, const bls::LightingContext& lighting,
                     const Matrix44f& viewMat, const Vector3f& surfaceWS) const override;

    core::EmitMask Emits(u32 surface, core::PassSlot pass) const override;

    std::span<const core::SurfaceParamDecl> Params() const override {
        return {};
    }

private:
    static constexpr u32 kLayerCount = 18; ///< kM3LayerCount (m3_surface_table.h)
    /// The environment map's register: t13, which the shared SRV layout
    /// already types as a cube array for the WC3 HD IBL probe. Sharing it is
    /// deliberate — the layout is a slot-TYPE map, not an ownership map, and
    /// the two passes never draw in the same frame — but it does mean t13's
    /// binding is a cube everywhere, which is why the environment slot binds
    /// Defaults::BlackCube rather than Defaults::White when it is off. Every
    /// other layer takes its own register out of kM3RegisterPool (M3Layer::reg).
    static constexpr u32 kEnvRegister = 13;
    /// The scene's depth copy, read by Load (D2): the soft fade's.
    static constexpr u32 kSceneDepthRegister = 15;
    /// The screen mask (D2): .r the key's shadow, .g the AO.
    static constexpr u32 kScreenMaskRegister = 12;
    /// The local lights a transparent surface takes forward: the game's
    /// single pass carries 3 points and 7 spots (lighting.fx:17-18).
    static constexpr u32 kForwardLights = 10;

    // Mirrors of m3_standard.slang's constant buffers, uploaded transposed.
    struct alignas(16) M3PassCb {
        Matrix44f view;
        Matrix44f projection;
        Vector4f cameraPosWS; // Camera::SightOrigin
        Vector4f keyLightDir;      // .xyz direction the light travels
        Vector4f keyLightDiffuse;  // .rgb colour x multiplier
        Vector4f keyLightSpecular; // .rgb spec colour x multiplier (x rig HDR spec)
        Vector4f ambient;          // .rgb; .w rig emissive multiplier
        Vector4f fillLightDir;
        Vector4f fillLightDiffuse;
        Vector4f backLightDir;
        Vector4f backLightDiffuse;
        Vector4f teamParams; // .xy p_fTeamColorIntensity
        // The depth copy's axis (DepthCopyViewAxis): a world point's copy depth
        // is dot(p, xyz) + w, whichever handedness the pass's view has.
        Vector4f depthAxis;
        // The grid as an effect's floor: .x its height, .y 1 when counted.
        Vector4f ground;
        // The key cascade, for a transparent surface that samples it itself
        // (RenderPipeline::FrameKeyShadow): world to its clip space; .x the
        // kernel radius in shadow-map UV, .y the depth bias, .z one texel.
        Matrix44f worldToShadow;
        Vector4f shadowKernel;
        // Forward local lights (lighting.fx PIXEL_SINGLEPASS), world space,
        // the deferred pass's packing; .x of localCount the count.
        Vector4f localCount;
        Vector4f localPos[kForwardLights];      // .w attenuation end
        Vector4f localColor[kForwardLights];    // .w attenuation start
        Vector4f localSpecular[kForwardLights]; // .w the cone's cos hot
        Vector4f localSpot[kForwardLights];     // .xyz direction, .w cos fall
        Vector4f fogColor; // .w 1 where the map's fog shows
        Vector4f fogShape; // .x density, .y falloff, .z start height, .w game units a scene unit
    };
    struct alignas(16) M3DrawCb {
        Matrix44f world;
        Vector4f params0;     // .x alphaRef, .y unshaded, .z spec exp, .w flags
        Vector4f uvTransform; // .x mul (SNORM-folded), .y add, .z emis mult
        Vector4f teamDiffuse;
        Vector4f teamEmissive;
        Vector4f layerTint[kLayerCount];  // rgbMultiply, all four channels
        Vector4f layerColor[kLayerCount]; // a solid layer's constant colour
        Vector4f layerAdd[kLayerCount]; // .x = rgbAdd, .z = mapAlpha, .w =
                                        // postScale (an HLSL cbuffer array
                                        // strides by 16 whatever the element)
        u32 layerCtl[kLayerCount][4];   // x uvSet | wrap | invert | clamp,
                                        // y channels, z mode,
                                        // w blendOp / diffuse team mode
        // p_m<L>UVTransform's two live rows: .xy linear, .z translation.
        // Resolved per draw out of FrameState::texAnimMatrices, so two actors
        // sharing a template scroll independently.
        Vector4f layerUvRow0[kLayerCount];
        Vector4f layerUvRow1[kLayerCount];
        // CalcFresnelTerm — .xyz p_v<L>FresnelExponentBiasScale + .w the mode
        // (| 4 saturate, 8 transform, 16 normalise), then p_m<L>FresnelTransform's
        // three rows, .xyz the 3x3 and .w the translation.
        Vector4f layerFresnel[kLayerCount];
        Vector4f layerFresnelRow0[kLayerCount];
        Vector4f layerFresnelRow1[kLayerCount];
        Vector4f layerFresnelRow2[kLayerCount];
        Vector4f worldParams; // .x SC2 units per renderer unit (planar-world UVs),
                              // .y the soft falloff in renderer units (0 off),
                              // .z HeightMapScale (0 off)
        Vector4f normalBlend[2]; // p_vNormalBlendingFactors, ...2
        Vector4f modelTint;      // .rgb an SC2 model particle's pose tint
        // A DIS_: .x p_vStrength2D's numerator (strength x fade x 0.1), .yz the
        // viewport's reciprocal size, .w the buffer's encode gain reciprocal.
        Vector4f displaceParams;
        // A splat laid on a geoset (params0.w bit 65536): renderer space to the
        // projector's unit box, and its U axis in world space.
        Matrix44f splatBox;
        Vector4f splatU;
        // A REF_: the plane's normal and its switches; the strength and the
        // distortion's two scales; the target's size and its reciprocal.
        Vector4f reflectNormal;
        Vector4f reflectParams;
        Vector4f reflectScreen;
        // A VON_: world space to its UVW; the density, near plane, falloff and
        // whether it marches from the eye; the scroll; per noise map what it
        // reads and a generated volume's size and atlas columns.
        Matrix44f volumeToUv;
        Vector4f volumeParams;
        Vector4f volumeScroll;
        u32 volumeNoise[2][4];
        // The environment layer's: the third row of its cube's transform (its
        // first two are layerUvRow0 and 1), and M3Surface::envMultipliers.
        Vector4f envUvRow2;
        Vector4f envMultipliers;
    };

    struct PsoKey {
        gfx::Format rtv = gfx::Format::Unknown;
        gfx::Format dsv = gfx::Format::Unknown;
        gfx::Format extra0 = gfx::Format::Unknown;
        gfx::Format extra1 = gfx::Format::Unknown;
        gfx::Format extra2 = gfx::Format::Unknown;
        u32 extraRtvCount = 0;
        u32 layoutId = 0;
        u32 stride = 0;
        u8 blend = 0; ///< m3::BlendMode.
        /// The MRT entry point + extraColorWrite: on exactly when the pass is
        /// the G-buffer one AND the sidecar attachment is bound (count == 3).
        bool mrt = false;
        bool skinned = false;
        /// m3::MaterialFlag::TwoSided — the only raster state that varies per
        /// surface, so it has to key the PSO rather than ride the draw CB.
        bool twoSided = false;
        /// The debug entry (or its MRT twin) in place of the material's.
        bool debug = false;
        /// The depth half of a DepthPrepass pair: no colour, depth written.
        bool depthOnly = false;
        /// A caster without an alpha test: no pixel shader.
        bool solid = false;
        /// render_detail::HairPart, but LateDepth, which the prepass draws.
        u8 hair = 0;
        /// 0 the scene pass; 1 the prepass (linear depth and normal, D7);
        /// 2 a shadow caster (depth only); 3 a DIS_ into the distortion buffer;
        /// 4 a VOL_'s thickness; 5 its fog; 6 a transparent shadow's colour;
        /// 7 a REF_; 8 a VON_'s back faces; 9 its march from the front faces,
        /// 10 from the eye over its back faces.
        u8 pass = 0;

        auto operator<=>(const PsoKey&) const = default;
    };

    gfx::PipelineHandle GetOrBuildPso(const PsoKey& key);

    /// The textures and the draw call, once Draw has bound the PSO, streams
    /// and constants. Skipped by a wireframe view that replaces the surfaces.
    void DrawSurface(const render_detail::DrawItem& item, const core::PassContext& ctx,
                     const M3Surface& surface, const model::GPUGeoset& geo, const PsoKey& key);
    /// The mesh overlay for the item's geoset, against the binds Draw made.
    void EmitOverlay(const render_detail::DrawItem& item, const core::PassContext& ctx,
                     const PsoKey& key);

    /// Fill a pass CB (view/proj/camera + the key/fill/back rig + ambient +
    /// team params) the one way, so the ribbon's own CB carries the SAME
    /// lighting a geoset gets — otherwise a lit ribbon shades against zero
    /// lights and comes out black.
    void WritePassCb(M3PassCb& c, const Matrix44f& view, const Matrix44f& proj,
                     const Vector3f& camPos, bool linearShading);
    /// The frame's `.m3` local lights into @p c, for the transparents that
    /// take them forward (TransparentLocalLights); the opaques take the same
    /// lights from the deferred pass.
    void WriteLocalLights(M3PassCb& c);

    /// The world-vertex PSO — its own vertex layout (sc2::M3WorldVertex),
    /// forward entry only, blend from the surface. No skinned/MRT variants,
    /// and no @ref M3WorldVertexKind in it: ribbons and particles that agree
    /// on formats and blend agree on the pipeline state too, so they share
    /// the entry rather than doubling the cache.
    struct WorldVertexPsoKey {
        gfx::Format rtv = gfx::Format::Unknown;
        gfx::Format dsv = gfx::Format::Unknown;
        gfx::Format extra0 = gfx::Format::Unknown;
        gfx::Format extra1 = gfx::Format::Unknown;
        gfx::Format extra2 = gfx::Format::Unknown;
        u32 extraRtvCount = 0;
        u8 blend = 0; ///< m3::BlendMode.
        bool twoSided = false;
        bool displace = false; ///< A DIS_ into the distortion buffer.
        u8 screenList = 0;     ///< 14/15: a screen-space emitter's off-screen target.
        u8 shadow = 0;         ///< Into a shadow map: 1 its depth, 2 a transparent's colour.
        auto operator<=>(const WorldVertexPsoKey&) const = default;
    };
    gfx::PipelineHandle GetOrBuildWorldVertexPso(const WorldVertexPsoKey& key);

    /// @brief UnlitShading's rules verbatim: a per-geoset palette, skinning
    ///        attributes in the interleaved buffer, no per-actor palette.
    bool ResolveSkinned(const render_detail::RenderableView& view,
                        const model::GPUGeoset& geo) const;

    static const M3SurfaceTable* TableOf(const render_detail::RenderableView& view);

    RenderService& rs_;
    bool initTried_ = false;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsSkinned_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psMrt_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psDebug_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psDebugMrt_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psPrepass_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psCaster_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psDisplace_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psVolumeThickness_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psVolumeFog_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psVolumeNoiseBack_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psVolumeNoise_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psReflection_ = gfx::ShaderHandle::Invalid;
    // The mirrors' blur (shaders/sc2_reflection_blur.slang): its stages, CB and
    // pipeline, and per mirror slot an intermediate and the blurred image.
    gfx::ShaderHandle vsMirrorBlur_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psMirrorBlur_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle mirrorBlurCb_ = gfx::BufferHandle::Invalid;
    gfx::PipelineHandle mirrorBlurPso_ = gfx::PipelineHandle::Invalid;
    struct MirrorBlurTargets {
        gfx::TextureHandle across = gfx::TextureHandle::Invalid;
        gfx::TextureHandle blurred = gfx::TextureHandle::Invalid;
        u32 width = 0;
        u32 height = 0;
    };
    std::vector<MirrorBlurTargets> mirrorBlurTargets_;
    std::vector<Mirror> mirrors_;
    bool mirrorPass_ = false;
    Vector3f mirrorEye_{0.0f, 0.0f, 0.0f};
    Vector3f mirrorTarget_{0.0f, 0.0f, 0.0f};
    // Lens flares (shaders/sc2_lens_flare.slang): their own stages, CB, vertex
    // buffer and pipelines, one per scene-pass format set it has drawn into.
    gfx::ShaderHandle vsFlare_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psFlare_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle flareCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle flareVb_ = gfx::BufferHandle::Invalid;
    u32 flareVbCapacity_ = 0;
    std::map<PsoKey, gfx::PipelineHandle> flarePsos_;
    // The screen-space particles' composite (shaders/sc2_screen_particles.slang):
    // its stages, CB, a pipeline per scene format, and the runs' off-screen
    // target, one for the view and one for a mirror's, so neither resizes the other.
    gfx::ShaderHandle vsScreenParticles_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psScreenParticles_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle screenParticlesCb_ = gfx::BufferHandle::Invalid;
    std::map<gfx::Format, gfx::PipelineHandle> screenParticlesPsos_;
    struct ScreenParticleTargetSlot {
        gfx::TextureHandle texture = gfx::TextureHandle::Invalid;
        gfx::Format format = gfx::Format::Unknown;
        u32 width = 0;
        u32 height = 0;
    };
    ScreenParticleTargetSlot screenParticleTargets_[2];
    // The mesh overlay's vertex stages (shaders/m3_overlay.slang).
    gfx::ShaderHandle vsOverlay_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsOverlaySkinned_ = gfx::ShaderHandle::Invalid;
    /// DebugViewData at b3, written per draw only while a debug view is on.
    gfx::BufferHandle debugCb_ = gfx::BufferHandle::Invalid;
    /// `vsM3World`: the ribbon strips and the particle quads.
    gfx::ShaderHandle vsWorld_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle passCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle drawCb_ = gfx::BufferHandle::Invalid;
    // The world-vertex pass CB is its own: DrawWorldVertices runs in the
    // transparent interleave after BeginPass' draws, so rewriting passCb_
    // would corrupt a later geoset draw's lights. Only view/projection/
    // cameraPos are needed.
    gfx::BufferHandle worldPassCb_ = gfx::BufferHandle::Invalid;
    std::map<PsoKey, gfx::PipelineHandle> psos_;
    std::map<WorldVertexPsoKey, gfx::PipelineHandle> worldVertexPsos_;

    /// The VOL_ thickness targets, one per volume geoset drawn this frame, and
    /// which geoset (by its render model and index) each holds.
    static constexpr gfx::Format kVolumeThicknessFormat = gfx::Format::R32_FLOAT;
    struct VolumeSlot {
        const model::RenderModel* model = nullptr;
        i32 geoIdx = -1;
    };
    std::vector<gfx::TextureHandle> volumeTargets_;
    std::vector<VolumeSlot> volumeSlots_;
    u32 volumeWidth_ = 0;
    u32 volumeHeight_ = 0;
    /// The frame's density of the VOL_ @p surf draws, the sampled one when the
    /// actor has it.
    static f32 VolumeDensity(const M3Surface& surf, const model::RenderModel& render);
    /// The volumes generated for VON_ noise maps (m3_noise_volume.h), as slice
    /// atlases, cached as the game caches them: type 1 once, type 2 per
    /// amplitude and multiplier. Null for a map that has none.
    struct NoiseAtlas {
        u8 type = 0;
        f32 amplitude = 0.0f;
        f32 persistence = 0.0f;
        gfx::TextureHandle texture = gfx::TextureHandle::Invalid;
        u32 width = 0;
        u32 height = 0;
        u32 depth = 0;
        u32 columns = 1;
    };
    std::vector<NoiseAtlas> noiseAtlases_;
    const NoiseAtlas* NoiseAtlasFor(u8 type, f32 amplitude, f32 persistence);

    // Captured in BeginPass, read by Draw.
    Matrix44f passView_ = Matrix44f::identity();
    Matrix44f passProj_ = Matrix44f::identity();
    Vector3f passCameraPos_ = {0.0f, 0.0f, 0.0f};
    core::PassSlot passSlot_ = core::PassSlot::OpaqueColor;
    core::DebugFrame passDebug_;
    core::DebugTargetInfo passDebugTarget_;
    ShadowStage shadowStage_ = ShadowStage::Main;
};

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes

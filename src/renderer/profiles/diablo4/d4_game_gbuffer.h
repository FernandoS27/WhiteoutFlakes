#pragma once

// D4GameGBuffer — route B's G-buffer (D4_ROUTE_B_PLAN.md P12).
//
// The game's own programs (d4_game_programs.h) on D3D12's native registers,
// into four targets and a depth-stencil at the game's formats and clears.
// Fed as the game feeds them: the rows d4_game_constants.h fills, in the
// camera's true view; a skinned geoset segment by segment on its palette
// (D4GameSkin), anything else through a constant bone stream; each draw's
// stencil reference its pass's plus the actor's bits. What it draws is
// recorded, and route A leaves those surfaces. A surface one of whose
// textures has not landed is route A's that frame.
//
// Elsewhere, and on every backend under "Flakes" shading (P22), our own exact
// programs draw it (d4_retail_programs.h, D4_EXACT_SHADERS_PLAN.md P18), the
// same rows packed in their three buffers; WDX_D4_MODULE=1 takes them first
// under route B too, the check against the game's. It records what it drew
// only where the game's lights or the module's frame (P21) can light it; else
// the G-buffer shows in the channel views alone.

#include "gfx/gfx.h"
#include "renderer/profiles/diablo4/d4_game_constants.h"
#include "whiteout/flakes/enums.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

namespace whiteout::flakes::renderer::particle::d4 {
struct MaterialMotion;
}

namespace whiteout::flakes::renderer::core {
class ISurfaceTable;
}
namespace whiteout::flakes::renderer::render_detail {
struct DrawItem;
}
namespace whiteout::flakes::renderer::bls {
class BlsShaderCache;
}

namespace whiteout::flakes::renderer::profiles::diablo4 {

struct D4ActorAppearance;
struct D4GameLightPrograms;
struct D4GameMaterial;
struct D4GameSkin;
struct D4GameTexture;
struct D4Persona;
struct D4Surface;
class D4DecalGround;
class D4PoseHistory;
class D4RetailPrograms;

/// The adapter's baked vertex record, in bytes.
inline constexpr u32 kD4VertexStride = 60;

class D4GameGBuffer {
public:
    static constexpr u32 kTargets = 4;
    /// The texture registers a surface's programs read: the pixel stage's (a
    /// lit forward program's reach t39, past what route B binds), the vertex
    /// stage's.
    static constexpr usize kPsTextures = 48, kVsTextures = 16;
    /// The targets' formats, RT0..RT3: velocity, view normal, roughness /
    /// metal / AO, albedo (§10.1).
    static constexpr std::array<gfx::Format, kTargets> kFormats = {
        gfx::Format::B8G8R8A8_UNORM, gfx::Format::R10G10B10A2_UNORM, gfx::Format::B8G8R8A8_UNORM,
        gfx::Format::B8G8R8A8_UNORM_SRGB};
    static constexpr gfx::Format kDepthFormat = gfx::Format::D24_UNORM_S8_UINT;

    /// What a frame gives the pass besides the device.
    struct Frame {
        i32 width = 0;
        i32 height = 0;
        /// Row vectors; the view right-handed, the projection's depth 0 to 1.
        Matrix44f view = Matrix44f::identity();
        Matrix44f projection = Matrix44f::identity();
        /// Slot 151's value: what the tone map multiplies by.
        f32 exposure = 1.0f;
        u32 anisotropy = 1;
        /// The scene's clock in seconds, which the game's animations run on.
        f32 time = 0.0f;
        /// The sun: toward it in world space, its colour and its intensity
        /// (D4GameView's).
        Vector3f sunDir{0.0f, 0.0f, 0.0f};
        Vector3f sunTint{0.0f, 0.0f, 0.0f};
        f32 sunIntensity = 0.0f;
        f32 timeOfDay = 0.0f; ///< D4GameView's.
        /// Renderer units per game unit: the blend layers draw in the game's.
        f32 units = 1.0f;
        /// This frame's ripple field and its place (D4GameRipples), which the
        /// water of layer 18 reads. Invalid is flat water.
        gfx::TextureHandle ripples = gfx::TextureHandle::Invalid;
        Vector4f ripplePlace{0.0f, 0.0f, 0.0f, 0.0f};
        D4TemporalFrame temporal; ///< D4GameView's.
    };
    /// One surface's draw, its textures resolved.
    struct Surface {
        const D4Surface* surface = nullptr;
        const D4GameMaterial* game = nullptr;
        /// By t-register, a texture SNO's handle; Invalid reads zero. The
        /// pixel program's, then the vertex program's (the module's alone).
        std::span<const gfx::TextureHandle> textures;
        std::span<const gfx::TextureHandle> vsTextures;
        /// The same for its depth pre-pass (D4GameMaterial::depthPass).
        std::span<const gfx::TextureHandle> depthTextures;
        std::span<const gfx::TextureHandle> depthVsTextures;
        const D4ActorAppearance* look = nullptr;
        const D4Persona* persona = nullptr; ///< D4SurfaceTable::Persona
        const particle::d4::MaterialMotion* motion = nullptr; ///< D4SurfaceTable::MotionOf
        u8 actorStencil = 0;
        u8 druidForm = 0;
        /// The actor's effect values and fade (D4SurfaceTable::EffectValues,
        /// EffectFade): instance rows 16 and 17.
        Vector4f effect{1.0f, 1.0f, 1.0f, 0.0f};
        Vector4f effectFade{1.0f, 1.0f, 1.0f, 0.0f};
        bool mirrored = false;
        /// The look entry draws it two-sided (D4Surface::lookTwoSided).
        bool lookTwoSided = false;
        bool inGameUnits = false; ///< D4Surface::inGameUnits
        Matrix44f world = Matrix44f::identity();
        /// Its world last frame; none where it was not there then.
        std::optional<Matrix44f> prevWorld;
        /// The adapter's baked record (60 bytes) and its R32 indices.
        gfx::BufferHandle vb = gfx::BufferHandle::Invalid;
        gfx::BufferHandle ib = gfx::BufferHandle::Invalid;
        u32 indexCount = 0;
        /// The record's length: the module's rigid bone stream runs as long.
        u32 vertexCount = 0;
        /// Skinned: the geoset's segments and each node's skinning matrix.
        /// Null draws it whole through the constant bone stream.
        std::shared_ptr<const D4GameSkin> skin;
        const Matrix44f* offsets = nullptr;
        const Matrix44f* prevOffsets = nullptr; ///< last frame's, null as prevWorld
        i32 nodeCount = 0;
        /// The geoset whose D4GameSkin::meshUvs its vertex program reads.
        std::shared_ptr<const D4GameSkin> meshUvs;
        /// The geoset whose D4GameSkin::tree and wind a SpeedTree program reads.
        std::shared_ptr<const D4GameSkin> tree;
    };

    /// @param device the device, asked at each use: it can come and go.
    /// @param cache the shader cache the module's bundles come from.
    D4GameGBuffer(std::function<gfx::IGFXDevice*()> device, std::function<bls::BlsShaderCache*()> cache);
    ~D4GameGBuffer();
    D4GameGBuffer(const D4GameGBuffer&) = delete;
    D4GameGBuffer& operator=(const D4GameGBuffer&) = delete;

    /// @brief Whether the pass can draw: the device runs native programs
    ///        (D3D12), or the module's bundles are staged for it.
    bool Available();
    /// @brief Whether the device runs the game's own programs, and so its lights.
    bool Native() const;
    /// @brief Whether the frame (D4GameLights, D4GameDisplay) runs through the
    ///        module's slots: where the module draws first and every frame slot
    ///        is built for the backend.
    bool ModuleFrame();
    /// @brief Whether the pass's lights can run: the game's or the module's.
    bool CanLight() {
        return GamePrograms() || ModuleFrame();
    }
    D4RetailPrograms& Module() {
        return *module_;
    }
    /// @brief Who may draw, from the settings, before a frame's pass: the
    ///        game's programs where the device runs them (route B), the module
    ///        (on by default), both, or neither.
    void SetSources(bool gamePrograms, bool module) {
        gamePrograms_ = gamePrograms;
        moduleOn_ = module;
    }
    /// @brief Draw through the module first under route B too, the game's
    ///        programs taking what it lacks: WDX_D4_MODULE's switch.
    void SetPreferModule(bool prefer) {
        preferModule_ = prefer;
    }
    /// @brief Destroy every GPU object while the device is alive.
    void ReleaseGpu();

    /// @brief Open the pass: the targets (re)made at the frame's size and
    ///        cleared, its rows written.
    bool Begin(const Frame& frame);
    /// @brief Draw a viewer surface when route B can, recording it; false
    ///        leaves it to route A. A GBufferBlend one waits for DrawBlends.
    bool Draw(const render_detail::DrawItem& item);
    /// @brief Lay the GBufferBlend surfaces of @p items over the open pass after
    ///        its meshes, as sub_1408138E0 does: layer 22 behind a fresh copy of
    ///        the depth (slot 39), 18 behind another and the refraction copy
    ///        (slots 9, 131), then 17, whose passes draw the velocity alone.
    ///        Each layer by sort priority, then far to near (sub_140C97940).
    ///        None where the device cannot resume a pass.
    /// @param softParticles When set, draws layer 22's particles (the gSoft
    ///        particle's) after its surfaces, given that layer's depth copy.
    void DrawBlends(const std::vector<render_detail::DrawItem>& items,
                    const std::function<void(gfx::TextureHandle sceneDepth)>& softParticles = {});
    /// @brief End the pass with its decals, layer 15: @p items' GBufferBlend
    ///        surfaces, then @p particles', each over what is laid and given a
    ///        copy of its depth (slot 39). With @p groundZ, a height in the
    ///        world's units, the viewer's ground lies there to take them
    ///        (D4DecalGround). None, the pass left open, where @p items has
    ///        none and @p particles is empty, or the device cannot resume a pass.
    void DrawDecals(const std::vector<render_detail::DrawItem>& items, std::optional<f32> groundZ,
                    const std::function<void(gfx::TextureHandle sceneDepth)>& particles);
    /// @brief Draw @p s; false when its program cannot run, and why in @p why
    ///        when that lasts.
    bool DrawSurface(const Surface& s, const char** why = nullptr);
    void End();

    // What the forward pass shares (D4GameForward::DrawModel).
    /// What a Surface's texture spans view.
    struct SurfaceTextures {
        std::array<gfx::TextureHandle, kPsTextures> ps{}, depthPs{};
        std::array<gfx::TextureHandle, kVsTextures> vs{}, depthVs{};
    };
    /// @brief @p item as a surface, its textures resolved into @p store: one
    ///        the G-buffer draws, or with @p forward one of a forward family.
    ///        False when it is not one or waits on a texture, and why in
    ///        @p why when that lasts.
    bool Prepare(const render_detail::DrawItem& item, bool forward, SurfaceTextures& store, Surface& s,
                 const char** why) const;
    /// @brief What a vertex slot of @p vsFlags (kD4Retail*) reads that @p s
    ///        has not; null when it has all.
    static const char* StreamsMissing(const Surface& s, u8 vsFlags);
    /// @brief The module's model input for a vertex slot of @p vsFlags: the
    ///        record, then the streams it reads; their strides set in @p desc.
    static std::vector<gfx::InputElement> ModelInput(u8 vsFlags, gfx::GraphicsPipelineDesc& desc);
    /// @brief The depth, stencil and culling of @p m's pass, into @p desc.
    ///        @p twoSided: its look entry's, which turns culling off whatever
    ///        the pass says (DrawItem_DrawMesh_q).
    static void FillPassStates(gfx::GraphicsPipelineDesc& desc, const D4GameMaterial& m, bool mirrored, bool twoSided);
    /// @brief FillPassStates, with the pass's writes and the G-buffer's targets.
    static void FillGBufferStates(gfx::GraphicsPipelineDesc& desc, const D4GameMaterial& m, bool mirrored,
                                  bool twoSided);
    /// @brief A draw's instance rows (instanced_vs.slang) for @p world, last
    ///        frame's @p prevWorld, at least 18 of them.
    static void FillInstance(std::span<Vector4f> rows, const Matrix44f& world, const Matrix44f& prevWorld,
                             const Vector4f& effect, const Vector4f& fade);
    /// @brief Bind @p s's record, the streams a vertex slot of @p vsFlags
    ///        reads, and its indices.
    bool BindModelStreams(gfx::IGFXCommandList* cmd, const Surface& s, u8 vsFlags);
    /// @brief Draw @p s by the game's segments, each palette at the vertex
    ///        stage's b2, or whole on the identity's.
    bool DrawPosed(gfx::IGFXCommandList* cmd, const Surface& s);

    /// @brief Forget what the last frame drew, at each frame's start, and take
    ///        its target's @p history, which must outlive the frame.
    void StartFrame(const D4PoseHistory& history) {
        drawn_.clear();
        history_ = &history;
    }
    /// The frame's, null before the first.
    const D4PoseHistory* History() const {
        return history_;
    }
    /// @brief Whether this frame's pass drew surface @p surface (its place in
    ///        the table) of actor @p handle.
    bool Drew(u32 handle, u32 surface) const {
        return drawn_.count({handle, surface}) > 0;
    }

    /// RT @p i as the lights read it: the albedo as the decals left it over
    /// the ground, where one was laid.
    gfx::TextureHandle Target(u32 i) const;
    /// Where the pass's ground lies and how much of it the decals cover
    /// (D4DecalGround::Cover); Invalid when none was laid.
    gfx::TextureHandle GroundCover() const;
    gfx::TextureHandle DepthStencil() const {
        return depth_;
    }
    /// The last Begin's frame.
    const Frame& CurrentFrame() const {
        return frame_;
    }
    /// The light programs of a model the pass drew, the install's; null
    /// before one.
    const std::shared_ptr<const D4GameLightPrograms>& LightPrograms() const {
        return lights_;
    }
    /// @brief Take them from @p table, of a model whose particle the pass drew:
    ///        a scene of particles alone has no mesh to bring them.
    void TakeLights(const core::ISurfaceTable* table);

    /// @brief What a frame's dithers compare with (slot 40): the install's blue
    ///        noise where the temporal anti-aliasing settles it, else its mean,
    ///        which cuts them at their middle.
    gfx::TextureHandle BlueNoiseFor(const D4TemporalFrame& temporal);

    /// @brief Paint the pixels route B drew with @p view's channel over
    ///        @p color, in a pass of its own that keeps its contents; a pixel
    ///        route A drew nearer in @p sceneDepth keeps route A's. @p cameraView
    ///        turns the stored view normal back into the world's. False for a
    ///        view without a G-buffer channel.
    bool DrawView(DebugView view, gfx::TextureHandle color, gfx::Format colorFormat,
                  gfx::TextureHandle sceneDepth, const Matrix44f& cameraView);

private:
    struct Pipeline {
        gfx::ShaderHandle vs = gfx::ShaderHandle::Invalid;
        gfx::ShaderHandle ps = gfx::ShaderHandle::Invalid;
        gfx::PipelineHandle pso = gfx::PipelineHandle::Invalid;
    };
    struct BoneStream {
        std::weak_ptr<const D4GameSkin> skin;
        gfx::BufferHandle vb = gfx::BufferHandle::Invalid;
    };
    /// Each tree's wind as it steps, and the random stream they share.
    struct TreeWinds;
    /// What a draw's rows are filled in: the world, the view and b0.
    struct DrawFrame {
        Matrix44f world, prevWorld;
        const D4GameView& view;
        gfx::BufferHandle statics;
    };

    bool Init();
    /// b0 for the pass's frame seen through @p view.
    bool WriteStatic(gfx::BufferHandle cb, const D4GameView& view);
    /// The pass's frame for @p s, in the game's units for the blend layers and
    /// for a surface that shares its depth with one drawn in them.
    DrawFrame FrameFor(const Surface& s) const;
    /// Draw: @p item when its family is GBufferBlend's under @p blend.
    bool Lay(const render_detail::DrawItem& item, bool blend);
    /// The handle a register of kind @p t reads in place of @p bound.
    gfx::TextureHandle EngineTexture(const D4GameTexture* t, gfx::TextureHandle bound) const;
    /// What the blend layers read: their copies' targets and programs.
    bool MakeCopies();
    /// Whether the pass can stop for a copy and go on; said once when not.
    bool CanPause();
    void CopyDepth();
    void CopyRefraction();
    /// Open the pass again, @p first in RT0's place when set.
    void Resume(gfx::TextureHandle first = gfx::TextureHandle::Invalid);
    /// The game's programs draw: route B on a device that runs them.
    bool GamePrograms() const {
        return gamePrograms_ && Native();
    }
    /// The module draws before the game's programs, or alone.
    bool ModuleFirst() const {
        return moduleOn_ && (!GamePrograms() || preferModule_);
    }
    /// (shader SNO, pass, permutation, mirrored winding, two-sided look) -> its
    /// pipeline, made on first use.
    gfx::PipelineHandle PipelineFor(const D4GameMaterial& m, bool mirrored, bool twoSided);
    /// The same for the module's slots, whose shaders the bundles own; the
    /// vertex slot's kD4Retail* flags say which streams it reads.
    gfx::PipelineHandle ModulePipelineFor(const D4GameMaterial& m, gfx::ShaderHandle vs, gfx::ShaderHandle ps,
                                          u8 vsFlags, bool mirrored, bool twoSided);
    bool DrawNative(const Surface& s, const char** why);
    /// False with @p why for a slot the module lacks, and @p miss set.
    bool DrawModule(const Surface& s, const char** why, bool* miss);
    /// A surface whose pass 0 draws only where a depth pre-pass did: that pass,
    /// then the surface, both through the module.
    bool DrawAfterDepthPass(const Surface& s, const char** why);
    gfx::SamplerHandle SamplerFor(i32 engineId);
    gfx::BufferHandle BonesFor(const std::shared_ptr<const D4GameSkin>& skin);
    gfx::BufferHandle MeshUvsFor(const std::shared_ptr<const D4GameSkin>& geoset);
    gfx::BufferHandle TreeFor(const std::shared_ptr<const D4GameSkin>& geoset);
    /// One vertex's rigid bones per vertex, for a backend whose stride is the pipeline's.
    gfx::BufferHandle RigidStream(u32 vertices);
    void MakeTargets(i32 width, i32 height);
    void DestroyTargets();

    std::function<gfx::IGFXDevice*()> device_;
    std::unique_ptr<D4RetailPrograms> module_;
    bool gamePrograms_ = true;
    bool moduleOn_ = true;
    bool preferModule_ = false;
    bool initTried_ = false;
    std::array<gfx::TextureHandle, kTargets> targets_{};
    gfx::TextureHandle depth_ = gfx::TextureHandle::Invalid;
    i32 width_ = 0;
    i32 height_ = 0;
    Frame frame_;
    const D4PoseHistory* history_ = nullptr;
    /// The pass's camera and the last frame's, in the renderer's units.
    D4GameView view_;
    /// The last pass's clock, for the step; negative before the first.
    f32 lastTime_ = -1.0f;
    /// The clock's step to this pass (CBStatic 1.y).
    f32 step_ = 0.0f;
    /// b0 once a pass; b1, b2, b3, b5, b6 and b8 once a draw.
    gfx::BufferHandle cbStatic_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbCommon_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbAppearance_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbActor_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbOther_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbBones_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbPrevBones_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbMatTex_ = gfx::BufferHandle::Invalid;
    /// Every palette entry the identity, for what draws unskinned.
    gfx::BufferHandle identityBones_ = gfx::BufferHandle::Invalid;
    /// One vertex's bones, read at stride 0: index 0 at full weight.
    gfx::BufferHandle rigidBones_ = gfx::BufferHandle::Invalid;
    /// The module's b1 and b2 (D4ModuleDrawCb, D4ModulePoseCb); its b0 is cbStatic_.
    gfx::BufferHandle cbDraw_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbPose_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle identityPose_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle rigidStream_ = gfx::BufferHandle::Invalid;
    u32 rigidVertices_ = 0;
    gfx::TextureHandle exposure_ = gfx::TextureHandle::Invalid;
    f32 exposureValue_ = -1.0f;
    /// The blue noise at its mean, the install's and whose it is, and the frame's.
    gfx::TextureHandle meanNoise_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle blueNoise_ = gfx::TextureHandle::Invalid;
    std::shared_ptr<const D4GameLightPrograms> blueNoiseOf_;
    gfx::TextureHandle frameNoise_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle pigment_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle noise_ = gfx::TextureHandle::Invalid;
    /// What a texture register with nothing shipped reads: zero.
    gfx::TextureHandle zero_ = gfx::TextureHandle::Invalid;
    using PipelineKey = std::tuple<i32, u32, u32, bool, bool>;
    std::map<PipelineKey, Pipeline> pipelines_;
    std::map<PipelineKey, gfx::PipelineHandle> modulePipelines_;
    std::map<i32, gfx::SamplerHandle> samplers_;
    u32 samplerAnisotropy_ = 0;
    std::map<const D4GameSkin*, BoneStream> bones_;
    std::map<const D4GameSkin*, BoneStream> meshUvs_;
    std::map<const D4GameSkin*, BoneStream> trees_;
    std::unique_ptr<TreeWinds> winds_;
    std::set<std::pair<u32, u32>> drawn_;
    /// The surfaces whose lasting refusal was logged.
    std::set<const void*> refused_;
    std::shared_ptr<const D4GameLightPrograms> lights_;
    bool open_ = false;
    std::unique_ptr<D4DecalGround> ground_;
    bool groundLaid_ = false;
    // The blend layers' copies: the device depth (R32F), and at half size the
    // albedo and the decoded normal. Layer 22 reads the last frame's refraction.
    bool blending_ = false;
    // The frame in the game's units, as the forward pass draws. The blend layers
    // take it for their material's distances (a soft edge's, the water's depths).
    gfx::BufferHandle cbGameStatic_ = gfx::BufferHandle::Invalid;
    D4GameView gameView_;
    bool copiesTried_ = false;
    bool cannotPause_ = false; ///< said once
    bool refractionMade_ = false;
    gfx::TextureHandle depthCopy_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle refraction_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle refractionNormal_ = gfx::TextureHandle::Invalid;
    gfx::ShaderHandle screenVs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle depthCopyPs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle refractionPs_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle depthCopyPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle refractionPso_ = gfx::PipelineHandle::Invalid;
    gfx::SamplerHandle linearClamp_ = gfx::SamplerHandle::Invalid;
    // The debug view's full-screen pass.
    gfx::ShaderHandle viewVs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle viewPs_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle viewCb_ = gfx::BufferHandle::Invalid;
    std::map<gfx::Format, gfx::PipelineHandle> viewPsos_;
};

} // namespace whiteout::flakes::renderer::profiles::diablo4

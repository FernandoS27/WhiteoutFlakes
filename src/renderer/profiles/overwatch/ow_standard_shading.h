#pragma once

// ============================================================================
// OwStandardShading — Overwatch's IShadingModel.
//
// The host half of externals/Wc3Shaders/ow_shaders/: one PBR over the game's
// maps, decoded as they were measured (specs/OVERWATCH_PLAN.md §3.5), lit by one
// of the game's own maps (io/ow/ow_environment.h) with its sun where the viewer's
// key light is. Not the game's shaders, which are compiled one per material.
//
// A solid surface goes into a G-buffer (ow_gbuffer.h) in a pass of its own,
// PassSlot::OwGBuffer, and the scene pass lights it from there with LightGBuffer.
// One that blends, fades, or whose light the G-buffer cannot carry is lit as it is
// drawn, over that. The shaders, constant buffers, PSO cache and the key light's
// shadow map, which the pipeline fits, are this model's.
// ============================================================================

#include "renderer/assets/asset_claim.h"
#include "core/debug_view.h"
#include "core/surface_vocabulary.h"
#include "gfx/gfx.h"
#include "renderer/profiles/overwatch/ow_game_gbuffer.h"
#include "renderer/profiles/overwatch/ow_gbuffer.h"
#include "renderer/profiles/overwatch/ow_shaders.h"
#include "shading/shading_model.h"
#include "whiteout/flakes/types.h"

#include <map>
#include <set>
#include <string>
#include <utility>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::renderer::profiles::overwatch {

struct OwSurface;
class OwSurfaceTable;

/// @brief Toward the sun for a camera at @p eye looking at @p target, where the
///        key light of Diablo II Resurrected's rig is.
Vector3f OwViewerSunDirection(const Vector3f& eye, const Vector3f& target);

class OwStandardShading final : public shading::IShadingModel {
public:
    explicit OwStandardShading(RenderService& rs) : rs_(rs) {}
    ~OwStandardShading() override;

    OwStandardShading(const OwStandardShading&) = delete;
    OwStandardShading& operator=(const OwStandardShading&) = delete;

    /// @brief Create the shaders and constant buffers. Idempotent; a no-op
    ///        before the device exists.
    void Init();
    /// @brief Destroy every GPU object while the device is still alive —
    ///        called from RenderPipeline::CleanupGFX, never the destructor.
    void ReleaseGpu();
    /// @brief Hand the shaders back to the cache, which goes before the device does.
    void ReleaseShaders() {
        shaders_.Release();
    }
    /// @brief One that is no graph's; Invalid where the backend has none. The cache's, so
    ///        never destroyed.
    gfx::ShaderHandle Shader(const OwProgram& program) const;

    core::ShadingModelId Id() const override {
        return core::ShadingModelId::OwStandard;
    }
    bool IsAvailable() const override;
    bool BeginPass(const core::PassContext& ctx,
                   const render_detail::CollectedDrawLists& lists) override;
    void Draw(const render_detail::DrawItem& item, const core::PassContext& ctx) override;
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

    /// @brief Whether something in the scene asks how far behind it the rest is.
    bool SceneWantsDepth() const;

    static constexpr i32 kShadowResolution = 2048;
    /// The pixel register the shadow map is sampled at.
    static constexpr u32 kShadowSlot = 15;
    /// @brief The key light's depth target, made on first use; Invalid before
    ///        the device exists.
    gfx::TextureHandle ShadowMap();

    /// What fills the G-buffer, in the frame's order: the game's programs for solid
    /// surfaces and for decals, where they run at all, then our shaders for the rest.
    enum class Fill : u8 { GameSolids, GameDecals, OurSolids, OurDecals };
    /// @brief Make the frame's G-buffer; false where it cannot be drawn. Forgets the
    ///        last one. With @p game the game's programs may fill it.
    bool PrepareGBuffer(i32 width, i32 height, bool game);
    /// @brief Open PassSlot::OwGBuffer's pass for @p fill, whose draws @ref Draw
    ///        takes; false, with none open, where it has nothing to do.
    bool BeginGBuffer(Fill fill);
    void EndGBuffer();
    /// @brief No G-buffer this frame: every surface is lit as it is drawn.
    void ForgetGBuffer();
    /// @brief Inside the scene pass, ahead of the opaque draws: what the G-buffer
    ///        holds, lit. Nothing when it holds nothing.
    void LightGBuffer();

private:
    // Mirrors of ow_light.slang's and ow_material.slang's constant buffers,
    // matrices transposed.
    struct alignas(16) PassCb {
        Matrix44f view;
        Matrix44f projection;
        Matrix44f invViewProj;
        Vector4f cameraPosWS;
        Vector4f depthAxis;
        Vector4f keyDir;
        Vector4f keyColor;
        Vector4f surroundings; // .x cube bound, .y its roughest mip, .z a hero's share, .w the clock
        Vector4f irradiance[3];
        Matrix44f shadowMatrix;
        Vector4f shadowParams; // .x on, .y texel in UV, .z normal offset
    };
    struct alignas(16) DrawCb {
        Matrix44f world;
        /// .x cut-off (0 = no test), .y the draw's own opacity, .z Blend, .w they are eyes
        Vector4f how;
        u32 bound[4]; // .x a bit per map that has landed
        Vector4f eyes[4]; // Right and up of the first and of the second (OwEyeDesc).
    };
    /// How a draw goes over what is there (ow_material.slang's kBlend...).
    enum class Blend : u8 {
        Solid,
        Alpha,
        Add,
        Premultiplied,
        Tint,      ///< What a tint leaves of the colours behind,
        TintLight, ///< and then its light on top: two draws of one surface.
    };
    static Blend BlendOf(const OwSurface& surface);
    struct PsoKey {
        /// The graph that draws it, null for the families' shaders.
        const io::OwGraph* graph = nullptr;
        gfx::Format rtv = gfx::Format::Unknown;
        gfx::Format dsv = gfx::Format::Unknown;
        gfx::Format extra0 = gfx::Format::Unknown;
        gfx::Format extra1 = gfx::Format::Unknown;
        gfx::Format extra2 = gfx::Format::Unknown;
        u32 extraRtvCount = 0;
        u32 layoutId = 0;
        u32 stride = 0;
        bool skinned = false;
        Blend blend = Blend::Solid;
        bool twoSided = false;
        /// The faces turned away and no others.
        bool backFaces = false;
        /// The G-buffer entry: an opaque draw while the pass binds the
        /// linear-depth and normal attachments.
        bool mrt = false;
        /// Into OwGBuffer's targets.
        bool gbuffer = false;
        /// There, over what they hold: OwDecalDesc::changes.
        u32 decal = 0;
        /// A key-light shadow caster: depth only, into the map.
        bool caster = false;
        /// A debug view: a channel of the material in the colour's place.
        bool debug = false;

        auto operator<=>(const PsoKey&) const = default;
    };

    gfx::PipelineHandle GetOrBuildPso(const PsoKey& key);
    bool ResolveSkinned(const render_detail::RenderableView& view, const model::GPUGeoset& geo,
                        gfx::BufferHandle& outPalette) const;
    /// The cube at @p path, Invalid until it lands.
    gfx::TextureHandle Reflections(const std::string& path);
    /// Whether the G-buffer has what the decal of @p item lies on. Else it goes over
    /// that as a sheet, when it is lit.
    bool GroundIsDeferred(const render_detail::DrawItem& item, const OwSurface& decal) const;
    static const OwSurfaceTable* TableOf(const render_detail::RenderableView& view);
    /// Surface @p i of @p view, or what stands in for it where its graph has no shader;
    /// null for none.
    const OwSurface* SurfaceOf(const render_detail::RenderableView& view, u32 i) const;
    gfx::ShaderHandle GraphShader(const io::OwGraph& graph, OwShaders::Entry entry) const;
    /// By the game's program into the open pass, one of its fills or the scene's;
    /// false where it does not draw @p surface there.
    bool DrawGame(const render_detail::DrawItem& item, const OwSurface& surface, bool scene);
    /// Whether the game's program draws @p surface over the lit scene.
    bool GameDrawsOver(const OwSurface& surface) const;
    OwGBuffer::SceneTarget SceneTarget() const;
    /// Whether the G-buffer's one lookup for skins is @p surface's, which it becomes
    /// where there is none yet.
    bool TakeSkinTable(gfx::TextureHandle table);

    RenderService& rs_;
    bool initTried_ = false;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsSkinned_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psMrt_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psGBuffer_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psDecal_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psCaster_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psDebug_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsOverlay_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsOverlaySkinned_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsLights_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psLights_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle passCb_ = gfx::BufferHandle::Invalid;
    /// The casters' pass constants, apart from the scene's: both are written
    /// in one frame, and neither rings.
    gfx::BufferHandle casterPassCb_ = gfx::BufferHandle::Invalid;
    gfx::TextureHandle noPatterns_ = gfx::TextureHandle::Invalid; ///< An array, for want of one.
    gfx::BufferHandle drawCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle materialCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle debugCb_ = gfx::BufferHandle::Invalid;
    gfx::TextureHandle shadowMap_ = gfx::TextureHandle::Invalid;
    /// Bound where the map is off: the programs declare it either way.
    gfx::TextureHandle shadowFallback_ = gfx::TextureHandle::Invalid;
    /// What this pass's colour draws sample: the map, or the fallback.
    gfx::TextureHandle passShadow_ = gfx::TextureHandle::Invalid;
    std::string reflectionsPath_;
    assets::AssetClaim reflections_;
    gfx::TextureHandle passReflections_ = gfx::TextureHandle::Invalid;
    std::map<PsoKey, gfx::PipelineHandle> psos_;
    mutable OwShaders shaders_; ///< Opened as they are asked for.
    /// How far the scene is, in the renderer's units, which some graphs ask; Invalid
    /// where the frame has not copied it.
    gfx::TextureHandle passSceneDepth_ = gfx::TextureHandle::Invalid;
    OwGBuffer gbuffer_;
    OwGameGBuffer game_;
    Fill fill_ = Fill::OurSolids;
    bool gameFills_ = false; ///< This frame's G-buffer.
    /// What the frame's G-buffer took, a geoset and its surface, which the scene
    /// pass leaves.
    std::set<std::pair<const model::GPUGeoset*, u32>> deferred_;
    /// The skins' lookup the light pass binds: the first one drawn. A skin with
    /// another is lit as it is drawn.
    gfx::TextureHandle skinTable_ = gfx::TextureHandle::Invalid;
    core::DebugFrame passDebug_;
    core::DebugTargetInfo passDebugTarget_;
};

} // namespace whiteout::flakes::renderer::profiles::overwatch

#pragma once

// ============================================================================
// D4StandardShading — Diablo IV's route A, the opaque families (P5.4).
//
// The host half of d4_standard.slang, d4_layered.slang and d4_vfx.slang: each
// surface's D4MaterialBlock (the actor, environment, layered and VFX programs'
// maps and values, design §3.7) through the
// G-buffer's quantisation and the deferred lights' BRDF (§3.8), lit forward by
// D4LightRig, the sun through its key-light map. Shaped on D2rStandardShading:
// its own engine shaders, constant buffers and PSO cache, the casters it draws
// into the map, and the G-buffer twin an opaque draw writes for GTAO.
// ============================================================================

#include "core/surface_vocabulary.h"
#include "core/vertex_layout.h"
#include "gfx/gfx.h"
#include "renderer/profiles/diablo4/d4_light_rig.h"
#include "renderer/profiles/diablo4/d4_material_block.h"
#include "shading/shading_model.h"
#include "whiteout/flakes/types.h"

#include <map>
#include <memory>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
}
namespace whiteout::flakes::renderer::effects {
struct D4WorldLight;
}

namespace whiteout::flakes::renderer::profiles::diablo4 {

class D4GameDisplay;
class D4GameForward;
class D4GameGBuffer;
class D4GameLights;
class D4GameRipples;
class D4GameScreenVectors;
struct D4Surface;
class D4SurfaceTable;

/// @brief A pass's blend target as the device takes it.
gfx::BlendDesc D4PassBlend(const D4Blend& blend);

class D4StandardShading final : public shading::IShadingModel {
public:
    static constexpr i32 kShadowResolution = 2048;
    /// The pixel texture slot the key light's map is sampled at, past the
    /// material's bindings.
    static constexpr u32 kShadowSlot = kD4Bindings;
    /// The effects' lights a pass shades with, each in kLocalLightRows rows
    /// (d4_standard.slang's D4LocalLight).
    static constexpr u32 kLocalLights = 16;
    static constexpr u32 kLocalLightRows = 5;

    explicit D4StandardShading(RenderService& rs);
    ~D4StandardShading() override;

    D4StandardShading(const D4StandardShading&) = delete;
    D4StandardShading& operator=(const D4StandardShading&) = delete;

    /// @brief Create the shaders and constant buffers. Idempotent; a no-op
    ///        before the device exists.
    void Init();

    /// @brief Destroy every GPU object while the device is still alive —
    ///        called from RenderPipeline::CleanupGFX, never the destructor.
    void ReleaseGpu();

    /// @brief The key light's depth map, made on first ask; the pipeline's
    ///        D4 shadow pass draws the casters into it.
    gfx::TextureHandle ShadowMap();

    /// @brief Route B's G-buffer, whose surfaces this model's colour passes
    ///        leave alone.
    D4GameGBuffer& Game() {
        return *game_;
    }
    /// @brief Route B's lights over that G-buffer.
    D4GameLights& GameLights() {
        return *gameLights_;
    }
    /// @brief Route B's tone map.
    D4GameDisplay& GameDisplay() {
        return *gameDisplay_;
    }
    /// @brief The forward pass through the module's slots, route A's
    ///        particles' where it carries them.
    D4GameForward& GameForward() {
        return *gameForward_;
    }
    /// @brief The field the water's ripples are drawn into and read from.
    D4GameRipples& Ripples() {
        return *ripples_;
    }
    /// @brief The targets of the effects that move the scene, which the
    ///        Distortion pass draws them into.
    D4GameScreenVectors& ScreenVectors() {
        return *screenVectors_;
    }
    /// @brief The surface @p item draws; null when its actor has none.
    static const D4Surface* SurfaceOf(const render_detail::DrawItem& item);
    /// @brief The placed lights a pass shades with: the weather's point light
    ///        at the first player's place, then the effects', by actor and
    ///        start order, each with a radius and a colour; kLocalLights at most.
    std::vector<effects::D4WorldLight> LocalLights() const;

    core::ShadingModelId Id() const override {
        return core::ShadingModelId::D4Standard;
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

    // Mirrors of d4_standard.slang's constant buffers, matrices transposed;
    // the particle program (D4ParticleShading) binds them too.
    struct alignas(16) D4PassCb {
        Matrix44f view;
        Matrix44f projection;
        Vector4f cameraPosWS;
        Vector4f depthAxis;
        Vector4f sunDir;
        Vector4f sunColor;
        Vector4f actorLights[8]; // the heroes' two, then the monsters': toward it, its colour
        Vector4f ambient[3];     // D4LightRig::ambient
        Vector4f exposure;       // .x the tone map's exposure
        Matrix44f shadowMatrix; // world to the key light's map
        Vector4f shadowParams;  // .x on, .y one texel in UV, .z the normal offset
        u32 splitSum[kD4SplitSumSize * kD4SplitSumSize]; // D4SplitSumTable
        Vector4f localInfo; // .x how many lights `locals` holds
        Vector4f locals[kLocalLights * kLocalLightRows];
    };
    struct alignas(16) D4DrawCb {
        Matrix44f world;
        Vector4f params0; // .x 1 the heroes' lights reach it, 2 the monsters', .y alpha scale, .w blended
        // CBActor rows 26..57, the actor's dyes (P5.5); row 0's .w <= 0 turns
        // them off. With the draw: D3D12 has four CB slots a stage.
        Vector4f dye[30];
        Vector4f roughness[2];
    };

private:
    struct PsoKey {
        gfx::Format rtv = gfx::Format::Unknown;
        gfx::Format dsv = gfx::Format::Unknown;
        gfx::Format extra0 = gfx::Format::Unknown;
        gfx::Format extra1 = gfx::Format::Unknown;
        gfx::Format extra2 = gfx::Format::Unknown;
        u32 extraRtvCount = 0;
        u32 layoutId = 0;
        u32 stride = 0;
        bool skinned = false;
        bool blended = false;
        bool twoSided = false;
        /// d4_layered.slang's entries.
        bool layered = false;
        /// d4_vfx.slang's entries, blended and depth-written as pass 0 says.
        bool vfx = false;
        D4Blend passBlend;
        bool depthWrite = true;
        /// The G-buffer entry: an opaque draw while the pass binds the
        /// linear-depth and normal attachments.
        bool mrt = false;
        /// Depth alone into the key light's map (psD4ShadowCaster).
        bool caster = false;

        auto operator<=>(const PsoKey&) const = default;
    };

    gfx::PipelineHandle GetOrBuildPso(const PsoKey& key);
    bool ResolveSkinned(const render_detail::RenderableView& view, const model::GPUGeoset& geo,
                        gfx::BufferHandle& outPalette) const;
    static const D4SurfaceTable* TableOf(const render_detail::RenderableView& view);

    RenderService& rs_;
    bool initTried_ = false;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsSkinned_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psMrt_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psLayered_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psLayeredMrt_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsVfx_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsVfxSkinned_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psVfx_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psCaster_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle passCb_ = gfx::BufferHandle::Invalid;
    // The casters' pass, from the light: its own, as the colour pass's is
    // written once a pass and still read.
    gfx::BufferHandle casterPassCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle boundPassCb_ = gfx::BufferHandle::Invalid;
    gfx::TextureHandle shadowMap_ = gfx::TextureHandle::Invalid;
    // 1 x 1, bound while no map was drawn: the slot is declared either way.
    gfx::TextureHandle shadowFallback_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle passShadow_ = gfx::TextureHandle::Invalid;
    gfx::BufferHandle drawCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle materialCb_ = gfx::BufferHandle::Invalid;
    std::map<PsoKey, gfx::PipelineHandle> psos_;
    bool passDrawsSurfaces_ = true;
    std::unique_ptr<D4GameGBuffer> game_;
    std::unique_ptr<D4GameLights> gameLights_;
    std::unique_ptr<D4GameDisplay> gameDisplay_;
    std::unique_ptr<D4GameForward> gameForward_;
    std::unique_ptr<D4GameRipples> ripples_;
    std::unique_ptr<D4GameScreenVectors> screenVectors_;
};

} // namespace whiteout::flakes::renderer::profiles::diablo4

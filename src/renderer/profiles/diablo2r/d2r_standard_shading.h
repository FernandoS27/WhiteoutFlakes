#pragma once

// ============================================================================
// D2rStandardShading — Diablo II Resurrected's IShadingModel, milestone 1.
//
// The host half of d2r_standard.slang: a plain PBR over the game's albedo,
// normal and ORM maps (decoded as `ps_models_p` decodes them), lit by
// D2rLightRig. Shaped on D3StandardShading — its own engine shaders, constant
// buffers and PSO cache — plus HD's G-buffer twin: an opaque draw writes the
// linear depth and view normal GTAO reads. Its surfaces cast the key light's
// shadow map (ShadowRule::D2r), which the pipeline fits and this model owns.
//
// Milestone 2 (D2R's own shading) keeps the surface table, the texture
// binding, the constant buffers and the rig, and changes the shader's body.
// ============================================================================

#include "core/surface_vocabulary.h"
#include "core/vertex_layout.h"
#include "gfx/gfx.h"
#include "shading/shading_model.h"
#include "whiteout/flakes/types.h"

#include <map>
#include <memory>

namespace whiteout::flakes::io {
struct D2rHairTable;
}

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::renderer::profiles::diablo2r {

struct D2rSurface;
class D2rSurfaceTable;

class D2rStandardShading final : public shading::IShadingModel {
public:
    explicit D2rStandardShading(RenderService& rs) : rs_(rs) {}
    ~D2rStandardShading() override;

    D2rStandardShading(const D2rStandardShading&) = delete;
    D2rStandardShading& operator=(const D2rStandardShading&) = delete;

    /// @brief Create the shaders and constant buffers. Idempotent; a no-op
    ///        before the device exists.
    void Init();

    /// @brief Destroy every GPU object while the device is still alive —
    ///        called from RenderPipeline::CleanupGFX, never the destructor.
    void ReleaseGpu();

    core::ShadingModelId Id() const override {
        return core::ShadingModelId::D2rStandard;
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

    /// The key light's map: one 2048 slice, as the game's default quality
    /// draws it at (its resolution was not found in the client).
    static constexpr i32 kShadowResolution = 2048;
    /// @brief The key light's depth target, made on first use; Invalid
    ///        before the device exists.
    gfx::TextureHandle ShadowMap();

private:
    static constexpr u32 kMaxEffectLights = 16;
    // Mirrors of d2r_standard.slang's constant buffers, matrices transposed.
    struct alignas(16) D2rPassCb {
        Matrix44f view;
        Matrix44f projection;
        Vector4f cameraPosWS;
        Vector4f depthAxis;
        Vector4f keyDir;
        Vector4f keyColor;
        Vector4f fillDir;
        Vector4f fillColor;
        Vector4f backDir;
        Vector4f backColor;
        Vector4f skyColor;
        Vector4f groundColor;
        Vector4f effectLightInfo;
        Vector4f effectLightPos[kMaxEffectLights];
        Vector4f effectLightColor[kMaxEffectLights];
        Vector4f effectLightFalloff[kMaxEffectLights];
        Matrix44f shadowMatrix;
        Vector4f shadowParams; // .x on, .y tap spacing in UV, .z normal offset
    };
    struct alignas(16) D2rDrawCb {
        Matrix44f world;
        Vector4f params0; // .x alpha threshold, .y alpha scale, .z two-sided, .w emissive
        Vector4f params1; // .x albedo, .y normal, .z ORM bound; .w blended
        Vector4f params2; // hair: .x RootInfluence, .y HeightInfluence, .z Thickness, .w Diffuse
        Vector4f params3; // hair: .x Specular, .y HRT bound, .z flow bound, .w the blended twin
        Vector4f params4; // .x an item's colour, `tint`
        Vector4f tint[6]; // models::d2r::ColorTransform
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
        bool skinned = false;
        bool blended = false;
        bool twoSided = false;
        /// The G-buffer entry: an opaque draw while the pass binds the
        /// linear-depth and normal attachments.
        bool mrt = false;
        /// An object effect's surface: its material's output mode (d2r_fx.slang's
        /// numbering); 0xFF for the model's own.
        u8 fxMode = 0xFF;
        /// And its VertexDisplacement: the vertex programs that push the mesh.
        bool fxDisplaced = false;
        /// A hair surface whose table is on the GPU: the hair program.
        bool hair = false;
        /// A key-light shadow caster: depth only, into the map.
        bool caster = false;

        auto operator<=>(const PsoKey&) const = default;
    };

    // d2r_standard.slang's D2rFxMeshData.
    struct alignas(16) D2rFxMeshCb {
        Vector4f baseST, blendST, bmaskST, amaskST, contrib, distBST, distMST, cursors, dissolveST, color, misc;
        i32 modes[4];
        i32 maskFlags[4];
        i32 features[4];
        i32 features2[4];
        i32 fresnel[4];
        Vector4f displaceST;
        Vector4f displace; // .x the push in the mesh's units, .y on
    };

    gfx::PipelineHandle GetOrBuildPso(const PsoKey& key);
    /// @p table as a 64-layer array, uploaded on its first draw.
    gfx::TextureHandle HairTableTexture(const std::shared_ptr<const io::D2rHairTable>& table);
    /// An object effect's surface, drawn with what its effect drew this frame.
    void DrawFx(const render_detail::DrawItem& item, const model::GPUGeoset& geo, i32 fxEffect);
    /// A surface into the key light's map, cut where its colour draw cuts.
    void DrawCaster(const render_detail::DrawItem& item, const model::GPUGeoset& geo, const D2rSurface& surf);
    bool ResolveSkinned(const render_detail::RenderableView& view, const model::GPUGeoset& geo,
                        gfx::BufferHandle& outPalette) const;
    static const D2rSurfaceTable* TableOf(const render_detail::RenderableView& view);

    RenderService& rs_;
    bool initTried_ = false;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsSkinned_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsFx_ = gfx::ShaderHandle::Invalid;        ///< a displaced tracked mesh's
    gfx::ShaderHandle vsFxSkinned_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psMrt_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psFx_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psHair_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psHairMrt_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psCaster_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle fxCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle passCb_ = gfx::BufferHandle::Invalid;
    /// The casters' pass constants, apart from the scene's: both are written
    /// in one frame, and neither rings.
    gfx::BufferHandle casterPassCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle boundPassCb_ = gfx::BufferHandle::Invalid;
    gfx::TextureHandle shadowMap_ = gfx::TextureHandle::Invalid;
    /// Bound where the map is off: the programs declare it either way.
    gfx::TextureHandle shadowFallback_ = gfx::TextureHandle::Invalid;
    /// What this pass's colour draws sample: the map, or the fallback.
    gfx::TextureHandle passShadow_ = gfx::TextureHandle::Invalid;
    gfx::BufferHandle drawCb_ = gfx::BufferHandle::Invalid;
    std::map<PsoKey, gfx::PipelineHandle> psos_;
    struct HairTableGpu {
        std::shared_ptr<const io::D2rHairTable> table; ///< Held so the key stays unique.
        gfx::TextureHandle texture = gfx::TextureHandle::Invalid;
    };
    std::map<const io::D2rHairTable*, HairTableGpu> hairTables_;
    bool passDrawsSurfaces_ = true;
};

} // namespace whiteout::flakes::renderer::profiles::diablo2r

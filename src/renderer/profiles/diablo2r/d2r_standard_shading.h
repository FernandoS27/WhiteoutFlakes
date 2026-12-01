#pragma once

// ============================================================================
// D2rStandardShading — Diablo II Resurrected's IShadingModel, milestone 1.
//
// The host half of d2r_standard.slang: a plain PBR over the game's albedo,
// normal and ORM maps (decoded as `ps_models_p` decodes them), lit by
// D2rLightRig. Shaped on D3StandardShading — its own engine shaders, constant
// buffers and PSO cache — plus HD's G-buffer twin: an opaque draw writes the
// linear depth and view normal GTAO reads.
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

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::renderer::profiles::diablo2r {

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

private:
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
        Vector4f skyColor;
        Vector4f groundColor;
    };
    struct alignas(16) D2rDrawCb {
        Matrix44f world;
        Vector4f params0; // .x alpha threshold, .y alpha scale, .z two-sided, .w emissive
        Vector4f params1; // .x albedo, .y normal, .z ORM bound; .w blended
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

        auto operator<=>(const PsoKey&) const = default;
    };

    gfx::PipelineHandle GetOrBuildPso(const PsoKey& key);
    bool ResolveSkinned(const render_detail::RenderableView& view, const model::GPUGeoset& geo,
                        gfx::BufferHandle& outPalette) const;
    static const D2rSurfaceTable* TableOf(const render_detail::RenderableView& view);

    RenderService& rs_;
    bool initTried_ = false;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsSkinned_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psMrt_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle passCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle drawCb_ = gfx::BufferHandle::Invalid;
    std::map<PsoKey, gfx::PipelineHandle> psos_;
    bool passDrawsSurfaces_ = true;
};

} // namespace whiteout::flakes::renderer::profiles::diablo2r

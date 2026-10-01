#pragma once

// ============================================================================
// M2CombinerShading — the WoW `.m2` surface path.
//
// One draw per `.skin` batch. The batch names its shaders (m2_shader_select.h)
// and its material names its state (m2_material.h); both were resolved into
// M2SurfaceTable at load, so this file is binding and nothing else.
//
// Owns its shaders, constant buffers and PSO cache rather than going through
// BlsPsoBuilder, for the reason unlit_shading.h states: `bls::PsoRequest`
// requires a `const BlsProgram*`, engine shaders never enter a `.bls`, and
// producing a bundle needs WDX_BUILD_WC3_SHADERS — mutually exclusive with the
// WDX_USE_PREBUILT_SHADERS that CI and every fresh clone build with.
// ============================================================================

#include "core/surface_vocabulary.h"
#include "core/vertex_layout.h"
#include "gfx/gfx.h"
#include "m2_lighting.h"
#include "wow_light_buffer.h"
#include "wow_shadow.h"
#include "m2_material.h"
#include "m2_shader_select.h"
#include "m2_surface_table.h"
#include "shading/shading_model.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <map>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief The model's own alpha, what BeginDraw gates the pass and the cull on
///        (12.1's alpha2), kept apart from a batch's element alpha as the client
///        keeps them.
f32 ModelAlpha(const render_detail::RenderableView& view, const model::GPUGeoset& geo);

class M2CombinerShading final : public shading::IShadingModel {
public:
    explicit M2CombinerShading(RenderService& rs) : rs_(rs) {}
    ~M2CombinerShading() override;

    M2CombinerShading(const M2CombinerShading&) = delete;
    M2CombinerShading& operator=(const M2CombinerShading&) = delete;

    /// @brief Create the 51 shaders and the two constant buffers. Idempotent,
    ///        and a no-op before the device exists.
    void Init();

    /// @brief Destroy every GPU object while the device is still alive — the
    ///        same ordered teardown UnlitShading documents.
    void ReleaseGpu();

    core::ShadingModelId Id() const override {
        return core::ShadingModelId::M2Combiners;
    }
    bool IsAvailable() const override;

    bool BeginPass(const core::PassContext& ctx,
                   const render_detail::CollectedDrawLists& lists) override;
    void Draw(const render_detail::DrawItem& item, const core::PassContext& ctx) override;

    core::SurfaceClass Classify(const render_detail::RenderableView& view,
                                const model::GPUGeoset& geo) const override;
    core::SurfaceClass ClassifySurface(const render_detail::RenderableView& view,
                                       const model::GPUGeoset& geo, u32 surface) const override;
    void M2SortKeys(const render_detail::RenderableView& view, const model::GPUGeoset& geo,
                    u32 surface, const render_detail::M2SortInputs& in,
                    render_detail::M2SortKey& key) const override;

    core::VertexNeeds Needs(u32 surface) const override;

    i32 SelectLights(bls::FrameInputs& frame, const bls::LightingContext& lighting,
                     const Matrix44f& viewMat, const Vector3f& surfaceWS) const override;

    core::EmitMask Emits(u32 surface, core::PassSlot pass) const override;

    std::span<const core::SurfaceParamDecl> Params() const override {
        return {};
    }

    /// @brief 12.1's casters for one cascade (M2_FLAGS_RE.md §5.1h), inside its
    ///        layer's depth pass: each `.m2` actor's shadow batches for the
    ///        sections it draws this frame, unless its caster box misses
    ///        @p cascade (RenderModel::casterMin). @p lightView takes renderer
    ///        units.
    void DrawShadowCasters(const render_detail::CollectedDrawLists& lists,
                           const Matrix44f& lightView, const WowCascade& cascade);

private:
    // Mirrors `WowLightBlock` in wow_light.slang.
    struct alignas(16) LightBlockCb {
        Vector4f sky;
        Vector4f horizon;
        Vector4f ground;
        Vector4f direction;
        Vector4f position;
        Vector4f attenuation;
        Vector4f diffuse;
    };
    // Mirrors `WowFogSet` in wow_light.slang.
    struct alignas(16) FogCb {
        Vector4f reg[kWowFogLayers * 14];
        Vector4f frame; // .xyz the camera, renderer units; .w yards per unit
        Vector4f count; // .x the records in use
    };
    /// The zone's fog records for this pass's camera, or its interior record.
    FogCb FogFor(const core::PassContext& ctx, bool interior = false) const;
    /// Renderer units per yard. The active profile's, not the pass's: the
    /// transparent scene's context carries no profile.
    f32 UnitsPerYard() const;

    /// @p lighting with @p ambientAdd joining its three ambients.
    static LightBlockCb LightBlockFor(const M2LocalLighting& lighting, const Vector3f& ambientAdd);
    /// This pass's light buffer, or black where there is none.
    gfx::TextureHandle LightBufferOrBlack() const;

    // Mirror `M2PassData` / `M2DrawData` in m2_combiners.slang. Matrices are
    // uploaded transposed, matching the row-vector convention every shader here
    // uses.
    struct alignas(16) M2PassCb {
        Matrix44f view;
        Matrix44f projection;
        Vector4f cameraPosWS;
        FogCb fog;
        FogCb interiorFog;
        Vector4f viewAxis; // the depth copy's: depth = dot(p, xyz) + w
        Vector4f clusterCount;
        Vector4f clusterPos[kWowClusterLights];   // .xyz world, .w attenuation start
        Vector4f clusterColor[kWowClusterLights]; // .rgb colour, .w 1/(end − start)
        Vector4f clusterOuter[kWowClusterLights]; // WowLightRows' other four
        Vector4f clusterShape[kWowClusterLights];
        Vector4f clusterAxis[kWowClusterLights];
        Vector4f clusterCone[kWowClusterLights];
        Vector4f shadowRows[47]; // 12.1's cb9: WowBuildShadowMaskBlock's rows 0-46
        Vector4f aoParams;       // .x 12.1's k
    };

    struct alignas(16) M2DrawCb {
        Matrix44f world;
        Matrix44f texMtx0;
        Matrix44f texMtx1;
        Vector4f elementColor;
        Vector4f unitWeights;
        Vector4f params; // .x M2ShaderBlend, .y fogMode, .z lit, .w env mode
        LightBlockCb light;
        Vector4f vertexMode; // .x bone-wind mode, .y light source: 1 buffer, 2 clusters
        Vector4f soft;       // .x on, .y scale per renderer unit, .z exponent, .w fog strength
        Vector4f edgeFade;   // M2Surface::edgeFade
        Vector4f tabard[3];  // kM2DefaultTabardColors
        Vector4f fogSource;  // .x 1: the interior record (M2SurfaceTable::InteriorFog)
    };

    // Everything baked into a pipeline. `blend` and `materialFlags` are here
    // rather than the derived states themselves because they are what *decides*
    // those states — keying on the inputs keeps the key small and makes two
    // batches with the same material share a PSO.
    struct PsoKey {
        gfx::Format rtv = gfx::Format::Unknown;
        gfx::Format dsv = gfx::Format::Unknown;
        gfx::Format extra0 = gfx::Format::Unknown;
        gfx::Format extra1 = gfx::Format::Unknown;
        gfx::Format extra2 = gfx::Format::Unknown;
        u32 extraRtvCount = 0;
        u32 layoutId = core::VertexLayoutCache::kWc3Interleaved;
        u32 stride = 0;
        u8 vsIndex = 0;
        u8 psIndex = 0;
        u8 blend = 0;
        u16 materialFlags = 0;
        bool mirrored = false;
        /// The debug entry in place of the combiner.
        bool debug = false;
        /// 12.1's depth-stencil row (M2DepthRow).
        u8 depthRow = 0;
        /// A prepass draw: 12.1's prepass program, laying the surface's depth.
        bool normals = false;

        auto operator<=>(const PsoKey&) const = default;
    };

    gfx::PipelineHandle GetOrBuildPso(const PsoKey& key);

    // Mirrors `M2DecalData` in m2_decal.slang.
    struct alignas(16) M2DecalCb {
        Matrix44f boxToWorld;
        Matrix44f viewProj;
        Matrix44f invViewProj;
        Matrix44f worldToModel;
        Matrix44f texMtx0;
        Matrix44f texMtx1;
        Matrix44f viewToWorld;
        Vector4f cameraPos;
        Vector4f viewAxis;
        Vector4f viewport;
        Vector4f clipSize;
        Vector4f planeU;
        Vector4f planeV;
        Vector4f color;
        Vector4f params; // .x texture gain, .y additive, .z lit
        LightBlockCb light;
        Vector4f fogMode; // M2DecalFog: .x the fog mode, .y 1 for blend 7, .z strength
        FogCb fog;
    };

    struct DecalPsoKey {
        gfx::Format rtv = gfx::Format::Unknown;
        gfx::Format dsv = gfx::Format::Unknown;
        gfx::Format extra0 = gfx::Format::Unknown;
        gfx::Format extra1 = gfx::Format::Unknown;
        gfx::Format extra2 = gfx::Format::Unknown;
        u32 extraRtvCount = 0;
        u8 blend = 0;
        bool paintsModels = false;

        auto operator<=>(const DecalPsoKey&) const = default;
    };

    gfx::PipelineHandle GetOrBuildDecalPso(const DecalPsoKey& key);

    /// @brief A `flags2 & 2` batch in the Decals pass: its box, projected
    ///        through the depth copy (M2_FLAGS_RE.md §5.1a).
    void DrawDecal(const render_detail::DrawItem& item, const M2Surface& surf,
                   const M2SurfaceTable& table, const model::GPUGeoset& geo,
                   const core::PassContext& ctx);

    // Mirrors `M2ProjectedData` in m2_projected.slang.
    struct alignas(16) M2ProjectedCb {
        Matrix44f viewProj;
        Matrix44f texMtx0;
        Matrix44f texMtx1;
        Vector4f rect;
        Vector4f ground;
        Vector4f planeU;
        Vector4f planeV;
        Vector4f planeW;
        Vector4f color;
        Vector4f params; // .x program, .y lit, .z M2ShaderBlend
        LightBlockCb light;
        Vector4f fogMode; // .x the blend's fog mode
        FogCb fog;
    };

    struct ProjectedPsoKey {
        gfx::Format rtv = gfx::Format::Unknown;
        gfx::Format dsv = gfx::Format::Unknown;
        gfx::Format extra0 = gfx::Format::Unknown;
        gfx::Format extra1 = gfx::Format::Unknown;
        gfx::Format extra2 = gfx::Format::Unknown;
        u32 extraRtvCount = 0;
        u8 blend = 0;
        u16 materialFlags = 0;

        auto operator<=>(const ProjectedPsoKey&) const = default;
    };

    gfx::PipelineHandle GetOrBuildProjectedPso(const ProjectedPsoKey& key);

    /// @brief A `flags & 4` batch: its receivers redrawn with its textures
    ///        through the projector (M2_FLAGS_RE.md §5.1b). The ground the
    ///        grid stands for is the one receiver the viewer has.
    void DrawProjected(const render_detail::DrawItem& item, const M2Surface& surf,
                       const model::GPUGeoset& geo, const core::PassContext& ctx);

    /// @brief The table for @p view, or null when the actor carries one built
    ///        by another product — which a mixed scene has plenty of.
    static const M2SurfaceTable* TableOf(const render_detail::RenderableView& view);

    RenderService& rs_;
    bool initTried_ = false;

    std::array<gfx::ShaderHandle, static_cast<usize>(M2VertexShader::Count)> vs_{};
    std::array<gfx::ShaderHandle, static_cast<usize>(M2PixelShader::Count)> ps_{};
    gfx::BufferHandle passCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle drawCb_ = gfx::BufferHandle::Invalid;
    gfx::ShaderHandle psDebug_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psNormal_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psPrepassOpaque_ = gfx::ShaderHandle::Invalid;
    // The mesh overlay's vertex stage (shaders/m2_overlay.slang).
    gfx::ShaderHandle vsOverlay_ = gfx::ShaderHandle::Invalid;
    /// DebugViewData at b3, written per draw only while a debug view is on.
    gfx::BufferHandle debugCb_ = gfx::BufferHandle::Invalid;
    gfx::ShaderHandle vsDecal_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psDecal_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle decalCb_ = gfx::BufferHandle::Invalid;
    std::map<DecalPsoKey, gfx::PipelineHandle> decalPsos_;
    gfx::ShaderHandle vsProjected_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psProjected_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle projectedCb_ = gfx::BufferHandle::Invalid;
    std::map<ProjectedPsoKey, gfx::PipelineHandle> projectedPsos_;

    // Ordered rather than hashed: the key is comparable by construction and a
    // model's batch count keeps this in the low hundreds, where the log factor
    // is free and a hash collision cannot bind the wrong pipeline.
    std::map<PsoKey, gfx::PipelineHandle> psos_;

    // The casters' pipelines: the geoset's vertex layout and 12.1's cull.
    struct ShadowPsoKey {
        u32 layoutId = 0;
        u32 stride = 0;
        u8 cull = 0;

        auto operator<=>(const ShadowPsoKey&) const = default;
    };
    gfx::PipelineHandle GetOrBuildShadowPso(const ShadowPsoKey& key);
    gfx::ShaderHandle vsShadow_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psShadow_ = gfx::ShaderHandle::Invalid;
    // A cascade's look and ortho, once per layer: a ring, unlike passCb_.
    gfx::BufferHandle shadowPassCb_ = gfx::BufferHandle::Invalid;
    std::map<ShadowPsoKey, gfx::PipelineHandle> shadowPsos_;

    Matrix44f passView_ = Matrix44f::identity();
    Matrix44f passProj_ = Matrix44f::identity();
    Vector3f passCameraPos_ = {0.0f, 0.0f, 0.0f};
    gfx::TextureHandle passDepthCopy_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle passSoftDepth_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle passNormals_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle passLightBuffer_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle passShadowMask_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle passShadowCascades_ = gfx::TextureHandle::Invalid;
    bool passShadows_ = false;
    core::DebugFrame passDebug_;
    core::DebugTargetInfo passDebugTarget_;

    // Every model's CM2Lighting this pass: in the world the zone's sun is its
    // only light, so they are one, and a batch adds its model's ambient.
    M2LocalLighting passLighting_;
};

} // namespace whiteout::flakes::renderer::profiles::wow

#pragma once

// ============================================================================
// WmoShading — the WoW `.wmo` surface path: one draw per MOBA batch through a
// port of 12.1's `uber` program (wmo_uber.slang).
//
// The batch's 12.1 state word was built into WmoSurfaceTable at load; this
// file turns it into the constants and states `MapObjRender_ApplyMaterial`
// (0x141B48FD0) and `MapObjRender_BuildPipeline` (0x141B16FB0) produce, and
// nothing else. The zone light, the fog records, the light buffer, the shadow
// mask and the cascades are the `.m2` path's, read the same way.
// ============================================================================

#include "core/debug_view.h"
#include "core/surface_vocabulary.h"
#include "gfx/gfx.h"
#include "m2_lighting.h"
#include "shading/shading_model.h"
#include "whiteout/flakes/types.h"
#include "wmo_surface_table.h"
#include "wow_light_buffer.h"
#include "wow_shadow.h"
#include "wow_zone_light.h"

#include <array>
#include <map>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::renderer::profiles::wow {

class WmoShading final : public shading::IShadingModel {
public:
    explicit WmoShading(RenderService& rs) : rs_(rs) {}
    ~WmoShading() override = default;

    WmoShading(const WmoShading&) = delete;
    WmoShading& operator=(const WmoShading&) = delete;

    /// @brief Create the shaders and the constant buffers. Idempotent, and a
    ///        no-op before the device exists.
    void Init();
    void ReleaseGpu();

    core::ShadingModelId Id() const override {
        return core::ShadingModelId::WmoUber;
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

    /// @brief The frame's `.wmo` sun-shadow casters into the bound cascade
    ///        layer (`MapObjRender_DrawShadowCasters` 0x141B48120): every
    ///        caster surface of each placement the lists draw, of the groups
    ///        that touch @p cascade (`ShadowCasters_AddMapObjGroup`
    ///        0x141B8EAC0). @p lightView is the cascade's look taking
    ///        renderer units.
    void DrawShadowCasters(const render_detail::CollectedDrawLists& lists,
                           const Matrix44f& lightView, const WowCascade& cascade);
    std::span<const core::SurfaceParamDecl> Params() const override {
        return {};
    }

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
    // Mirrors `WowFogSet`.
    struct alignas(16) FogCb {
        Vector4f reg[kWowFogLayers * 14];
        Vector4f frame;
        Vector4f count;
    };
    // Mirror `WmoPassData` / `WmoDrawData` in wmo_uber.slang.
    struct alignas(16) PassCb {
        Matrix44f view;
        Matrix44f projection;
        Vector4f cameraPosWS;
        FogCb fog;
        FogCb interiorFog;
        Vector4f viewAxis;
        Vector4f clusterCount;
        Vector4f clusterPos[kWowClusterLights];
        Vector4f clusterColor[kWowClusterLights];
        Vector4f clusterOuter[kWowClusterLights];
        Vector4f clusterShape[kWowClusterLights];
        Vector4f clusterAxis[kWowClusterLights];
        Vector4f clusterCone[kWowClusterLights];
        Vector4f shadowRows[47];
        Vector4f aoParams;
    };
    struct alignas(16) DrawCb {
        Matrix44f world;
        Vector4f texRows[4];
        LightBlockCb light;
        Vector4f light2Sky;
        Vector4f light2Ground;
        Vector4f light2Horizon;
        Vector4f light2Direct;
        i32 material[4];
        i32 uvGen[4];
        Vector4f params;
        Vector4f extensionColor;
        Vector4f source;
    };

    enum class Program : u8 { Forward = 0, Prepass = 1, PrepassOpaque = 2 };

    struct PsoKey {
        gfx::Format rtv = gfx::Format::Unknown;
        gfx::Format dsv = gfx::Format::Unknown;
        gfx::Format extra0 = gfx::Format::Unknown;
        gfx::Format extra1 = gfx::Format::Unknown;
        gfx::Format extra2 = gfx::Format::Unknown;
        u32 extraRtvCount = 0;
        u32 layoutId = 0;
        u32 stride = 0;
        u8 blend = 0; ///< EGxBlend
        bool cull = true;
        bool mirrored = false;
        bool depthWrite = true;
        bool debug = false; ///< the debug views' PS
        Program program = Program::Forward;

        auto operator<=>(const PsoKey&) const = default;
    };

    gfx::PipelineHandle GetOrBuildPso(const PsoKey& key);
    gfx::PipelineHandle GetOrBuildShadowPso(u32 layoutId, u32 stride);

    // Mirrors `LiquidDrawData` in wow_liquid.slang.
    struct alignas(16) LiquidCb {
        Matrix44f world;
        Vector4f uvRows[3];
        Vector4f depthRows[3];
        Vector4f anim;
        Vector4f colorA;
        Vector4f colorB;
        Vector4f sunToward;
        Vector4f sunPos;
        Vector4f sunFalloff;
        Vector4f ambient;
        Vector4f direct;
        Vector4f specular;
        Vector4f params;
        Vector4f bumpRows[3];
        Vector4f flowRows[3];
        Vector4f reflection;
        Vector4f bump;
        Vector4f gains;
    };
    struct LiquidPsoKey {
        gfx::Format rtv = gfx::Format::Unknown;
        gfx::Format dsv = gfx::Format::Unknown;
        gfx::Format extra0 = gfx::Format::Unknown;
        gfx::Format extra1 = gfx::Format::Unknown;
        gfx::Format extra2 = gfx::Format::Unknown;
        u32 extraRtvCount = 0;
        u32 layoutId = 0;
        u32 stride = 0;
        bool magma = false;
        bool medium = false; ///< water at `waterDetail` 1

        auto operator<=>(const LiquidPsoKey&) const = default;
    };
    gfx::PipelineHandle GetOrBuildLiquidPso(const LiquidPsoKey& key);

    // Mirrors `DetailDrawData` in wow_detail_doodad.slang.
    struct alignas(16) DetailCb {
        Matrix44f world;
        Vector4f upright[3];
        Vector4f params;
        Vector4f wind;
        Vector4f pusher;
        Vector4f fade;
        Vector4f ramp;
        LightBlockCb light;
        Vector4f source;
        Vector4f cloud[5];
    };
    struct DetailPsoKey {
        gfx::Format rtv = gfx::Format::Unknown;
        gfx::Format dsv = gfx::Format::Unknown;
        gfx::Format extra0 = gfx::Format::Unknown;
        gfx::Format extra1 = gfx::Format::Unknown;
        gfx::Format extra2 = gfx::Format::Unknown;
        u32 extraRtvCount = 0;
        u32 layoutId = 0;
        u32 stride = 0;
        u32 instanceStride = 0;
        u8 mode = 0; ///< WmoSurface::detailMode: 2 additive, else alpha

        auto operator<=>(const DetailPsoKey&) const = default;
    };
    gfx::PipelineHandle GetOrBuildDetailPso(const DetailPsoKey& key);
    /// A group's detail doodads of one kind (wmo_detail_doodads.cpp), instanced.
    void DrawDetailDoodads(const render_detail::DrawItem& item, const core::PassContext& ctx,
                           const WmoSurface& surf, const model::GPUGeoset& geo);
    /// A group liquid (wmo_liquid.cpp): 12.1's `waterDetail` 0 programs.
    void DrawLiquid(const render_detail::DrawItem& item, const core::PassContext& ctx,
                    const WmoSurface& surf, const model::GPUGeoset& geo);
    static const WmoSurfaceTable* TableOf(const render_detail::RenderableView& view);

    /// The colours 12.1's `MapObjRender_ComputeLightColors` (0x141B4A810)
    /// hands a lighting mode: sky, horizon, ground, direct.
    struct ModeColors {
        Vector3f sky{0.0f, 0.0f, 0.0f};
        Vector3f horizon{0.0f, 0.0f, 0.0f};
        Vector3f ground{0.0f, 0.0f, 0.0f};
        Vector3f direct{0.0f, 0.0f, 0.0f};
    };
    ModeColors ColorsFor(WmoLightMode mode, const WmoSurfaceTable& table) const;
    FogCb FogFor(const core::PassContext& ctx, bool interior = false) const;
    f32 UnitsPerYard() const;

    RenderService& rs_;
    bool initTried_ = false;

    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psPrepass_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psPrepassOpaque_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psDebug_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsOverlay_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsShadow_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psShadow_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsLiquidWater_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psLiquidWater_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsLiquidMagma_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psLiquidMagma_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsLiquidProcWater_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psLiquidMediumWater_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsDetail_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psDetail_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle passCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle drawCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle debugCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle shadowPassCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle liquidCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle detailCb_ = gfx::BufferHandle::Invalid;
    std::map<PsoKey, gfx::PipelineHandle> psos_;
    std::map<std::pair<u32, u32>, gfx::PipelineHandle> shadowPsos_; ///< by layout, stride
    std::map<LiquidPsoKey, gfx::PipelineHandle> liquidPsos_;
    std::map<DetailPsoKey, gfx::PipelineHandle> detailPsos_;

    // Captured in BeginPass.
    gfx::TextureHandle passNormals_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle passLightBuffer_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle passShadowMask_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle passShadowCascades_ = gfx::TextureHandle::Invalid;
    bool passShadows_ = false;
    M2LocalLighting passSun_;
    core::DebugFrame passDebug_;
    core::DebugTargetInfo passDebugTarget_;
};

} // namespace whiteout::flakes::renderer::profiles::wow

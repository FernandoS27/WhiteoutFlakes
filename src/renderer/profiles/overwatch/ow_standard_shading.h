#pragma once

// ============================================================================
// OwStandardShading — Overwatch's IShadingModel.
//
// The host half of ow_standard.slang: one PBR over the game's maps, decoded as
// they were measured (specs/OVERWATCH_PLAN.md §3.5), lit by one of the game's own
// maps (io/ow/ow_environment.h) with its sun where the viewer's key light is.
// Not the game's shaders, which are compiled one per material. Shaped on
// D2rStandardShading: its own engine shaders, constant buffers and PSO cache, a
// G-buffer twin for GTAO, and the key light's shadow map, which the pipeline
// fits and this model owns.
// ============================================================================

#include "renderer/assets/asset_claim.h"
#include "core/debug_view.h"
#include "core/surface_vocabulary.h"
#include "gfx/gfx.h"
#include "shading/shading_model.h"
#include "whiteout/flakes/types.h"

#include <map>
#include <string>

namespace whiteout::flakes::io {
struct OwSurfaceDesc;
}
namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::renderer::profiles::overwatch {

struct OwSurface;
class OwSurfaceTable;

/// @brief The sun and a weak light from behind, which parts a model from a dark
///        background. Directions are toward the light, colours linear.
struct OwLightRig {
    Vector3f keyDir{0.0f, 0.0f, 1.0f};
    Vector3f keyColor{0.0f, 0.0f, 0.0f};
    Vector3f backDir{0.0f, 0.0f, 1.0f};
    Vector3f backColor{0.0f, 0.0f, 0.0f};
};
/// @brief The rig for a camera at @p eye looking at @p target, where Diablo II
///        Resurrected's is.
OwLightRig OwViewerLightRig(const Vector3f& eye, const Vector3f& target,
                            const Vector3f& sun = {1.0f, 1.0f, 1.0f});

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

    static constexpr i32 kShadowResolution = 2048;
    /// @brief The key light's depth target, made on first use; Invalid before
    ///        the device exists.
    gfx::TextureHandle ShadowMap();

private:
    // Mirrors of ow_standard.slang's constant buffers, matrices transposed.
    struct alignas(16) PassCb {
        Matrix44f view;
        Matrix44f projection;
        Vector4f cameraPosWS;
        Vector4f depthAxis;
        Vector4f keyDir;
        Vector4f keyColor;
        Vector4f backDir;
        Vector4f backColor;
        Vector4f surroundings; // .x cube bound, .y its roughest mip, .z mean luminance
        Vector4f irradiance[9];
        Matrix44f shadowMatrix;
        Vector4f shadowParams; // .x on, .y texel in UV, .z normal offset
    };
    struct alignas(16) DrawCb {
        Matrix44f world;
        Vector4f maps0;  // bound: .x base colour, .y normal, .z packed, .w occlusion (its UV set)
        Vector4f maps1;  // .x emission (0 none, 1 mask, 2 colour), .y its scale, .z opacity's
                         // source, .w base alpha is occlusion (its UV set)
        Vector4f alpha;  // .x cut-off (0 = no test), .y the draw's own opacity, .z blended, .w kind
        Vector4f values; // .xy UV scale, .z glass reflectance, .w the emission's UV set
        Vector4f extra;  // .xyz bound, .w the kind's switch
        Vector4f kindValues[5];
        Vector4f dyes[24];
        Vector4f dyeKinks;
    };
    /// What the shader reads for the surface's kind alone; @p c already says
    /// which of its maps are bound.
    static void FillKind(DrawCb& c, const io::OwSurfaceDesc& desc);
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
    static const OwSurfaceTable* TableOf(const render_detail::RenderableView& view);

    RenderService& rs_;
    bool initTried_ = false;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsSkinned_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psMrt_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psCaster_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psDebug_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsOverlay_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsOverlaySkinned_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle passCb_ = gfx::BufferHandle::Invalid;
    /// The casters' pass constants, apart from the scene's: both are written
    /// in one frame, and neither rings.
    gfx::BufferHandle casterPassCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle drawCb_ = gfx::BufferHandle::Invalid;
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
    core::DebugFrame passDebug_;
    core::DebugTargetInfo passDebugTarget_;
};

} // namespace whiteout::flakes::renderer::profiles::overwatch

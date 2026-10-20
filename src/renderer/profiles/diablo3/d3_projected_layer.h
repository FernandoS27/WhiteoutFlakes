#pragma once

// ============================================================================
// D3ProjectedLayer — render phase 15, "Projected Additive".
//
// The engine draws every phase-15 pass (blood pools, scorch marks, the rings
// under a spell) into a square layer from a camera looking straight down on
// the hero (`Render_DrawProjectedLayerPrepass` W:0x7452D0), then lays that
// layer over every receiver below it (`Render_CompositeProjectedLayer`
// W:0x748B10). Drawn in place instead, those passes float wherever their
// geometry hangs and, with their depth test ALWAYS, cover whatever stands on
// them. D3_RENDER_AUDIT/re_items.md §1 is the record.
//
// A viewer's ground is the grid (physics/ground_plane.h), so that is the one
// receiver, and while the grid is hidden nothing receives — the rule the
// StarCraft II splats follow. The projector follows the view's focus, as the
// engine's follows the main camera's.
// ============================================================================

#include "gfx/gfx.h"
#include "renderer/profiles/diablo3/d3_core_textures.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::renderer::profiles::diablo3 {

/// @brief The layer's camera, in renderer units and the renderer's conventions.
struct D3Projector {
    Matrix44f view = Matrix44f::identity();
    Matrix44f projection = Matrix44f::identity();
    Vector3f eye = {0.0f, 0.0f, 0.0f};
    /// The box the layer covers, on the ground: its centre, and its half
    /// extents along the projector's right and up.
    Vector3f centre = {0.0f, 0.0f, 0.0f};
    Vector3f halfRight = {0.0f, 0.0f, 0.0f};
    Vector3f halfUp = {0.0f, 0.0f, 0.0f};
};

/// @brief `View_SetupProjectedLayerProjector` (W:0x58E4D0) over @p focus, with
///        the ground at @p groundZ, both in renderer units.
///
/// 500 game units above a point 10 back along both axes from the focus, looking
/// straight down with screen-up along (-1,-1,0); an orthographic box 180 x 144
/// with its depth +-1000 around the eye.
D3Projector D3ProjectorAt(const Vector3f& focus, f32 groundZ);

class D3ProjectedLayer {
public:
    /// The layer's side: the "PMA RT" at the highest graphics quality
    /// (`PostFX_CreateRenderTargets` W:0x74A440 caps it here).
    static constexpr u32 kSize = 2048;

    explicit D3ProjectedLayer(RenderService& rs) : rs_(rs), core_(rs) {}
    ~D3ProjectedLayer() = default;

    D3ProjectedLayer(const D3ProjectedLayer&) = delete;
    D3ProjectedLayer& operator=(const D3ProjectedLayer&) = delete;

    void Init();
    void ReleaseGpu();
    bool IsAvailable() const;

    /// @brief Open the layer's pass, cleared to (0,0,0,1): no colour, and the
    ///        whole of what is below showing through.
    ///
    /// The depth attachment, in @p depthFormat, is there only so the scene's
    /// pipelines draw into it unchanged; phase 15 tests ALWAYS and writes none.
    bool Begin(gfx::IGFXCommandList* cmd, gfx::Format depthFormat);
    void End(gfx::IGFXCommandList* cmd);

    /// @brief The layer onto the ground, inside the scene's own pass.
    void Composite(gfx::IGFXCommandList* cmd, const Matrix44f& viewProj, const D3Projector& p,
                   gfx::Format rtv, u32 extraCount, const gfx::Format* extra, gfx::Format dsv);

private:
    RenderService& rs_;
    D3CoreTextures core_;
    bool initTried_ = false;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    gfx::TextureHandle color_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle depth_ = gfx::TextureHandle::Invalid;
    gfx::Format depthFormat_ = gfx::Format::Unknown;

    gfx::PipelineHandle pso_ = gfx::PipelineHandle::Invalid;
    gfx::Format psoRtv_ = gfx::Format::Unknown;
    gfx::Format psoDsv_ = gfx::Format::Unknown;
    u32 psoExtraCount_ = 0;
    gfx::Format psoExtra_[3] = {};
};

} // namespace whiteout::flakes::renderer::profiles::diablo3

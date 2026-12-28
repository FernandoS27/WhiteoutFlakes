#pragma once

// ============================================================================
// Warcraft III HD's fog over the opaques (`GBuffer::ApplyASSAOAndFog`
// 0x1401AAF00): one full-screen pass over the linear depth, after the ambient
// occlusion and before the transparents. fog.bls draws every style but the
// volumetric one, which has volumetricfog.bls.
// ============================================================================

#include "gfx/gfx.h"
#include "renderer/bls/bls_frame.h"
#include "whiteout/flakes/types.h"

#include <array>

namespace whiteout::flakes::renderer::bls {
class BlsShaderCache;
struct BlsShader;
} // namespace whiteout::flakes::renderer::bls

namespace whiteout::flakes::renderer::profiles::wc3 {

struct Wc3FogView {
    bls::FogParams fog;
    Matrix44f viewLh = Matrix44f::identity();
    Matrix44f projectionLh = Matrix44f::identity();
    i32 width = 0;
    i32 height = 0;
    gfx::TextureHandle linearDepth = gfx::TextureHandle::Invalid;
};

class Wc3FogService {
public:
    Wc3FogService() = default;
    Wc3FogService(const Wc3FogService&) = delete;
    Wc3FogService& operator=(const Wc3FogService&) = delete;

    /// @p spriteVb is the tonemap's full-screen triangle, @p sceneFormat the
    /// HDR scene's.
    void Init(gfx::IGFXDevice& gfx, bls::BlsShaderCache& cache, gfx::BufferHandle spriteVb,
              gfx::Format sceneFormat);
    void Shutdown();

    /// Whether it draws @p fog. False without one, or without its program: the
    /// draws then fog themselves.
    bool Draws(const bls::FogParams& fog) const;

    /// Over @p scene, outside any render pass.
    void Run(gfx::IGFXCommandList* cmd, const Wc3FogView& view, gfx::TextureHandle scene);

private:
    gfx::PipelineHandle Pipeline(i32 mode);

    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::Format sceneFormat_ = gfx::Format::Unknown;
    bls::BlsShader* spriteVs_ = nullptr;
    bls::BlsShader* fogPs_ = nullptr;
    bls::BlsShader* volumetricVs_ = nullptr;
    bls::BlsShader* volumetricPs_ = nullptr;
    gfx::BufferHandle spriteVb_ = gfx::BufferHandle::Invalid; // borrowed
    gfx::BufferHandle clipVb_ = gfx::BufferHandle::Invalid;   // volumetricfog's positions
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    gfx::SamplerHandle pointClamp_ = gfx::SamplerHandle::Invalid;
    std::array<gfx::PipelineHandle, 7> pso_{}; ///< by fog mode
};

} // namespace whiteout::flakes::renderer::profiles::wc3

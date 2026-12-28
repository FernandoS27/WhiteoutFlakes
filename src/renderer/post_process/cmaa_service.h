#pragma once

// ============================================================================
// Warcraft III's anti-aliasing (`GBuffer::ApplyAntiAliasing`,
// `EffectCMAA::Execute`): Intel's CMAA 1 over the finished HDR scene. Four
// half-size full-screen passes, each program at one pixel per 2×2 quad of the
// scene, writing full-size textures. A depth marker keeps the later passes to
// the quads the one before found something in.
// ============================================================================

#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <array>

namespace whiteout::flakes::renderer::bls {
class BlsShaderCache;
struct BlsShader;
} // namespace whiteout::flakes::renderer::bls

namespace whiteout::flakes::renderer::post_process {

class CmaaService {
public:
    CmaaService() = default;
    ~CmaaService() {
        Shutdown();
    }
    CmaaService(const CmaaService&) = delete;
    CmaaService& operator=(const CmaaService&) = delete;

    void Init(gfx::IGFXDevice& gfx, bls::BlsShaderCache& cache);
    void Shutdown();

    /// Whether @p gfx can run it: a pixel program has to write textures.
    static bool Supported(const gfx::IGFXDevice& gfx);
    /// Supported, with the programs in the pack.
    bool IsReady() const {
        return ready_;
    }

    /// Smooths @p scene in place, outside any render pass. False when it could
    /// not, with the scene as it was.
    bool Run(gfx::IGFXCommandList* cmd, gfx::TextureHandle scene, gfx::Format sceneFormat, i32 width,
             i32 height);

private:
    enum Pass : usize { Edge0, Edge1, Combine, Process, PassCount };

    bool EnsurePipelines(gfx::Format sceneFormat);
    bool EnsureTargets(i32 width, i32 height);
    void ReleasePipelines();
    void ReleaseTargets();
    void Blit(gfx::IGFXCommandList* cmd, gfx::PipelineHandle pso, gfx::TextureHandle from,
              gfx::TextureHandle to);
    /// The bindings every one of the four shares, and the draw.
    void DrawPass(gfx::IGFXCommandList* cmd, Pass pass, gfx::TextureHandle colour, gfx::TextureHandle edges);

    gfx::IGFXDevice* gfx_ = nullptr;
    bool ready_ = false;
    gfx::Format workFormat_ = gfx::Format::Unknown;
    gfx::Format sceneFormat_ = gfx::Format::Unknown; ///< the one toScene_ was made for
    i32 width_ = 0;
    i32 height_ = 0;

    bls::BlsShader* vs_ = nullptr; // borrowed from the cache
    std::array<bls::BlsShader*, PassCount> ps_{};
    gfx::ShaderHandle blitVs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle blitPs_ = gfx::ShaderHandle::Invalid;
    std::array<gfx::PipelineHandle, PassCount> pso_{};
    gfx::PipelineHandle toOutput_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle toScene_ = gfx::PipelineHandle::Invalid;

    gfx::BufferHandle triangle_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    gfx::SamplerHandle point_ = gfx::SamplerHandle::Invalid;
    gfx::SamplerHandle linear_ = gfx::SamplerHandle::Invalid;

    gfx::TextureHandle work_ = gfx::TextureHandle::Invalid;     ///< the colours beside an edge
    gfx::TextureHandle output_ = gfx::TextureHandle::Invalid;   ///< the scene, smoothed
    gfx::TextureHandle packed_ = gfx::TextureHandle::Invalid;   ///< half size: each quad's edges
    gfx::TextureHandle refined_ = gfx::TextureHandle::Invalid;  ///< the edges kept, per pixel
    gfx::TextureHandle combined_ = gfx::TextureHandle::Invalid; ///< their four directions, per pixel
    gfx::TextureHandle marker_ = gfx::TextureHandle::Invalid;   ///< half size
};

} // namespace whiteout::flakes::renderer::post_process

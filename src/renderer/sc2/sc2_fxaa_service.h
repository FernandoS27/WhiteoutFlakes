#pragma once

// StarCraft II's anti-aliasing (0x1028306D0, PSAntiAliasing.fx): FXAA over the
// graded picture. The host half of sc2_fxaa.slang. Init and Shutdown as
// Sc2SsaoService.

#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <utility>
#include <vector>

namespace whiteout::flakes::renderer::sc2 {

class Sc2FxaaService {
public:
    /// The picture's own format: the game keeps it at eight bits too.
    static constexpr gfx::Format kPictureFormat = gfx::Format::R8G8B8A8_UNORM;

    Sc2FxaaService() = default;
    Sc2FxaaService(const Sc2FxaaService&) = delete;
    Sc2FxaaService& operator=(const Sc2FxaaService&) = delete;

    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    /// @brief The picture to draw first, or Invalid when the pass cannot run.
    gfx::TextureHandle Picture(i32 width, i32 height);
    /// @brief Draws Picture() smoothed over @p dst, a view of @p format; @p encodes
    ///        when writing to it encodes sRGB.
    void Run(gfx::IGFXCommandList* cmd, gfx::TextureHandle dst, gfx::Format format, gfx::Format depthFormat,
             bool encodes);

private:
    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::SamplerHandle linear_ = gfx::SamplerHandle::Invalid;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    std::vector<std::pair<gfx::Format, gfx::PipelineHandle>> psos_;
    gfx::TextureHandle picture_ = gfx::TextureHandle::Invalid;
    i32 width_ = 0;
    i32 height_ = 0;
};

} // namespace whiteout::flakes::renderer::sc2

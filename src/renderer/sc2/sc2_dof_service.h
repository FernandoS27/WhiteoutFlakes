#pragma once

// StarCraft II's depth of field (0x1028315F0, psdof.fx), which a model camera's
// lens turns on: the scene blended with three blurs of itself by how far out of
// focus each pixel is. The host half of sc2_dof.slang. Init and Shutdown as
// Sc2SsaoService.
//
// The bokeh kind (type 2), which no shipped camera asks for, is drawn as the
// usual one.

#include "gfx/gfx.h"
#include "whiteout/flakes/display.h"
#include "whiteout/flakes/types.h"

#include <array>

namespace whiteout::flakes::renderer::sc2 {

/// Mirrors Sc2DofCB in sc2_dof.slang.
struct Sc2DofConstants {
    f32 window[4] = {};
    f32 lens[4] = {};
    f32 ramp[4] = {};
    f32 size[4] = {};
};
static_assert(sizeof(Sc2DofConstants) == 64);

struct Sc2DofView {
    /// Its distances in scene units.
    CameraFocus focus;
    /// Scene units in one game unit.
    f32 worldScale = 1.0f;
    i32 width = 0;
    i32 height = 0;
    gfx::TextureHandle linearDepth = gfx::TextureHandle::Invalid;
    /// The scene's.
    gfx::Format format = gfx::Format::R16G16B16A16_FLOAT;
};

Sc2DofConstants BuildSc2DofConstants(const Sc2DofView& view);

class Sc2DofService {
public:
    Sc2DofService() = default;
    Sc2DofService(const Sc2DofService&) = delete;
    Sc2DofService& operator=(const Sc2DofService&) = delete;

    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    /// @brief Blurs @p scene in place, outside any render pass. False when
    ///        nothing drew.
    bool Run(gfx::IGFXCommandList* cmd, const Sc2DofView& view, gfx::TextureHandle scene);

private:
    enum Pass : u32 { Scene, Coc, Depth, CocBlur, DepthBlur, Medium, Large, Blend, Copy, PassCount };
    /// Of a quarter of the view's size.
    enum Target : u32 { SceneA, SceneB, LargeA, LargeB, CocA, CocB, DepthA, DepthB, TargetCount };

    static gfx::Format FormatOf(Target target);
    bool Ensure(const Sc2DofView& view);
    void DestroyTargets();
    void DestroyPipelines();

    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    std::array<gfx::ShaderHandle, PassCount> ps_{};
    std::array<gfx::PipelineHandle, PassCount> pso_{};
    std::array<gfx::TextureHandle, TargetCount> targets_{};
    /// Of the scene's size and format; the blend draws there.
    gfx::TextureHandle scratch_ = gfx::TextureHandle::Invalid;
    gfx::SamplerHandle linear_ = gfx::SamplerHandle::Invalid;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    gfx::Format format_ = gfx::Format::Unknown;
    i32 width_ = 0;
    i32 height_ = 0;
};

} // namespace whiteout::flakes::renderer::sc2

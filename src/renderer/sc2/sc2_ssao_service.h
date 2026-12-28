#pragma once

// StarCraft II's ambient occlusion as its Extreme preset draws it (0x102835860,
// psssao.fx): 24 samples a pixel over the prepass' depth and normal, and two
// passes of a blur that keeps to one surface. The host half of sc2_ssao.slang.
// Init, Shutdown and Run as Sc2ScreenMaskService, which reads the result.

#include "gfx/gfx.h"
#include "renderer/sc2/sc2_unproject.h"
#include "whiteout/flakes/types.h"

#include <array>

namespace whiteout::flakes::renderer::sc2 {

/// A CLight's AO params, in game units. The defaults are the core <SLightInfo>'s.
struct Sc2SsaoLight {
    f32 radius = 0.1f;
    f32 fullOcclusion = 0.0f;
    f32 noOcclusion = 0.02f;
    f32 power = 1.97f;
    /// UseSeparateDetailSSAO: a quarter of the samples go to a set of their own.
    bool separateDetail = true;
    f32 detailRadius = 0.023f;
    f32 detailFullOcclusion = 0.0f;
    f32 detailNoOcclusion = 0.015f;
    f32 detailPower = 3.61f;
};

inline constexpr u32 kSc2SsaoSamples = 24;

/// Mirrors Sc2SsaoCB in sc2_ssao.slang.
struct Sc2SsaoConstants {
    f32 unproject[4] = {};
    f32 size[4] = {};
    f32 coarse[4] = {};
    f32 detail[4] = {};
    f32 points[kSc2SsaoSamples][4] = {};
};
static_assert(sizeof(Sc2SsaoConstants) == 64 + 16 * kSc2SsaoSamples);

struct Sc2SsaoView {
    Sc2SsaoLight light;
    /// Of the prepass' projection; its reach in scene units.
    Sc2Unproject lens;
    /// Scene units in one game unit.
    f32 worldScale = 1.0f;
    i32 width = 0;
    i32 height = 0;
    gfx::TextureHandle linearDepth = gfx::TextureHandle::Invalid;
    gfx::TextureHandle normals = gfx::TextureHandle::Invalid;
    /// Where the two passes before the last one draw.
    std::array<gfx::TextureHandle, 2> scratch{};
    /// The scratch's and the result's.
    gfx::Format format = gfx::Format::R8_UNORM;
};

Sc2SsaoConstants BuildSc2SsaoConstants(const Sc2SsaoView& view);

class Sc2SsaoService {
public:
    Sc2SsaoService() = default;
    Sc2SsaoService(const Sc2SsaoService&) = delete;
    Sc2SsaoService& operator=(const Sc2SsaoService&) = delete;

    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    /// @brief The AO into @p dst, outside any render pass; @p dst is
    ///        as the scratch, at the view's size. False when nothing drew.
    bool Run(gfx::IGFXCommandList* cmd, const Sc2SsaoView& view, gfx::TextureHandle dst);

private:
    gfx::PipelineHandle MakePipeline(gfx::ShaderHandle ps, gfx::Format format);

    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psBlur_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle pso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle psoBlur_ = gfx::PipelineHandle::Invalid;
    gfx::Format format_ = gfx::Format::Unknown;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
};

} // namespace whiteout::flakes::renderer::sc2

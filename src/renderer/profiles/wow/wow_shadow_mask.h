#pragma once

// ============================================================================
// WowShadowMaskService — World of Warcraft 12.1's shadow mask
// (`ShadowMask_Render` 0x1419DB8C0, M2_FLAGS_RE.md §5.1h): the prepass, the
// cascades and the AO into the full-size (shadow, AO, exterior, 1) target the
// opaque lists read as t12, darkened under the cloud layers.
// ============================================================================

#include "gfx/gfx.h"
#include "renderer/profiles/wow/wow_shadow.h"

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief What one mask is drawn from.
struct WowShadowMaskView {
    WowShadowMaskBlock block;
    f32 tanHalfFovX = 1.0f;
    f32 tanHalfFovY = 1.0f;
    f32 unitsPerYard = 1.0f;
    i32 width = 0;
    i32 height = 0;
    gfx::TextureHandle normals = gfx::TextureHandle::Invalid;
    gfx::TextureHandle depthCopy = gfx::TextureHandle::Invalid;
    gfx::TextureHandle ambientOcclusion = gfx::TextureHandle::Invalid; ///< read under block[47].x
    gfx::TextureHandle cascades = gfx::TextureHandle::Invalid;
    gfx::TextureHandle fallback = gfx::TextureHandle::Invalid; ///< bound where nothing else is
    /// cb2 (WowBuildCloudBlock) and the three cloud textures, black where a layer is off.
    std::array<Vector4f, 5> clouds{};
    std::array<gfx::TextureHandle, 3> cloudTextures{gfx::TextureHandle::Invalid, gfx::TextureHandle::Invalid,
                                                    gfx::TextureHandle::Invalid};
    gfx::SamplerHandle compare = gfx::SamplerHandle::Invalid;
    gfx::SamplerHandle cloudSampler = gfx::SamplerHandle::Invalid; ///< linear, wrapping
};

class WowShadowMaskService {
public:
    /// 12.1's default RenderFormat, BGRA8Unorm, in the viewer's channel order.
    static constexpr gfx::Format kFormat = gfx::Format::R8G8B8A8_UNORM;

    WowShadowMaskService() = default;
    WowShadowMaskService(const WowShadowMaskService&) = delete;
    WowShadowMaskService& operator=(const WowShadowMaskService&) = delete;

    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    /// @brief The mask into @p dst, outside any render pass. False when nothing
    ///        could draw.
    bool Run(gfx::IGFXCommandList* cmd, const WowShadowMaskView& view, gfx::TextureHandle dst);

private:
    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle pso_ = gfx::PipelineHandle::Invalid;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
};

} // namespace whiteout::flakes::renderer::profiles::wow

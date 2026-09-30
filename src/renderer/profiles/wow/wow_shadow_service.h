#pragma once

// ============================================================================
// WowShadowService — the GPU side of 12.1's shadow map: the frame's cascades
// (wow_shadow.h) and the Depth32Float array they render into, one layer per
// view cascade plus the interior layer (`CSM_CreateShadowMapArray`
// 0x1419DCF70).
// ============================================================================

#include "gfx/gfx.h"
#include "renderer/profiles/wow/wow_shadow.h"

namespace whiteout::flakes::renderer::profiles::wow {

class WowShadowService {
public:
    WowShadowService() = default;
    WowShadowService(const WowShadowService&) = delete;
    WowShadowService& operator=(const WowShadowService&) = delete;

    void Init(gfx::IGFXDevice& gfx);
    void Shutdown();

    /// @brief The frame's cascades, and the array resized to @p settings.
    void Update(const WowShadowView& view, const Vector3f& sunDirection,
                const WowShadowSettings& settings);

    const WowCascades& Cascades() const {
        return cascades_;
    }
    /// @brief The array, `size`² × (cascades + 1); Invalid before an Update.
    gfx::TextureHandle DepthArray() const {
        return depthArray_;
    }
    u32 Size() const {
        return size_;
    }
    u32 Layers() const {
        return layers_;
    }

private:
    gfx::IGFXDevice* gfx_ = nullptr;
    WowCascades cascades_;
    gfx::TextureHandle depthArray_ = gfx::TextureHandle::Invalid;
    u32 size_ = 0;
    u32 layers_ = 0;
};

} // namespace whiteout::flakes::renderer::profiles::wow

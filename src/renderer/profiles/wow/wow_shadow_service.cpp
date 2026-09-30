#include "renderer/profiles/wow/wow_shadow_service.h"

namespace whiteout::flakes::renderer::profiles::wow {

void WowShadowService::Init(gfx::IGFXDevice& gfx) {
    gfx_ = &gfx;
}

void WowShadowService::Shutdown() {
    if (gfx_ && depthArray_ != gfx::TextureHandle::Invalid)
        gfx_->Destroy(depthArray_);
    depthArray_ = gfx::TextureHandle::Invalid;
    size_ = 0;
    layers_ = 0;
    gfx_ = nullptr;
}

void WowShadowService::Update(const WowShadowView& view, const Vector3f& sunDirection,
                              const WowShadowSettings& settings) {
    cascades_ = WowComputeCascades(view, sunDirection, settings);
    const u32 layers = cascades_.count + 1;
    if (!gfx_ || (depthArray_ != gfx::TextureHandle::Invalid && size_ == settings.textureSize &&
                  layers_ == layers))
        return;
    if (depthArray_ != gfx::TextureHandle::Invalid)
        gfx_->Destroy(depthArray_);
    gfx::TextureDesc td{};
    td.width = static_cast<i32>(settings.textureSize);
    td.height = static_cast<i32>(settings.textureSize);
    td.mipLevels = 1;
    td.arraySize = static_cast<i32>(layers);
    td.format = gfx::Format::D32_FLOAT;
    td.usage = gfx::TextureUsage::DepthStencil | gfx::TextureUsage::ShaderResource;
    depthArray_ = gfx_->CreateTexture(td, nullptr);
    size_ = settings.textureSize;
    layers_ = layers;
}

} // namespace whiteout::flakes::renderer::profiles::wow

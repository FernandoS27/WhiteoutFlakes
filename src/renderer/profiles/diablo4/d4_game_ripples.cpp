#include "renderer/profiles/diablo4/d4_game_ripples.h"

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {
// `sub_14070C2D0`: how far over the focus point the eye sits, and the depths
// it sees behind and before it.
constexpr f32 kEyeHeight = 500.0f, kDepth = 1000.0f;
} // namespace

void D4GameRipples::ReleaseGpu() {
    if (auto* dev = device_())
        dev->Destroy(field_);
    field_ = gfx::TextureHandle::Invalid;
}

void D4GameRipples::CameraOver(const Vector3f& focus, Matrix44f& view, Matrix44f& projection) {
    // Looking down -z with +y up, the view's axes are the world's.
    view = Matrix44f::identity();
    view.data[3][0] = -focus.x;
    view.data[3][1] = -focus.y;
    view.data[3][2] = -(focus.z + kEyeHeight);
    projection = Matrix44f::identity();
    projection.data[0][0] = projection.data[1][1] = 2.0f / kSide;
    projection.data[2][2] = -1.0f / (2.0f * kDepth);
    projection.data[3][2] = 0.5f;
}

bool D4GameRipples::Begin() {
    auto* dev = device_();
    if (!dev)
        return false;
    if (field_ == gfx::TextureHandle::Invalid)
        field_ = dev->CreateColorTarget(kTexels, kTexels, kFormat);
    if (field_ == gfx::TextureHandle::Invalid)
        return false;
    auto* cmd = dev->GetImmediateContext();
    const f32 flat[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    cmd->BeginRenderPass(field_, gfx::TextureHandle::Invalid, flat, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(kTexels), static_cast<f32>(kTexels), 0, 1});
    cmd->SetScissor({0, 0, kTexels, kTexels});
    return true;
}

void D4GameRipples::End() {
    device_()->GetImmediateContext()->EndRenderPass();
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

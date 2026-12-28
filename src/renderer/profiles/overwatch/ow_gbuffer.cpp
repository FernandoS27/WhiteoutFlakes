#include "renderer/profiles/overwatch/ow_gbuffer.h"

#include <algorithm>

namespace whiteout::flakes::renderer::profiles::overwatch {

namespace {

// ow_lights.slang's registers after the targets, and ow_light.slang's.
constexpr u32 kDepthSlot = OwGBuffer::kTargets;
constexpr u32 kSkinTableSlot = 5;
constexpr u32 kReflectionsSlot = 14;
constexpr u32 kShadowSlot = 15;

} // namespace

gfx::BlendDesc OwBlend(gfx::BlendFactor src, gfx::BlendFactor dst, u32 channels) {
    gfx::BlendDesc b;
    b.enable = channels != 0;
    b.srcColor = src;
    b.dstColor = dst;
    b.srcAlpha = gfx::BlendFactor::Zero;
    b.dstAlpha = gfx::BlendFactor::One;
    b.channels = static_cast<u8>(channels);
    return b;
}

void OwGBuffer::Destroy(gfx::IGFXDevice& device, Set& set) {
    for (gfx::TextureHandle& t : set.targets)
        if (t != gfx::TextureHandle::Invalid)
            device.Destroy(t);
    if (set.depth != gfx::TextureHandle::Invalid)
        device.Destroy(set.depth);
    set = {};
}

void OwGBuffer::ReleaseGpu(gfx::IGFXDevice& device) {
    for (Set& set : sets_)
        Destroy(device, set);
    for (auto& [formats, pso] : pipelines_)
        if (pso != gfx::PipelineHandle::Invalid)
            device.Destroy(pso);
    pipelines_.clear();
    vsLights_ = psLights_ = gfx::ShaderHandle::Invalid;
}

bool OwGBuffer::Prepare(gfx::IGFXDevice& device, i32 width, i32 height) {
    if (width <= 0 || height <= 0 || psLights_ == gfx::ShaderHandle::Invalid)
        return false;
    if (sets_[current_].width != width || sets_[current_].height != height)
        current_ ^= 1;
    Set& set = sets_[current_];
    if (set.width != width || set.height != height) {
        Destroy(device, set);
        for (u32 i = 0; i < kTargets; ++i)
            set.targets[i] = device.CreateColorTarget(width, height, kFormats[i]);
        gfx::TextureDesc depth{};
        depth.width = width;
        depth.height = height;
        depth.format = kDepthFormat;
        depth.usage = gfx::TextureUsage::DepthStencil | gfx::TextureUsage::ShaderResource;
        set.depth = device.CreateTexture(depth, nullptr);
        if (set.depth == gfx::TextureHandle::Invalid ||
            std::find(set.targets.begin(), set.targets.end(), gfx::TextureHandle::Invalid) != set.targets.end()) {
            Destroy(device, set);
            return false;
        }
        set.width = width;
        set.height = height;
    }
    // Last frame's light pass read them.
    for (u32 slot = 0; slot <= kDepthSlot; ++slot)
        device.GetImmediateContext()->BindShaderResource(gfx::ShaderStage::Pixel, slot,
                                                         gfx::TextureHandle::Invalid);
    return true;
}

void OwGBuffer::Begin(gfx::IGFXDevice& device, bool load) {
    static constexpr f32 kClear[kTargets][4] = {};
    const Set& set = sets_[current_];
    auto* cmd = device.GetImmediateContext();
    if (load)
        cmd->BeginRenderPassLoadMrt(set.targets.data(), kTargets, set.depth, true);
    else
        cmd->BeginRenderPass(set.targets.data(), kTargets, set.depth, kClear, 1.0f, 0);
    cmd->SetViewport({0.0f, 0.0f, static_cast<f32>(set.width), static_cast<f32>(set.height), 0.0f, 1.0f});
    cmd->SetScissor({0, 0, set.width, set.height});
}

void OwGBuffer::End(gfx::IGFXDevice& device) {
    device.GetImmediateContext()->EndRenderPass();
}

void OwGBuffer::Light(gfx::IGFXDevice& device, const SceneTarget& scene, const Inputs& inputs) {
    gfx::PipelineHandle& pso =
        pipelines_[{scene.color, scene.extra[0], scene.extra[1], scene.extra[2], scene.depth}];
    if (pso == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc desc{};
        desc.vs = vsLights_;
        desc.ps = psLights_;
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.depthStencil.depthTest = true;
        desc.depthStencil.depthWrite = true;
        desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
        desc.rtvFormat = scene.color;
        desc.dsvFormat = scene.depth;
        for (u32 i = 0; i < 3; ++i)
            desc.extraRtvFormats[i] = scene.extra[i];
        desc.extraRtvCount = scene.extraCount;
        desc.extraColorWrite = true;
        pso = device.CreateGraphicsPipeline(desc);
        if (pso == gfx::PipelineHandle::Invalid)
            return;
    }
    using Stage = gfx::ShaderStage;
    auto* cmd = device.GetImmediateContext();
    const Set& set = sets_[current_];
    cmd->BindPipeline(pso);
    for (const Stage stage : {Stage::Vertex, Stage::Pixel})
        cmd->BindConstantBuffer(stage, 0, inputs.pass);
    for (u32 i = 0; i < kTargets; ++i)
        cmd->BindShaderResource(Stage::Pixel, i, set.targets[i]);
    cmd->BindShaderResource(Stage::Pixel, kDepthSlot, set.depth);
    cmd->BindShaderResource(Stage::Pixel, kSkinTableSlot, inputs.skinTable);
    cmd->BindShaderResource(Stage::Pixel, kReflectionsSlot, inputs.reflections);
    cmd->BindShaderResource(Stage::Pixel, kShadowSlot, inputs.shadow);
    cmd->BindSampler(Stage::Pixel, 1, inputs.clamp);
    cmd->BindSampler(Stage::Pixel, 3, inputs.shadowCompare);
    cmd->Draw(3);
}

} // namespace whiteout::flakes::renderer::profiles::overwatch

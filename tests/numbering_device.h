#pragma once

// A graphics device for tests of what is held, not of what is drawn.

#include "gfx/gfx.h"

namespace whiteout::flakes::tests {

/// Makes textures and buffers by number; nothing is drawn.
class NumberingDevice final : public gfx::IGFXDevice {
public:
    u64 made = 0;

    gfx::BufferHandle CreateBuffer(const gfx::BufferDesc&, const void*) override {
        return static_cast<gfx::BufferHandle>(++made);
    }
    gfx::TextureHandle CreateTexture(const gfx::TextureDesc&, const void*) override {
        return static_cast<gfx::TextureHandle>(++made);
    }
    gfx::ShaderHandle CreateShader(gfx::ShaderStage, const void*, usize) override { return {}; }
    gfx::PipelineHandle CreateGraphicsPipeline(const gfx::GraphicsPipelineDesc&) override { return {}; }
    gfx::PipelineHandle CreateComputePipeline(const gfx::ComputePipelineDesc&) override { return {}; }
    gfx::SamplerHandle CreateSampler(const gfx::SamplerDesc&) override { return {}; }
    void Destroy(gfx::BufferHandle) override {}
    void Destroy(gfx::TextureHandle) override {}
    void Destroy(gfx::ShaderHandle) override {}
    void Destroy(gfx::PipelineHandle) override {}
    void Destroy(gfx::SamplerHandle) override {}
    gfx::GfxApi GetApi() const override { return gfx::GfxApi::WebGPU; }
    void UpdateBuffer(gfx::BufferHandle, const void*, usize) override {}
    void* MapBuffer(gfx::BufferHandle) override { return nullptr; }
    void UnmapBuffer(gfx::BufferHandle) override {}
    gfx::SwapChainHandle CreateSwapChain(void*, i32, i32, gfx::Format) override { return {}; }
    void ResizeSwapChain(gfx::SwapChainHandle, i32, i32) override {}
    void DestroySwapChain(gfx::SwapChainHandle) override {}
    void Present(gfx::SwapChainHandle) override {}
    void WaitIdle() override {}
    gfx::TextureHandle GetSwapChainBackBuffer(gfx::SwapChainHandle) override { return {}; }
    gfx::TextureHandle GetSwapChainBackBufferLinear(gfx::SwapChainHandle) override { return {}; }
    gfx::Format GetSwapChainFormat(gfx::SwapChainHandle) const override { return {}; }
    gfx::TextureHandle CreateColorTarget(i32, i32, gfx::Format) override { return {}; }
    gfx::TextureHandle CreateDepthTarget(i32, i32, gfx::Format) override { return {}; }
    bool IsTextureSrgb(gfx::TextureHandle) const override { return false; }
    gfx::IGFXCommandList* GetImmediateContext() override { return nullptr; }
    const char* GetDeviceName() const override { return "numbering"; }
    gfx::Format PreferredDepthStencilFormat() const override { return {}; }
};

} // namespace whiteout::flakes::tests

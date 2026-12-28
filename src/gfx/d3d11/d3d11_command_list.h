#pragma once

#include "gfx/gfx.h"

#include <array>

struct ID3D11DepthStencilState;
struct ID3D11DepthStencilView;
struct ID3D11RenderTargetView;

namespace whiteout::flakes::gfx::d3d11 {

class D3D11Device;

class D3D11CommandList final : public IGFXCommandList {
public:
    explicit D3D11CommandList(D3D11Device& device);
    ~D3D11CommandList() override = default;

    void BeginRenderPass(TextureHandle color, TextureHandle depth, const f32 clearColor[4],
                         f32 clearDepth, u8 clearStencil) override;
    void BeginRenderPass(const TextureHandle* colors, u32 colorCount, TextureHandle depth,
                         const f32 (*clearColors)[4], f32 clearDepth, u8 clearStencil) override;
    void BeginRenderPassLoad(TextureHandle color, TextureHandle depth, f32 clearDepth,
                             u8 clearStencil, bool loadDepth) override;
    void BeginRenderPassLoadMrt(const TextureHandle* colors, u32 colorCount, TextureHandle depth,
                                bool loadDepth) override;
    bool SupportsMrtLoad() const override {
        return true;
    }
    bool BeginDepthSlicePass(TextureHandle depth, u32 arraySlice, f32 clearDepth,
                             u8 clearStencil) override;
    bool BeginColorSubresourcePass(const TextureHandle* colors, u32 colorCount, u32 mip,
                                   u32 slice, const f32 (*clearColors)[4]) override;
    void SetPassStorage(std::span<const TextureHandle> textures) override;
    void EndRenderPass() override;

    // GPU profiler zones are Vulkan-only today. Stubs keep the
    // interface uniform; can swap for TracyD3D12* macros if/when we
    // want the d3d backends profiled too.
    void BeginGpuZone(const char* /*name*/) override {}
    void EndGpuZone() override {}

    void SetViewport(const Viewport&) override;
    void SetScissor(const Scissor&) override;
    void SetStencilRef(u32 ref) override;

    void BindPipeline(PipelineHandle) override;

    void BindVertexBuffer(u32 slot, BufferHandle, u32 stride, u32 offset) override;
    void BindIndexBuffer(BufferHandle, Format) override;
    void BindConstantBuffer(ShaderStage, u32 slot, BufferHandle) override;
    void BindShaderResource(ShaderStage, u32 slot, TextureHandle) override;
    void BindShaderResourceMip(ShaderStage, u32 slot, TextureHandle, u32 mip) override;
    void BindShaderResource(ShaderStage, u32 slot, BufferHandle) override;
    void BindUnorderedAccess(u32 slot, BufferHandle) override;
    void BindSampler(ShaderStage, u32 slot, SamplerHandle) override;

    void ClearDepth(TextureHandle depth, f32 clearDepth, u8 clearStencil) override;

    void CopyBuffer(BufferHandle dst, BufferHandle src) override;

    void Draw(u32 vertexCount, u32 firstVertex) override;
    void DrawIndexed(u32 indexCount, u32 firstIndex, i32 baseVertex) override;
    void DrawIndexedInstanced(u32 indexCount, u32 instanceCount, u32 firstIndex, i32 baseVertex,
                              u32 firstInstance) override;
    void Dispatch(u32 gx, u32 gy, u32 gz) override;

private:
    // The pass's targets, with the textures SetPassStorage named beside them.
    void SetTargets(u32 count, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv);

    D3D11Device& device_;
    bool inRenderPass_ = false;
    std::array<TextureHandle, kMaxPixelStorage> passStorage_{};
    // D3D11 sets the reference with the depth-stencil state, so both are kept.
    ID3D11DepthStencilState* depthState_ = nullptr;
    u32 stencilRef_ = 0;
};

} // namespace whiteout::flakes::gfx::d3d11

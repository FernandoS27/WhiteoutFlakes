#pragma once

#include "d3d12_resources.h"
#include "gfx/gfx.h"

#include <array>

namespace whiteout::flakes::gfx::d3d12 {

class D3D12Device;

class D3D12CommandList final : public IGFXCommandList, public INativeDxilCommands {
public:
    explicit D3D12CommandList(D3D12Device& device);
    ~D3D12CommandList() override = default;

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

    INativeDxilCommands* NativeDxil() override {
        return this;
    }
    void SetConstants(u32 reg, BufferHandle, u32 offset) override;
    void SetTexture(u32 reg, TextureHandle) override;
    void SetSampler(u32 reg, SamplerHandle) override;
    void SetStorage(u32 reg, TextureHandle) override;
    void SetStageConstants(ShaderStage, u32 reg, BufferHandle, u32 offset) override;
    void SetStagedTexture(u32 reg, NativeShape, TextureHandle) override;
    void SetStagedBuffer(u32 reg, BufferHandle) override;
    void Reset() override;

    void OnFrameBegin();

    void TransitionBuffer(BufferEntry&, D3D12_RESOURCE_STATES newState);
    void TransitionTexture(TextureEntry&, D3D12_RESOURCE_STATES newState);
    // The view of a texture of one row as a line; 0 where it is none.
    D3D12_CPU_DESCRIPTOR_HANDLE LineViewOf(TextureEntry&);

private:
    void EnsureDescriptorHeapsBound();
    // A draw's tables, from one slice: a heap change mid-list can then only
    // come before any of them is set.
    DescriptorHeapRing::Slice AllocateDescriptors(u32 count);
    void ApplyGraphicsBindings();
    void ApplyComputeBindings();
    // A native pipeline's registers, on its root signature.
    void ApplyNativeBindings(bool compute);
    void ApplyStagedBindings();
    void PromoteSrv(BufferHandle, ShaderStage);
    void PromoteSrv(TextureHandle, ShaderStage);

    D3D12Device& device_;

    bool inRenderPass_ = false;
    bool lastWasCompute_ = false;
    bool haveAnyPipeline_ = false;
    bool native_ = false;
    bool pixelStorage_ = false;
    bool staged_ = false;

    // The heaps last given to SetDescriptorHeaps; either ring can move to a
    // fresh heap mid-list.
    ID3D12DescriptorHeap* boundCbvSrvUavHeap_ = nullptr;
    ID3D12DescriptorHeap* boundSamplerHeap_ = nullptr;

    TextureHandle currentColorRt_{};
    TextureHandle currentDepthRt_{};

    // The open BeginColorSubresourcePass's targets, and the subresource of
    // each that EndRenderPass returns to the shader-read state.
    std::array<TextureHandle, kMaxColorAttachments> subresourceColors_{};
    std::array<UINT, kMaxColorAttachments> subresourceIndices_{};
    u32 subresourceCount_ = 0;

    struct CbvSlot {
        BufferHandle buffer = BufferHandle::Invalid;
    };
    std::array<CbvSlot, kRootCbvsPerStage> cbvVs_{};
    std::array<CbvSlot, kRootCbvsPerStage> cbvPs_{};
    std::array<CbvSlot, kRootCbvsPerStage> cbvCs_{};

    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kSrvsPerStage> srvVs_{};
    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kSrvsPerPixelStage> srvPs_{};
    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kSrvsPerStage> srvCs_{};

    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kUavsForCompute> uavCs_{};
    // SetPassStorage's, until the pass ends.
    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kMaxPixelStorage> uavPs_{};

    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kSamplersPerStage> samplerVs_{};
    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kSamplersPerStage> samplerPs_{};
    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kSamplersForCompute> samplerCs_{};

    // The native registers. Textures are kept by handle: their state is set
    // when a draw or dispatch reads them, by which stage.
    struct NativeCbv {
        BufferHandle buffer = BufferHandle::Invalid;
        u32 offset = 0;
    };
    std::array<NativeCbv, NativeDxilLimits::kConstants> nativeCbv_{};
    std::array<TextureHandle, NativeDxilLimits::kTextures> nativeSrv_{};
    std::array<TextureHandle, NativeDxilLimits::kStorage> nativeUav_{};
    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, NativeDxilLimits::kSamplers> nativeSampler_{};

    // The staged registers, on the same terms: a texture or a buffer.
    struct StagedSrv {
        NativeShape shape = NativeShape::Plane;
        TextureHandle texture = TextureHandle::Invalid;
        BufferHandle buffer = BufferHandle::Invalid;
    };
    std::array<NativeCbv, NativeStagedLimits::kConstants> stagedCbvVs_{};
    std::array<NativeCbv, NativeStagedLimits::kConstants> stagedCbvPs_{};
    std::array<StagedSrv, NativeStagedLimits::kTextures> stagedSrv_{};
};

} // namespace whiteout::flakes::gfx::d3d12

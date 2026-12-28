#pragma once

// IGFXCommandList for Metal. The PIMPL boundary keeps Obj-C / Metal
// state out of this header — the per-frame command buffer + encoder
// pointers live in MetalDeviceState (metal_device_state.h, .mm-only).
// Bind* methods stash to plain-C++ scratch arrays and FlushBindings
// (called from Draw / DrawIndexed / Dispatch) translates them into
// per-stage Metal setVertexBuffer:/setFragmentBuffer:/setVertexTexture:
// /setFragmentTexture:/setVertexSamplerState:/setFragmentSamplerState:
// calls. See the Metal-backend plan for the (stage, slot) → Metal index
// mapping rationale.

#include "gfx/gfx.h"
#include "metal_handles.h"

#import <Metal/Metal.h>

#include <array>

namespace whiteout::flakes::gfx::metal {

class MetalDevice;

class MetalCommandList final : public IGFXCommandList {
public:
    explicit MetalCommandList(MetalDevice& device);
    ~MetalCommandList() override;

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

    // Tracy has a Metal backend but wiring it up is a polish task.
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
    void FlushBindings();
    // Both load-op passes: every colour attachment keeps its contents.
    void BeginLoadPass(const TextureHandle* colors, u32 colorCount, TextureHandle depth,
                       f32 clearDepth, u8 clearStencil, bool loadDepth);
    // The MTLTexture a pending texture SRV names: the whole texture, or a view
    // of the one mip BindShaderResourceMip asked for. nil when unavailable.
    id<MTLTexture> PendingTexture(u32 idx);

    MetalDevice& device_;
    // Encoder state, so every new render encoder is handed it again.
    u32 stencilRef_ = 0;

    // Captured per Bind*; FlushBindings consumes them at every Draw / Dispatch.
    // VS lives in [0, kStageBindingShift); PS in [kStageBindingShift, 2*kStageBindingShift).
    // Per-stage indices are reconstructed at flush time (PS-side subtracts
    // kStageBindingShift so slang's [[buffer(N)]]/[[texture(N)]] indices line up).
    struct PendingCb {
        BufferHandle buffer{};
        u64 offset = 0;
        u64 size = 0;
    };
    static constexpr u32 kAllMips = ~0u;
    struct PendingSrv {
        TextureHandle texture{};
        BufferHandle storage{};
        u64 storageOffset = 0; // captured at Bind for the ring-rotation-safe path
        bool isBuffer = false;
        u32 mip = kAllMips; // BindShaderResourceMip's mip, else the whole texture
    };
    struct PendingSmp {
        SamplerHandle sampler{};
    };

    std::array<PendingCb, 2 * kStageBindingShift> pendingCBs_{};
    std::array<PendingSrv, 2 * kStageBindingShift + kPsHighSrvCount> pendingSRVs_{};
    std::array<PendingSmp, 2 * kStageBindingShift> pendingSamplers_{};

    // VS storage buffers at t16 and up (the HD bones, the mesh overlay's
    // elements). slangc emits them at [[buffer(slot)]], the indices the
    // vertex-buffer slots bind at, so FlushBindings gives each index to
    // whichever the bound pipeline reads there and restores a vertex buffer
    // a storage buffer displaced.
    struct PendingVb {
        id<MTLBuffer> buffer = nil;
        u64 offset = 0;
        bool displaced = false;
    };
    std::array<PendingVb, kMaxVertexBufferSlots> pendingVBs_{};
    std::array<PendingSrv, kMaxVertexBufferSlots> pendingVsStorage_{};

    // BindIndexBuffer stash. DrawIndexed reads it. Metal doesn't have a
    // SetIndexBuffer encoder call — the buffer is passed directly into
    // drawIndexedPrimitives at draw time.
    struct PendingIndex {
        id<MTLBuffer> buffer = nil;
        u64 offset = 0;
        MTLIndexType format = MTLIndexTypeUInt16;
    };
    PendingIndex pendingIndex_{};

    // BindUnorderedAccess stash. Dispatch flushes it on the compute
    // encoder; not consumed by Draw (Wc3 graphics doesn't use UAVs).
    // See the slot-vs-Metal-buffer-index commentary on BindUnorderedAccess.
    struct PendingUav {
        BufferHandle handle{};
        u64 offset = 0;
        u32 slot = 0;
    };
    PendingUav pendingComputeUav_{};

    PipelineHandle lastBoundPipeline_ = PipelineHandle::Invalid;
    std::array<TextureHandle, kMaxPixelStorage> passStorage_{};
};

} // namespace whiteout::flakes::gfx::metal

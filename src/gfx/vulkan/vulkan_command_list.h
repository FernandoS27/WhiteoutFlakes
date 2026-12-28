#pragma once

// IGFXCommandList for Vulkan. Holds per-frame Bind* pending state
// that FlushDescriptors translates into push-descriptor / pool-set
// writes at the top of every Draw / Dispatch.

#include "gfx/gfx.h"

#include <array>
#include <memory>
#include <vector>

#if defined(TRACY_ENABLE)
namespace tracy {
class VkCtxScope;
}
#endif

namespace whiteout::flakes::gfx::vulkan {

class VulkanDevice;

class VulkanCommandList final : public IGFXCommandList {
public:
    explicit VulkanCommandList(VulkanDevice& device);
    ~VulkanCommandList() override;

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

    void BeginGpuZone(const char* name) override;
    void EndGpuZone() override;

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
    // False when the frame's descriptor sets could not be allocated at all.
    bool FlushDescriptors();
    // Each Begin*Pass: a new command buffer starts with nothing bound.
    void OnPassBegin(bool startingNewFrame);
    // SetPassStorage's images, writable for the pass and readable after it.
    void MovePassStorage(bool writable);
    // Set 3 for a `pixelStorage` pipeline; the sets below it stay bound, since
    // the two pipeline layouts agree on them. False when it cannot be made.
    bool BindPassStorage();
    // A draw whose pipeline or vertex buffers did not resolve, or whose pass has
    // no image to draw into, is skipped rather than run on an older binding.
    bool DrawBlocked() const {
        return pipelineDead_ || deadVertexSlots_ != 0 || passBlocked_;
    }

    VulkanDevice& device_;

    bool pipelineDead_ = false;
    bool indexDead_ = false;
    u32 deadVertexSlots_ = 0; // bit per slot, without nullDescriptor
    bool passBlocked_ = false;

    // CapturedOffset locks in the buffer's ring slot at Bind time so
    // intervening MapBuffer rotations don't move the data this draw
    // expects to read.
    struct PendingCb {
        BufferHandle buffer{};
        u64 offset = 0;
    };
    // A texture's whole view, or the one mip BindShaderResourceMip named.
    static constexpr u32 kAllMips = ~0u;
    struct PendingSrv {
        TextureHandle texture{};
        u32 mip = kAllMips;
    };
    struct PendingSmp {
        SamplerHandle sampler{};
    };
    // Sized to match kCbBindingCount / kSrvImageCount /
    // kSamplerBindingCount: VS in [0, kStageBindingShift), PS upper, and the
    // SRVs' PS t16..t47 last (SrvBindingOf).
    std::array<PendingCb, 32> pendingCBs_{};
    std::array<PendingSrv, 64> pendingSRVs_{};
    std::array<PendingSmp, 36> pendingSamplers_{};
    // Indexed like kStorageBindings; offset captured at Bind like the CBs.
    std::array<PendingCb, 7> pendingStorage_{};
    bool cbSetDirty_ = false;
    // Dynamic in every pipeline, so set whenever a pass begins.
    u32 stencilRef_ = 0;
    bool srvSetDirty_ = false;
    bool samplerSetDirty_ = false;
    std::array<TextureHandle, kMaxPixelStorage> passStorage_{};
    bool pixelStoragePipeline_ = false;
    bool storageSetBound_ = false;

    // UAV storage buffer bound for the next compute Dispatch (slot 0). The
    // capture compute shader is the only compute user; one slot suffices.
    BufferHandle pendingComputeUav_ = BufferHandle::Invalid;

    // Slot-0 attachment kept under the legacy name so existing call sites
    // (PSO format match, transient depth allocator) read unchanged. MRT
    // adds activeColorAttachments_/Count_ for the EndRenderPass transition
    // sweep that has to touch every bound color RTV.
    TextureHandle activeColorAttachment_ = TextureHandle::Invalid;
    static constexpr u32 kMaxMrtColorAttachments = 4;
    TextureHandle activeColorAttachments_[kMaxMrtColorAttachments] = {};
    u32 activeColorAttachmentCount_ = 0;
    TextureHandle activeDepthAttachment_ = TextureHandle::Invalid;
    // Array slice the next BeginRenderPass attaches as depth (BeginDepthSlicePass).
    static constexpr u32 kNoDepthSlice = ~0u;
    u32 depthSlice_ = kNoDepthSlice;
    // The open BeginColorSubresourcePass's targets, whose (mip, layer)
    // EndRenderPass returns to the shader-read layout the rest of each is in.
    TextureHandle subresourceColors_[kMaxMrtColorAttachments] = {};
    u32 subresourceCount_ = 0;
    u32 subresourceMip_ = 0;
    u32 subresourceLayer_ = 0;
    // Raw VkFormat held as u32 so this header stays free of vulkan.h.
    u32 activeColorFormat_ = 0;
    PipelineHandle lastBoundPipeline_ = PipelineHandle::Invalid;

    // Tracks the most recent SetViewport so ClearDepth can compute a
    // `vkCmdClearAttachments` rect that matches the active viewport.
    // Updated in BeginRenderPass (full surface) and SetViewport.
    f32 currentVpX_ = 0.0f;
    f32 currentVpY_ = 0.0f;
    f32 currentVpW_ = 0.0f;
    f32 currentVpH_ = 0.0f;

#if defined(TRACY_ENABLE)
    // Tracy's only runtime-named GPU-zone API is the RAII VkCtxScope;
    // heap-allocate per BeginGpuZone, destroy in EndGpuZone.
    std::vector<std::unique_ptr<tracy::VkCtxScope>> gpuZoneStack_;
#endif
};

} // namespace whiteout::flakes::gfx::vulkan

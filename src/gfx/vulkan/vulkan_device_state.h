#pragma once

// Aggregate device state + free-function declarations for the
// lifetime utilities (pipeline-cache I/O, deferred-delete drains,
// swap-chain acquire).

#include "gfx/common/slot_map.h"
#include "vulkan_handles.h"

#if defined(TRACY_ENABLE)
#include <tracy/TracyVulkan.hpp>
#endif

#include <array>
#include <deque>
#include <filesystem>
#include <vector>

namespace whiteout::flakes::gfx::vulkan {

struct VulkanDeviceState {
    // The linked loader's entry point, so every Vulkan call shares one loader
    // (see VULKAN_HPP_ENABLE_DYNAMIC_LOADER_TOOL in CMakeLists.txt).
    vk::raii::Context ctx{vkGetInstanceProcAddr};
    vk::raii::Instance instance = nullptr;
    vk::raii::DebugUtilsMessengerEXT debugMessenger = nullptr;
    vk::raii::PhysicalDevice physicalDevice = nullptr;
    vk::raii::Device device = nullptr;
    u32 queueFamily = 0;
    vk::raii::Queue queue = nullptr;
    VmaAllocator allocator = VK_NULL_HANDLE;

    // Async-transfer queue. Dedicated DMA family on discrete NVIDIA/AMD;
    // aliases the graphics queue on Intel iGPU / mobile / MoltenVK.
    // Upload submits signal transferTimelineSem; the graphics submit
    // waits on transferLastSignaled.
    u32 transferQueueFamily = 0;
    vk::raii::Queue transferQueue = nullptr;
    bool hasAsyncTransfer = false;
    vk::raii::Semaphore transferTimelineSem = nullptr;
    u64 transferNextValue = 0;
    u64 transferLastSignaled = 0;

    vk::raii::CommandPool transferCommandPool = nullptr;
    std::deque<PendingDelete> pendingTransferDeletes;

    // The device clamps depth for a pipeline with depthClip off.
    bool depthClamp = false;
    // A pixel program can write an image whose format it does not name.
    bool pixelStorage = false;
    // VK_EXT_line_rasterization's smooth lines, and widths past one pixel:
    // together, the lines Direct3D draws.
    bool smoothLines = false;
    bool wideLines = false;
    // VK_EXT_robustness2 nullDescriptor: a binding with nothing live behind it
    // is written null and reads zero. Without it, nullTexture / nullBuffer
    // stand in. Samplers are never null: defaultSamplers, per binding.
    bool nullDescriptor = false;
    TextureHandle nullTexture = TextureHandle::Invalid;
    BufferHandle nullBuffer = BufferHandle::Invalid;
    std::vector<SamplerHandle> defaultSamplers;
    bool deviceLostReported = false;
    // samplerAnisotropy is enabled, up to this many taps (0 = not supported).
    f32 maxSamplerAnisotropy = 0.0f;

    u64 minUniformBufferAlign = 256;

    // Default slot count for CpuWritable buffers when the caller
    // doesn't pass BufferDesc::ringSlotsHint.
    static constexpr u32 kCbRingSlots = 256;

    // Shared backing buffer that every CpuWritable CreateBuffer
    // sub-allocates from. Falls back to per-CB VMA when the cursor
    // overflows kSharedCbCapacity.
    static constexpr u64 kSharedCbCapacity = 64ull * 1024 * 1024;
    VkBuffer sharedCbBuffer = VK_NULL_HANDLE;
    VmaAllocation sharedCbAllocation = VK_NULL_HANDLE;
    void* sharedCbMapped = nullptr;
    u64 sharedCbCursor = 0;

    vk::raii::DescriptorSetLayout cbSetLayout = nullptr;
    vk::raii::DescriptorSetLayout srvSetLayout = nullptr;
    vk::raii::DescriptorSetLayout samplerSetLayout = nullptr;
    vk::raii::PipelineLayout pipelineLayout = nullptr;

    // The `pixelStorage` pipelines' layout: those three sets, and one of the
    // images a pixel program writes. Null where the device cannot.
    vk::raii::DescriptorSetLayout storageSetLayout = nullptr;
    vk::raii::PipelineLayout storagePipelineLayout = nullptr;

    // Fixed compute descriptor layout (set 0): binding 0 = uniform buffer,
    // 1 = sampled image, 2 = storage buffer. Every compute pipeline the
    // engine builds (currently just the frame-capture copy shader) uses
    // this shape — see framebuffer_capture.slang's [[vk::binding]] hints.
    vk::raii::DescriptorSetLayout computeSetLayout = nullptr;
    vk::raii::PipelineLayout computeLayout = nullptr;

    // Pipeline cache persisted to pipelineCachePath; empty path = none.
    // The driver embeds a UUID prefix, so a stale blob is rejected
    // safely on driver/device change.
    vk::raii::PipelineCache pipelineCache = nullptr;
    std::filesystem::path pipelineCachePath;

    // Graphics-timeline deferred-delete tracking. Each submit signals
    // timelineSem at nextSubmitValue then increments; Destroy() tags
    // entries with the pending value.
    vk::raii::Semaphore timelineSem = nullptr;
    u64 nextSubmitValue = 1;
    // A recent counter value of timelineSem, refreshed when too old.
    u64 completedSubmitValue = 0;
    std::deque<PendingDelete> pendingDeletes;

    SlotMap<BufferEntry> buffers;
    SlotMap<TextureEntry> textures;
    SlotMap<ShaderEntry> shaders;
    SlotMap<PipelineEntry> pipelines;
    SlotMap<SamplerEntry> samplers;
    SlotMap<SwapChainEntry> swapchains;

    // CreateTexture queues new sampled textures here; EnsureRecording
    // drains with one batched pipelineBarrier2 before the first render
    // pass (layout transitions are illegal inside dynamic rendering).
    std::vector<u64> pendingSrvTransitions;

    std::array<FrameContext, kFramesInFlight> frames{};
    u32 frameIndex = 0;

#if defined(TRACY_ENABLE)
    tracy::VkCtx* tracyCtx = nullptr;
#endif
};

// Each set covers bindings 0..N-1, split per-stage: VS at offset 0,
// PS at offset kStageBindingShift.
inline constexpr u32 kCbSetIndex = 0;
inline constexpr u32 kSrvSetIndex = 1;
inline constexpr u32 kSamplerSetIndex = 2;
inline constexpr u32 kStorageImageSetIndex = 3;
inline constexpr u32 kStageBindingShift = 16;
inline constexpr u32 kCbBindingCount = 32;
inline constexpr u32 kSrvBindingCount = 32;
// PS t16..t47 as TEXTURES (Diablo III's landscape programs read t16/t17,
// Diablo IV's programs up to t47): set 1 bindings 36..47 for t16..t27, between
// the PS storage buffers below (32..35) and the VS ones (48..50), and 51..70
// for t28..t47 past them. The samplers have nothing to dodge, so PS s16..s19
// run on to 32..35.
inline constexpr u32 kPsHighSrvBase = 36;
inline constexpr u32 kPsTopSrvBase = 51;
inline constexpr u32 kPsHighSrvCount = 32;
inline constexpr u32 kSrvImageCount = kSrvBindingCount + kPsHighSrvCount;
/// The binding of PS texture t(16 + k).
inline constexpr u32 PsHighSrvBinding(u32 k) {
    return k < 12 ? kPsHighSrvBase + k : kPsTopSrvBase + (k - 12);
}
inline constexpr u32 kSamplerBindingCount = 36;

// Structured-buffer SRVs share set 1 with the textures, past both stages'
// texture ranges: PS t16..t19 at 32..35 (the WC3 3.0.0 cluster buffers are
// t16..t18), VS t16 (the >256-bone palette) at 48, VS t17 (the mesh overlay's
// elements) at 49, VS t18 (the weight views' slot table) at 50.
// cb_structs.slang and mesh_overlay.slang declare the same numbers.
//
// A binding NOT in this list is dropped silently: `BindShaderResource` looks
// the number up here and does nothing when it misses, which is how the slot
// table came back as zeroes on Vulkan alone while D3D drew it.
inline constexpr u32 kStorageBindings[] = {32, 33, 34, 35, 48, 49, 50};
static_assert(PsHighSrvBinding(11) < 48 && PsHighSrvBinding(12) > 50,
              "the PS high textures run into the VS storage buffers");
inline constexpr u32 kStorageBindingCount = sizeof(kStorageBindings) / sizeof(kStorageBindings[0]);
inline constexpr u32 StorageBindingFor(ShaderStage stage, u32 slot) {
    return stage == ShaderStage::Pixel ? kStageBindingShift + slot : 2 * kStageBindingShift + slot;
}

void DrainPendingDeletes(VulkanDeviceState& state);
void DrainPendingTransferDeletes(VulkanDeviceState& state);

// Logs VK_ERROR_DEVICE_LOST once, with where it was seen.
void ReportDeviceLost(VulkanDeviceState& state, vk::Result result, const char* where);

// Opens the frame's command buffer if it is not recording: waits for the
// slot's fence, drains the deletes, resets its descriptor pools.
void EnsureRecording(VulkanDeviceState& state, FrameContext& frame);
// The descriptor pool the frame allocates from, a fresh one of the same size
// once it is full. False only when no pool can be made.
bool CreateFrameDescriptorPool(VulkanDeviceState& state, vk::raii::DescriptorPool& out);
bool AllocateFrameSets(VulkanDeviceState& state, FrameContext& frame,
                       const VkDescriptorSetLayout* layouts, u32 count, VkDescriptorSet* out);

// A swap-chain proxy's layout moves its partner's with it: one image, two views.
void SyncProxyLayout(VulkanDeviceState& state, const TextureEntry& texture);

void LoadPipelineCache(VulkanDeviceState& state);
void SavePipelineCache(VulkanDeviceState& state);

// Single-layer view of one slice of a depth texture array, created on first
// use and kept on the entry; VK_NULL_HANDLE when out of range.
VkImageView DepthSliceView(VulkanDeviceState& state, TextureEntry& texture, u32 slice);
// Single-mip, single-layer 2D view of a colour texture for a subresource pass,
// cached the same way; VK_NULL_HANDLE when out of range.
VkImageView SubresourceView(VulkanDeviceState& state, TextureEntry& texture, u32 mip, u32 layer);
// Sampled view of one mip, every layer, of the texture's own view type, cached
// the same way; VK_NULL_HANDLE when out of range.
VkImageView MipView(VulkanDeviceState& state, TextureEntry& texture, u32 mip);

// Acquires the next image (if not already this frame) and re-points
// the proxy texture entries; nulls them when there is no image to draw into.
u32 AcquireSwapChainImageIfNeeded(VulkanDeviceState& state, SwapChainEntry& sc);

} // namespace whiteout::flakes::gfx::vulkan

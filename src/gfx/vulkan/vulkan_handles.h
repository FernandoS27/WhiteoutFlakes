#pragma once

// Per-resource entry types stored in VulkanDeviceState's SlotMaps, plus
// the per-frame sync bundle, swap-chain state, and the deferred-delete
// queue entry shape.

#include "gfx/gfx.h"

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>

#include <memory>
#include <utility>
#include <vector>

namespace whiteout::flakes::gfx::vulkan {

inline constexpr u32 kFramesInFlight = 3;

// CpuWritable buffers ring `slotCount` slots of `slotStride` bytes;
// MapBuffer rotates so each draw sees its own write even when the
// same logical buffer is mapped many times per frame.
struct BufferEntry {
    VkBuffer buffer = VK_NULL_HANDLE;          // own VMA buffer OR alias of sharedCb
    VmaAllocation allocation = VK_NULL_HANDLE; // null for shared-ring sub-allocs
    void* mapped = nullptr;
    BufferDesc desc{};

    u64 slotStride = 0;
    u32 slotCount = 1;
    u32 currentSlot = 0;
    u64 baseOffset = 0; // non-zero only for shared-ring sub-allocs
    u64 currentOffset() const {
        return baseOffset + slotStride * currentSlot;
    }
    // The graphics-timeline value of the submit that last wrote each slot
    // (filled at the first rotation), so a write never lands on a slot the
    // GPU has yet to read; and whether that was logged.
    std::vector<u64> slotSubmits;
    bool ringLogged = false;
};

// Swap-chain proxy mode: the renderer caches one handle at swap-chain
// creation and we repoint image/view every Acquire.
struct TextureEntry {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    bool ownsImage = true;

    // For swap-chain proxies the view is borrowed from SwapChainEntry —
    // `view` is the raw handle and `ownedView` stays null.
    vk::raii::ImageView ownedView = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    // One single-layer view per array slice, created by the first
    // BeginDepthSlicePass on it (null = not created yet).
    std::vector<vk::raii::ImageView> sliceViews;
    u32 arrayLayers = 1;
    u32 mipLevels = 1;
    // Above 1 for a volume, whose depth slices a pass reaches as the layers of
    // its 2D views (it is 2D_ARRAY_COMPATIBLE) but a barrier only as its mip.
    u32 depth = 1;
    bool colorAttachment = false; // created with COLOR_ATTACHMENT usage
    // Type of `view`, which a one-mip sampled view keeps.
    vk::ImageViewType viewType = vk::ImageViewType::e2D;
    // BeginColorSubresourcePass attachment views (index layer * mipLevels +
    // mip) and BindShaderResourceMip sampled views (index mip), on the same
    // terms as sliceViews.
    std::vector<vk::raii::ImageView> subresourceViews;
    std::vector<vk::raii::ImageView> mipViews;
    // A sampled depth image: EndRenderPass leaves it shader-readable, and a
    // depth-stencil one samples through this depth-only view.
    bool sampledDepth = false;
    vk::raii::ImageView depthOnlyView = nullptr;

    vk::Format format = vk::Format::eUndefined;
    vk::ImageLayout currentLayout = vk::ImageLayout::eUndefined;
    vk::ImageAspectFlags aspect = vk::ImageAspectFlagBits::eColor;
    i32 width = 0;
    i32 height = 0;

    SwapChainHandle swapChainProxy = SwapChainHandle::Invalid;
    bool isLinearView = false;
};

struct ShaderEntry {
    vk::raii::ShaderModule module = nullptr;
    ShaderStage stage = ShaderStage::Vertex;
};

struct PipelineEntry {
    vk::raii::Pipeline pipeline = nullptr;
    bool isCompute = false;
    bool pixelStorage = false; // on storagePipelineLayout
    // Cross-checked against the active render pass's color format
    // in VulkanCommandList::BindPipeline.
    vk::Format colorFormat = vk::Format::eUndefined;
};

struct SamplerEntry {
    vk::raii::Sampler sampler = nullptr;
};

struct FrameContext {
    vk::raii::CommandPool commandPool = nullptr;
    vk::raii::CommandBuffer commandBuffer = nullptr;
    vk::raii::Fence inFlightFence = nullptr;
    // SRV/sampler sets are pool-allocated (only one push-descriptor
    // set is allowed per pipeline layout, taken by the CB set).
    // Pool reset at frame start frees every set in one shot.
    vk::raii::DescriptorPool descriptorPool = nullptr;
    // Pools of the same size a frame moves on to once the first is full,
    // reset with it; `overflowInUse` counts the ones this frame has reached.
    std::vector<vk::raii::DescriptorPool> overflowPools;
    u32 overflowInUse = 0;
    bool recording = false;
};

struct SwapChainEntry {
    vk::raii::SurfaceKHR surface = nullptr;
    vk::raii::SwapchainKHR swapchain = nullptr;
    vk::Extent2D extent{};
    vk::Format formatSrgb = vk::Format::eUndefined;
    vk::Format formatLinear = vk::Format::eUndefined;

    // Images are swapchain-owned (no destroy); views are ours.
    std::vector<vk::Image> images;
    std::vector<vk::raii::ImageView> viewsSrgb;
    std::vector<vk::raii::ImageView> viewsLinear;

    // Per-image acquire + render-done semaphores. Pinned per image so
    // binary-semaphore reuse rules don't fire when the host frame slot
    // rotates faster than the swap chain. Acquire uses a swap-with-
    // spare dance (we don't know the image index until acquire returns).
    std::vector<vk::raii::Semaphore> imageAcquireSems;
    vk::raii::Semaphore spareAcquireSem = nullptr;
    std::vector<vk::raii::Semaphore> imageRenderDoneSems;

    u32 imageIndex = 0;
    bool acquiredThisFrame = false;
    // The acquired image's semaphores: the acquire one until a submit has
    // waited on it (any submit, so a mid-frame flush keeps the pair), and the
    // one Present's submit signals.
    VkSemaphore pendingAcquireSem = VK_NULL_HANDLE;
    VkSemaphore renderDoneSem = VK_NULL_HANDLE;
    // Set when acquire or present reported the surface no longer matches
    // the swap chain — a window resize, a DPI change, a monitor swap.
    // Rebuilt at the next safe point (end of frame, in Present), never
    // mid-frame: the extent the surface hands back may differ from the one
    // this frame's depth / G-buffer attachments were sized to, and a render
    // area larger than an attachment is invalid.
    bool outOfDate = false;

    TextureHandle proxySrgb = TextureHandle::Invalid;
    TextureHandle proxyLinear = TextureHandle::Invalid;
};

// Type-erased move-only deleter. std::function rejects the move-only
// vk::raii::* captures; std::move_only_function is C++23.
struct VulkanDeviceState;
struct PendingDelete {
    struct DeleterBase {
        virtual ~DeleterBase() = default;
        virtual void Run(VulkanDeviceState& s) = 0;
    };
    template <typename F>
    struct DeleterImpl : DeleterBase {
        F fn;
        explicit DeleterImpl(F&& f) : fn(std::move(f)) {}
        void Run(VulkanDeviceState& s) override {
            fn(s);
        }
    };

    u64 timelineValue = 0;
    std::unique_ptr<DeleterBase> deleter;
};

template <typename F>
inline PendingDelete MakePendingDelete(u64 v, F&& f) {
    PendingDelete pd;
    pd.timelineValue = v;
    pd.deleter = std::make_unique<PendingDelete::DeleterImpl<std::decay_t<F>>>(std::forward<F>(f));
    return pd;
}

} // namespace whiteout::flakes::gfx::vulkan

// IGFXCommandList for Vulkan. First BeginRenderPass each frame waits
// on the prev-frame fence and resets the command buffer; subsequent
// passes keep recording into the same buffer until Present submits.

#include "vulkan_command_list.h"
#include "vulkan_device.h"
#include "vulkan_device_state.h"
#include "vulkan_handles.h"
#include "vulkan_translate.h"

#include <cstdio>
#include <cstring>

#if defined(TRACY_ENABLE)
#include <tracy/Tracy.hpp>
#include <tracy/TracyVulkan.hpp>
#endif

namespace whiteout::flakes::gfx::vulkan {

namespace {

void TransitionImageLayout(vk::raii::CommandBuffer& cb, VkImage image, vk::ImageAspectFlags aspect,
                           vk::ImageLayout oldLayout, vk::ImageLayout newLayout,
                           vk::PipelineStageFlags2 srcStage, vk::AccessFlags2 srcAccess,
                           vk::PipelineStageFlags2 dstStage, vk::AccessFlags2 dstAccess) {
    vk::ImageMemoryBarrier2 barrier{
        .srcStageMask = srcStage,
        .srcAccessMask = srcAccess,
        .dstStageMask = dstStage,
        .dstAccessMask = dstAccess,
        .oldLayout = oldLayout,
        .newLayout = newLayout,
        .image = vk::Image(image),
        // Whole-resource range keeps currentLayout valid for any view
        // (mip chains, cube arrays) the renderer might bind later.
        .subresourceRange =
            {
                aspect,
                0,
                VK_REMAINING_MIP_LEVELS,
                0,
                VK_REMAINING_ARRAY_LAYERS,
            },
    };
    vk::DependencyInfo dep{
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &barrier,
    };
    cb.pipelineBarrier2(dep);
}

} // namespace

void EnsureRecording(VulkanDeviceState& state, FrameContext& frame) {
    if (frame.recording)
        return;
    {
#if defined(TRACY_ENABLE)
        ZoneScopedN("vkWaitForFences");
#endif
        ReportDeviceLost(state, state.device.waitForFences(*frame.inFlightFence, vk::True, UINT64_MAX),
                         "frame fence");
    }
    state.device.resetFences(*frame.inFlightFence);
    DrainPendingDeletes(state);
    DrainPendingTransferDeletes(state);
    frame.descriptorPool.reset(vk::DescriptorPoolResetFlags{});
    for (auto& pool : frame.overflowPools)
        pool.reset(vk::DescriptorPoolResetFlags{});
    frame.overflowInUse = 0;
    frame.commandBuffer.reset({});
    (void)frame.commandBuffer.begin({
        .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit,
    });
    frame.recording = true;

    // Batch every CreateTexture-queued transition into one barrier.
    // Must run before any BeginRenderPass — layout transitions are
    // illegal inside dynamic rendering.
    if (!state.pendingSrvTransitions.empty()) {
        std::vector<vk::ImageMemoryBarrier2> barriers;
        barriers.reserve(state.pendingSrvTransitions.size());
        for (u64 slot : state.pendingSrvTransitions) {
            auto* texture = state.textures.Get(slot);
            if (!texture || !texture->image)
                continue;
            if (texture->currentLayout == vk::ImageLayout::eShaderReadOnlyOptimal)
                continue;
            barriers.push_back(vk::ImageMemoryBarrier2{
                .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
                .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
                .dstAccessMask = vk::AccessFlagBits2::eShaderRead,
                .oldLayout = texture->currentLayout,
                .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
                .image = vk::Image(texture->image),
                .subresourceRange =
                    {
                        texture->aspect,
                        0,
                        VK_REMAINING_MIP_LEVELS,
                        0,
                        VK_REMAINING_ARRAY_LAYERS,
                    },
            });
            texture->currentLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        }
        if (!barriers.empty()) {
            frame.commandBuffer.pipelineBarrier2(vk::DependencyInfo{
                .imageMemoryBarrierCount = static_cast<u32>(barriers.size()),
                .pImageMemoryBarriers = barriers.data(),
            });
        }
        state.pendingSrvTransitions.clear();
    }
}

bool AllocateFrameSets(VulkanDeviceState& state, FrameContext& frame,
                       const VkDescriptorSetLayout* layouts, u32 count, VkDescriptorSet* out) {
    // Raw vkAllocateDescriptorSets bypasses raii's free-on-destroy, which is
    // illegal on these reset-only pools. A failed call allocates none of them.
    for (u32 attempt = 0; attempt < 2; ++attempt) {
        const VkDescriptorPool pool =
            frame.overflowInUse == 0 ? static_cast<VkDescriptorPool>(*frame.descriptorPool)
                                     : static_cast<VkDescriptorPool>(
                                           *frame.overflowPools[frame.overflowInUse - 1]);
        const VkDescriptorSetAllocateInfo ai{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = pool,
            .descriptorSetCount = count,
            .pSetLayouts = layouts,
        };
        const VkResult r = vkAllocateDescriptorSets(*state.device, &ai, out);
        if (r == VK_SUCCESS)
            return true;
        if (r != VK_ERROR_OUT_OF_POOL_MEMORY && r != VK_ERROR_FRAGMENTED_POOL)
            break;
        // This frame has more draws than the pool was sized for: carry on in
        // the next one, made the first time a frame gets this far.
        if (frame.overflowInUse == frame.overflowPools.size()) {
            vk::raii::DescriptorPool next = nullptr;
            if (!CreateFrameDescriptorPool(state, next))
                break;
            frame.overflowPools.push_back(std::move(next));
        }
        ++frame.overflowInUse;
    }
    static bool logged = false;
    if (!logged) {
        logged = true;
        std::fprintf(stderr, "[vk] descriptor set allocation failed; draws skipped\n");
    }
    return false;
}

VulkanCommandList::VulkanCommandList(VulkanDevice& device) : device_(device) {}
VulkanCommandList::~VulkanCommandList() = default;

void VulkanCommandList::OnPassBegin(bool startingNewFrame) {
    passBlocked_ = false;
    deadVertexSlots_ = 0;
    indexDead_ = false;
    storageSetBound_ = false;
    MovePassStorage(true);
    if (!startingNewFrame)
        return;
    // EnsureRecording reset the command buffer and descriptor pools, so every
    // set bound last frame is gone: the first FlushDescriptors rebuilds them.
    cbSetDirty_ = true;
    srvSetDirty_ = true;
    samplerSetDirty_ = true;
    pipelineDead_ = false;
}

void VulkanCommandList::BeginRenderPass(TextureHandle color, TextureHandle depth,
                                        const f32 clearColor[4], f32 clearDepth, u8 clearStencil) {
    // The shadow pass calls with color=Invalid and clearColor=nullptr —
    // memcpy from a null source would null-deref. Zero-init when null;
    // the downstream MRT path skips the clear if the color handle is
    // Invalid anyway.
    f32 clears[1][4] = {};
    if (clearColor)
        std::memcpy(clears[0], clearColor, sizeof(clears[0]));
    const TextureHandle colors[1] = {color};
    BeginRenderPass(colors, 1, depth, clears, clearDepth, clearStencil);
}

void VulkanCommandList::BeginRenderPass(const TextureHandle* colors, u32 colorCount,
                                        TextureHandle depth, const f32 (*clearColors)[4],
                                        f32 clearDepth, u8 clearStencil) {
    assert(colorCount <= kMaxColorAttachments && "Vulkan BeginRenderPass: too many color attachments");

    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];

    const bool startingNewFrame = !frame.recording;
    EnsureRecording(state, frame);
    OnPassBegin(startingNewFrame);

    auto* depthTex = state.textures.Get(static_cast<u64>(depth));

    // Acquire-on-first-bind for swap-chain proxies — sweep every color
    // slot so an MRT pass that includes the back-buffer anywhere still
    // works.
    for (u32 i = 0; i < colorCount; ++i) {
        auto* tex = state.textures.Get(static_cast<u64>(colors[i]));
        if (tex && tex->swapChainProxy != SwapChainHandle::Invalid) {
            if (auto* sc = state.swapchains.Get(static_cast<u64>(tex->swapChainProxy))) {
                AcquireSwapChainImageIfNeeded(state, *sc);
            }
        }
    }
    // A back buffer with no image this frame (an out-of-date surface): no
    // pass, and its draws are skipped until the next one begins.
    for (u32 i = 0; i < colorCount; ++i) {
        auto* tex = state.textures.Get(static_cast<u64>(colors[i]));
        if (tex && (!tex->image || !tex->view)) {
            passBlocked_ = true;
            return;
        }
    }

    auto* slot0Tex = (colorCount > 0) ? state.textures.Get(static_cast<u64>(colors[0])) : nullptr;
    activeColorAttachment_ = slot0Tex ? colors[0] : TextureHandle::Invalid;
    activeColorFormat_ = slot0Tex ? static_cast<u32>(slot0Tex->format)
                                  : static_cast<u32>(vk::Format::eUndefined);

    // Track every bound color attachment for EndRenderPass's
    // ShaderReadOnly transition sweep.
    activeColorAttachmentCount_ = 0;

    // Batch color + depth attachment transitions into one barrier2.
    std::array<vk::ImageMemoryBarrier2, kMaxColorAttachments + 1> attachBarriers{};
    u32 barrierCount = 0;

    vk::RenderingAttachmentInfo colorAttaches[kMaxColorAttachments] = {};
    u32 boundColorCount = 0;
    for (u32 i = 0; i < colorCount; ++i) {
        auto* tex = state.textures.Get(static_cast<u64>(colors[i]));
        if (!tex)
            continue;
        const bool backBuffer = tex->swapChainProxy != SwapChainHandle::Invalid;
        attachBarriers[barrierCount++] = vk::ImageMemoryBarrier2{
            // A back buffer's acquire is waited at colour output: start there.
            .srcStageMask = backBuffer ? vk::PipelineStageFlagBits2::eColorAttachmentOutput
                                       : vk::PipelineStageFlagBits2::eTopOfPipe,
            .srcAccessMask = {},
            .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
            .oldLayout = tex->currentLayout,
            .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .image = vk::Image(tex->image),
            .subresourceRange =
                {
                    vk::ImageAspectFlagBits::eColor,
                    0,
                    VK_REMAINING_MIP_LEVELS,
                    0,
                    VK_REMAINING_ARRAY_LAYERS,
                },
        };
        tex->currentLayout = vk::ImageLayout::eColorAttachmentOptimal;
        SyncProxyLayout(state, *tex);

        vk::ClearColorValue cc{};
        std::memcpy(cc.float32.data(), clearColors[i], sizeof(f32) * 4);

        colorAttaches[boundColorCount++] = vk::RenderingAttachmentInfo{
            .imageView = vk::ImageView(tex->view),
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = vk::ClearValue{.color = cc},
        };

        if (activeColorAttachmentCount_ < kMaxMrtColorAttachments) {
            activeColorAttachments_[activeColorAttachmentCount_++] = colors[i];
        }
    }
    // Compatibility alias for code further down that referenced the
    // pre-MRT single-color variable name.
    auto* colorTex = slot0Tex;
    (void)colorTex;

    vk::RenderingAttachmentInfo depthAttach{};
    if (depthTex) {
        attachBarriers[barrierCount++] = vk::ImageMemoryBarrier2{
            .srcStageMask = vk::PipelineStageFlagBits2::eTopOfPipe,
            .srcAccessMask = {},
            .dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                            vk::PipelineStageFlagBits2::eLateFragmentTests,
            .dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                             vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
            .oldLayout = depthTex->currentLayout,
            .newLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
            .image = vk::Image(depthTex->image),
            .subresourceRange =
                {
                    depthTex->aspect,
                    0,
                    VK_REMAINING_MIP_LEVELS,
                    0,
                    VK_REMAINING_ARRAY_LAYERS,
                },
        };
        depthTex->currentLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;

        // BeginDepthSlicePass routes through here with a slice selected.
        const VkImageView depthView = (depthSlice_ != kNoDepthSlice)
                                          ? DepthSliceView(state, *depthTex, depthSlice_)
                                          : depthTex->view;
        depthAttach = vk::RenderingAttachmentInfo{
            .imageView = vk::ImageView(depthView),
            .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue =
                vk::ClearValue{
                    .depthStencil = {clearDepth, clearStencil},
                },
        };
    }

    if (barrierCount > 0) {
        frame.commandBuffer.pipelineBarrier2({
            .imageMemoryBarrierCount = barrierCount,
            .pImageMemoryBarriers = attachBarriers.data(),
        });
    }

    const i32 width = colorTex ? colorTex->width : (depthTex ? depthTex->width : 0);
    const i32 height = colorTex ? colorTex->height : (depthTex ? depthTex->height : 0);

    vk::RenderingInfo info{
        .renderArea = {{0, 0}, {static_cast<u32>(width), static_cast<u32>(height)}},
        .layerCount = 1,
        .colorAttachmentCount = boundColorCount,
        .pColorAttachments = boundColorCount ? colorAttaches : nullptr,
        .pDepthAttachment = depthTex ? &depthAttach : nullptr,
        .pStencilAttachment =
            depthTex && static_cast<bool>(depthTex->aspect & vk::ImageAspectFlagBits::eStencil)
                ? &depthAttach
                : nullptr,
    };
    frame.commandBuffer.beginRendering(info);

    // Negative viewport height = Y-flip to match D3D conventions
    // (renderer projection matrices assume top-left origin).
    vk::Viewport vp{
        0.0f, static_cast<f32>(height), static_cast<f32>(width), -static_cast<f32>(height), 0.0f,
        1.0f};
    frame.commandBuffer.setViewport(0, vp);
    vk::Rect2D scissor{{0, 0}, {static_cast<u32>(width), static_cast<u32>(height)}};
    frame.commandBuffer.setScissor(0, scissor);
    frame.commandBuffer.setStencilReference(vk::StencilFaceFlagBits::eFrontAndBack, stencilRef_);

    activeDepthAttachment_ = depthTex ? depth : TextureHandle::Invalid;
    currentVpX_ = 0.0f;
    currentVpY_ = 0.0f;
    currentVpW_ = static_cast<f32>(width);
    currentVpH_ = static_cast<f32>(height);
}

void VulkanCommandList::BeginRenderPassLoadMrt(const TextureHandle* colors, u32 colorCount,
                                               TextureHandle depth, bool loadDepth) {
    // The MRT BeginRenderPass with every attachment loaded: each one was a
    // colour attachment or sampled since, so the barriers wait on both.
    assert(colorCount <= kMaxColorAttachments && "Vulkan BeginRenderPassLoadMrt: too many color attachments");

    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    const bool startingNewFrame = !frame.recording;
    EnsureRecording(state, frame);
    OnPassBegin(startingNewFrame);

    for (u32 i = 0; i < colorCount; ++i) {
        auto* tex = state.textures.Get(static_cast<u64>(colors[i]));
        if (!tex)
            continue;
        if (tex->swapChainProxy != SwapChainHandle::Invalid) {
            if (auto* sc = state.swapchains.Get(static_cast<u64>(tex->swapChainProxy)))
                AcquireSwapChainImageIfNeeded(state, *sc);
        }
        // As BeginRenderPass: a back buffer with no image this frame.
        if (!tex->image || !tex->view) {
            passBlocked_ = true;
            return;
        }
    }

    auto* depthTex = state.textures.Get(static_cast<u64>(depth));
    auto* slot0Tex = (colorCount > 0) ? state.textures.Get(static_cast<u64>(colors[0])) : nullptr;
    activeColorAttachment_ = slot0Tex ? colors[0] : TextureHandle::Invalid;
    activeColorFormat_ = slot0Tex ? static_cast<u32>(slot0Tex->format)
                                  : static_cast<u32>(vk::Format::eUndefined);
    activeColorAttachmentCount_ = 0;

    std::array<vk::ImageMemoryBarrier2, kMaxColorAttachments + 1> attachBarriers{};
    u32 barrierCount = 0;
    vk::RenderingAttachmentInfo colorAttaches[kMaxColorAttachments] = {};
    u32 boundColorCount = 0;
    for (u32 i = 0; i < colorCount; ++i) {
        auto* tex = state.textures.Get(static_cast<u64>(colors[i]));
        if (!tex)
            continue;
        attachBarriers[barrierCount++] = vk::ImageMemoryBarrier2{
            .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput |
                            vk::PipelineStageFlagBits2::eFragmentShader,
            .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eShaderRead,
            .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentRead |
                             vk::AccessFlagBits2::eColorAttachmentWrite,
            .oldLayout = tex->currentLayout,
            .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .image = vk::Image(tex->image),
            .subresourceRange =
                {
                    vk::ImageAspectFlagBits::eColor,
                    0,
                    VK_REMAINING_MIP_LEVELS,
                    0,
                    VK_REMAINING_ARRAY_LAYERS,
                },
        };
        tex->currentLayout = vk::ImageLayout::eColorAttachmentOptimal;
        SyncProxyLayout(state, *tex);
        colorAttaches[boundColorCount++] = vk::RenderingAttachmentInfo{
            .imageView = vk::ImageView(tex->view),
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eLoad,
            .storeOp = vk::AttachmentStoreOp::eStore,
        };
        if (activeColorAttachmentCount_ < kMaxMrtColorAttachments)
            activeColorAttachments_[activeColorAttachmentCount_++] = colors[i];
    }

    vk::RenderingAttachmentInfo depthAttach{};
    if (depthTex) {
        attachBarriers[barrierCount++] = vk::ImageMemoryBarrier2{
            .srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests |
                            vk::PipelineStageFlagBits2::eFragmentShader,
            .srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite |
                             vk::AccessFlagBits2::eShaderRead,
            .dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                            vk::PipelineStageFlagBits2::eLateFragmentTests,
            .dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                             vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
            .oldLayout = depthTex->currentLayout,
            .newLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
            .image = vk::Image(depthTex->image),
            .subresourceRange =
                {
                    depthTex->aspect,
                    0,
                    VK_REMAINING_MIP_LEVELS,
                    0,
                    VK_REMAINING_ARRAY_LAYERS,
                },
        };
        depthTex->currentLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
        depthAttach = vk::RenderingAttachmentInfo{
            .imageView = vk::ImageView(depthTex->view),
            .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
            .loadOp = loadDepth ? vk::AttachmentLoadOp::eLoad : vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = vk::ClearValue{.depthStencil = {1.0f, 0}},
        };
    }

    if (barrierCount > 0) {
        frame.commandBuffer.pipelineBarrier2({
            .imageMemoryBarrierCount = barrierCount,
            .pImageMemoryBarriers = attachBarriers.data(),
        });
    }

    const i32 width = slot0Tex ? slot0Tex->width : (depthTex ? depthTex->width : 0);
    const i32 height = slot0Tex ? slot0Tex->height : (depthTex ? depthTex->height : 0);
    vk::RenderingInfo info{
        .renderArea = {{0, 0}, {static_cast<u32>(width), static_cast<u32>(height)}},
        .layerCount = 1,
        .colorAttachmentCount = boundColorCount,
        .pColorAttachments = boundColorCount ? colorAttaches : nullptr,
        .pDepthAttachment = depthTex ? &depthAttach : nullptr,
        .pStencilAttachment =
            depthTex && static_cast<bool>(depthTex->aspect & vk::ImageAspectFlagBits::eStencil)
                ? &depthAttach
                : nullptr,
    };
    frame.commandBuffer.beginRendering(info);

    vk::Viewport vp{
        0.0f, static_cast<f32>(height), static_cast<f32>(width), -static_cast<f32>(height), 0.0f,
        1.0f};
    frame.commandBuffer.setViewport(0, vp);
    vk::Rect2D scissor{{0, 0}, {static_cast<u32>(width), static_cast<u32>(height)}};
    frame.commandBuffer.setScissor(0, scissor);
    frame.commandBuffer.setStencilReference(vk::StencilFaceFlagBits::eFrontAndBack, stencilRef_);

    activeDepthAttachment_ = depthTex ? depth : TextureHandle::Invalid;
    currentVpX_ = 0.0f;
    currentVpY_ = 0.0f;
    currentVpW_ = static_cast<f32>(width);
    currentVpH_ = static_cast<f32>(height);
}

bool VulkanCommandList::BeginDepthSlicePass(TextureHandle depth, u32 arraySlice, f32 clearDepth,
                                            u8 clearStencil) {
    auto& state = device_.State();
    auto* depthTex = state.textures.Get(static_cast<u64>(depth));
    if (!depthTex || DepthSliceView(state, *depthTex, arraySlice) == VK_NULL_HANDLE)
        return false;
    depthSlice_ = arraySlice;
    BeginRenderPass(nullptr, 0, depth, nullptr, clearDepth, clearStencil);
    depthSlice_ = kNoDepthSlice;
    return true;
}

bool VulkanCommandList::BeginColorSubresourcePass(const TextureHandle* colors, u32 colorCount,
                                                  u32 mip, u32 slice,
                                                  const f32 (*clearColors)[4]) {
    if (colorCount == 0 || colorCount > kMaxMrtColorAttachments)
        return false;
    auto& state = device_.State();
    TextureEntry* texs[kMaxMrtColorAttachments] = {};
    VkImageView views[kMaxMrtColorAttachments] = {};
    i32 width = 0;
    i32 height = 0;
    for (u32 i = 0; i < colorCount; ++i) {
        texs[i] = state.textures.Get(static_cast<u64>(colors[i]));
        views[i] = texs[i] ? SubresourceView(state, *texs[i], mip, slice) : VK_NULL_HANDLE;
        if (views[i] == VK_NULL_HANDLE)
            return false;
        const i32 w = std::max(1, texs[i]->width >> mip);
        const i32 h = std::max(1, texs[i]->height >> mip);
        if (i > 0 && (w != width || h != height))
            return false;
        width = w;
        height = h;
    }

    auto& frame = state.frames[state.frameIndex];
    const bool startingNewFrame = !frame.recording;
    EnsureRecording(state, frame);
    OnPassBegin(startingNewFrame);

    // Outside a subresource pass every subresource of these images is in the
    // shader-read layout, so currentLayout stays true for the whole image; the
    // pass moves its (mip, layer) alone out of it, and EndRenderPass back.
    std::array<vk::ImageMemoryBarrier2, kMaxMrtColorAttachments> barriers{};
    u32 barrierCount = 0;
    for (u32 i = 0; i < colorCount; ++i) {
        if (texs[i]->currentLayout == vk::ImageLayout::eShaderReadOnlyOptimal)
            continue;
        barriers[barrierCount++] = vk::ImageMemoryBarrier2{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eShaderRead,
            .oldLayout = texs[i]->currentLayout,
            .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
            .image = vk::Image(texs[i]->image),
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, VK_REMAINING_MIP_LEVELS, 0,
                                 VK_REMAINING_ARRAY_LAYERS},
        };
        texs[i]->currentLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    }
    if (barrierCount > 0)
        frame.commandBuffer.pipelineBarrier2(
            {.imageMemoryBarrierCount = barrierCount, .pImageMemoryBarriers = barriers.data()});

    vk::RenderingAttachmentInfo colorAttaches[kMaxMrtColorAttachments] = {};
    for (u32 i = 0; i < colorCount; ++i) {
        barriers[i] = vk::ImageMemoryBarrier2{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentRead |
                             vk::AccessFlagBits2::eColorAttachmentWrite,
            .oldLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
            .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .image = vk::Image(texs[i]->image),
            // A volume's slices are its mip's one layer to a barrier.
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, mip, 1,
                                 texs[i]->depth > 1 ? 0u : slice, 1},
        };
        vk::ClearColorValue cc{};
        if (clearColors)
            std::memcpy(cc.float32.data(), clearColors[i], sizeof(f32) * 4);
        colorAttaches[i] = vk::RenderingAttachmentInfo{
            .imageView = vk::ImageView(views[i]),
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = clearColors ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = vk::ClearValue{.color = cc},
        };
        subresourceColors_[i] = colors[i];
    }
    frame.commandBuffer.pipelineBarrier2(
        {.imageMemoryBarrierCount = colorCount, .pImageMemoryBarriers = barriers.data()});
    subresourceCount_ = colorCount;
    subresourceMip_ = mip;
    subresourceLayer_ = slice;

    frame.commandBuffer.beginRendering(vk::RenderingInfo{
        .renderArea = {{0, 0}, {static_cast<u32>(width), static_cast<u32>(height)}},
        .layerCount = 1,
        .colorAttachmentCount = colorCount,
        .pColorAttachments = colorAttaches,
    });
    // Y-flipped like BeginRenderPass's, over the mip.
    frame.commandBuffer.setViewport(
        0, vk::Viewport{0.0f, static_cast<f32>(height), static_cast<f32>(width),
                        -static_cast<f32>(height), 0.0f, 1.0f});
    frame.commandBuffer.setScissor(
        0, vk::Rect2D{{0, 0}, {static_cast<u32>(width), static_cast<u32>(height)}});
    frame.commandBuffer.setStencilReference(vk::StencilFaceFlagBits::eFrontAndBack, stencilRef_);

    activeColorAttachment_ = colors[0];
    activeColorAttachmentCount_ = 0;
    activeDepthAttachment_ = TextureHandle::Invalid;
    activeColorFormat_ = static_cast<u32>(texs[0]->format);
    currentVpX_ = 0.0f;
    currentVpY_ = 0.0f;
    currentVpW_ = static_cast<f32>(width);
    currentVpH_ = static_cast<f32>(height);
    return true;
}

void VulkanCommandList::BeginRenderPassLoad(TextureHandle color, TextureHandle depth,
                                            f32 clearDepth, u8 clearStencil, bool loadDepth) {
    // Same shape as the MRT BeginRenderPass with one color attachment,
    // but the color attachment's loadOp is vk::AttachmentLoadOp::eLoad
    // so its prior contents survive. Caller must have left the texture
    // in eColorAttachmentOptimal (or eShaderReadOnlyOptimal, which we
    // re-transition here).
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];

    const bool startingNewFrame = !frame.recording;
    EnsureRecording(state, frame);
    OnPassBegin(startingNewFrame);

    auto* colorTex = state.textures.Get(static_cast<u64>(color));
    auto* depthTex = state.textures.Get(static_cast<u64>(depth));

    if (colorTex && colorTex->swapChainProxy != SwapChainHandle::Invalid) {
        if (auto* sc = state.swapchains.Get(static_cast<u64>(colorTex->swapChainProxy))) {
            AcquireSwapChainImageIfNeeded(state, *sc);
        }
    }
    if (colorTex && (!colorTex->image || !colorTex->view)) {
        passBlocked_ = true;
        return;
    }

    activeColorAttachment_ = colorTex ? color : TextureHandle::Invalid;
    activeColorAttachmentCount_ = 0;
    activeColorFormat_ = colorTex ? static_cast<u32>(colorTex->format)
                                  : static_cast<u32>(vk::Format::eUndefined);

    std::array<vk::ImageMemoryBarrier2, 2> attachBarriers{};
    u32 barrierCount = 0;

    vk::RenderingAttachmentInfo colorAttach{};
    if (colorTex) {
        // Transition from whatever layout the texture is in (typically
        // eShaderReadOnlyOptimal after the previous pass's EndRenderPass
        // sweep) back to eColorAttachmentOptimal. The load-op variant
        // is used right after a sampling pass — we have to re-acquire
        // write access here.
        attachBarriers[barrierCount++] = vk::ImageMemoryBarrier2{
            // Sampled since, or drawn into by the pass before (and for a back
            // buffer, the acquire waited at colour output).
            .srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader |
                            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            .srcAccessMask =
                vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eColorAttachmentWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentRead |
                             vk::AccessFlagBits2::eColorAttachmentWrite,
            .oldLayout = colorTex->currentLayout,
            .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .image = vk::Image(colorTex->image),
            .subresourceRange =
                {
                    vk::ImageAspectFlagBits::eColor,
                    0,
                    VK_REMAINING_MIP_LEVELS,
                    0,
                    VK_REMAINING_ARRAY_LAYERS,
                },
        };
        colorTex->currentLayout = vk::ImageLayout::eColorAttachmentOptimal;
        SyncProxyLayout(state, *colorTex);

        colorAttach = vk::RenderingAttachmentInfo{
            .imageView = vk::ImageView(colorTex->view),
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eLoad,
            .storeOp = vk::AttachmentStoreOp::eStore,
        };

        if (activeColorAttachmentCount_ < kMaxMrtColorAttachments) {
            activeColorAttachments_[activeColorAttachmentCount_++] = color;
        }
    }

    vk::RenderingAttachmentInfo depthAttach{};
    if (depthTex) {
        attachBarriers[barrierCount++] = vk::ImageMemoryBarrier2{
            .srcStageMask = vk::PipelineStageFlagBits2::eTopOfPipe,
            .srcAccessMask = {},
            .dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                            vk::PipelineStageFlagBits2::eLateFragmentTests,
            .dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                             vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
            .oldLayout = depthTex->currentLayout,
            .newLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
            .image = vk::Image(depthTex->image),
            .subresourceRange =
                {
                    depthTex->aspect,
                    0,
                    VK_REMAINING_MIP_LEVELS,
                    0,
                    VK_REMAINING_ARRAY_LAYERS,
                },
        };
        depthTex->currentLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;

        depthAttach = vk::RenderingAttachmentInfo{
            .imageView = vk::ImageView(depthTex->view),
            .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
            .loadOp = loadDepth ? vk::AttachmentLoadOp::eLoad : vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue =
                vk::ClearValue{
                    .depthStencil = {clearDepth, clearStencil},
                },
        };
    }

    if (barrierCount > 0) {
        frame.commandBuffer.pipelineBarrier2({
            .imageMemoryBarrierCount = barrierCount,
            .pImageMemoryBarriers = attachBarriers.data(),
        });
    }

    const i32 width = colorTex ? colorTex->width : (depthTex ? depthTex->width : 0);
    const i32 height = colorTex ? colorTex->height : (depthTex ? depthTex->height : 0);

    vk::RenderingInfo info{
        .renderArea = {{0, 0}, {static_cast<u32>(width), static_cast<u32>(height)}},
        .layerCount = 1,
        .colorAttachmentCount = colorTex ? 1u : 0u,
        .pColorAttachments = colorTex ? &colorAttach : nullptr,
        .pDepthAttachment = depthTex ? &depthAttach : nullptr,
        .pStencilAttachment =
            depthTex && static_cast<bool>(depthTex->aspect & vk::ImageAspectFlagBits::eStencil)
                ? &depthAttach
                : nullptr,
    };
    frame.commandBuffer.beginRendering(info);

    vk::Viewport vp{
        0.0f, static_cast<f32>(height), static_cast<f32>(width), -static_cast<f32>(height), 0.0f,
        1.0f};
    frame.commandBuffer.setViewport(0, vp);
    vk::Rect2D scissor{{0, 0}, {static_cast<u32>(width), static_cast<u32>(height)}};
    frame.commandBuffer.setScissor(0, scissor);
    frame.commandBuffer.setStencilReference(vk::StencilFaceFlagBits::eFrontAndBack, stencilRef_);

    activeDepthAttachment_ = depthTex ? depth : TextureHandle::Invalid;
    currentVpX_ = 0.0f;
    currentVpY_ = 0.0f;
    currentVpW_ = static_cast<f32>(width);
    currentVpH_ = static_cast<f32>(height);
}

void VulkanCommandList::SetPassStorage(std::span<const TextureHandle> textures) {
    assert(textures.size() <= passStorage_.size());
    passStorage_.fill(TextureHandle::Invalid);
    std::copy_n(textures.begin(), std::min(textures.size(), passStorage_.size()), passStorage_.begin());
}

void VulkanCommandList::MovePassStorage(bool writable) {
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    std::array<vk::ImageMemoryBarrier2, kMaxPixelStorage> barriers{};
    u32 count = 0;
    for (const TextureHandle h : passStorage_) {
        auto* texture = state.textures.Get(static_cast<u64>(h));
        if (!texture || !texture->image)
            continue;
        const vk::ImageLayout to =
            writable ? vk::ImageLayout::eGeneral : vk::ImageLayout::eShaderReadOnlyOptimal;
        barriers[count++] = vk::ImageMemoryBarrier2{
            .srcStageMask = writable ? vk::PipelineStageFlagBits2::eAllCommands
                                     : vk::PipelineStageFlagBits2::eFragmentShader,
            .srcAccessMask =
                writable ? vk::AccessFlagBits2::eMemoryWrite : vk::AccessFlagBits2::eShaderWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
            .dstAccessMask = writable ? vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite
                                      : vk::AccessFlagBits2::eShaderRead,
            .oldLayout = texture->currentLayout,
            .newLayout = to,
            .image = vk::Image(texture->image),
            .subresourceRange = {texture->aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS},
        };
        texture->currentLayout = to;
    }
    if (count > 0)
        frame.commandBuffer.pipelineBarrier2(
            {.imageMemoryBarrierCount = count, .pImageMemoryBarriers = barriers.data()});
    if (!writable)
        passStorage_.fill(TextureHandle::Invalid);
}

bool VulkanCommandList::BindPassStorage() {
    if (!pixelStoragePipeline_ || storageSetBound_)
        return true;
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    const VkDescriptorSetLayout layout = *state.storageSetLayout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (!AllocateFrameSets(state, frame, &layout, 1, &set))
        return false;
    std::array<vk::DescriptorImageInfo, kMaxPixelStorage> infos{};
    std::array<vk::WriteDescriptorSet, kMaxPixelStorage> writes{};
    u32 count = 0;
    for (u32 i = 0; i < kMaxPixelStorage; ++i) {
        auto* texture = state.textures.Get(static_cast<u64>(passStorage_[i]));
        if (!texture)
            continue;
        infos[count] = vk::DescriptorImageInfo{.imageView = vk::ImageView(texture->view),
                                               .imageLayout = vk::ImageLayout::eGeneral};
        writes[count] = vk::WriteDescriptorSet{
            .dstSet = vk::DescriptorSet(set),
            .dstBinding = i,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eStorageImage,
            .pImageInfo = &infos[count],
        };
        ++count;
    }
    if (count > 0)
        state.device.updateDescriptorSets(
            vk::ArrayProxy<const vk::WriteDescriptorSet>{count, writes.data()}, nullptr);
    frame.commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *state.storagePipelineLayout,
                                           kStorageImageSetIndex, vk::DescriptorSet(set), nullptr);
    storageSetBound_ = true;
    return true;
}

void VulkanCommandList::EndRenderPass() {
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    if (!frame.recording)
        return;
    if (!passBlocked_)
        frame.commandBuffer.endRendering();
    MovePassStorage(false);
    if (passBlocked_) {
        // Begin never opened one.
        activeColorAttachment_ = TextureHandle::Invalid;
        activeColorAttachmentCount_ = 0;
        activeDepthAttachment_ = TextureHandle::Invalid;
        activeColorFormat_ = static_cast<u32>(vk::Format::eUndefined);
        return;
    }

    // A subresource pass's targets: only their (mip, layer) left ShaderReadOnly.
    if (subresourceCount_ > 0) {
        std::array<vk::ImageMemoryBarrier2, kMaxMrtColorAttachments> barriers{};
        u32 count = 0;
        for (u32 i = 0; i < subresourceCount_; ++i) {
            auto* texture = state.textures.Get(static_cast<u64>(subresourceColors_[i]));
            if (!texture || !texture->image)
                continue;
            barriers[count++] = vk::ImageMemoryBarrier2{
                .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
                .dstAccessMask = vk::AccessFlagBits2::eShaderRead,
                .oldLayout = vk::ImageLayout::eColorAttachmentOptimal,
                .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
                .image = vk::Image(texture->image),
                .subresourceRange = {vk::ImageAspectFlagBits::eColor, subresourceMip_, 1,
                                     texture->depth > 1 ? 0u : subresourceLayer_, 1},
            };
        }
        if (count > 0)
            frame.commandBuffer.pipelineBarrier2(
                {.imageMemoryBarrierCount = count, .pImageMemoryBarriers = barriers.data()});
        subresourceCount_ = 0;
    }

    // Eagerly transition every bound color attachment to ShaderReadOnly
    // so a following pass can sample them (HDR → tonemap, linear depth
    // → SSAO, etc.). Swap-chain proxies are consumed by Present, so we
    // skip them. Sweeps the MRT slot list, not just slot 0.
    for (u32 i = 0; i < activeColorAttachmentCount_; ++i) {
        if (activeColorAttachments_[i] == TextureHandle::Invalid)
            continue;
        auto* texture = state.textures.Get(static_cast<u64>(activeColorAttachments_[i]));
        if (!texture || !texture->image)
            continue;
        if (texture->swapChainProxy != SwapChainHandle::Invalid)
            continue;
        if (texture->currentLayout == vk::ImageLayout::eShaderReadOnlyOptimal)
            continue;
        TransitionImageLayout(frame.commandBuffer, texture->image, texture->aspect,
                              texture->currentLayout, vk::ImageLayout::eShaderReadOnlyOptimal,
                              vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                              vk::AccessFlagBits2::eColorAttachmentWrite,
                              vk::PipelineStageFlagBits2::eFragmentShader,
                              vk::AccessFlagBits2::eShaderRead);
        texture->currentLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    }
    // A sampled depth image likewise, for a depth copy or a shadow lookup.
    if (auto* depthTex = state.textures.Get(static_cast<u64>(activeDepthAttachment_));
        depthTex && depthTex->sampledDepth &&
        depthTex->currentLayout != vk::ImageLayout::eShaderReadOnlyOptimal) {
        TransitionImageLayout(frame.commandBuffer, depthTex->image, depthTex->aspect,
                              depthTex->currentLayout, vk::ImageLayout::eShaderReadOnlyOptimal,
                              vk::PipelineStageFlagBits2::eLateFragmentTests,
                              vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                              vk::PipelineStageFlagBits2::eFragmentShader,
                              vk::AccessFlagBits2::eShaderRead);
        depthTex->currentLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    }
    activeColorAttachment_ = TextureHandle::Invalid;
    activeColorAttachmentCount_ = 0;
    activeDepthAttachment_ = TextureHandle::Invalid;
    activeColorFormat_ = static_cast<u32>(vk::Format::eUndefined);
    lastBoundPipeline_ = PipelineHandle::Invalid;
}

void VulkanCommandList::BeginGpuZone(const char* name) {
#if defined(TRACY_ENABLE)
    auto& state = device_.State();
    if (!state.tracyCtx || !name)
        return;
    auto& frame = state.frames[state.frameIndex];
    EnsureRecording(state, frame);
    const size_t nameLen = std::strlen(name);
    static const char kFile[] = __FILE__;
    static const char kFunc[] = "GpuZone";
    gpuZoneStack_.push_back(std::make_unique<tracy::VkCtxScope>(
        state.tracyCtx, static_cast<uint32_t>(__LINE__), kFile, sizeof(kFile) - 1, kFunc,
        sizeof(kFunc) - 1, name, nameLen, static_cast<VkCommandBuffer>(*frame.commandBuffer),
        /*is_active=*/true));
#else
    (void)name;
#endif
}

void VulkanCommandList::EndGpuZone() {
#if defined(TRACY_ENABLE)
    if (gpuZoneStack_.empty())
        return;
    gpuZoneStack_.pop_back(); // ~VkCtxScope emits the end timestamp
#endif
}

void VulkanCommandList::SetViewport(const Viewport& v) {
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    if (!frame.recording)
        return;
    // Flip Y: see comment in BeginRenderPass.
    vk::Viewport vp{v.x, v.y + v.height, v.width, -v.height, v.minDepth, v.maxDepth};
    frame.commandBuffer.setViewport(0, vp);
    currentVpX_ = v.x;
    currentVpY_ = v.y;
    currentVpW_ = v.width;
    currentVpH_ = v.height;
}

void VulkanCommandList::SetScissor(const Scissor& sc) {
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    if (!frame.recording)
        return;
    vk::Rect2D r{{sc.x, sc.y}, {static_cast<u32>(sc.width), static_cast<u32>(sc.height)}};
    frame.commandBuffer.setScissor(0, r);
}

void VulkanCommandList::SetStencilRef(u32 ref) {
    stencilRef_ = ref;
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    if (frame.recording)
        frame.commandBuffer.setStencilReference(vk::StencilFaceFlagBits::eFrontAndBack, ref);
}

// ---- Pipeline + vertex/index/constant binding -----------------------------

void VulkanCommandList::BindPipeline(PipelineHandle h) {
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    if (!frame.recording)
        return;
    auto* pipeline = state.pipelines.Get(static_cast<u64>(h));
    pipelineDead_ = pipeline == nullptr;
    if (!pipeline)
        return;
    // Pre-Draw catch for VUID-vkCmdDraw-08910 so the format mismatch
    // is attributed to BindPipeline, not a validation-layer cmd dump.
    const vk::Format activeFmt = static_cast<vk::Format>(activeColorFormat_);
    if (!pipeline->isCompute && pipeline->colorFormat != vk::Format::eUndefined &&
        activeFmt != vk::Format::eUndefined && pipeline->colorFormat != activeFmt) {
        std::fprintf(stderr,
                     "[vk] BindPipeline format mismatch: pipeline=%s renderpass=%s "
                     "(handle=%llu)\n",
                     vk::to_string(pipeline->colorFormat).c_str(), vk::to_string(activeFmt).c_str(),
                     static_cast<unsigned long long>(h));
    }
    lastBoundPipeline_ = h;
    pixelStoragePipeline_ = pipeline->pixelStorage;
    frame.commandBuffer.bindPipeline(pipeline->isCompute ? vk::PipelineBindPoint::eCompute
                                                         : vk::PipelineBindPoint::eGraphics,
                                     *pipeline->pipeline);
}

void VulkanCommandList::BindVertexBuffer(u32 slot, BufferHandle h, u32 /*stride*/, u32 offset) {
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    if (!frame.recording)
        return;
    auto* buffer = state.buffers.Get(static_cast<u64>(h));
    if (!buffer) {
        // As D3D12's empty view: a null buffer reads zero. Without
        // nullDescriptor the slot would keep an older buffer, so draws skip.
        if (state.nullDescriptor)
            frame.commandBuffer.bindVertexBuffers(slot, vk::Buffer{}, vk::DeviceSize{0});
        else if (slot < 32)
            deadVertexSlots_ |= 1u << slot;
        return;
    }
    if (slot < 32)
        deadVertexSlots_ &= ~(1u << slot);
    const vk::Buffer buf = vk::Buffer(buffer->buffer);
    // Ring offset matters for CpuWritable buffers (ribbons, particles).
    const vk::DeviceSize off = offset + buffer->currentOffset();
    frame.commandBuffer.bindVertexBuffers(slot, buf, off);
}

void VulkanCommandList::BindIndexBuffer(BufferHandle h, Format format) {
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    if (!frame.recording)
        return;
    auto* buffer = state.buffers.Get(static_cast<u64>(h));
    indexDead_ = buffer == nullptr; // an indexed draw would read an older one
    if (!buffer)
        return;
    const vk::IndexType type =
        (format == Format::R16_UINT) ? vk::IndexType::eUint16 : vk::IndexType::eUint32;
    frame.commandBuffer.bindIndexBuffer(vk::Buffer(buffer->buffer), buffer->currentOffset(), type);
}

// PS slots shift by kStageBindingShift to match the slang convention.
static u32 BindingForStage(ShaderStage stage, u32 slot) {
    return slot + (stage == ShaderStage::Pixel ? kStageBindingShift : 0);
}

// A texture's place in pendingSRVs_: its binding, but PS t16..t47 after the
// rest, since their bindings start at kPsHighSrvBase.
static u32 SrvIndexFor(ShaderStage stage, u32 slot) {
    if (stage == ShaderStage::Pixel && slot >= kStageBindingShift)
        return slot < kStageBindingShift + kPsHighSrvCount
                   ? kSrvBindingCount + (slot - kStageBindingShift)
                   : ~0u;
    return BindingForStage(stage, slot);
}
static u32 SrvBindingOf(u32 index) {
    return index < kSrvBindingCount ? index : PsHighSrvBinding(index - kSrvBindingCount);
}
static_assert(kSrvImageCount == 64 && kSamplerBindingCount == 36 && kCbBindingCount == 32,
              "resize VulkanCommandList's pending arrays");

void VulkanCommandList::BindConstantBuffer(ShaderStage stage, u32 slot, BufferHandle handle) {
    const u32 binding = BindingForStage(stage, slot);
    if (binding >= pendingCBs_.size())
        return;
    // Capture the ring offset now; later MapBuffer rotations would
    // otherwise leave this draw reading the wrong slot.
    auto& state = device_.State();
    auto* entry = state.buffers.Get(static_cast<u64>(handle));
    const u64 off = entry ? entry->currentOffset() : 0;
    auto& cur = pendingCBs_[binding];
    if (cur.buffer == handle && cur.offset == off)
        return; // identical → no-op
    cur = {handle, off};
    cbSetDirty_ = true;
}

void VulkanCommandList::BindShaderResource(ShaderStage stage, u32 slot, TextureHandle texture) {
    const u32 index = SrvIndexFor(stage, slot);
    if (index >= pendingSRVs_.size())
        return;
    auto& cur = pendingSRVs_[index];
    if (cur.texture == texture && cur.mip == kAllMips)
        return; // identical → no-op
    cur = {texture};
    srvSetDirty_ = true;
}

void VulkanCommandList::BindShaderResourceMip(ShaderStage stage, u32 slot, TextureHandle texture,
                                              u32 mip) {
    const u32 index = SrvIndexFor(stage, slot);
    if (index >= pendingSRVs_.size())
        return;
    auto& cur = pendingSRVs_[index];
    if (cur.texture == texture && cur.mip == mip)
        return;
    cur = {texture, mip};
    srvSetDirty_ = true;
}

// Structured buffers land on the storage bindings of set 1 (kStorageBindings).
static_assert(kStorageBindingCount == 7, "resize VulkanCommandList::pendingStorage_");
void VulkanCommandList::BindShaderResource(ShaderStage stage, u32 slot, BufferHandle handle) {
    const u32 binding = StorageBindingFor(stage, slot);
    for (u32 i = 0; i < kStorageBindingCount; ++i) {
        if (kStorageBindings[i] != binding)
            continue;
        auto* entry = device_.State().buffers.Get(static_cast<u64>(handle));
        const u64 off = entry ? entry->currentOffset() : 0;
        auto& cur = pendingStorage_[i];
        if (cur.buffer == handle && cur.offset == off)
            return;
        cur = {handle, off};
        srvSetDirty_ = true;
        return;
    }
}

// UAV slot 0 feeds the compute Dispatch's storage-buffer binding.
void VulkanCommandList::BindUnorderedAccess(u32 slot, BufferHandle h) {
    if (slot == 0)
        pendingComputeUav_ = h;
}

void VulkanCommandList::BindSampler(ShaderStage stage, u32 slot, SamplerHandle sampler) {
    const u32 binding = BindingForStage(stage, slot);
    if (binding >= pendingSamplers_.size())
        return;
    auto& cur = pendingSamplers_[binding];
    if (cur.sampler == sampler)
        return; // identical → no-op
    cur = {sampler};
    samplerSetDirty_ = true;
}

bool VulkanCommandList::FlushDescriptors() {
    if (!BindPassStorage())
        return false;
    if (!cbSetDirty_ && !srvSetDirty_ && !samplerSetDirty_)
        return true;

    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];

    // Every binding is written, live or not. A set from a recycled pool, or a
    // push binding not pushed, holds whatever an earlier draw left there,
    // often a view of something freed since. With nullDescriptor the rest are
    // null and read zero; without it the stand-ins made at init are.
    const auto* nullTex =
        state.nullDescriptor ? nullptr : state.textures.Get(static_cast<u64>(state.nullTexture));
    const auto* nullBuf =
        state.nullDescriptor ? nullptr : state.buffers.Get(static_cast<u64>(state.nullBuffer));
    const bool fillImages = state.nullDescriptor || nullTex;
    const bool fillBuffers = state.nullDescriptor || nullBuf;
    const vk::ImageView nullView = nullTex ? vk::ImageView(nullTex->view) : vk::ImageView{};
    const vk::DescriptorBufferInfo nullBufferInfo =
        nullBuf ? vk::DescriptorBufferInfo{.buffer = vk::Buffer(nullBuf->buffer),
                                           .offset = nullBuf->baseOffset,
                                           .range = nullBuf->desc.size}
                : vk::DescriptorBufferInfo{.buffer = vk::Buffer{}, .offset = 0, .range = VK_WHOLE_SIZE};

    // CBs use push descriptors (rewritten every Bind by ring rotation).
    // SRVs + samplers are pool-allocated (Vulkan caps push sets to one
    // per pipeline layout, so the lower-churn sets get the pool path).

    // ---- Set 0: CBs (push descriptors, no allocation) ----
    if (cbSetDirty_) {
        std::array<vk::DescriptorBufferInfo, kCbBindingCount> infos{};
        std::array<vk::WriteDescriptorSet, kCbBindingCount> writes{};
        u32 count = 0;
        for (u32 i = 0; i < pendingCBs_.size() && i < kCbBindingCount; ++i) {
            if (auto* buffer = state.buffers.Get(static_cast<u64>(pendingCBs_[i].buffer))) {
                infos[count] = vk::DescriptorBufferInfo{
                    .buffer = vk::Buffer(buffer->buffer),
                    .offset = pendingCBs_[i].offset,
                    .range = buffer->slotCount > 1 ? buffer->desc.size : VK_WHOLE_SIZE,
                };
            } else if (fillBuffers) {
                infos[count] = nullBufferInfo;
            } else {
                continue;
            }
            writes[count] = vk::WriteDescriptorSet{
                // dstSet is ignored by vkCmdPushDescriptorSetKHR.
                .dstBinding = i,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eUniformBuffer,
                .pBufferInfo = &infos[count],
            };
            ++count;
        }
        if (count > 0) {
            frame.commandBuffer.pushDescriptorSetKHR(
                vk::PipelineBindPoint::eGraphics, *state.pipelineLayout, kCbSetIndex,
                vk::ArrayProxy<const vk::WriteDescriptorSet>{count, writes.data()});
        }
        cbSetDirty_ = false;
    }

    // SRV + sampler are bound as a contiguous pair, allocated in one call so
    // neither is ever bound without the other.
    if (srvSetDirty_ || samplerSetDirty_) {
        const std::array<VkDescriptorSetLayout, 2> layouts = {*state.srvSetLayout,
                                                              *state.samplerSetLayout};
        std::array<VkDescriptorSet, 2> sets{VK_NULL_HANDLE, VK_NULL_HANDLE};
        if (!AllocateFrameSets(state, frame, layouts.data(), 2, sets.data()))
            return false; // still dirty: the next draw tries again

        constexpr u32 kWrites = kStorageBindingCount + kSrvImageCount + kSamplerBindingCount;
        std::array<vk::DescriptorImageInfo, kSrvImageCount + kSamplerBindingCount> imageInfos{};
        std::array<vk::DescriptorBufferInfo, kStorageBindingCount> bufferInfos{};
        std::array<vk::WriteDescriptorSet, kWrites> writes{};
        u32 count = 0;
        u32 imageCount = 0;

        // ---- Set 1: storage buffers, then SRVs ----
        for (u32 i = 0; i < kStorageBindingCount; ++i) {
            if (auto* buffer = state.buffers.Get(static_cast<u64>(pendingStorage_[i].buffer))) {
                bufferInfos[i] = vk::DescriptorBufferInfo{
                    .buffer = vk::Buffer(buffer->buffer),
                    .offset = pendingStorage_[i].offset,
                    .range = buffer->desc.size,
                };
            } else if (fillBuffers) {
                bufferInfos[i] = nullBufferInfo;
            } else {
                continue;
            }
            writes[count++] = vk::WriteDescriptorSet{
                .dstSet = vk::DescriptorSet(sets[0]),
                .dstBinding = kStorageBindings[i],
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eStorageBuffer,
                .pBufferInfo = &bufferInfos[i],
            };
        }
        for (u32 i = 0; i < pendingSRVs_.size(); ++i) {
            vk::ImageView view{};
            if (auto* texture = state.textures.Get(static_cast<u64>(pendingSRVs_[i].texture))) {
                view = *texture->depthOnlyView ? *texture->depthOnlyView
                                               : vk::ImageView(texture->view);
                if (pendingSRVs_[i].mip != kAllMips)
                    view = vk::ImageView(MipView(state, *texture, pendingSRVs_[i].mip));
            }
            if (!view) {
                if (!fillImages)
                    continue;
                view = nullView;
            }
            imageInfos[imageCount] = vk::DescriptorImageInfo{
                .imageView = view,
                .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
            };
            writes[count++] = vk::WriteDescriptorSet{
                .dstSet = vk::DescriptorSet(sets[0]),
                .dstBinding = SrvBindingOf(i),
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eSampledImage,
                .pImageInfo = &imageInfos[imageCount++],
            };
        }

        // ---- Set 2: samplers, never null: an unbound slot reads the default
        // D3D12 gives it (a comparison sampler where a shader compares) ----
        for (u32 i = 0; i < pendingSamplers_.size() && i < kSamplerBindingCount; ++i) {
            auto* sm = state.samplers.Get(static_cast<u64>(pendingSamplers_[i].sampler));
            if (!sm && i < state.defaultSamplers.size())
                sm = state.samplers.Get(static_cast<u64>(state.defaultSamplers[i]));
            if (!sm)
                continue;
            imageInfos[imageCount] = vk::DescriptorImageInfo{.sampler = *sm->sampler};
            writes[count++] = vk::WriteDescriptorSet{
                .dstSet = vk::DescriptorSet(sets[1]),
                .dstBinding = i,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eSampler,
                .pImageInfo = &imageInfos[imageCount++],
            };
        }

        if (count > 0) {
            state.device.updateDescriptorSets(
                vk::ArrayProxy<const vk::WriteDescriptorSet>{count, writes.data()}, nullptr);
        }
        frame.commandBuffer.bindDescriptorSets(
            vk::PipelineBindPoint::eGraphics, *state.pipelineLayout,
            /*firstSet*/ kSrvSetIndex,
            vk::ArrayProxy<const vk::DescriptorSet>{
                static_cast<u32>(sets.size()), reinterpret_cast<const vk::DescriptorSet*>(sets.data())},
            /*dynamicOffsets*/ nullptr);

        srvSetDirty_ = false;
        samplerSetDirty_ = false;
    }
    return true;
}

void VulkanCommandList::ClearDepth(TextureHandle depth, f32 clearDepth, u8 clearStencil) {
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    auto* texture = state.textures.Get(static_cast<u64>(depth));
    if (!texture || !frame.recording)
        return;

    // Inside a render pass, vkCmdClearDepthStencilImage is illegal AND
    // would force the depth image into eTransferDstOptimal — wrong for
    // the subsequent attachment writes. Use vkCmdClearAttachments with
    // the current viewport as the clear rect (matching d3d11/d3d12
    // ClearDepthStencilView semantics — the clear is scoped to the
    // viewport-restricted region).
    const bool insideRenderPass = (activeDepthAttachment_ == depth);
    if (insideRenderPass) {
        // The stencil aspect only when the pass bound one: naming an
        // unbound aspect is a validation error that drops the whole clear.
        vk::ClearAttachment attach{
            .aspectMask = texture->aspect & (vk::ImageAspectFlagBits::eDepth |
                                             vk::ImageAspectFlagBits::eStencil),
            .clearValue = vk::ClearValue{.depthStencil = {clearDepth, clearStencil}},
        };
        const i32 rx = static_cast<i32>(currentVpX_);
        const i32 ry = static_cast<i32>(currentVpY_);
        const u32 rw = static_cast<u32>(std::max(0.0f, currentVpW_));
        const u32 rh = static_cast<u32>(std::max(0.0f, currentVpH_));
        vk::ClearRect rect{
            .rect = {{rx, ry}, {rw, rh}},
            .baseArrayLayer = 0,
            .layerCount = 1,
        };
        frame.commandBuffer.clearAttachments(attach, rect);
        return;
    }

    // Outside a render pass — fall back to the image clear. Currently
    // unused, kept so a future caller that wants a global pre-pass clear
    // still has a working path.
    TransitionImageLayout(frame.commandBuffer, texture->image, texture->aspect,
                          texture->currentLayout, vk::ImageLayout::eTransferDstOptimal,
                          vk::PipelineStageFlagBits2::eTopOfPipe, {},
                          vk::PipelineStageFlagBits2::eClear, vk::AccessFlagBits2::eTransferWrite);
    vk::ClearDepthStencilValue v{clearDepth, clearStencil};
    vk::ImageSubresourceRange range{texture->aspect, 0, 1, 0, 1};
    frame.commandBuffer.clearDepthStencilImage(vk::Image(texture->image),
                                               vk::ImageLayout::eTransferDstOptimal, v, range);
    texture->currentLayout = vk::ImageLayout::eTransferDstOptimal;
}
void VulkanCommandList::CopyBuffer(BufferHandle dst, BufferHandle src) {
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    if (!frame.recording)
        return;
    auto* dstBuffer = state.buffers.Get(static_cast<u64>(dst));
    auto* srcBuffer = state.buffers.Get(static_cast<u64>(src));
    if (!dstBuffer || !srcBuffer)
        return;
    vk::BufferCopy region{
        .srcOffset = srcBuffer->baseOffset,
        .dstOffset = dstBuffer->baseOffset,
        .size = std::min(dstBuffer->desc.size, srcBuffer->desc.size),
    };
    frame.commandBuffer.copyBuffer(vk::Buffer(srcBuffer->buffer), vk::Buffer(dstBuffer->buffer),
                                   region);
}

void VulkanCommandList::Draw(u32 vertexCount, u32 firstVertex) {
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    if (!frame.recording || DrawBlocked() || !FlushDescriptors())
        return;
    frame.commandBuffer.draw(vertexCount, /*instances*/ 1, firstVertex, /*firstInstance*/ 0);
}

void VulkanCommandList::DrawIndexed(u32 indexCount, u32 firstIndex, i32 baseVertex) {
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    if (!frame.recording || DrawBlocked() || indexDead_ || !FlushDescriptors())
        return;
    frame.commandBuffer.drawIndexed(indexCount, /*instances*/ 1, firstIndex, baseVertex,
                                    /*firstInstance*/ 0);
}

void VulkanCommandList::DrawIndexedInstanced(u32 indexCount, u32 instanceCount, u32 firstIndex,
                                             i32 baseVertex, u32 firstInstance) {
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    if (!frame.recording || DrawBlocked() || indexDead_ || !FlushDescriptors())
        return;
    frame.commandBuffer.drawIndexed(indexCount, instanceCount, firstIndex, baseVertex, firstInstance);
}

void VulkanCommandList::Dispatch(u32 gx, u32 gy, u32 gz) {
    auto& state = device_.State();
    auto& frame = state.frames[state.frameIndex];
    if (!frame.recording || pipelineDead_)
        return;

    // Compute uses a dedicated single-set layout (uniform buffer / sampled
    // image / storage buffer) — see CreatePipelineLayout. Bindings come from
    // pendingCBs_[0], pendingSRVs_[0] and pendingComputeUav_.
    auto* cbBuf = state.buffers.Get(static_cast<u64>(pendingCBs_[0].buffer));
    auto* srvTex = state.textures.Get(static_cast<u64>(pendingSRVs_[0].texture));
    auto* uavBuf = state.buffers.Get(static_cast<u64>(pendingComputeUav_));
    if (!cbBuf || !srvTex || !uavBuf || !srvTex->image) {
        std::fprintf(stderr, "[vk] Dispatch: compute bindings incomplete — skipped\n");
        return;
    }

    // The sampled source must be in shader-read layout for the compute read.
    if (srvTex->currentLayout != vk::ImageLayout::eShaderReadOnlyOptimal) {
        TransitionImageLayout(
            frame.commandBuffer, srvTex->image, srvTex->aspect, srvTex->currentLayout,
            vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eAllCommands,
            vk::AccessFlagBits2::eMemoryWrite, vk::PipelineStageFlagBits2::eComputeShader,
            vk::AccessFlagBits2::eShaderRead);
        srvTex->currentLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    }

    const VkDescriptorSetLayout rawLayout = *state.computeSetLayout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (!AllocateFrameSets(state, frame, &rawLayout, 1, &set))
        return;

    vk::DescriptorBufferInfo cbInfo{
        .buffer = vk::Buffer(cbBuf->buffer),
        .offset = pendingCBs_[0].offset,
        .range = cbBuf->slotCount > 1 ? cbBuf->desc.size : VK_WHOLE_SIZE,
    };
    vk::DescriptorImageInfo srvInfo{
        .imageView = vk::ImageView(srvTex->view),
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    vk::DescriptorBufferInfo uavInfo{
        .buffer = vk::Buffer(uavBuf->buffer),
        .offset = uavBuf->currentOffset(),
        .range = uavBuf->desc.size,
    };
    const std::array<vk::WriteDescriptorSet, 3> writes = {
        vk::WriteDescriptorSet{.dstSet = vk::DescriptorSet(set),
                               .dstBinding = 0,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eUniformBuffer,
                               .pBufferInfo = &cbInfo},
        vk::WriteDescriptorSet{.dstSet = vk::DescriptorSet(set),
                               .dstBinding = 1,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eSampledImage,
                               .pImageInfo = &srvInfo},
        vk::WriteDescriptorSet{.dstSet = vk::DescriptorSet(set),
                               .dstBinding = 2,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eStorageBuffer,
                               .pBufferInfo = &uavInfo},
    };
    state.device.updateDescriptorSets(writes, nullptr);

    frame.commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *state.computeLayout,
                                           /*firstSet*/ 0, vk::DescriptorSet(set),
                                           /*dynamicOffsets*/ nullptr);
    frame.commandBuffer.dispatch(gx, gy, gz);

    // Make the storage-buffer writes visible to the CopyBuffer that follows.
    vk::MemoryBarrier2 barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
    };
    frame.commandBuffer.pipelineBarrier2(vk::DependencyInfo{
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &barrier,
    });

    // The graphics descriptor sets were not touched; force a rebuild before
    // the next draw so it doesn't read a compute-era set.
    cbSetDirty_ = srvSetDirty_ = samplerSetDirty_ = true;
}

} // namespace whiteout::flakes::gfx::vulkan

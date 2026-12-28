// Texture create/destroy + render targets + initial-data upload.

#include "vulkan_device.h"
#include "vulkan_device_state.h"
#include "vulkan_handles.h"
#include "vulkan_transfer.h"
#include "vulkan_translate.h"

#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

namespace whiteout::flakes::gfx::vulkan {

namespace {

// Mip footprint matching D3D12::GetCopyableFootprints + DXTex slice
// ordering. Tightly packed — no row padding.
struct SubresLayout {
    u32 width;
    u32 height;
    u64 rowsInBlocks;
    u64 rowSizeBytes;
    u64 sliceSizeBytes;
};

SubresLayout ComputeSubresLayout(Format fmt, u32 width, u32 height) {
    SubresLayout L{};
    L.width = width;
    L.height = height;
    const u32 bytesPerBlock = FormatBytesPerBlock(fmt);
    if (IsBlockCompressed(fmt)) {
        const u32 blocksW = std::max(1u, (width + 3) / 4);
        const u32 blocksH = std::max(1u, (height + 3) / 4);
        L.rowSizeBytes = static_cast<u64>(blocksW) * bytesPerBlock;
        L.rowsInBlocks = blocksH;
    } else {
        L.rowSizeBytes = static_cast<u64>(width) * bytesPerBlock;
        L.rowsInBlocks = height;
    }
    L.sliceSizeBytes = L.rowSizeBytes * L.rowsInBlocks;
    return L;
}

// Stage initialPixels through the transfer queue: Undefined →
// TransferDst → copy → ShaderReadOnly. Graphics waits on the
// transfer timeline at submit time. A volume's (@p depth > 1) mips hold
// their depth slices, slice after slice.
bool UploadTexturePixels(VulkanDeviceState& state, VkImage image, const TextureDesc& desc,
                         vk::ImageAspectFlags aspect, const void* initialPixels, u32 depth = 1) {
    const u32 mipLevels = std::max(1u, static_cast<u32>(desc.mipLevels));
    const u32 layers = std::max(1u, static_cast<u32>(desc.arraySize));

    struct Subres {
        u64 stagingOffset;
        u32 width;
        u32 height;
        u32 depth;
        u64 sizeBytes;
    };
    std::vector<Subres> subs;
    subs.reserve(static_cast<usize>(mipLevels) * layers);
    u64 totalBytes = 0;
    for (u32 layer = 0; layer < layers; ++layer) {
        u32 w = desc.width;
        u32 h = desc.height;
        u32 d = depth;
        for (u32 mip = 0; mip < mipLevels; ++mip) {
            const auto L = ComputeSubresLayout(desc.format, w, h);
            subs.push_back({totalBytes, w, h, d, L.sliceSizeBytes * d});
            totalBytes += L.sliceSizeBytes * d;
            w = std::max(1u, w / 2);
            h = std::max(1u, h / 2);
            d = std::max(1u, d / 2);
        }
    }
    if (totalBytes == 0)
        return true;

    // ---- Staging buffer (host-visible + mapped) ----
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = totalBytes;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    aci.flags =
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer stagingBuf = VK_NULL_HANDLE;
    VmaAllocation stagingAlloc = VK_NULL_HANDLE;
    VmaAllocationInfo stagingInfo{};
    if (vmaCreateBuffer(state.allocator, &bci, &aci, &stagingBuf, &stagingAlloc, &stagingInfo) !=
        VK_SUCCESS) {
        return false;
    }
    std::memcpy(stagingInfo.pMappedData, initialPixels, totalBytes);
    vmaFlushAllocation(state.allocator, stagingAlloc, 0, totalBytes);

    return SubmitTransferAndDeferStaging(
        state, stagingBuf, stagingAlloc, [&](vk::raii::CommandBuffer& cmdBuf) {
            vk::ImageMemoryBarrier2 toCopy{
                .srcStageMask = vk::PipelineStageFlagBits2::eTopOfPipe,
                .srcAccessMask = vk::AccessFlagBits2::eNone,
                .dstStageMask = vk::PipelineStageFlagBits2::eCopy,
                .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
                .oldLayout = vk::ImageLayout::eUndefined,
                .newLayout = vk::ImageLayout::eTransferDstOptimal,
                .image = vk::Image(image),
                .subresourceRange = {aspect, 0, mipLevels, 0, layers},
            };
            cmdBuf.pipelineBarrier2(
                {.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &toCopy});

            std::vector<vk::BufferImageCopy> regions;
            regions.reserve(subs.size());
            for (u32 layer = 0; layer < layers; ++layer) {
                for (u32 mip = 0; mip < mipLevels; ++mip) {
                    const auto& sub = subs[layer * mipLevels + mip];
                    regions.push_back(vk::BufferImageCopy{
                        .bufferOffset = sub.stagingOffset,
                        .imageSubresource = {aspect, mip, layer, 1},
                        .imageOffset = {0, 0, 0},
                        .imageExtent = {sub.width, sub.height, sub.depth},
                    });
                }
            }
            cmdBuf.copyBufferToImage(vk::Buffer(stagingBuf), vk::Image(image),
                                     vk::ImageLayout::eTransferDstOptimal, regions);

            // dstStage=BottomOfPipe is the only legal "end of work"
            // mask on a transfer queue; shader visibility comes from
            // the timeline-semaphore wait on the graphics submit.
            vk::ImageMemoryBarrier2 toRead{
                .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eBottomOfPipe,
                .dstAccessMask = {},
                .oldLayout = vk::ImageLayout::eTransferDstOptimal,
                .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
                .image = vk::Image(image),
                .subresourceRange = {aspect, 0, mipLevels, 0, layers},
            };
            cmdBuf.pipelineBarrier2(
                {.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &toRead});
        });
}

} // namespace

TextureHandle VulkanDevice::CreateTexture(const TextureDesc& desc, const void* initialPixels) {
    auto& state = *state_;
    const vk::Format fmt = ToVkFormat(desc.format);
    if (fmt == vk::Format::eUndefined)
        return TextureHandle::Invalid;

    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = static_cast<VkFormat>(fmt);
    ici.extent = {static_cast<u32>(desc.width), static_cast<u32>(desc.height), 1};
    ici.mipLevels = static_cast<u32>(desc.mipLevels);
    ici.arrayLayers = static_cast<u32>(desc.arraySize);
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = 0;
    if (hasFlag(desc.usage, TextureUsage::ShaderResource))
        ici.usage |= VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (hasFlag(desc.usage, TextureUsage::RenderTarget))
        ici.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (hasFlag(desc.usage, TextureUsage::DepthStencil))
        ici.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (hasFlag(desc.usage, TextureUsage::Storage))
        ici.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    // Sampled images that get uploaded on the transfer queue need
    // CONCURRENT sharing (QFOT barriers buy back nothing on modern
    // drivers). RTs stay EXCLUSIVE — they don't cross families.
    const bool sampledImg = hasFlag(desc.usage, TextureUsage::ShaderResource);
    const u32 sharedFamilies[2] = {state.queueFamily, state.transferQueueFamily};
    if (sampledImg && state.hasAsyncTransfer) {
        ici.sharingMode = VK_SHARING_MODE_CONCURRENT;
        ici.queueFamilyIndexCount = 2;
        ici.pQueueFamilyIndices = sharedFamilies;
    } else {
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }
    if (desc.isCube)
        ici.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;

    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;

    TextureEntry texture{};
    if (vmaCreateImage(state.allocator, &ici, &aci, &texture.image, &texture.allocation, nullptr) !=
        VK_SUCCESS) {
        return TextureHandle::Invalid;
    }

    const bool isDepth = hasFlag(desc.usage, TextureUsage::DepthStencil);
    const bool hasStencilAspect =
        (fmt == vk::Format::eD24UnormS8Uint || fmt == vk::Format::eD32SfloatS8Uint);
    texture.aspect =
        isDepth ? (vk::ImageAspectFlagBits::eDepth |
                   (hasStencilAspect ? vk::ImageAspectFlagBits::eStencil : vk::ImageAspectFlags{}))
                : vk::ImageAspectFlags(vk::ImageAspectFlagBits::eColor);

    // eCubeArray for every cube, including a lone one (arraySize 6). D3D11
    // and D3D12 have always built TEXTURECUBEARRAY SRVs unconditionally, so
    // an eCube here would have meant one shader declaration could not satisfy
    // both families; a one-element cube array satisfies all four. arraySize is
    // a multiple of 6 either way.
    vk::ImageViewType viewType = desc.isCube            ? vk::ImageViewType::eCubeArray
                                 : (desc.arraySize > 1) ? vk::ImageViewType::e2DArray
                                                        : vk::ImageViewType::e2D;
    auto viewR = state.device.createImageView({
        .image = vk::Image(texture.image),
        .viewType = viewType,
        .format = fmt,
        .subresourceRange =
            {
                .aspectMask = texture.aspect,
                .baseMipLevel = 0,
                .levelCount = static_cast<u32>(desc.mipLevels),
                .baseArrayLayer = 0,
                .layerCount = static_cast<u32>(desc.arraySize),
            },
    });
    if (viewR.result != vk::Result::eSuccess) {
        vmaDestroyImage(state.allocator, texture.image, texture.allocation);
        return TextureHandle::Invalid;
    }
    texture.ownedView = std::move(viewR.value);
    texture.view = *texture.ownedView;

    texture.format = fmt;
    texture.currentLayout = vk::ImageLayout::eUndefined;
    texture.width = desc.width;
    texture.height = desc.height;
    texture.arrayLayers = static_cast<u32>(std::max(1, desc.arraySize));
    texture.mipLevels = static_cast<u32>(std::max(1, desc.mipLevels));
    texture.colorAttachment = hasFlag(desc.usage, TextureUsage::RenderTarget);
    texture.viewType = viewType;
    texture.ownsImage = true;

    const bool sampled = hasFlag(desc.usage, TextureUsage::ShaderResource);
    texture.sampledDepth = isDepth && sampled;
    const bool hasInitData = sampled && initialPixels != nullptr;
    const VkImage rawImage = texture.image;

    // Upload before SlotMap insert so a failure orphans the local entry.
    if (hasInitData) {
        if (!UploadTexturePixels(state, rawImage, desc, texture.aspect, initialPixels)) {
            vmaDestroyImage(state.allocator, texture.image, texture.allocation);
            return TextureHandle::Invalid;
        }
        texture.currentLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    }

    const u64 slot = state.textures.Insert(std::move(texture));
    // Sampled textures without initial data get transitioned by
    // EnsureRecording at the next frame start.
    if (sampled && !hasInitData) {
        state.pendingSrvTransitions.push_back(slot);
    }
    return static_cast<TextureHandle>(slot);
}

TextureHandle VulkanDevice::CreateVolumeTexture(const VolumeTextureDesc& desc, const void* initial) {
    auto& state = *state_;
    const vk::Format fmt = ToVkFormat(desc.format);
    // A storage volume is the native D3D12 programs' alone.
    if (fmt == vk::Format::eUndefined || desc.width <= 0 || desc.height <= 0 || desc.depth <= 0 ||
        desc.storage)
        return TextureHandle::Invalid;
    const u32 mips = static_cast<u32>(std::max(1, desc.mipLevels));

    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_3D;
    ici.format = static_cast<VkFormat>(fmt);
    ici.extent = {static_cast<u32>(desc.width), static_cast<u32>(desc.height),
                  static_cast<u32>(desc.depth)};
    ici.mipLevels = mips;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (desc.renderTarget) {
        // A pass draws one depth slice through a 2D view of it.
        ici.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        ici.flags = VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
    }
    // Sampled, so CONCURRENT where uploads take the transfer queue, as CreateTexture's.
    const u32 sharedFamilies[2] = {state.queueFamily, state.transferQueueFamily};
    if (state.hasAsyncTransfer) {
        ici.sharingMode = VK_SHARING_MODE_CONCURRENT;
        ici.queueFamilyIndexCount = 2;
        ici.pQueueFamilyIndices = sharedFamilies;
    } else {
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }

    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    TextureEntry texture{};
    if (vmaCreateImage(state.allocator, &ici, &aci, &texture.image, &texture.allocation, nullptr) !=
        VK_SUCCESS)
        return TextureHandle::Invalid;

    auto viewR = state.device.createImageView({
        .image = vk::Image(texture.image),
        .viewType = vk::ImageViewType::e3D,
        .format = fmt,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, mips, 0, 1},
    });
    if (viewR.result != vk::Result::eSuccess) {
        vmaDestroyImage(state.allocator, texture.image, texture.allocation);
        return TextureHandle::Invalid;
    }
    texture.ownedView = std::move(viewR.value);
    texture.view = *texture.ownedView;
    texture.format = fmt;
    texture.currentLayout = vk::ImageLayout::eUndefined;
    texture.width = desc.width;
    texture.height = desc.height;
    texture.depth = static_cast<u32>(desc.depth);
    texture.mipLevels = mips;
    texture.colorAttachment = desc.renderTarget;
    texture.viewType = vk::ImageViewType::e3D;

    if (initial) {
        const TextureDesc upload{.width = desc.width, .height = desc.height,
                                 .mipLevels = static_cast<i32>(mips), .format = desc.format};
        if (!UploadTexturePixels(state, texture.image, upload, texture.aspect, initial,
                                 texture.depth)) {
            vmaDestroyImage(state.allocator, texture.image, texture.allocation);
            return TextureHandle::Invalid;
        }
        texture.currentLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    }
    const u64 slot = state.textures.Insert(std::move(texture));
    if (!initial)
        state.pendingSrvTransitions.push_back(slot);
    return static_cast<TextureHandle>(slot);
}

namespace {

TextureHandle CreateRenderTargetImage(VulkanDeviceState& state, i32 w, i32 h, vk::Format fmt,
                                      VkImageUsageFlags usage, vk::ImageAspectFlags aspect) {
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = static_cast<VkFormat>(fmt);
    ici.extent = {static_cast<u32>(w), static_cast<u32>(h), 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;

    TextureEntry texture{};
    if (vmaCreateImage(state.allocator, &ici, &aci, &texture.image, &texture.allocation, nullptr) !=
        VK_SUCCESS) {
        return TextureHandle::Invalid;
    }
    texture.aspect = aspect;

    auto viewR = state.device.createImageView({
        .image = vk::Image(texture.image),
        .viewType = vk::ImageViewType::e2D,
        .format = fmt,
        .subresourceRange = {aspect, 0, 1, 0, 1},
    });
    if (viewR.result != vk::Result::eSuccess) {
        vmaDestroyImage(state.allocator, texture.image, texture.allocation);
        return TextureHandle::Invalid;
    }
    texture.ownedView = std::move(viewR.value);
    texture.view = *texture.ownedView;
    texture.format = fmt;
    texture.currentLayout = vk::ImageLayout::eUndefined;
    texture.width = w;
    texture.height = h;
    texture.ownsImage = true;
    texture.colorAttachment = (usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0;
    return static_cast<TextureHandle>(state.textures.Insert(std::move(texture)));
}

} // namespace

TextureHandle VulkanDevice::CreateColorTarget(i32 w, i32 h, Format f) {
    const vk::Format fmt = ToVkFormat(f);
    if (fmt == vk::Format::eUndefined)
        return TextureHandle::Invalid;
    return CreateRenderTargetImage(*state_, w, h, fmt,
                                   VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                   vk::ImageAspectFlagBits::eColor);
}

TextureHandle VulkanDevice::CreateDepthTarget(i32 w, i32 h, Format f) {
    const vk::Format fmt = ToVkFormat(f);
    if (fmt == vk::Format::eUndefined)
        return TextureHandle::Invalid;
    const bool hasStencil =
        (fmt == vk::Format::eD24UnormS8Uint || fmt == vk::Format::eD32SfloatS8Uint);
    const auto aspect = vk::ImageAspectFlagBits::eDepth |
                        (hasStencil ? vk::ImageAspectFlags(vk::ImageAspectFlagBits::eStencil)
                                    : vk::ImageAspectFlags{});
    const TextureHandle handle = CreateRenderTargetImage(
        *state_, w, h, fmt,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, aspect);
    auto* texture = state_->textures.Get(static_cast<u64>(handle));
    if (!texture)
        return handle;
    texture->sampledDepth = true;
    // A view may name one aspect only when it is sampled.
    if (hasStencil) {
        auto viewR = state_->device.createImageView({
            .image = vk::Image(texture->image),
            .viewType = vk::ImageViewType::e2D,
            .format = fmt,
            .subresourceRange = {vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1},
        });
        if (viewR.result == vk::Result::eSuccess)
            texture->depthOnlyView = std::move(viewR.value);
    }
    return handle;
}

VkImageView DepthSliceView(VulkanDeviceState& state, TextureEntry& texture, u32 slice) {
    if (!texture.image || slice >= texture.arrayLayers ||
        !(texture.aspect & vk::ImageAspectFlagBits::eDepth))
        return VK_NULL_HANDLE;
    while (texture.sliceViews.size() <= slice)
        texture.sliceViews.emplace_back(nullptr);
    if (!*texture.sliceViews[slice]) {
        auto viewR = state.device.createImageView({
            .image = vk::Image(texture.image),
            .viewType = vk::ImageViewType::e2D,
            .format = texture.format,
            .subresourceRange = {texture.aspect, 0, 1, slice, 1},
        });
        if (viewR.result != vk::Result::eSuccess)
            return VK_NULL_HANDLE;
        texture.sliceViews[slice] = std::move(viewR.value);
    }
    return *texture.sliceViews[slice];
}

VkImageView SubresourceView(VulkanDeviceState& state, TextureEntry& texture, u32 mip, u32 layer) {
    if (!texture.image || !texture.ownsImage || !texture.colorAttachment ||
        mip >= texture.mipLevels || layer >= std::max(texture.arrayLayers, texture.depth))
        return VK_NULL_HANDLE;
    const u32 index = layer * texture.mipLevels + mip;
    while (texture.subresourceViews.size() <= index)
        texture.subresourceViews.emplace_back(nullptr);
    if (!*texture.subresourceViews[index]) {
        auto viewR = state.device.createImageView({
            .image = vk::Image(texture.image),
            .viewType = vk::ImageViewType::e2D,
            .format = texture.format,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, mip, 1, layer, 1},
        });
        if (viewR.result != vk::Result::eSuccess)
            return VK_NULL_HANDLE;
        texture.subresourceViews[index] = std::move(viewR.value);
    }
    return *texture.subresourceViews[index];
}

VkImageView MipView(VulkanDeviceState& state, TextureEntry& texture, u32 mip) {
    if (!texture.image || !texture.ownsImage || mip >= texture.mipLevels)
        return VK_NULL_HANDLE;
    while (texture.mipViews.size() <= mip)
        texture.mipViews.emplace_back(nullptr);
    if (!*texture.mipViews[mip]) {
        // A depth-stencil image samples its depth alone, as depthOnlyView does.
        const vk::ImageAspectFlags aspect =
            (texture.aspect & vk::ImageAspectFlagBits::eDepth)
                ? vk::ImageAspectFlags(vk::ImageAspectFlagBits::eDepth)
                : texture.aspect;
        auto viewR = state.device.createImageView({
            .image = vk::Image(texture.image),
            .viewType = texture.viewType,
            .format = texture.format,
            .subresourceRange = {aspect, mip, 1, 0, texture.arrayLayers},
        });
        if (viewR.result != vk::Result::eSuccess)
            return VK_NULL_HANDLE;
        texture.mipViews[mip] = std::move(viewR.value);
    }
    return *texture.mipViews[mip];
}

void VulkanDevice::Destroy(TextureHandle h) {
    auto& state = *state_;
    auto* texture = state.textures.Get(static_cast<u64>(h));
    if (!texture)
        return;
    TextureEntry moved = std::move(*texture);
    state.textures.Remove(static_cast<u64>(h));
    state.pendingDeletes.push_back(MakePendingDelete(
        state.nextSubmitValue, [owned = std::move(moved)](VulkanDeviceState& st) mutable {
            // ownedView auto-destroys. Proxies (!ownsImage) borrow
            // swap-chain images and skip vmaDestroyImage.
            if (owned.ownsImage && owned.image && owned.allocation)
                vmaDestroyImage(st.allocator, owned.image, owned.allocation);
        }));
}

// ── Readback ─────────────────────────────────────────────────────────────
//
// Copy a rendered image into a host-visible buffer and map it. Two things
// this has to get right that the upload path does not:
//
//   * The frame's rendering is recorded but not submitted until Present, and
//     an off-screen target is never presented. SubmitFrame is the headless
//     flush; without it the copy reads an image nothing has drawn into yet
//     and every pixel comes back black.
//   * The copy runs on the GRAPHICS queue, not the transfer queue. The image
//     is owned by the graphics family, and when the device picked a dedicated
//     transfer family (hasAsyncTransfer) reading it from there without an
//     ownership transfer is undefined.
bool VulkanDevice::IsTextureSrgb(TextureHandle h) const {
    const auto* tex = state_->textures.Get(static_cast<u64>(h));
    if (!tex)
        return false;
    // An sRGB format is exactly one that has a distinct linear partner.
    return LinearPartnerOf(tex->format) != tex->format;
}

bool VulkanDevice::ReadbackTexture(TextureHandle h, i32 width, i32 height,
                                   std::vector<u8>& outRgba) {
    auto& state = *state_;
    auto* tex = state.textures.Get(static_cast<u64>(h));
    if (!tex || tex->image == VK_NULL_HANDLE || width <= 0 || height <= 0)
        return false;
    // A size mismatch means the target was resized under the caller; cropping
    // silently would hand back a torn image.
    if (tex->width != width || tex->height != height)
        return false;

    // Flush whatever this frame recorded, then let it finish.
    SubmitFrame();
    WaitIdle();

    constexpr size_t kBpp = 4;
    const size_t rowBytes = static_cast<size_t>(width) * kBpp;
    const VkDeviceSize totalBytes = rowBytes * static_cast<size_t>(height);

    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = totalBytes;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer dstBuf = VK_NULL_HANDLE;
    VmaAllocation dstAlloc = VK_NULL_HANDLE;
    VmaAllocationInfo dstInfo{};
    if (vmaCreateBuffer(state.allocator, &bci, &aci, &dstBuf, &dstAlloc, &dstInfo) != VK_SUCCESS)
        return false;

    // The current frame's pool is graphics-family and idle after the flush
    // above; the buffer is freed before anything resets it.
    auto& frame = state.frames[state.frameIndex];
    auto cbsR = state.device.allocateCommandBuffers({
        .commandPool = *frame.commandPool,
        .level = vk::CommandBufferLevel::ePrimary,
        .commandBufferCount = 1,
    });
    if (cbsR.result != vk::Result::eSuccess) {
        vmaDestroyBuffer(state.allocator, dstBuf, dstAlloc);
        return false;
    }
    vk::raii::CommandBuffer cmdBuf = std::move(cbsR.value[0]);
    (void)cmdBuf.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit});

    // Transition from the layout the last pass left, and put it back after —
    // the rest of the frame still expects to find it there. Transitioning
    // from eUndefined would be legal but would discard the contents, which is
    // exactly what must not happen here.
    const vk::ImageLayout original = tex->currentLayout == vk::ImageLayout::eUndefined
                                         ? vk::ImageLayout::eColorAttachmentOptimal
                                         : tex->currentLayout;
    vk::ImageMemoryBarrier2 toCopy{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eCopy,
        .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
        .oldLayout = original,
        .newLayout = vk::ImageLayout::eTransferSrcOptimal,
        .image = vk::Image(tex->image),
        .subresourceRange = {tex->aspect, 0, 1, 0, 1},
    };
    cmdBuf.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &toCopy});

    vk::BufferImageCopy region{
        .bufferOffset = 0,
        .bufferRowLength = 0,   // tightly packed
        .bufferImageHeight = 0, // ditto
        .imageSubresource = {tex->aspect, 0, 0, 1},
        .imageOffset = {0, 0, 0},
        .imageExtent = {static_cast<u32>(width), static_cast<u32>(height), 1},
    };
    cmdBuf.copyImageToBuffer(vk::Image(tex->image), vk::ImageLayout::eTransferSrcOptimal,
                             vk::Buffer(dstBuf), region);

    vk::ImageMemoryBarrier2 restore{
        .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
        .srcAccessMask = vk::AccessFlagBits2::eTransferRead,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryRead,
        .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
        .newLayout = original,
        .image = vk::Image(tex->image),
        .subresourceRange = {tex->aspect, 0, 1, 0, 1},
    };
    cmdBuf.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &restore});
    (void)cmdBuf.end();
    tex->currentLayout = original;
    SyncProxyLayout(state, *tex);

    auto fenceR = state.device.createFence({});
    if (fenceR.result != vk::Result::eSuccess) {
        vmaDestroyBuffer(state.allocator, dstBuf, dstAlloc);
        return false;
    }
    vk::raii::Fence fence = std::move(fenceR.value);
    vk::CommandBufferSubmitInfo cbInfo{.commandBuffer = *cmdBuf};
    vk::SubmitInfo2 submit{.commandBufferInfoCount = 1, .pCommandBufferInfos = &cbInfo};
    ReportDeviceLost(state, state.queue.submit2(submit, *fence), "readback submit");
    ReportDeviceLost(state, state.device.waitForFences({*fence}, VK_TRUE, UINT64_MAX),
                     "readback fence");

    vmaInvalidateAllocation(state.allocator, dstAlloc, 0, totalBytes);
    const auto* mapped = static_cast<const u8*>(dstInfo.pMappedData);
    if (!mapped) {
        vmaDestroyBuffer(state.allocator, dstBuf, dstAlloc);
        return false;
    }

    const bool bgra =
        tex->format == vk::Format::eB8G8R8A8Unorm || tex->format == vk::Format::eB8G8R8A8Srgb;
    outRgba.resize(totalBytes);
    std::memcpy(outRgba.data(), mapped, totalBytes);
    if (bgra) {
        // The contract is RGBA8; swap-chain images are usually BGRA.
        for (size_t i = 0; i + 3 < outRgba.size(); i += kBpp)
            std::swap(outRgba[i], outRgba[i + 2]);
    }
    vmaDestroyBuffer(state.allocator, dstBuf, dstAlloc);
    return true;
}

} // namespace whiteout::flakes::gfx::vulkan

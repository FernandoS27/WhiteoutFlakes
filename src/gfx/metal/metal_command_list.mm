// MetalCommandList — Phase D implementation.
//
// Real per-stage binding + Draw / DrawIndexed. Bind* stashes into
// scratch arrays; FlushBindings translates the dirty subset into
// setVertex*/setFragment* calls on the active render encoder right
// before each Draw. The (stage, slot) → Metal per-stage buffer/texture/
// sampler index mapping mirrors slangc's emit:
//   • VS  slot N → vertex   stage index N
//   • PS  slot N → fragment stage index (N - kStageBindingShift)
// kStageBindingShift = 16 keeps PS slot bookkeeping in the upper half
// of the abstract index space (consistent with the Vulkan / WebGPU
// backends), while the per-stage Metal call sees a clean 0-based index.

#include "metal_command_list.h"
#include "metal_device.h"
#include "metal_device_state.h"
#include "metal_handles.h"
#include "metal_translate.h"

#import <Metal/Metal.h>

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes::gfx::metal {

// Defined in metal_swap_chain.mm.
void AcquireSwapChainImageIfNeeded(MetalDeviceState& state, SwapChainEntry& sc);
// Defined in metal_delete_queue.mm.
void DrainPendingDeletes(MetalDeviceState& state);

namespace {

// Lazily open the per-frame command buffer at first BeginRenderPass /
// CopyBuffer / Dispatch. Mirrors webgpu_command_list.cpp's
// EnsureEncoderOpen pattern: one command buffer per frame, Present
// commits, addCompletedHandler bumps completedEpoch so the deferred-
// delete queue (drained right here at frame-open) can release safely.
FrameContext& EnsureFrameOpen(MetalDeviceState& state) {
    auto& frame = state.frames[state.currentFrame];
    if (!frame.commandBuffer) {
        // No frame-pacing wait here. EnsureFrameOpen is called from
        // BeginRenderPass *and* from CopyBuffer / ClearDepth, the
        // latter possibly before any Present has run that frame. A
        // dispatch_semaphore wait here would over-acquire (wait twice
        // in a single logical frame) and deadlock once nobody signals
        // in time. Pacing comes from [CAMetalLayer nextDrawable] in
        // AcquireSwapChainImageIfNeeded, which blocks on the layer's
        // drawable queue (maximumDrawableCount = kFramesInFlight).
        DrainPendingDeletes(state);
        // Use the descriptor variant so we can opt into the
        // EncoderExecutionStatus error reporting — without this, a
        // device-lost CB's `error.userInfo[MTLCommandBufferEncoderInfoErrorKey]`
        // is nil and we lose all signpost / encoder-label context.
        MTLCommandBufferDescriptor* cbd = [[MTLCommandBufferDescriptor alloc] init];
        cbd.errorOptions = MTLCommandBufferErrorOptionEncoderExecutionStatus;
        cbd.retainedReferences = YES;
        frame.commandBuffer =
            [state.commandQueue commandBufferWithDescriptor:cbd];
        if (state.validationRequested && frame.commandBuffer)
            frame.commandBuffer.label = @"wf.frame";
        frame.recording = true;
    }
    return frame;
}

SwapChainEntry* SwapChainOwnerOfTexture(MetalDeviceState& state, TextureHandle h) {
    if (h == TextureHandle::Invalid)
        return nullptr;
    auto* tex = state.textures.Get(static_cast<u64>(h));
    if (!tex || tex->swapChainProxy == SwapChainHandle::Invalid)
        return nullptr;
    return state.swapchains.Get(static_cast<u64>(tex->swapChainProxy));
}

// Translate a (stage, slot) into the per-stage Metal index. Encoded
// (idx) lives in [0, kStageBindingShift) for VS and
// [kStageBindingShift, 2*kStageBindingShift) for PS. The flush picks
// per-stage setters from the encoded idx — VS first, then PS minus the
// shift.
inline bool IsPixelIdx(u32 idx) {
    return idx >= kStageBindingShift;
}
inline u32 StageLocalIdx(u32 idx) {
    return IsPixelIdx(idx) ? idx - kStageBindingShift : idx;
}
inline u32 EncodeIdx(ShaderStage stage, u32 slot) {
    return (stage == ShaderStage::Pixel ? kStageBindingShift : 0u) + slot;
}
// A PS texture may also take t16..t47, which encode past both halves.
inline u32 TextureSlotCount(ShaderStage stage) {
    return stage == ShaderStage::Pixel ? kSrvBindingCount + kPsHighSrvCount : kSrvBindingCount;
}

} // namespace

MetalCommandList::MetalCommandList(MetalDevice& device) : device_(device) {}
MetalCommandList::~MetalCommandList() = default;

// ============================================================
// BeginRenderPass / EndRenderPass
// ============================================================

void MetalCommandList::BeginRenderPass(TextureHandle color, TextureHandle depth,
                                       const f32 clearColor[4], f32 clearDepth,
                                       u8 clearStencil) {
    // No colour is a depth-only pass, which comes with a null clearColor.
    if (color == TextureHandle::Invalid) {
        if (!BeginDepthSlicePass(depth, 0, clearDepth, clearStencil))
            std::fprintf(stderr, "[gfx/metal] BeginRenderPass: no attachment available\n");
        return;
    }
    f32 clears[1][4] = {};
    if (clearColor)
        std::memcpy(clears[0], clearColor, sizeof(clears[0]));
    const TextureHandle colors[1] = {color};
    BeginRenderPass(colors, 1, depth, clears, clearDepth, clearStencil);
}

void MetalCommandList::BeginRenderPass(const TextureHandle* colors, u32 colorCount,
                                       TextureHandle depth, const f32 (*clearColors)[4],
                                       f32 clearDepth, u8 clearStencil) {
    assert(colorCount <= kMaxColorAttachments && "Metal BeginRenderPass: too many color attachments");
    @autoreleasepool {
        auto& state = device_.State();

        // Acquire-on-first-bind sweeps every color slot so a back-buffer
        // anywhere in the MRT list still gets its drawable acquired.
        for (u32 i = 0; i < colorCount; ++i) {
            if (auto* sc = SwapChainOwnerOfTexture(state, colors[i]))
                AcquireSwapChainImageIfNeeded(state, *sc);
        }

        auto* slot0Tex = (colorCount > 0)
                             ? state.textures.Get(static_cast<u64>(colors[0]))
                             : nullptr;
        if (!slot0Tex || !slot0Tex->texture) {
            std::fprintf(stderr,
                "[gfx/metal] BeginRenderPass: color attachment unavailable\n");
            return;
        }

        FrameContext& frame = EnsureFrameOpen(state);

        // Metal forbids render + compute encoders on the same CB.
        // Close prior compute/blit encoders cleanly.
        if (frame.computeEncoder) {
            [frame.computeEncoder endEncoding];
            frame.computeEncoder = nil;
        }
        if (frame.blitEncoder) {
            [frame.blitEncoder endEncoding];
            frame.blitEncoder = nil;
        }


        MTLRenderPassDescriptor* rpd = [MTLRenderPassDescriptor renderPassDescriptor];
        // MRT: walk every requested color slot and attach in-order.
        u32 boundSlot = 0;
        for (u32 i = 0; i < colorCount; ++i) {
            auto* tex = state.textures.Get(static_cast<u64>(colors[i]));
            if (!tex || !tex->texture)
                continue;
            MTLRenderPassColorAttachmentDescriptor* ca = rpd.colorAttachments[boundSlot++];
            ca.texture = tex->texture;
            ca.loadAction = MTLLoadActionClear;
            ca.storeAction = MTLStoreActionStore;
            ca.clearColor = MTLClearColorMake(clearColors[i][0], clearColors[i][1],
                                              clearColors[i][2], clearColors[i][3]);
        }
        // Legacy alias for code further down that referenced the
        // pre-MRT single-color variable name.
        auto* colorTex = slot0Tex;

        frame.passHasDepth = false;
        if (auto* depthTex = state.textures.Get(static_cast<u64>(depth))) {
            if (depthTex->texture) {
                rpd.depthAttachment.texture = depthTex->texture;
                rpd.depthAttachment.loadAction = MTLLoadActionClear;
                rpd.depthAttachment.storeAction = MTLStoreActionStore;
                rpd.depthAttachment.clearDepth = clearDepth;
                if (HasStencilAspect(depthTex->format)) {
                    rpd.stencilAttachment.texture = depthTex->texture;
                    rpd.stencilAttachment.loadAction = MTLLoadActionClear;
                    rpd.stencilAttachment.storeAction = MTLStoreActionStore;
                    rpd.stencilAttachment.clearStencil = clearStencil;
                }
                frame.passHasDepth = true;
            }
        }

        frame.renderEncoder = [frame.commandBuffer renderCommandEncoderWithDescriptor:rpd];
        [frame.renderEncoder setStencilReferenceValue:stencilRef_];
        // Always label encoders — costs nothing and is the only way to
        // identify them in a CB-error backtrace. The label includes the
        // color attachment's texture address so multi-pass frames can
        // distinguish HDR-scene / tonemap / swap-chain passes.
        if (frame.renderEncoder)
            frame.renderEncoder.label = [NSString stringWithFormat:@"wf.pass:%p",
                                                                    colorTex->texture];

        // Reset per-pass state. Encoders don't carry over state across
        // their own end/begin pair, so any cached "last bound" must
        // re-issue. We re-issue lazily through the dirty arrays.
        for (auto& cb : pendingCBs_)
            cb = {};
        for (auto& sr : pendingSRVs_)
            sr = {};
        for (auto& sm : pendingSamplers_)
            sm = {};
        pendingVBs_ = {};
        pendingVsStorage_ = {};
        lastBoundPipeline_ = PipelineHandle::Invalid;
    }
}

void MetalCommandList::BeginRenderPassLoad(TextureHandle color, TextureHandle depth,
                                           f32 clearDepth, u8 clearStencil, bool loadDepth) {
    BeginLoadPass(&color, 1, depth, clearDepth, clearStencil, loadDepth);
}

void MetalCommandList::BeginRenderPassLoadMrt(const TextureHandle* colors, u32 colorCount,
                                              TextureHandle depth, bool loadDepth) {
    BeginLoadPass(colors, colorCount, depth, 1.0f, 0, loadDepth);
}

void MetalCommandList::BeginLoadPass(const TextureHandle* colors, u32 colorCount,
                                     TextureHandle depth, f32 clearDepth, u8 clearStencil,
                                     bool loadDepth) {
    assert(colorCount <= kMaxColorAttachments && "Metal BeginRenderPassLoad: too many color attachments");
    @autoreleasepool {
        auto& state = device_.State();
        for (u32 i = 0; i < colorCount; ++i) {
            if (auto* sc = SwapChainOwnerOfTexture(state, colors[i]))
                AcquireSwapChainImageIfNeeded(state, *sc);
        }

        auto* colorTex = colorCount > 0 ? state.textures.Get(static_cast<u64>(colors[0])) : nullptr;
        // No colour at all is a depth-only pass; a colour with no image is not.
        const bool depthOnly = colorCount == 0 || colors[0] == TextureHandle::Invalid;
        if (depthOnly ? !state.textures.Get(static_cast<u64>(depth)) : (!colorTex || !colorTex->texture)) {
            std::fprintf(stderr, "[gfx/metal] BeginRenderPassLoad: color attachment unavailable\n");
            return;
        }

        FrameContext& frame = EnsureFrameOpen(state);
        if (frame.computeEncoder) {
            [frame.computeEncoder endEncoding];
            frame.computeEncoder = nil;
        }
        if (frame.blitEncoder) {
            [frame.blitEncoder endEncoding];
            frame.blitEncoder = nil;
        }

        MTLRenderPassDescriptor* rpd = [MTLRenderPassDescriptor renderPassDescriptor];
        u32 boundSlot = 0;
        for (u32 i = 0; i < colorCount; ++i) {
            auto* tex = state.textures.Get(static_cast<u64>(colors[i]));
            if (!tex || !tex->texture)
                continue;
            MTLRenderPassColorAttachmentDescriptor* ca = rpd.colorAttachments[boundSlot++];
            ca.texture = tex->texture;
            // Load-op preserves the prior contents.
            ca.loadAction = MTLLoadActionLoad;
            ca.storeAction = MTLStoreActionStore;
        }

        frame.passHasDepth = false;
        if (auto* depthTex = state.textures.Get(static_cast<u64>(depth))) {
            if (depthTex->texture) {
                rpd.depthAttachment.texture = depthTex->texture;
                rpd.depthAttachment.loadAction =
                    loadDepth ? MTLLoadActionLoad : MTLLoadActionClear;
                rpd.depthAttachment.storeAction = MTLStoreActionStore;
                rpd.depthAttachment.clearDepth = clearDepth;
                if (HasStencilAspect(depthTex->format)) {
                    rpd.stencilAttachment.texture = depthTex->texture;
                    rpd.stencilAttachment.loadAction =
                        loadDepth ? MTLLoadActionLoad : MTLLoadActionClear;
                    rpd.stencilAttachment.storeAction = MTLStoreActionStore;
                    rpd.stencilAttachment.clearStencil = clearStencil;
                }
                frame.passHasDepth = true;
            }
        }

        frame.renderEncoder = [frame.commandBuffer renderCommandEncoderWithDescriptor:rpd];
        [frame.renderEncoder setStencilReferenceValue:stencilRef_];
        if (frame.renderEncoder)
            frame.renderEncoder.label = [NSString stringWithFormat:@"wf.pass.load:%p",
                                                                    colorTex ? colorTex->texture : nil];

        for (auto& cb : pendingCBs_)
            cb = {};
        for (auto& sr : pendingSRVs_)
            sr = {};
        for (auto& sm : pendingSamplers_)
            sm = {};
        pendingVBs_ = {};
        pendingVsStorage_ = {};
        lastBoundPipeline_ = PipelineHandle::Invalid;
    }
}

bool MetalCommandList::BeginDepthSlicePass(TextureHandle depth, u32 arraySlice, f32 clearDepth,
                                           u8 clearStencil) {
    @autoreleasepool {
        auto& state = device_.State();
        auto* tex = state.textures.Get(static_cast<u64>(depth));
        // arraySize counts a cube array's faces, as the attachment's slice does.
        if (!tex || !tex->texture || !tex->isDepth ||
            arraySlice >= static_cast<u32>(tex->arraySize))
            return false;

        FrameContext& frame = EnsureFrameOpen(state);
        if (frame.computeEncoder) {
            [frame.computeEncoder endEncoding];
            frame.computeEncoder = nil;
        }
        if (frame.blitEncoder) {
            [frame.blitEncoder endEncoding];
            frame.blitEncoder = nil;
        }

        MTLRenderPassDescriptor* rpd = [MTLRenderPassDescriptor renderPassDescriptor];
        rpd.depthAttachment.texture = tex->texture;
        rpd.depthAttachment.slice = arraySlice;
        rpd.depthAttachment.loadAction = MTLLoadActionClear;
        rpd.depthAttachment.storeAction = MTLStoreActionStore;
        rpd.depthAttachment.clearDepth = clearDepth;
        if (HasStencilAspect(tex->format)) {
            rpd.stencilAttachment.texture = tex->texture;
            rpd.stencilAttachment.slice = arraySlice;
            rpd.stencilAttachment.loadAction = MTLLoadActionClear;
            rpd.stencilAttachment.storeAction = MTLStoreActionStore;
            rpd.stencilAttachment.clearStencil = clearStencil;
        }
        frame.passHasDepth = true;

        // The encoder's default viewport and scissor cover the attachment.
        frame.renderEncoder = [frame.commandBuffer renderCommandEncoderWithDescriptor:rpd];
        [frame.renderEncoder setStencilReferenceValue:stencilRef_];
        if (frame.renderEncoder)
            frame.renderEncoder.label =
                [NSString stringWithFormat:@"wf.pass.depth:%p:%u", tex->texture, arraySlice];

        for (auto& cb : pendingCBs_)
            cb = {};
        for (auto& sr : pendingSRVs_)
            sr = {};
        for (auto& sm : pendingSamplers_)
            sm = {};
        pendingVBs_ = {};
        pendingVsStorage_ = {};
        lastBoundPipeline_ = PipelineHandle::Invalid;
        return frame.renderEncoder != nil;
    }
}

bool MetalCommandList::BeginColorSubresourcePass(const TextureHandle* colors, u32 colorCount,
                                                 u32 mip, u32 slice,
                                                 const f32 (*clearColors)[4]) {
    if (colorCount == 0 || colorCount > kMaxColorAttachments)
        return false;
    @autoreleasepool {
        auto& state = device_.State();
        TextureEntry* texs[kMaxColorAttachments] = {};
        i32 width = 0;
        i32 height = 0;
        for (u32 i = 0; i < colorCount; ++i) {
            texs[i] = state.textures.Get(static_cast<u64>(colors[i]));
            auto* tex = texs[i];
            if (!tex || !tex->texture || !tex->ownsTexture || tex->isDepth ||
                !(tex->texture.usage & MTLTextureUsageRenderTarget) ||
                mip >= static_cast<u32>(tex->mipLevels))
                return false;
            // A volume's slices are its depth's, fewer down the mips.
            const NSUInteger slices = tex->texture.textureType == MTLTextureType3D
                                          ? std::max<NSUInteger>(1, tex->texture.depth >> mip)
                                          : static_cast<NSUInteger>(tex->arraySize);
            if (slice >= slices)
                return false;
            const i32 w = std::max(1, tex->width >> mip);
            const i32 h = std::max(1, tex->height >> mip);
            if (i > 0 && (w != width || h != height))
                return false;
            width = w;
            height = h;
        }

        FrameContext& frame = EnsureFrameOpen(state);
        if (frame.computeEncoder) {
            [frame.computeEncoder endEncoding];
            frame.computeEncoder = nil;
        }
        if (frame.blitEncoder) {
            [frame.blitEncoder endEncoding];
            frame.blitEncoder = nil;
        }

        // Attachments name the level and slice directly; no view needed.
        MTLRenderPassDescriptor* rpd = [MTLRenderPassDescriptor renderPassDescriptor];
        for (u32 i = 0; i < colorCount; ++i) {
            MTLRenderPassColorAttachmentDescriptor* ca = rpd.colorAttachments[i];
            ca.texture = texs[i]->texture;
            ca.level = mip;
            if (texs[i]->texture.textureType == MTLTextureType3D)
                ca.depthPlane = slice;
            else
                ca.slice = slice;
            ca.loadAction = clearColors ? MTLLoadActionClear : MTLLoadActionLoad;
            ca.storeAction = MTLStoreActionStore;
            if (clearColors)
                ca.clearColor = MTLClearColorMake(clearColors[i][0], clearColors[i][1],
                                                  clearColors[i][2], clearColors[i][3]);
        }
        frame.passHasDepth = false;

        // The encoder's default viewport and scissor cover the attachment: the mip.
        frame.renderEncoder = [frame.commandBuffer renderCommandEncoderWithDescriptor:rpd];
        [frame.renderEncoder setStencilReferenceValue:stencilRef_];
        if (frame.renderEncoder)
            frame.renderEncoder.label = [NSString stringWithFormat:@"wf.pass.sub:%p:%u:%u",
                                                                    texs[0]->texture, mip, slice];

        for (auto& cb : pendingCBs_)
            cb = {};
        for (auto& sr : pendingSRVs_)
            sr = {};
        for (auto& sm : pendingSamplers_)
            sm = {};
        pendingVBs_ = {};
        pendingVsStorage_ = {};
        lastBoundPipeline_ = PipelineHandle::Invalid;
        return frame.renderEncoder != nil;
    }
}

void MetalCommandList::SetPassStorage(std::span<const TextureHandle> textures) {
    passStorage_.fill(TextureHandle::Invalid);
    std::copy_n(textures.begin(), std::min(textures.size(), passStorage_.size()), passStorage_.begin());
}

void MetalCommandList::EndRenderPass() {
    passStorage_.fill(TextureHandle::Invalid);
    @autoreleasepool {
        auto& state = device_.State();
        FrameContext& frame = state.frames[state.currentFrame];
        if (frame.renderEncoder) {
            [frame.renderEncoder endEncoding];
            frame.renderEncoder = nil;
        }
    }
}

// ============================================================
// Viewport / Scissor
// ============================================================

void MetalCommandList::SetViewport(const Viewport& vp) {
    auto& state = device_.State();
    FrameContext& frame = state.frames[state.currentFrame];
    if (!frame.renderEncoder)
        return;
    MTLViewport mvp;
    mvp.originX = vp.x;
    mvp.originY = vp.y;
    mvp.width = vp.width;
    mvp.height = vp.height;
    mvp.znear = vp.minDepth;
    mvp.zfar = vp.maxDepth;
    [frame.renderEncoder setViewport:mvp];
}

void MetalCommandList::SetStencilRef(u32 ref) {
    stencilRef_ = ref;
    auto& state = device_.State();
    FrameContext& frame = state.frames[state.currentFrame];
    if (frame.renderEncoder)
        [frame.renderEncoder setStencilReferenceValue:ref];
}

void MetalCommandList::SetScissor(const Scissor& sc) {
    auto& state = device_.State();
    FrameContext& frame = state.frames[state.currentFrame];
    if (!frame.renderEncoder)
        return;
    MTLScissorRect r;
    r.x = static_cast<NSUInteger>(sc.x);
    r.y = static_cast<NSUInteger>(sc.y);
    r.width = static_cast<NSUInteger>(sc.width);
    r.height = static_cast<NSUInteger>(sc.height);
    [frame.renderEncoder setScissorRect:r];
}

// ============================================================
// Pipeline + binds (record-only; Flush at Draw time)
// ============================================================

void MetalCommandList::BindPipeline(PipelineHandle h) {
    lastBoundPipeline_ = h;
    auto& state = device_.State();
    FrameContext& frame = state.frames[state.currentFrame];
    auto* pso = state.pipelines.Get(static_cast<u64>(h));
    if (!pso)
        return;

    // Compute PSO: the renderer binds it without a prior BeginRenderPass.
    // Apply via the compute encoder (created lazily here if no render
    // pass is active). Draw/Dispatch don't auto-issue setComputePipelineState,
    // so we set it here. Bind* and FlushBindings still record state into
    // pendingCBs_/pendingSRVs_ which Dispatch flushes through
    // setBuffer:offset:atIndex / setTexture:atIndex / setSamplerState:atIndex
    // on the compute encoder.
    if (pso->isCompute) {
        if (frame.renderEncoder) {
            [frame.renderEncoder endEncoding];
            frame.renderEncoder = nil;
        }
        EnsureFrameOpen(state);
        if (!frame.computeEncoder) {
            frame.computeEncoder = [frame.commandBuffer computeCommandEncoder];
            if (state.validationRequested && frame.computeEncoder)
                frame.computeEncoder.label = @"wf.cs";
            // A new encoder is a new binding scope, as in BeginRenderPass:
            // the last render pass's binds must not reach the kernel.
            for (auto& cb : pendingCBs_)
                cb = {};
            for (auto& sr : pendingSRVs_)
                sr = {};
            for (auto& sm : pendingSamplers_)
                sm = {};
        }
        if (pso->compute && frame.computeEncoder)
            [frame.computeEncoder setComputePipelineState:pso->compute];
        return;
    }

    // Graphics PSO. Apply immediately (cheap on Metal — it's one ObjC
    // call). Draw doesn't need to re-issue. The encoder still requires
    // a fresh setRenderPipelineState every pass because pass state
    // doesn't carry across encoders; FlushBindings re-applies on first
    // Draw of a pass via the same lastBoundPipeline_ check.
    if (!frame.renderEncoder)
        return;
    if (!pso->graphics)
        return;

    // Pick the PSO variant matching the active pass's depth state.
    // graphicsColorOnly is only built when the primary variant has a
    // depth attachment format set (see CreateGraphicsPipeline). Both
    // variants share the same VS/PS/blend/vertex-descriptor — the
    // depth-stencil state we set below covers the depth-test side.
    const bool useColorOnly =
        !frame.passHasDepth && pso->graphicsColorOnly != nil;
    [frame.renderEncoder setRenderPipelineState:(useColorOnly
                                                     ? pso->graphicsColorOnly
                                                     : pso->graphics)];
    // Depth-stencil state is meaningless when there's no depth
    // attachment, but it's also harmless: Metal silently ignores it.
    // We still set it on depth-passes so PSOs with depthTest=false /
    // depthWrite=false retain those semantics.
    if (frame.passHasDepth && pso->depthStencil)
        [frame.renderEncoder setDepthStencilState:pso->depthStencil];
    [frame.renderEncoder setCullMode:pso->cull];
    [frame.renderEncoder setFrontFacingWinding:pso->winding];
    [frame.renderEncoder setDepthClipMode:pso->depthClip];
    [frame.renderEncoder setDepthBias:pso->depthBias
                           slopeScale:pso->slopeScaledDepthBias
                                clamp:pso->depthBiasClamp];

    // Bind the zero buffer to every phantom-attribute index this PSO
    // declared. The phantom layouts use stepFunction=Constant, so the
    // 16-byte zero window is reused for every vertex. See
    // CreateGraphicsPipeline for the synthesis path.
    if (state.zeroVertexBuffer) {
        for (u32 idx : pso->phantomBufferIndices) {
            [frame.renderEncoder setVertexBuffer:state.zeroVertexBuffer
                                          offset:0
                                         atIndex:idx];
        }
    }
}

void MetalCommandList::BindVertexBuffer(u32 slot, BufferHandle h, u32 /*stride*/,
                                        u32 offset) {
    if (slot >= kMaxVertexBufferSlots)
        return;
    auto& state = device_.State();
    FrameContext& frame = state.frames[state.currentFrame];
    if (!frame.renderEncoder)
        return;
    auto* buf = state.buffers.Get(static_cast<u64>(h));
    if (!buf || !buf->buffer)
        return;
    // Stride is baked into the PSO's vertex descriptor at create time
    // (per Wc3 / WebGPU/Vulkan parity); Metal reads it from
    // MTLVertexBufferLayoutDescriptor.stride. We ignore the runtime
    // stride arg.
    [frame.renderEncoder setVertexBuffer:buf->buffer
                                  offset:buf->currentOffset() + offset
                                 atIndex:kVertexBufferIndexBase + slot];
    pendingVBs_[slot] = {buf->buffer, buf->currentOffset() + offset, false};
}

void MetalCommandList::BindIndexBuffer(BufferHandle h, Format fmt) {
    auto& state = device_.State();
    // Stash for DrawIndexed; Metal binds the index buffer at draw time,
    // not via a SetIndexBuffer-style encoder method.
    auto* buf = state.buffers.Get(static_cast<u64>(h));
    if (!buf)
        return;
    pendingIndex_.buffer = buf->buffer;
    pendingIndex_.offset = buf->currentOffset();
    pendingIndex_.format = (fmt == Format::R32_UINT) ? MTLIndexTypeUInt32
                                                     : MTLIndexTypeUInt16;
}

void MetalCommandList::BindConstantBuffer(ShaderStage stage, u32 slot, BufferHandle h) {
    if (slot >= kCbBindingCount)
        return;
    const u32 idx = EncodeIdx(stage, slot);
    auto& state = device_.State();
    auto* buf = state.buffers.Get(static_cast<u64>(h));
    if (!buf || !buf->buffer) {
        pendingCBs_[idx] = {};
        return;
    }
    pendingCBs_[idx].buffer = h;
    pendingCBs_[idx].offset = buf->currentOffset();
    pendingCBs_[idx].size = buf->desc.size;
}

void MetalCommandList::BindShaderResource(ShaderStage stage, u32 slot, TextureHandle h) {
    if (slot >= TextureSlotCount(stage))
        return;
    const u32 idx = EncodeIdx(stage, slot);
    pendingSRVs_[idx].texture = h;
    pendingSRVs_[idx].storage = BufferHandle::Invalid;
    pendingSRVs_[idx].isBuffer = false;
    pendingSRVs_[idx].mip = kAllMips;
}

void MetalCommandList::BindShaderResourceMip(ShaderStage stage, u32 slot, TextureHandle h,
                                             u32 mip) {
    if (slot >= TextureSlotCount(stage))
        return;
    const u32 idx = EncodeIdx(stage, slot);
    pendingSRVs_[idx].texture = h;
    pendingSRVs_[idx].storage = BufferHandle::Invalid;
    pendingSRVs_[idx].isBuffer = false;
    pendingSRVs_[idx].mip = mip;
}

id<MTLTexture> MetalCommandList::PendingTexture(u32 idx) {
    const auto& ps = pendingSRVs_[idx];
    auto* tex = device_.State().textures.Get(static_cast<u64>(ps.texture));
    if (!tex || !tex->texture)
        return nil;
    if (ps.mip == kAllMips)
        return tex->texture;
    if (!tex->ownsTexture || ps.mip >= static_cast<u32>(tex->mipLevels))
        return nil;
    if (tex->mipViews.size() <= ps.mip)
        tex->mipViews.resize(ps.mip + 1, nil);
    if (!tex->mipViews[ps.mip]) {
        // Same format and type, so no MTLTextureUsagePixelFormatView is needed.
        // arraySize counts a cube array's faces, which is what `slices` wants.
        const NSUInteger slices = static_cast<NSUInteger>(tex->arraySize);
        tex->mipViews[ps.mip] =
            [tex->texture newTextureViewWithPixelFormat:tex->texture.pixelFormat
                                            textureType:tex->texture.textureType
                                                 levels:NSMakeRange(ps.mip, 1)
                                                 slices:NSMakeRange(0, slices)];
    }
    return tex->mipViews[ps.mip];
}

void MetalCommandList::BindShaderResource(ShaderStage stage, u32 slot, BufferHandle h) {
    auto& state = device_.State();
    auto* buf = state.buffers.Get(static_cast<u64>(h));
    // VS t16 and up: see pendingVsStorage_.
    if (stage == ShaderStage::Vertex && slot >= kVertexBufferIndexBase) {
        if (slot - kVertexBufferIndexBase >= kMaxVertexBufferSlots)
            return;
        auto& ps = pendingVsStorage_[slot - kVertexBufferIndexBase];
        ps.storage = h;
        ps.storageOffset = buf ? buf->currentOffset() : 0;
        ps.isBuffer = true;
        return;
    }
    if (slot >= kSrvBindingCount)
        return;
    const u32 idx = EncodeIdx(stage, slot);
    pendingSRVs_[idx].texture = TextureHandle::Invalid;
    pendingSRVs_[idx].storage = h;
    // Capture ring offset at Bind time — see the CB Bind/Flush pattern.
    pendingSRVs_[idx].storageOffset = buf ? buf->currentOffset() : 0;
    pendingSRVs_[idx].isBuffer = true;
}

void MetalCommandList::BindUnorderedAccess(u32 slot, BufferHandle h) {
    // Compute-only path (Wc3 graphics never binds a UAV). Stored in
    // pendingComputeUav_ and flushed by Dispatch, which also maps the
    // slot onto the kernel's [[buffer(N)]] index.
    if (slot >= kCbBindingCount)
        return;
    auto& state = device_.State();
    auto* buf = state.buffers.Get(static_cast<u64>(h));
    pendingComputeUav_.handle = h;
    pendingComputeUav_.slot = slot;
    // Bind-time offset capture, same rationale as the CB path.
    pendingComputeUav_.offset = buf ? buf->currentOffset() : 0;
}

void MetalCommandList::BindSampler(ShaderStage stage, u32 slot, SamplerHandle h) {
    if (slot >= kSamplerBindingCount)
        return;
    const u32 idx = EncodeIdx(stage, slot);
    pendingSamplers_[idx].sampler = h;
}

// ============================================================
// FlushBindings — translate pending arrays → per-stage Metal calls
// ============================================================

void MetalCommandList::FlushBindings() {
    auto& state = device_.State();
    FrameContext& frame = state.frames[state.currentFrame];
    if (!frame.renderEncoder)
        return;

    // CBs. Iterate both halves of the encoded index space; route to
    // setVertexBuffer / setFragmentBuffer based on the half. Use the
    // offset CAPTURED AT BIND TIME (pc.offset) — re-reading
    // buf->currentOffset() here would read the slot after any
    // intervening Map (rotates the slot cursor), making this draw
    // sample the WRONG slot's data. Mirrors vulkan_command_list.cpp's
    // BindConstantBuffer-captures-offset pattern. Symptom of the bug:
    // all draws read stale / zeroed matrices → geometry collapses to
    // origin → screen renders all-black (Wc3 model invisible, but the
    // color clear + ImGui rendering on top still shows).
    for (u32 i = 0; i < pendingCBs_.size(); ++i) {
        const auto& pc = pendingCBs_[i];
        if (pc.buffer == BufferHandle::Invalid)
            continue;
        auto* buf = state.buffers.Get(static_cast<u64>(pc.buffer));
        if (!buf || !buf->buffer)
            continue;
        const u32 stageIdx = StageLocalIdx(i);
        if (IsPixelIdx(i))
            [frame.renderEncoder setFragmentBuffer:buf->buffer
                                            offset:pc.offset
                                           atIndex:stageIdx];
        else
            [frame.renderEncoder setVertexBuffer:buf->buffer
                                          offset:pc.offset
                                         atIndex:stageIdx];
    }

    // SRVs (textures + storage buffers). Storage-buffer SRVs share the
    // buffer index space with CBs on Metal — we slot them above the CB
    // range to avoid colliding with [[buffer(0..15)]] CBs.
    for (u32 i = 0; i < pendingSRVs_.size(); ++i) {
        const auto& ps = pendingSRVs_[i];
        const u32 stageIdx = StageLocalIdx(i);
        if (!ps.isBuffer && ps.texture != TextureHandle::Invalid) {
            id<MTLTexture> texture = PendingTexture(i);
            if (!texture)
                continue;
            if (IsPixelIdx(i))
                [frame.renderEncoder setFragmentTexture:texture atIndex:stageIdx];
            else
                [frame.renderEncoder setVertexTexture:texture atIndex:stageIdx];
        } else if (ps.isBuffer && ps.storage != BufferHandle::Invalid) {
            auto* buf = state.buffers.Get(static_cast<u64>(ps.storage));
            if (!buf || !buf->buffer)
                continue;
            // Storage buffers go at [[buffer(kCbBindingCount + slot)]]
            // — slang's set=1 binding=N collapses to per-stage index
            // kCbBindingCount + N (a fixed offset, applied symmetrically
            // both stages). Keeps the CB index range clean.
            const u32 sbIdx = kCbBindingCount + stageIdx;
            // Bind-time offset capture; see the CB flush comment.
            if (IsPixelIdx(i))
                [frame.renderEncoder setFragmentBuffer:buf->buffer
                                                offset:ps.storageOffset
                                               atIndex:sbIdx];
            else
                [frame.renderEncoder setVertexBuffer:buf->buffer
                                              offset:ps.storageOffset
                                             atIndex:sbIdx];
        }
    }

    // The textures the pixel program writes: its own indices, in the order of
    // the pass's storage slots.
    if (auto* pso = state.pipelines.Get(static_cast<u64>(lastBoundPipeline_));
        pso && !pso->storageTextureIndices.empty()) {
        usize next = 0;
        for (const TextureHandle h : passStorage_) {
            auto* tex = state.textures.Get(static_cast<u64>(h));
            if (!tex || !tex->texture || next >= pso->storageTextureIndices.size())
                continue;
            [frame.renderEncoder setFragmentTexture:tex->texture atIndex:pso->storageTextureIndices[next++]];
        }
    }

    // The indices vertex-buffer slots and VS storage buffers share. A pipeline
    // with a vertex layout on the slot keeps its vertex buffer there (put back
    // if an earlier draw's storage buffer took the index); any other pipeline
    // gets the storage buffer.
    auto* pso = state.pipelines.Get(static_cast<u64>(lastBoundPipeline_));
    const u32 vertexSlotMask = pso ? pso->vertexSlotMask : 0u;
    for (u32 i = 0; i < kMaxVertexBufferSlots; ++i) {
        auto& vb = pendingVBs_[i];
        const u32 mtlIdx = kVertexBufferIndexBase + i;
        if (vertexSlotMask & (1u << i)) {
            if (vb.displaced && vb.buffer) {
                [frame.renderEncoder setVertexBuffer:vb.buffer offset:vb.offset atIndex:mtlIdx];
                vb.displaced = false;
            }
            continue;
        }
        const auto& ps = pendingVsStorage_[i];
        if (ps.storage == BufferHandle::Invalid)
            continue;
        auto* buf = state.buffers.Get(static_cast<u64>(ps.storage));
        if (!buf || !buf->buffer)
            continue;
        [frame.renderEncoder setVertexBuffer:buf->buffer offset:ps.storageOffset atIndex:mtlIdx];
        vb.displaced = true;
    }

    // Samplers.
    for (u32 i = 0; i < pendingSamplers_.size(); ++i) {
        const auto& smp = pendingSamplers_[i];
        if (smp.sampler == SamplerHandle::Invalid)
            continue;
        auto* s = state.samplers.Get(static_cast<u64>(smp.sampler));
        if (!s || !s->sampler)
            continue;
        const u32 stageIdx = StageLocalIdx(i);
        if (IsPixelIdx(i))
            [frame.renderEncoder setFragmentSamplerState:s->sampler atIndex:stageIdx];
        else
            [frame.renderEncoder setVertexSamplerState:s->sampler atIndex:stageIdx];
    }
}

// ============================================================
// Draw / DrawIndexed / Dispatch
// ============================================================

void MetalCommandList::Draw(u32 vertexCount, u32 firstVertex) {
    auto& state = device_.State();
    FrameContext& frame = state.frames[state.currentFrame];
    if (!frame.renderEncoder || vertexCount == 0)
        return;
    FlushBindings();
    auto* pso = state.pipelines.Get(static_cast<u64>(lastBoundPipeline_));
    const MTLPrimitiveType prim = pso ? pso->primitive : MTLPrimitiveTypeTriangle;
    static u64 g_drawCounter = 0;
    NSString* tag = [NSString stringWithFormat:@"draw#%llu pso=%p v=%u f=%u",
                                                ++g_drawCounter,
                                                (void*)pso, vertexCount, firstVertex];
    [frame.renderEncoder pushDebugGroup:tag];
    [frame.renderEncoder drawPrimitives:prim
                            vertexStart:firstVertex
                            vertexCount:vertexCount];
    [frame.renderEncoder popDebugGroup];
}

void MetalCommandList::DrawIndexed(u32 indexCount, u32 firstIndex, i32 baseVertex) {
    auto& state = device_.State();
    FrameContext& frame = state.frames[state.currentFrame];
    if (!frame.renderEncoder || indexCount == 0 || !pendingIndex_.buffer)
        return;
    FlushBindings();
    auto* pso = state.pipelines.Get(static_cast<u64>(lastBoundPipeline_));
    const MTLPrimitiveType prim = pso ? pso->primitive : MTLPrimitiveTypeTriangle;
    const NSUInteger indexSize =
        (pendingIndex_.format == MTLIndexTypeUInt32) ? 4 : 2;
    [frame.renderEncoder drawIndexedPrimitives:prim
                                    indexCount:indexCount
                                     indexType:pendingIndex_.format
                                   indexBuffer:pendingIndex_.buffer
                             indexBufferOffset:pendingIndex_.offset
                                                 + firstIndex * indexSize
                                 instanceCount:1
                                    baseVertex:baseVertex
                                  baseInstance:0];
}

void MetalCommandList::DrawIndexedInstanced(u32 indexCount, u32 instanceCount, u32 firstIndex,
                                            i32 baseVertex, u32 firstInstance) {
    auto& state = device_.State();
    FrameContext& frame = state.frames[state.currentFrame];
    if (!frame.renderEncoder || indexCount == 0 || instanceCount == 0 || !pendingIndex_.buffer)
        return;
    FlushBindings();
    auto* pso = state.pipelines.Get(static_cast<u64>(lastBoundPipeline_));
    const MTLPrimitiveType prim = pso ? pso->primitive : MTLPrimitiveTypeTriangle;
    const NSUInteger indexSize =
        (pendingIndex_.format == MTLIndexTypeUInt32) ? 4 : 2;
    [frame.renderEncoder drawIndexedPrimitives:prim
                                    indexCount:indexCount
                                     indexType:pendingIndex_.format
                                   indexBuffer:pendingIndex_.buffer
                             indexBufferOffset:pendingIndex_.offset
                                                 + firstIndex * indexSize
                                 instanceCount:instanceCount
                                    baseVertex:baseVertex
                                  baseInstance:firstInstance];
}

void MetalCommandList::Dispatch(u32 gx, u32 gy, u32 gz) {
    @autoreleasepool {
        auto& state = device_.State();
        FrameContext& frame = state.frames[state.currentFrame];

        // Compute requires a compute encoder. BindPipeline(computePSO)
        // should have created one already; if the caller skipped
        // BindPipeline this is a programmer error and we'd dispatch
        // against a render encoder (Metal would reject).
        if (!frame.computeEncoder)
            return;
        if (gx == 0 || gy == 0 || gz == 0)
            return;

        auto* pso = state.pipelines.Get(static_cast<u64>(lastBoundPipeline_));
        if (!pso || !pso->isCompute || !pso->compute)
            return;

        // Flush bindings onto the compute encoder. Compute reuses the
        // same per-stage namespaces as VS (slang's Metal emit for a
        // compute kernel uses [[buffer(N)]] / [[texture(N)]] /
        // [[sampler(N)]] on the kernel function itself), so we walk the
        // VS half of pendingCBs_ / pendingSRVs_ / pendingSamplers_ —
        // the renderer's BindConstantBuffer(Vertex, ...) /
        // BindShaderResource(Vertex, ...) for the compute pass lands
        // there. (BindShaderResource(Pixel, ...) is also valid for
        // textures sampled inside the kernel; we walk PS half too.)
        u32 cbCount = 0;
        for (u32 i = 0; i < pendingCBs_.size(); ++i) {
            const auto& pc = pendingCBs_[i];
            if (pc.buffer == BufferHandle::Invalid)
                continue;
            auto* buf = state.buffers.Get(static_cast<u64>(pc.buffer));
            if (!buf || !buf->buffer)
                continue;
            const u32 stageIdx = StageLocalIdx(i);
            [frame.computeEncoder setBuffer:buf->buffer
                                     offset:pc.offset
                                    atIndex:stageIdx];
            cbCount = std::max(cbCount, stageIdx + 1);
        }
        for (u32 i = 0; i < pendingSRVs_.size(); ++i) {
            const auto& ps = pendingSRVs_[i];
            const u32 stageIdx = StageLocalIdx(i);
            if (!ps.isBuffer && ps.texture != TextureHandle::Invalid) {
                if (id<MTLTexture> texture = PendingTexture(i))
                    [frame.computeEncoder setTexture:texture atIndex:stageIdx];
            }
        }
        for (u32 i = 0; i < pendingSamplers_.size(); ++i) {
            const auto& smp = pendingSamplers_[i];
            if (smp.sampler == SamplerHandle::Invalid)
                continue;
            auto* s = state.samplers.Get(static_cast<u64>(smp.sampler));
            const u32 stageIdx = StageLocalIdx(i);
            if (s && s->sampler)
                [frame.computeEncoder setSamplerState:s->sampler atIndex:stageIdx];
        }
        // UAV (storage buffer). The renderer passes the kernel's `u`
        // register; slangc's Metal emit numbers constant buffers and
        // RW buffers in one [[buffer(N)]] namespace, constants first, so
        // the UAV lands after the bound constant buffers.
        if (pendingComputeUav_.handle != BufferHandle::Invalid) {
            auto* buf = state.buffers.Get(
                static_cast<u64>(pendingComputeUav_.handle));
            if (buf && buf->buffer)
                [frame.computeEncoder setBuffer:buf->buffer
                                         offset:pendingComputeUav_.offset
                                        atIndex:cbCount + pendingComputeUav_.slot];
        }

        // Dispatch. The renderer passes gx/gy/gz as threadgroup counts
        // (e.g. ((w+7)/8, (h+7)/8, 1) for an 8×8×1 kernel);
        // threadsPerThreadgroup lives on the PSO (computeThreads{X,Y,Z}).
        MTLSize grid = MTLSizeMake(gx, gy, gz);
        MTLSize tg = MTLSizeMake(pso->computeThreadsX,
                                  pso->computeThreadsY,
                                  pso->computeThreadsZ);
        [frame.computeEncoder dispatchThreadgroups:grid
                              threadsPerThreadgroup:tg];
    }
}

// ============================================================
// Misc: ClearDepth / CopyBuffer
// ============================================================

void MetalCommandList::ClearDepth(TextureHandle depth, f32 clearDepth, u8 clearStencil) {
    @autoreleasepool {
        auto& state = device_.State();
        auto* depthTex = state.textures.Get(static_cast<u64>(depth));
        if (!depthTex || !depthTex->texture)
            return;
        FrameContext& frame = EnsureFrameOpen(state);
        // Only one encoder may be live per command buffer.
        if (frame.renderEncoder) {
            [frame.renderEncoder endEncoding];
            frame.renderEncoder = nil;
        }
        if (frame.computeEncoder) {
            [frame.computeEncoder endEncoding];
            frame.computeEncoder = nil;
        }
        // Render-pass without a color attachment that only clears depth
        // / stencil. The encoder is closed immediately after the
        // implicit load — Metal performs the clear during render-pass
        // setup, no draw needed.
        MTLRenderPassDescriptor* rpd = [MTLRenderPassDescriptor renderPassDescriptor];
        rpd.depthAttachment.texture = depthTex->texture;
        rpd.depthAttachment.loadAction = MTLLoadActionClear;
        rpd.depthAttachment.storeAction = MTLStoreActionStore;
        rpd.depthAttachment.clearDepth = clearDepth;
        if (HasStencilAspect(depthTex->format)) {
            rpd.stencilAttachment.texture = depthTex->texture;
            rpd.stencilAttachment.loadAction = MTLLoadActionClear;
            rpd.stencilAttachment.storeAction = MTLStoreActionStore;
            rpd.stencilAttachment.clearStencil = clearStencil;
        }
        id<MTLRenderCommandEncoder> enc =
            [frame.commandBuffer renderCommandEncoderWithDescriptor:rpd];
        [enc endEncoding];
    }
}

void MetalCommandList::CopyBuffer(BufferHandle dst, BufferHandle src) {
    @autoreleasepool {
        auto& state = device_.State();
        auto* d = state.buffers.Get(static_cast<u64>(dst));
        auto* s = state.buffers.Get(static_cast<u64>(src));
        if (!d || !s || !d->buffer || !s->buffer)
            return;
        const u64 size = std::min(d->desc.size, s->desc.size);
        if (size == 0)
            return;
        FrameContext& frame = EnsureFrameOpen(state);
        if (frame.renderEncoder) {
            // Blit and render encoders can't coexist on the same
            // command buffer; close the render encoder before opening
            // blit. Caller is responsible for re-binding on the next
            // BeginRenderPass — the engine pattern is "EndRenderPass
            // then CopyBuffer then BeginRenderPass".
            [frame.renderEncoder endEncoding];
            frame.renderEncoder = nil;
        }
        // Dispatch leaves its compute encoder open for the next dispatch;
        // the capture path copies straight after one.
        if (frame.computeEncoder) {
            [frame.computeEncoder endEncoding];
            frame.computeEncoder = nil;
        }
        id<MTLBlitCommandEncoder> blit = [frame.commandBuffer blitCommandEncoder];
        [blit copyFromBuffer:s->buffer
                sourceOffset:s->currentOffset()
                    toBuffer:d->buffer
           destinationOffset:d->currentOffset()
                        size:size];
        [blit endEncoding];
    }
}

} // namespace whiteout::flakes::gfx::metal

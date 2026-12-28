#include <algorithm>
#include <cassert>
#include <cstring>
#include "d3d12_command_list.h"
#include "d3d12_device.h"

namespace whiteout::flakes::gfx::d3d12 {

namespace {
// The pixel stage's texture table runs longer than the others'.
constexpr u32 SrvTableOf(ShaderStage stage) {
    return stage == ShaderStage::Pixel ? kSrvsPerPixelStage : kSrvsPerStage;
}
} // namespace

D3D12CommandList::D3D12CommandList(D3D12Device& device) : device_(device) {
    OnFrameBegin();
}

void D3D12CommandList::OnFrameBegin() {
    boundCbvSrvUavHeap_ = nullptr;
    boundSamplerHeap_ = nullptr;
    haveAnyPipeline_ = false;
    lastWasCompute_ = false;
    inRenderPass_ = false;
    currentColorRt_ = TextureHandle::Invalid;
    currentDepthRt_ = TextureHandle::Invalid;

    for (auto& s : cbvVs_)
        s.buffer = BufferHandle::Invalid;
    for (auto& s : cbvPs_)
        s.buffer = BufferHandle::Invalid;
    for (auto& s : cbvCs_)
        s.buffer = BufferHandle::Invalid;
    for (auto& s : srvVs_)
        s.ptr = 0;
    for (auto& s : srvPs_)
        s.ptr = 0;
    for (auto& s : srvCs_)
        s.ptr = 0;
    for (auto& s : uavCs_)
        s.ptr = 0;
    uavPs_.fill({});
    for (auto& s : samplerVs_)
        s.ptr = 0;
    for (auto& s : samplerPs_)
        s.ptr = 0;
    for (auto& s : samplerCs_)
        s.ptr = 0;
    native_ = false;
    pixelStorage_ = false;
    staged_ = false;
    Reset();
}

void D3D12CommandList::EnsureDescriptorHeapsBound() {
    ID3D12DescriptorHeap* heaps[] = {
        device_.CbvSrvUavRing().Heap(),
        device_.SamplerRing().Heap(),
    };
    if (heaps[0] == boundCbvSrvUavHeap_ && heaps[1] == boundSamplerHeap_)
        return;
    device_.GetCmdList()->SetDescriptorHeaps(2, heaps);
    boundCbvSrvUavHeap_ = heaps[0];
    boundSamplerHeap_ = heaps[1];
}

DescriptorHeapRing::Slice D3D12CommandList::AllocateDescriptors(u32 count) {
    auto slice = device_.CbvSrvUavRing().Allocate(count);
    if (slice.cpu.ptr || !device_.ReplaceCbvSrvUavHeap())
        return slice;
    return device_.CbvSrvUavRing().Allocate(count);
}

void D3D12CommandList::TransitionBuffer(BufferEntry& e, D3D12_RESOURCE_STATES newState) {
    // A block's buffers are readable in every way (BufferBlocks).
    if (!e.resource || e.range.block)
        return;

    if (hasFlag(e.desc.usage, BufferUsage::CpuWritable))
        return;
    // READBACK-heap buffers are fixed in COPY_DEST and must never be
    // transitioned.
    if (hasFlag(e.desc.usage, BufferUsage::CpuReadable))
        return;
    if (e.currentState == newState)
        return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = e.resource;
    b.Transition.StateBefore = e.currentState;
    b.Transition.StateAfter = newState;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    device_.GetCmdList()->ResourceBarrier(1, &b);
    e.currentState = newState;
}

void D3D12CommandList::TransitionTexture(TextureEntry& e, D3D12_RESOURCE_STATES newState) {
    if (!e.resource)
        return;
    if (e.currentState == newState)
        return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = e.resource;
    b.Transition.StateBefore = e.currentState;
    b.Transition.StateAfter = newState;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    device_.GetCmdList()->ResourceBarrier(1, &b);
    e.currentState = newState;
    if (auto* twin = device_.GetTexture(static_cast<TextureHandle>(e.stateTwin)))
        twin->currentState = newState;
}

void D3D12CommandList::BeginRenderPass(TextureHandle color, TextureHandle depth,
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

void D3D12CommandList::BeginRenderPass(const TextureHandle* colors, u32 colorCount,
                                       TextureHandle depth, const f32 (*clearColors)[4],
                                       f32 clearDepth, u8 clearStencil) {
    assert(!inRenderPass_ && "Nested BeginRenderPass");
    assert(colorCount <= kMaxColorAttachments && "BeginRenderPass MRT: too many color attachments");
    inRenderPass_ = true;
    // Tracking single-slot for legacy queries — slot 0 carries the
    // representative target for things like the imgui pass that read
    // currentColorRt_. MRT consumers shouldn't rely on it for slot 1+.
    currentColorRt_ = (colorCount > 0) ? colors[0] : TextureHandle{};
    currentDepthRt_ = depth;

    auto* cmd = device_.GetCmdList();
    auto* depthEntry = device_.GetTexture(depth);

    D3D12_CPU_DESCRIPTOR_HANDLE rtvs[kMaxColorAttachments] = {};
    u32 boundRtvCount = 0;
    for (u32 i = 0; i < colorCount; ++i) {
        auto* entry = device_.GetTexture(colors[i]);
        if (!entry || !entry->hasRtv)
            continue;
        TransitionTexture(*entry, D3D12_RESOURCE_STATE_RENDER_TARGET);
        rtvs[boundRtvCount++] = entry->rtvCpu;
    }
    if (depthEntry)
        TransitionTexture(*depthEntry, D3D12_RESOURCE_STATE_DEPTH_WRITE);

    D3D12_CPU_DESCRIPTOR_HANDLE dsv =
        depthEntry && depthEntry->hasDsv ? depthEntry->dsvCpu : D3D12_CPU_DESCRIPTOR_HANDLE{0};

    cmd->OMSetRenderTargets(boundRtvCount, boundRtvCount ? rtvs : nullptr, FALSE,
                            dsv.ptr ? &dsv : nullptr);

    // Clear in original requested order — the per-slot clear color is
    // indexed by the caller's `colors` order, not by `boundRtvCount`,
    // since a missing RTV in the middle would otherwise mis-align.
    u32 outIdx = 0;
    for (u32 i = 0; i < colorCount; ++i) {
        auto* entry = device_.GetTexture(colors[i]);
        if (!entry || !entry->hasRtv)
            continue;
        cmd->ClearRenderTargetView(rtvs[outIdx++], clearColors[i], 0, nullptr);
    }

    if (dsv.ptr) {
        D3D12_CLEAR_FLAGS clearFlags = D3D12_CLEAR_FLAG_DEPTH;
        if (depthEntry && (depthEntry->desc.format == Format::D24_UNORM_S8_UINT ||
                           depthEntry->desc.format == Format::D32_FLOAT_S8_UINT)) {
            clearFlags |= D3D12_CLEAR_FLAG_STENCIL;
        }
        cmd->ClearDepthStencilView(dsv, clearFlags, clearDepth, clearStencil, 0, nullptr);
    }
}

bool D3D12CommandList::BeginDepthSlicePass(TextureHandle depth, u32 arraySlice, f32 clearDepth,
                                           u8 clearStencil) {
    assert(!inRenderPass_ && "Nested BeginRenderPass");
    auto* entry = device_.GetTexture(depth);
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv =
        entry ? device_.DepthSliceDsv(*entry, arraySlice) : D3D12_CPU_DESCRIPTOR_HANDLE{0};
    if (!dsv.ptr)
        return false;
    inRenderPass_ = true;
    currentColorRt_ = TextureHandle{};
    currentDepthRt_ = depth;

    // The whole resource moves to DEPTH_WRITE: state is tracked per texture,
    // not per slice, and the lit pass samples every slice afterwards.
    TransitionTexture(*entry, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    auto* cmd = device_.GetCmdList();
    cmd->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
    D3D12_CLEAR_FLAGS clearFlags = D3D12_CLEAR_FLAG_DEPTH;
    if (entry->desc.format == Format::D24_UNORM_S8_UINT ||
        entry->desc.format == Format::D32_FLOAT_S8_UINT)
        clearFlags |= D3D12_CLEAR_FLAG_STENCIL;
    cmd->ClearDepthStencilView(dsv, clearFlags, clearDepth, clearStencil, 0, nullptr);
    return true;
}

bool D3D12CommandList::BeginColorSubresourcePass(const TextureHandle* colors, u32 colorCount,
                                                 u32 mip, u32 slice,
                                                 const f32 (*clearColors)[4]) {
    assert(!inRenderPass_ && "Nested BeginRenderPass");
    if (colorCount == 0 || colorCount > kMaxColorAttachments)
        return false;
    TextureEntry* entries[kMaxColorAttachments] = {};
    D3D12_CPU_DESCRIPTOR_HANDLE rtvs[kMaxColorAttachments] = {};
    i32 width = 0;
    i32 height = 0;
    for (u32 i = 0; i < colorCount; ++i) {
        entries[i] = device_.GetTexture(colors[i]);
        rtvs[i] = entries[i] ? device_.SubresourceRtv(*entries[i], mip, slice)
                             : D3D12_CPU_DESCRIPTOR_HANDLE{0};
        if (!rtvs[i].ptr)
            return false;
        const i32 w = std::max(1, entries[i]->desc.width >> mip);
        const i32 h = std::max(1, entries[i]->desc.height >> mip);
        if (i > 0 && (w != width || h != height))
            return false;
        width = w;
        height = h;
    }
    inRenderPass_ = true;
    currentColorRt_ = colors[0];
    currentDepthRt_ = TextureHandle{};

    // State stays tracked per texture: the whole texture is made
    // shader-readable and only the target subresource leaves that state, until
    // EndRenderPass puts it back.
    D3D12_RESOURCE_BARRIER barriers[kMaxColorAttachments] = {};
    for (u32 i = 0; i < colorCount; ++i) {
        TransitionTexture(*entries[i], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        const D3D12_RESOURCE_DESC rd = entries[i]->resource->GetDesc();
        subresourceColors_[i] = colors[i];
        // A volume's depth slices are one subresource: its mip's.
        subresourceIndices_[i] = entries[i]->volumeDepth ? mip : mip + slice * rd.MipLevels;
        barriers[i].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barriers[i].Transition.pResource = entries[i]->resource;
        barriers[i].Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barriers[i].Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barriers[i].Transition.Subresource = subresourceIndices_[i];
    }
    subresourceCount_ = colorCount;
    auto* cmd = device_.GetCmdList();
    cmd->ResourceBarrier(colorCount, barriers);

    cmd->OMSetRenderTargets(colorCount, rtvs, FALSE, nullptr);
    if (clearColors)
        for (u32 i = 0; i < colorCount; ++i)
            cmd->ClearRenderTargetView(rtvs[i], clearColors[i], 0, nullptr);
    SetViewport({0.0f, 0.0f, static_cast<f32>(width), static_cast<f32>(height), 0.0f, 1.0f});
    return true;
}

void D3D12CommandList::BeginRenderPassLoad(TextureHandle color, TextureHandle depth,
                                           f32 clearDepth, u8 clearStencil, bool loadDepth) {
    // Same setup as BeginRenderPass, minus the ClearRenderTargetView.
    // The RTV stays in render-target state across BeginRenderPass calls
    // when the application explicitly chains a load-op pass, so the
    // existing contents survive.
    assert(!inRenderPass_ && "Nested BeginRenderPass");
    inRenderPass_ = true;
    currentColorRt_ = color;
    currentDepthRt_ = depth;

    auto* cmd = device_.GetCmdList();
    auto* colorEntry = device_.GetTexture(color);
    auto* depthEntry = device_.GetTexture(depth);

    if (colorEntry)
        TransitionTexture(*colorEntry, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (depthEntry)
        TransitionTexture(*depthEntry, D3D12_RESOURCE_STATE_DEPTH_WRITE);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv =
        colorEntry && colorEntry->hasRtv ? colorEntry->rtvCpu : D3D12_CPU_DESCRIPTOR_HANDLE{0};
    D3D12_CPU_DESCRIPTOR_HANDLE dsv =
        depthEntry && depthEntry->hasDsv ? depthEntry->dsvCpu : D3D12_CPU_DESCRIPTOR_HANDLE{0};

    cmd->OMSetRenderTargets(rtv.ptr ? 1 : 0, rtv.ptr ? &rtv : nullptr, FALSE,
                            dsv.ptr ? &dsv : nullptr);

    // No ClearRenderTargetView — load-op preserves contents. Depth is
    // cleared unless the caller asked to keep it.
    if (dsv.ptr && !loadDepth) {
        D3D12_CLEAR_FLAGS clearFlags = D3D12_CLEAR_FLAG_DEPTH;
        if (depthEntry && (depthEntry->desc.format == Format::D24_UNORM_S8_UINT ||
                           depthEntry->desc.format == Format::D32_FLOAT_S8_UINT)) {
            clearFlags |= D3D12_CLEAR_FLAG_STENCIL;
        }
        cmd->ClearDepthStencilView(dsv, clearFlags, clearDepth, clearStencil, 0, nullptr);
    }
}

void D3D12CommandList::BeginRenderPassLoadMrt(const TextureHandle* colors, u32 colorCount,
                                              TextureHandle depth, bool loadDepth) {
    // The MRT BeginRenderPass without its clears.
    assert(!inRenderPass_ && "Nested BeginRenderPass");
    assert(colorCount <= kMaxColorAttachments && "BeginRenderPassLoadMrt: too many color attachments");
    inRenderPass_ = true;
    currentColorRt_ = (colorCount > 0) ? colors[0] : TextureHandle{};
    currentDepthRt_ = depth;

    auto* cmd = device_.GetCmdList();
    auto* depthEntry = device_.GetTexture(depth);
    D3D12_CPU_DESCRIPTOR_HANDLE rtvs[kMaxColorAttachments] = {};
    u32 boundRtvCount = 0;
    for (u32 i = 0; i < colorCount; ++i) {
        auto* entry = device_.GetTexture(colors[i]);
        if (!entry || !entry->hasRtv)
            continue;
        TransitionTexture(*entry, D3D12_RESOURCE_STATE_RENDER_TARGET);
        rtvs[boundRtvCount++] = entry->rtvCpu;
    }
    if (depthEntry)
        TransitionTexture(*depthEntry, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    D3D12_CPU_DESCRIPTOR_HANDLE dsv =
        depthEntry && depthEntry->hasDsv ? depthEntry->dsvCpu : D3D12_CPU_DESCRIPTOR_HANDLE{0};
    cmd->OMSetRenderTargets(boundRtvCount, boundRtvCount ? rtvs : nullptr, FALSE,
                            dsv.ptr ? &dsv : nullptr);
    if (dsv.ptr && !loadDepth) {
        D3D12_CLEAR_FLAGS clearFlags = D3D12_CLEAR_FLAG_DEPTH;
        if (depthEntry->desc.format == Format::D24_UNORM_S8_UINT ||
            depthEntry->desc.format == Format::D32_FLOAT_S8_UINT) {
            clearFlags |= D3D12_CLEAR_FLAG_STENCIL;
        }
        cmd->ClearDepthStencilView(dsv, clearFlags, 1.0f, 0, 0, nullptr);
    }
}

void D3D12CommandList::SetPassStorage(std::span<const TextureHandle> textures) {
    assert(!inRenderPass_ && textures.size() <= uavPs_.size());
    uavPs_.fill({});
    for (usize i = 0; i < std::min(textures.size(), uavPs_.size()); ++i) {
        auto* e = device_.GetTexture(textures[i]);
        if (!e || !e->hasUav)
            continue;
        // Two passes in a row that write it are ordered by a barrier too.
        if (e->currentState == D3D12_RESOURCE_STATE_UNORDERED_ACCESS) {
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            b.UAV.pResource = e->resource;
            device_.GetCmdList()->ResourceBarrier(1, &b);
        }
        TransitionTexture(*e, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        uavPs_[i] = e->uavCpu;
    }
}

void D3D12CommandList::EndRenderPass() {
    assert(inRenderPass_ && "EndRenderPass without Begin");
    inRenderPass_ = false;
    uavPs_.fill({});
    if (subresourceCount_ == 0)
        return;
    D3D12_RESOURCE_BARRIER barriers[kMaxColorAttachments] = {};
    u32 count = 0;
    for (u32 i = 0; i < subresourceCount_; ++i) {
        auto* e = device_.GetTexture(subresourceColors_[i]);
        if (!e || !e->resource)
            continue;
        auto& b = barriers[count++];
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = e->resource;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        b.Transition.Subresource = subresourceIndices_[i];
    }
    if (count > 0)
        device_.GetCmdList()->ResourceBarrier(count, barriers);
    subresourceCount_ = 0;
}

void D3D12CommandList::SetViewport(const Viewport& vp) {
    D3D12_VIEWPORT v{};
    v.TopLeftX = vp.x;
    v.TopLeftY = vp.y;
    v.Width = vp.width;
    v.Height = vp.height;
    v.MinDepth = vp.minDepth;
    v.MaxDepth = vp.maxDepth;
    device_.GetCmdList()->RSSetViewports(1, &v);

    D3D12_RECT r{};
    r.left = static_cast<LONG>(vp.x);
    r.top = static_cast<LONG>(vp.y);
    r.right = static_cast<LONG>(vp.x + vp.width);
    r.bottom = static_cast<LONG>(vp.y + vp.height);
    device_.GetCmdList()->RSSetScissorRects(1, &r);
}

void D3D12CommandList::SetScissor(const Scissor& sc) {
    D3D12_RECT r{};
    r.left = sc.x;
    r.top = sc.y;
    r.right = sc.x + sc.width;
    r.bottom = sc.y + sc.height;
    device_.GetCmdList()->RSSetScissorRects(1, &r);
}

void D3D12CommandList::SetStencilRef(u32 ref) {
    device_.GetCmdList()->OMSetStencilRef(ref);
}

void D3D12CommandList::BindPipeline(PipelineHandle h) {
    auto* pso = device_.GetPipeline(h);
    if (!pso || !pso->pso) {
        // Draws skip until a live pipeline is bound, rather than run the
        // previous one with this draw's bindings.
        haveAnyPipeline_ = false;
        return;
    }

    auto* cmd = device_.GetCmdList();
    EnsureDescriptorHeapsBound();

    cmd->SetPipelineState(pso->pso);
    if (pso->isCompute) {
        cmd->SetComputeRootSignature(pso->native ? device_.GetNativeRS() : device_.GetComputeRS());
    } else {
        cmd->SetGraphicsRootSignature(pso->staged         ? pso->staged
                                      : pso->native       ? device_.GetNativeRS()
                                      : pso->pixelStorage ? device_.GetStorageRS()
                                                          : device_.GetGraphicsRS());
        cmd->IASetPrimitiveTopology(pso->topology);
    }
    lastWasCompute_ = pso->isCompute;
    native_ = pso->native;
    pixelStorage_ = pso->pixelStorage;
    staged_ = pso->staged != nullptr;
    haveAnyPipeline_ = true;
}

void D3D12CommandList::BindVertexBuffer(u32 slot, BufferHandle h, u32 stride, u32 offset) {
    auto* e = device_.GetBuffer(h);
    D3D12_VERTEX_BUFFER_VIEW vbv{};
    if (e && e->resource) {
        TransitionBuffer(*e, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
        D3D12_GPU_VIRTUAL_ADDRESS base =
            hasFlag(e->desc.usage, BufferUsage::CpuWritable) && e->cpuWritableVA
                ? e->cpuWritableVA
                : e->gpu;
        vbv.BufferLocation = base + offset;
        vbv.SizeInBytes = static_cast<UINT>(e->desc.size) - offset;
        vbv.StrideInBytes = stride;
    }
    device_.GetCmdList()->IASetVertexBuffers(slot, 1, &vbv);
}

void D3D12CommandList::BindIndexBuffer(BufferHandle h, Format fmt) {
    auto* e = device_.GetBuffer(h);
    D3D12_INDEX_BUFFER_VIEW ibv{};
    if (e && e->resource) {
        TransitionBuffer(*e, D3D12_RESOURCE_STATE_INDEX_BUFFER);
        D3D12_GPU_VIRTUAL_ADDRESS base =
            hasFlag(e->desc.usage, BufferUsage::CpuWritable) && e->cpuWritableVA
                ? e->cpuWritableVA
                : e->gpu;
        ibv.BufferLocation = base;
        ibv.SizeInBytes = static_cast<UINT>(e->desc.size);
        ibv.Format = ToDXGI(fmt);
    }
    device_.GetCmdList()->IASetIndexBuffer(&ibv);
}

void D3D12CommandList::BindConstantBuffer(ShaderStage stage, u32 slot, BufferHandle h) {
    if (slot >= kRootCbvsPerStage)
        return;

    switch (stage) {
    case ShaderStage::Vertex:
        cbvVs_[slot].buffer = h;
        break;
    case ShaderStage::Pixel:
        cbvPs_[slot].buffer = h;
        break;
    case ShaderStage::Compute:
        cbvCs_[slot].buffer = h;
        break;
    }
}

void D3D12CommandList::PromoteSrv(BufferHandle h, ShaderStage stage) {
    auto* e = device_.GetBuffer(h);
    if (!e || !e->resource)
        return;
    D3D12_RESOURCE_STATES s = (stage == ShaderStage::Pixel)
                                  ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE
                                  : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    TransitionBuffer(*e, s);
}

void D3D12CommandList::PromoteSrv(TextureHandle h, ShaderStage stage) {
    auto* e = device_.GetTexture(h);
    if (!e || !e->resource)
        return;
    D3D12_RESOURCE_STATES s = (stage == ShaderStage::Pixel)
                                  ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE
                                  : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    TransitionTexture(*e, s);
}

void D3D12CommandList::BindShaderResource(ShaderStage stage, u32 slot, TextureHandle h) {
    if (slot >= SrvTableOf(stage))
        return;
    auto* e = device_.GetTexture(h);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{0};
    if (e && e->hasSrv) {
        PromoteSrv(h, stage);
        cpu = e->srvCpu;
    }
    switch (stage) {
    case ShaderStage::Vertex:
        srvVs_[slot] = cpu;
        break;
    case ShaderStage::Pixel:
        srvPs_[slot] = cpu;
        break;
    case ShaderStage::Compute:
        srvCs_[slot] = cpu;
        break;
    }
}

void D3D12CommandList::BindShaderResourceMip(ShaderStage stage, u32 slot, TextureHandle h,
                                             u32 mip) {
    if (slot >= SrvTableOf(stage))
        return;
    auto* e = device_.GetTexture(h);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = e ? device_.MipSrv(*e, mip) : D3D12_CPU_DESCRIPTOR_HANDLE{0};
    // A target of the open subresource pass is already shader-readable outside
    // that subresource; a whole-texture transition would sweep it up too.
    const auto targets = subresourceColors_.begin() + subresourceCount_;
    if (cpu.ptr && std::find(subresourceColors_.begin(), targets, h) == targets)
        PromoteSrv(h, stage);
    switch (stage) {
    case ShaderStage::Vertex:
        srvVs_[slot] = cpu;
        break;
    case ShaderStage::Pixel:
        srvPs_[slot] = cpu;
        break;
    case ShaderStage::Compute:
        srvCs_[slot] = cpu;
        break;
    }
}

void D3D12CommandList::BindShaderResource(ShaderStage stage, u32 slot, BufferHandle h) {
    if (slot >= SrvTableOf(stage))
        return;
    auto* e = device_.GetBuffer(h);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{0};
    if (e && e->hasSrv) {
        PromoteSrv(h, stage);
        cpu = e->srvCpu;
    }
    switch (stage) {
    case ShaderStage::Vertex:
        srvVs_[slot] = cpu;
        break;
    case ShaderStage::Pixel:
        srvPs_[slot] = cpu;
        break;
    case ShaderStage::Compute:
        srvCs_[slot] = cpu;
        break;
    }
}

void D3D12CommandList::BindUnorderedAccess(u32 slot, BufferHandle h) {
    if (slot >= kUavsForCompute)
        return;
    auto* e = device_.GetBuffer(h);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{0};
    if (e && e->hasUav) {
        TransitionBuffer(*e, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        cpu = e->uavCpu;
    }
    uavCs_[slot] = cpu;
}

void D3D12CommandList::BindSampler(ShaderStage stage, u32 slot, SamplerHandle h) {
    auto* e = device_.GetSampler(h);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{0};
    if (e && e->valid)
        cpu = e->samplerCpu;
    switch (stage) {
    case ShaderStage::Vertex:
        if (slot < kSamplersPerStage)
            samplerVs_[slot] = cpu;
        break;
    case ShaderStage::Pixel:
        if (slot < kSamplersPerStage)
            samplerPs_[slot] = cpu;
        break;
    case ShaderStage::Compute:
        if (slot < kSamplersForCompute)
            samplerCs_[slot] = cpu;
        break;
    default:
        break;
    }
}

static void CopyDescriptorsOrNull(ID3D12Device* device, D3D12_CPU_DESCRIPTOR_HANDLE dstBase,
                                  u32 stride, const D3D12_CPU_DESCRIPTOR_HANDLE* src, u32 count,
                                  D3D12_CPU_DESCRIPTOR_HANDLE nullHandle,
                                  D3D12_DESCRIPTOR_HEAP_TYPE type) {
    for (u32 i = 0; i < count; ++i) {
        D3D12_CPU_DESCRIPTOR_HANDLE dst{};
        dst.ptr = dstBase.ptr + static_cast<SIZE_T>(i) * stride;
        D3D12_CPU_DESCRIPTOR_HANDLE s = src[i].ptr ? src[i] : nullHandle;
        device->CopyDescriptorsSimple(1, dst, s, type);
    }
}

static D3D12_GPU_VIRTUAL_ADDRESS ResolveCbvVA(D3D12Device& device, BufferHandle h) {
    if (h == BufferHandle::Invalid)
        return 0;
    auto* e = device.GetBuffer(h);
    if (!e)
        return 0;
    // An arena constant has no resource of its own, only this address.
    if (hasFlag(e->desc.usage, BufferUsage::CpuWritable) && e->cpuWritableVA)
        return e->cpuWritableVA;
    return e->resource ? e->gpu : 0;
}

void D3D12CommandList::ApplyGraphicsBindings() {
    device_.Blocks().EndWrites(device_.GetCmdList());
    if (staged_) {
        ApplyStagedBindings();
        return;
    }
    if (native_) {
        ApplyNativeBindings(false);
        return;
    }
    auto* cmd = device_.GetCmdList();
    auto* dev = device_.GetDevice();

    for (u32 i = 0; i < kRootCbvsPerStage; ++i) {
        D3D12_GPU_VIRTUAL_ADDRESS va = ResolveCbvVA(device_, cbvVs_[i].buffer);
        if (va)
            cmd->SetGraphicsRootConstantBufferView(static_cast<UINT>(GraphicsRP::CBV_VS_0) + i, va);
        va = ResolveCbvVA(device_, cbvPs_[i].buffer);
        if (va)
            cmd->SetGraphicsRootConstantBufferView(static_cast<UINT>(GraphicsRP::CBV_PS_0) + i, va);
    }

    // Either allocation can move its ring to a fresh heap, and binding a heap
    // drops the tables already set, so both come before the heaps and tables.
    const u32 stride = device_.CbvSrvUavRing().Stride();
    auto vs = AllocateDescriptors(kSrvsPerStage + kSrvsPerPixelStage + (pixelStorage_ ? kMaxPixelStorage : 0));
    const auto tableAt = [&](u32 index) {
        return DescriptorHeapRing::Slice{{vs.cpu.ptr + static_cast<SIZE_T>(index) * stride},
                                         {vs.gpu.ptr + static_cast<UINT64>(index) * stride}};
    };
    const DescriptorHeapRing::Slice ps = tableAt(kSrvsPerStage);
    const DescriptorHeapRing::Slice storage = tableAt(kSrvsPerStage + kSrvsPerPixelStage);
    CopyDescriptorsOrNull(dev, vs.cpu, stride, srvVs_.data(), kSrvsPerStage, device_.GetNullSrv(),
                          D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    CopyDescriptorsOrNull(dev, ps.cpu, stride, srvPs_.data(), kSrvsPerPixelStage, device_.GetNullSrv(),
                          D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    if (pixelStorage_)
        CopyDescriptorsOrNull(dev, storage.cpu, stride, uavPs_.data(), kMaxPixelStorage, device_.GetNullUav(),
                              D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    const auto samplerTable = [&](const auto& bound) {
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kSamplersPerStage> table;
        for (u32 i = 0; i < kSamplersPerStage; ++i)
            table[i] = bound[i].ptr ? bound[i] : device_.GetDefaultSamplerPs(i);
        return device_.SamplerTable(table.data(), kSamplersPerStage);
    };
    // A full cache moves the tables to a new heap: the vertex table, made
    // first, is made again in the heap the pixel one landed in.
    D3D12_GPU_DESCRIPTOR_HANDLE samplersVs = samplerTable(samplerVs_);
    ID3D12DescriptorHeap* const vsHeap = device_.SamplerRing().Heap();
    const D3D12_GPU_DESCRIPTOR_HANDLE samplersPs = samplerTable(samplerPs_);
    if (device_.SamplerRing().Heap() != vsHeap)
        samplersVs = samplerTable(samplerVs_);

    EnsureDescriptorHeapsBound();
    cmd->SetGraphicsRootDescriptorTable(static_cast<UINT>(GraphicsRP::SRV_TABLE_VS), vs.gpu);
    cmd->SetGraphicsRootDescriptorTable(static_cast<UINT>(GraphicsRP::SRV_TABLE_PS), ps.gpu);
    cmd->SetGraphicsRootDescriptorTable(static_cast<UINT>(GraphicsRP::SAMPLER_TABLE_PS), samplersPs);
    cmd->SetGraphicsRootDescriptorTable(static_cast<UINT>(GraphicsRP::SAMPLER_TABLE_VS), samplersVs);
    if (pixelStorage_)
        cmd->SetGraphicsRootDescriptorTable(static_cast<UINT>(GraphicsRP::STORAGE_TABLE_PS), storage.gpu);
}

void D3D12CommandList::ApplyComputeBindings() {
    device_.Blocks().EndWrites(device_.GetCmdList());
    if (native_) {
        ApplyNativeBindings(true);
        return;
    }
    auto* cmd = device_.GetCmdList();
    auto* dev = device_.GetDevice();

    for (u32 i = 0; i < kRootCbvsPerStage; ++i) {
        D3D12_GPU_VIRTUAL_ADDRESS va = ResolveCbvVA(device_, cbvCs_[i].buffer);
        if (va)
            cmd->SetComputeRootConstantBufferView(static_cast<UINT>(ComputeRP::CBV_0) + i, va);
    }

    // As ApplyGraphicsBindings: allocations, then heaps, then tables.
    const u32 stride = device_.CbvSrvUavRing().Stride();
    auto srv = AllocateDescriptors(kSrvsPerStage + kUavsForCompute);
    DescriptorHeapRing::Slice uav{{srv.cpu.ptr + static_cast<SIZE_T>(kSrvsPerStage) * stride},
                                  {srv.gpu.ptr + static_cast<UINT64>(kSrvsPerStage) * stride}};
    CopyDescriptorsOrNull(dev, srv.cpu, stride, srvCs_.data(), kSrvsPerStage, device_.GetNullSrv(),
                          D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    CopyDescriptorsOrNull(dev, uav.cpu, stride, uavCs_.data(), kUavsForCompute, device_.GetNullUav(),
                          D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kSamplersForCompute> table;
    for (u32 i = 0; i < kSamplersForCompute; ++i)
        table[i] = samplerCs_[i].ptr ? samplerCs_[i] : device_.GetNullSampler();
    const D3D12_GPU_DESCRIPTOR_HANDLE samplers =
        device_.SamplerTable(table.data(), kSamplersForCompute);

    EnsureDescriptorHeapsBound();
    cmd->SetComputeRootDescriptorTable(static_cast<UINT>(ComputeRP::SRV_TABLE), srv.gpu);
    cmd->SetComputeRootDescriptorTable(static_cast<UINT>(ComputeRP::UAV_TABLE), uav.gpu);
    cmd->SetComputeRootDescriptorTable(static_cast<UINT>(ComputeRP::SAMPLER_TABLE), samplers);
}

void D3D12CommandList::SetConstants(u32 reg, BufferHandle h, u32 offset) {
    if (reg < nativeCbv_.size())
        nativeCbv_[reg] = {h, offset};
}

void D3D12CommandList::SetTexture(u32 reg, TextureHandle h) {
    if (reg < nativeSrv_.size())
        nativeSrv_[reg] = h;
}

void D3D12CommandList::SetSampler(u32 reg, SamplerHandle h) {
    if (reg >= nativeSampler_.size())
        return;
    auto* e = device_.GetSampler(h);
    nativeSampler_[reg] = e && e->valid ? e->samplerCpu : D3D12_CPU_DESCRIPTOR_HANDLE{0};
}

void D3D12CommandList::SetStorage(u32 reg, TextureHandle h) {
    if (reg < nativeUav_.size())
        nativeUav_[reg] = h;
}

void D3D12CommandList::Reset() {
    nativeCbv_.fill({});
    nativeSrv_.fill(TextureHandle::Invalid);
    nativeUav_.fill(TextureHandle::Invalid);
    for (auto& s : nativeSampler_)
        s.ptr = 0;
    stagedCbvVs_.fill({});
    stagedCbvPs_.fill({});
    stagedSrv_.fill({});
}

void D3D12CommandList::SetStageConstants(ShaderStage stage, u32 reg, BufferHandle h, u32 offset) {
    auto& bound = stage == ShaderStage::Vertex ? stagedCbvVs_ : stagedCbvPs_;
    if (reg < bound.size())
        bound[reg] = {h, offset};
}

void D3D12CommandList::SetStagedTexture(u32 reg, NativeShape shape, TextureHandle h) {
    if (reg < stagedSrv_.size())
        stagedSrv_[reg] = {.shape = shape, .texture = h};
}

void D3D12CommandList::SetStagedBuffer(u32 reg, BufferHandle h) {
    if (reg < stagedSrv_.size())
        stagedSrv_[reg] = {.shape = NativeShape::Buffer, .buffer = h};
}

void D3D12CommandList::ApplyNativeBindings(bool compute) {
    auto* cmd = device_.GetCmdList();
    auto* dev = device_.GetDevice();

    for (u32 i = 0; i < NativeDxilLimits::kConstants; ++i) {
        D3D12_GPU_VIRTUAL_ADDRESS va = ResolveCbvVA(device_, nativeCbv_[i].buffer);
        if (!va)
            continue;
        va += nativeCbv_[i].offset;
        const UINT param = static_cast<UINT>(NativeRP::CBV_0) + i;
        if (compute)
            cmd->SetComputeRootConstantBufferView(param, va);
        else
            cmd->SetGraphicsRootConstantBufferView(param, va);
    }

    // Graphics reads its textures in the pixel stage only: the light and
    // post programs' vertex stages bind nothing.
    const D3D12_RESOURCE_STATES read = compute ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
                                               : D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, NativeDxilLimits::kTextures> srvs{};
    for (u32 i = 0; i < NativeDxilLimits::kTextures; ++i)
        if (auto* e = device_.GetTexture(nativeSrv_[i]); e && e->hasSrv) {
            TransitionTexture(*e, read);
            srvs[i] = e->cubeSrvCpu.ptr ? e->cubeSrvCpu : e->srvCpu;
        }
    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, NativeDxilLimits::kStorage> uavs{};
    for (u32 i = 0; i < NativeDxilLimits::kStorage; ++i)
        if (auto* e = device_.GetTexture(nativeUav_[i]); e && e->hasUav) {
            TransitionTexture(*e, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            uavs[i] = e->uavCpu;
        }

    // As ApplyGraphicsBindings: allocations, then heaps, then tables.
    const u32 stride = device_.CbvSrvUavRing().Stride();
    auto srv = AllocateDescriptors(NativeDxilLimits::kTextures + NativeDxilLimits::kStorage);
    DescriptorHeapRing::Slice uav{
        {srv.cpu.ptr + static_cast<SIZE_T>(NativeDxilLimits::kTextures) * stride},
        {srv.gpu.ptr + static_cast<UINT64>(NativeDxilLimits::kTextures) * stride}};
    CopyDescriptorsOrNull(dev, srv.cpu, stride, srvs.data(), NativeDxilLimits::kTextures,
                          device_.GetNullSrv(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    CopyDescriptorsOrNull(dev, uav.cpu, stride, uavs.data(), NativeDxilLimits::kStorage,
                          device_.GetNullUav(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, NativeDxilLimits::kSamplers> table;
    for (u32 i = 0; i < NativeDxilLimits::kSamplers; ++i)
        table[i] = nativeSampler_[i].ptr ? nativeSampler_[i] : device_.GetNullSampler();
    const D3D12_GPU_DESCRIPTOR_HANDLE samplers = device_.SamplerTable(table.data(), static_cast<u32>(table.size()));

    EnsureDescriptorHeapsBound();
    const auto setTable = [&](NativeRP slot, D3D12_GPU_DESCRIPTOR_HANDLE h) {
        if (compute)
            cmd->SetComputeRootDescriptorTable(static_cast<UINT>(slot), h);
        else
            cmd->SetGraphicsRootDescriptorTable(static_cast<UINT>(slot), h);
    };
    setTable(NativeRP::SRV_TABLE, srv.gpu);
    setTable(NativeRP::UAV_TABLE, uav.gpu);
    setTable(NativeRP::SAMPLER_TABLE, samplers);
}

// The view a staged register declared as `shape` reads of a texture; 0 = none.
static D3D12_CPU_DESCRIPTOR_HANDLE ViewOf(const TextureEntry& e, NativeShape shape) {
    if (!e.hasSrv)
        return {0};
    if (shape == NativeShape::Cube)
        return e.cubeSrvCpu;
    const bool plane = !e.volumeDepth && !e.desc.isCube;
    const bool fits = shape == NativeShape::Volume   ? e.volumeDepth != 0
                      : shape == NativeShape::Plane  ? plane && e.desc.arraySize <= 1
                      : shape == NativeShape::Planes ? plane && e.desc.arraySize > 1
                      : shape == NativeShape::Cubes  ? e.desc.isCube
                                                     : false;
    return fits ? e.srvCpu : D3D12_CPU_DESCRIPTOR_HANDLE{0};
}

D3D12_CPU_DESCRIPTOR_HANDLE D3D12CommandList::LineViewOf(TextureEntry& e) {
    if (e.line || !device_.MakeLine(e))
        return e.lineSrvCpu;
    auto* cmd = device_.GetCmdList();
    TransitionTexture(e, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION to{}, from{};
    to.pResource = e.line;
    from.pResource = e.resource;
    to.Type = from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    for (UINT mip = 0; mip < e.line->GetDesc().MipLevels; ++mip) {
        to.SubresourceIndex = from.SubresourceIndex = mip;
        cmd->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    }
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = e.line;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter =
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd->ResourceBarrier(1, &b);
    return e.lineSrvCpu;
}

void D3D12CommandList::ApplyStagedBindings() {
    auto* cmd = device_.GetCmdList();
    auto* dev = device_.GetDevice();

    const auto constants = [&](StagedRP first, const auto& bound) {
        for (u32 i = 0; i < NativeStagedLimits::kConstants; ++i)
            if (const D3D12_GPU_VIRTUAL_ADDRESS va = ResolveCbvVA(device_, bound[i].buffer))
                cmd->SetGraphicsRootConstantBufferView(static_cast<UINT>(first) + i,
                                                       va + bound[i].offset);
    };
    constants(StagedRP::CBV_VS_0, stagedCbvVs_);
    constants(StagedRP::CBV_PS_0, stagedCbvPs_);

    // Either stage may read any of them.
    constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const u32 stride = device_.CbvSrvUavRing().Stride();
    const auto table = AllocateDescriptors(NativeStagedLimits::kTextures);
    for (u32 i = 0; i < NativeStagedLimits::kTextures; ++i) {
        const StagedSrv& bound = stagedSrv_[i];
        const D3D12_CPU_DESCRIPTOR_HANDLE at{table.cpu.ptr + static_cast<SIZE_T>(i) * stride};
        if (auto* e = device_.GetBuffer(bound.buffer); e && e->resource) {
            // Made here: a CPU-writable buffer reads from another place after
            // each write.
            const D3D12_GPU_VIRTUAL_ADDRESS va = e->cpuWritableVA ? e->cpuWritableVA : e->gpu;
            TransitionBuffer(*e, kRead);
            D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            sd.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sd.Buffer.FirstElement = (va - e->resource->GetGPUVirtualAddress()) / 16;
            sd.Buffer.NumElements = static_cast<UINT>(e->desc.size / 16);
            dev->CreateShaderResourceView(e->resource, &sd, at);
            continue;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE view{0};
        if (auto* e = device_.GetTexture(bound.texture)) {
            view = bound.shape == NativeShape::Line ? LineViewOf(*e) : ViewOf(*e, bound.shape);
            if (view.ptr)
                TransitionTexture(*e, kRead);
        }
        dev->CopyDescriptorsSimple(1, at, view.ptr ? view : device_.NullSrvOf(bound.shape),
                                   D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }

    EnsureDescriptorHeapsBound();
    cmd->SetGraphicsRootDescriptorTable(static_cast<UINT>(StagedRP::SRV_TABLE), table.gpu);
}

void D3D12CommandList::ClearDepth(TextureHandle depth, f32 clearDepth, u8 clearStencil) {
    auto* e = device_.GetTexture(depth);
    if (!e || !e->hasDsv)
        return;
    TransitionTexture(*e, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    device_.GetCmdList()->ClearDepthStencilView(e->dsvCpu,
                                                D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL,
                                                clearDepth, clearStencil, 0, nullptr);
}

void D3D12CommandList::CopyBuffer(BufferHandle dst, BufferHandle src) {
    auto* d = device_.GetBuffer(dst);
    auto* s = device_.GetBuffer(src);
    if (!d || !s || !d->resource || !s->resource)
        return;

    // What the card writes has a resource of its own (gfx.h).
    assert(!d->range.block);
    if (d->range.block)
        return;
    auto* cmd = device_.GetCmdList();
    device_.Blocks().EndWrites(cmd);
    TransitionBuffer(*d, D3D12_RESOURCE_STATE_COPY_DEST);
    TransitionBuffer(*s, D3D12_RESOURCE_STATE_COPY_SOURCE);
    cmd->CopyBufferRegion(d->resource, 0, s->resource, s->offset, s->desc.size);
}

void D3D12CommandList::Draw(u32 vertexCount, u32 firstVertex) {
    if (!haveAnyPipeline_ || lastWasCompute_)
        return;
    ApplyGraphicsBindings();
    device_.GetCmdList()->DrawInstanced(vertexCount, 1, firstVertex, 0);
}

void D3D12CommandList::DrawIndexed(u32 indexCount, u32 firstIndex, i32 baseVertex) {
    if (!haveAnyPipeline_ || lastWasCompute_)
        return;
    ApplyGraphicsBindings();
    device_.GetCmdList()->DrawIndexedInstanced(indexCount, 1, firstIndex, baseVertex, 0);
}

void D3D12CommandList::DrawIndexedInstanced(u32 indexCount, u32 instanceCount, u32 firstIndex,
                                            i32 baseVertex, u32 firstInstance) {
    if (!haveAnyPipeline_ || lastWasCompute_)
        return;
    ApplyGraphicsBindings();
    device_.GetCmdList()->DrawIndexedInstanced(indexCount, instanceCount, firstIndex, baseVertex,
                                               firstInstance);
}

void D3D12CommandList::Dispatch(u32 gx, u32 gy, u32 gz) {
    if (!haveAnyPipeline_ || !lastWasCompute_)
        return;
    ApplyComputeBindings();
    device_.GetCmdList()->Dispatch(gx, gy, gz);
}

} // namespace whiteout::flakes::gfx::d3d12

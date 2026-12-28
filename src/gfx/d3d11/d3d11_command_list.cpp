#include <algorithm>
#include <cassert>
#include <cstring>
#include "d3d11_command_list.h"
#include "d3d11_device.h"

namespace whiteout::flakes::gfx::d3d11 {

D3D11CommandList::D3D11CommandList(D3D11Device& device) : device_(device) {}

void D3D11CommandList::SetPassStorage(std::span<const TextureHandle> textures) {
    assert(!inRenderPass_ && textures.size() <= passStorage_.size());
    passStorage_.fill(TextureHandle::Invalid);
    std::copy_n(textures.begin(), std::min(textures.size(), passStorage_.size()), passStorage_.begin());
}

void D3D11CommandList::SetTargets(u32 count, ID3D11RenderTargetView* const* rtvs,
                                  ID3D11DepthStencilView* dsv) {
    ID3D11UnorderedAccessView* uavs[kMaxPixelStorage] = {};
    u32 end = count;
    for (u32 i = count; i < kMaxPixelStorage; ++i) {
        auto* entry = device_.GetTexture(passStorage_[i]);
        uavs[i] = entry ? entry->uav : nullptr;
        if (uavs[i])
            end = i + 1;
    }
    auto* ctx = device_.GetD3DContext();
    if (end == count)
        ctx->OMSetRenderTargets(count, rtvs, dsv);
    else
        ctx->OMSetRenderTargetsAndUnorderedAccessViews(count, rtvs, dsv, count, end - count, uavs + count,
                                                       nullptr);
}

void D3D11CommandList::BeginRenderPass(TextureHandle color, TextureHandle depth,
                                       const f32 clearColor[4], f32 clearDepth, u8 clearStencil) {
    f32 clears[1][4] = {};
    if (clearColor)
        std::memcpy(clears[0], clearColor, sizeof(clears[0]));
    const TextureHandle colors[1] = {color};
    BeginRenderPass(colors, 1, depth, clears, clearDepth, clearStencil);
}

void D3D11CommandList::BeginRenderPass(const TextureHandle* colors, u32 colorCount,
                                       TextureHandle depth, const f32 (*clearColors)[4],
                                       f32 clearDepth, u8 clearStencil) {
    assert(!inRenderPass_ && "Nested BeginRenderPass");
    assert(colorCount <= kMaxColorAttachments && "D3D11 BeginRenderPass: too many color attachments");
    inRenderPass_ = true;

    auto* ctx = device_.GetD3DContext();

    ID3D11RenderTargetView* rtvs[kMaxColorAttachments] = {};
    UINT boundRtvCount = 0;
    for (u32 i = 0; i < colorCount; ++i) {
        auto* entry = device_.GetTexture(colors[i]);
        if (entry && entry->rtv)
            rtvs[boundRtvCount++] = entry->rtv;
    }
    auto* depthEntry = device_.GetTexture(depth);
    ID3D11DepthStencilView* dsv = depthEntry ? depthEntry->dsv : nullptr;

    SetTargets(boundRtvCount, boundRtvCount ? rtvs : nullptr, dsv);

    UINT outIdx = 0;
    for (u32 i = 0; i < colorCount; ++i) {
        auto* entry = device_.GetTexture(colors[i]);
        if (!entry || !entry->rtv)
            continue;
        ctx->ClearRenderTargetView(rtvs[outIdx++], clearColors[i]);
    }
    if (dsv)
        ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, clearDepth,
                                   clearStencil);
}

bool D3D11CommandList::BeginDepthSlicePass(TextureHandle depth, u32 arraySlice, f32 clearDepth,
                                           u8 clearStencil) {
    assert(!inRenderPass_ && "Nested BeginRenderPass");
    auto* entry = device_.GetTexture(depth);
    ID3D11DepthStencilView* dsv = entry ? device_.DepthSliceView(*entry, arraySlice) : nullptr;
    if (!dsv)
        return false;
    inRenderPass_ = true;
    auto* ctx = device_.GetD3DContext();
    SetTargets(0, nullptr, dsv);
    ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, clearDepth,
                               clearStencil);
    return true;
}

bool D3D11CommandList::BeginColorSubresourcePass(const TextureHandle* colors, u32 colorCount,
                                                 u32 mip, u32 slice,
                                                 const f32 (*clearColors)[4]) {
    assert(!inRenderPass_ && "Nested BeginRenderPass");
    if (colorCount == 0 || colorCount > kMaxColorAttachments)
        return false;
    ID3D11RenderTargetView* rtvs[kMaxColorAttachments] = {};
    i32 width = 0;
    i32 height = 0;
    for (u32 i = 0; i < colorCount; ++i) {
        auto* entry = device_.GetTexture(colors[i]);
        rtvs[i] = entry ? device_.SubresourceRtv(*entry, mip, slice) : nullptr;
        if (!rtvs[i])
            return false;
        const i32 w = std::max(1, entry->desc.width >> mip);
        const i32 h = std::max(1, entry->desc.height >> mip);
        if (i > 0 && (w != width || h != height))
            return false;
        width = w;
        height = h;
    }
    inRenderPass_ = true;
    auto* ctx = device_.GetD3DContext();
    SetTargets(colorCount, rtvs, nullptr);
    if (clearColors)
        for (u32 i = 0; i < colorCount; ++i)
            ctx->ClearRenderTargetView(rtvs[i], clearColors[i]);
    SetViewport({0.0f, 0.0f, static_cast<f32>(width), static_cast<f32>(height), 0.0f, 1.0f});
    SetScissor({0, 0, width, height});
    return true;
}

void D3D11CommandList::BeginRenderPassLoad(TextureHandle color, TextureHandle depth,
                                           f32 clearDepth, u8 clearStencil, bool loadDepth) {
    // Same as BeginRenderPass minus the color clear — preserves existing
    // contents for modulating post-process passes (GTAO apply, etc.).
    assert(!inRenderPass_ && "Nested BeginRenderPass");
    inRenderPass_ = true;

    auto* ctx = device_.GetD3DContext();
    auto* colorEntry = device_.GetTexture(color);
    auto* depthEntry = device_.GetTexture(depth);

    ID3D11RenderTargetView* rtv = colorEntry ? colorEntry->rtv : nullptr;
    ID3D11DepthStencilView* dsv = depthEntry ? depthEntry->dsv : nullptr;

    SetTargets(rtv ? 1 : 0, rtv ? &rtv : nullptr, dsv);

    if (dsv && !loadDepth)
        ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, clearDepth,
                                   clearStencil);
}

void D3D11CommandList::BeginRenderPassLoadMrt(const TextureHandle* colors, u32 colorCount,
                                              TextureHandle depth, bool loadDepth) {
    assert(!inRenderPass_ && "Nested BeginRenderPass");
    assert(colorCount <= kMaxColorAttachments && "D3D11 BeginRenderPassLoadMrt: too many color attachments");
    inRenderPass_ = true;

    auto* ctx = device_.GetD3DContext();
    ID3D11RenderTargetView* rtvs[kMaxColorAttachments] = {};
    UINT boundRtvCount = 0;
    for (u32 i = 0; i < colorCount; ++i) {
        auto* entry = device_.GetTexture(colors[i]);
        if (entry && entry->rtv)
            rtvs[boundRtvCount++] = entry->rtv;
    }
    auto* depthEntry = device_.GetTexture(depth);
    ID3D11DepthStencilView* dsv = depthEntry ? depthEntry->dsv : nullptr;
    SetTargets(boundRtvCount, boundRtvCount ? rtvs : nullptr, dsv);
    if (dsv && !loadDepth)
        ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
}

void D3D11CommandList::EndRenderPass() {
    assert(inRenderPass_ && "EndRenderPass without Begin");
    inRenderPass_ = false;
    // Unbind the render targets. Otherwise a resource just used as an RTV
    // stays bound to the output-merger, and binding it as an SRV/UAV in a
    // following pass (e.g. the frame-capture compute reading the composite)
    // trips D3D11's read/write hazard detection, which silently nulls that
    // binding — the shader then reads zeroes.
    auto* ctx = device_.GetD3DContext();
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    if (std::any_of(passStorage_.begin(), passStorage_.end(),
                    [](TextureHandle h) { return h != TextureHandle::Invalid; })) {
        ID3D11UnorderedAccessView* const none[kMaxPixelStorage] = {};
        ctx->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, kMaxPixelStorage, none,
                                                       nullptr);
        passStorage_.fill(TextureHandle::Invalid);
    }
}

void D3D11CommandList::SetViewport(const Viewport& vp) {
    D3D11_VIEWPORT d3dvp{};
    d3dvp.TopLeftX = vp.x;
    d3dvp.TopLeftY = vp.y;
    d3dvp.Width = vp.width;
    d3dvp.Height = vp.height;
    d3dvp.MinDepth = vp.minDepth;
    d3dvp.MaxDepth = vp.maxDepth;
    device_.GetD3DContext()->RSSetViewports(1, &d3dvp);
}

void D3D11CommandList::SetScissor(const Scissor& sc) {
    D3D11_RECT rect;
    rect.left = sc.x;
    rect.top = sc.y;
    rect.right = sc.x + sc.width;
    rect.bottom = sc.y + sc.height;
    device_.GetD3DContext()->RSSetScissorRects(1, &rect);
}

void D3D11CommandList::BindPipeline(PipelineHandle h) {
    auto* pso = device_.GetPipeline(h);
    if (!pso)
        return;

    auto* ctx = device_.GetD3DContext();

    if (pso->isCompute) {
        ctx->CSSetShader(pso->cs, nullptr, 0);
    } else {
        ctx->VSSetShader(pso->vs, nullptr, 0);
        ctx->PSSetShader(pso->ps, nullptr, 0);
        ctx->IASetInputLayout(pso->inputLayout);
        ctx->IASetPrimitiveTopology(pso->topology);
        ctx->RSSetState(pso->rasterState);

        f32 blendFactor[4] = {0, 0, 0, 0};
        ctx->OMSetBlendState(pso->blendState, blendFactor, 0xFFFFFFFF);
        depthState_ = pso->depthState;
        ctx->OMSetDepthStencilState(depthState_, stencilRef_);
    }
}

void D3D11CommandList::SetStencilRef(u32 ref) {
    stencilRef_ = ref;
    if (depthState_)
        device_.GetD3DContext()->OMSetDepthStencilState(depthState_, ref);
}

void D3D11CommandList::BindVertexBuffer(u32 slot, BufferHandle h, u32 stride, u32 offset) {
    auto* entry = device_.GetBuffer(h);
    ID3D11Buffer* buf = entry ? entry->buffer : nullptr;
    UINT s = stride, o = offset;
    device_.GetD3DContext()->IASetVertexBuffers(slot, 1, &buf, &s, &o);
}

void D3D11CommandList::BindIndexBuffer(BufferHandle h, Format fmt) {
    auto* entry = device_.GetBuffer(h);
    ID3D11Buffer* buf = entry ? entry->buffer : nullptr;
    device_.GetD3DContext()->IASetIndexBuffer(buf, ToDXGI(fmt), 0);
}

void D3D11CommandList::BindConstantBuffer(ShaderStage stage, u32 slot, BufferHandle h) {
    auto* entry = device_.GetBuffer(h);
    ID3D11Buffer* buf = entry ? entry->buffer : nullptr;
    auto* ctx = device_.GetD3DContext();
    switch (stage) {
    case ShaderStage::Vertex:
        ctx->VSSetConstantBuffers(slot, 1, &buf);
        break;
    case ShaderStage::Pixel:
        ctx->PSSetConstantBuffers(slot, 1, &buf);
        break;
    case ShaderStage::Compute:
        ctx->CSSetConstantBuffers(slot, 1, &buf);
        break;
    }
}

void D3D11CommandList::BindShaderResource(ShaderStage stage, u32 slot, TextureHandle h) {
    auto* entry = device_.GetTexture(h);
    ID3D11ShaderResourceView* srv = entry ? entry->srv : nullptr;
    auto* ctx = device_.GetD3DContext();
    switch (stage) {
    case ShaderStage::Vertex:
        ctx->VSSetShaderResources(slot, 1, &srv);
        break;
    case ShaderStage::Pixel:
        ctx->PSSetShaderResources(slot, 1, &srv);
        break;
    case ShaderStage::Compute:
        ctx->CSSetShaderResources(slot, 1, &srv);
        break;
    }
}

void D3D11CommandList::BindShaderResourceMip(ShaderStage stage, u32 slot, TextureHandle h,
                                             u32 mip) {
    auto* entry = device_.GetTexture(h);
    ID3D11ShaderResourceView* srv = entry ? device_.MipSrv(*entry, mip) : nullptr;
    auto* ctx = device_.GetD3DContext();
    switch (stage) {
    case ShaderStage::Vertex:
        ctx->VSSetShaderResources(slot, 1, &srv);
        break;
    case ShaderStage::Pixel:
        ctx->PSSetShaderResources(slot, 1, &srv);
        break;
    case ShaderStage::Compute:
        ctx->CSSetShaderResources(slot, 1, &srv);
        break;
    }
}

void D3D11CommandList::BindShaderResource(ShaderStage stage, u32 slot, BufferHandle h) {
    auto* entry = device_.GetBuffer(h);
    ID3D11ShaderResourceView* srv = entry ? entry->srv : nullptr;
    auto* ctx = device_.GetD3DContext();
    switch (stage) {
    case ShaderStage::Vertex:
        ctx->VSSetShaderResources(slot, 1, &srv);
        break;
    case ShaderStage::Pixel:
        ctx->PSSetShaderResources(slot, 1, &srv);
        break;
    case ShaderStage::Compute:
        ctx->CSSetShaderResources(slot, 1, &srv);
        break;
    }
}

void D3D11CommandList::BindUnorderedAccess(u32 slot, BufferHandle h) {
    auto* entry = device_.GetBuffer(h);
    ID3D11UnorderedAccessView* uav = entry ? entry->uav : nullptr;
    UINT initialCount = static_cast<UINT>(-1);
    device_.GetD3DContext()->CSSetUnorderedAccessViews(slot, 1, &uav, &initialCount);
}

void D3D11CommandList::BindSampler(ShaderStage stage, u32 slot, SamplerHandle h) {
    auto* entry = device_.GetSampler(h);
    ID3D11SamplerState* sampler = entry ? entry->sampler : nullptr;
    auto* ctx = device_.GetD3DContext();
    switch (stage) {
    case ShaderStage::Vertex:
        ctx->VSSetSamplers(slot, 1, &sampler);
        break;
    case ShaderStage::Pixel:
        ctx->PSSetSamplers(slot, 1, &sampler);
        break;
    case ShaderStage::Compute:
        ctx->CSSetSamplers(slot, 1, &sampler);
        break;
    }
}

void D3D11CommandList::ClearDepth(TextureHandle depth, f32 clearDepth, u8 clearStencil) {
    auto* depthEntry = device_.GetTexture(depth);
    if (depthEntry && depthEntry->dsv)
        device_.GetD3DContext()->ClearDepthStencilView(
            depthEntry->dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, clearDepth, clearStencil);
}

void D3D11CommandList::CopyBuffer(BufferHandle dst, BufferHandle src) {
    auto* dstEntry = device_.GetBuffer(dst);
    auto* srcEntry = device_.GetBuffer(src);
    if (dstEntry && srcEntry && dstEntry->buffer && srcEntry->buffer)
        device_.GetD3DContext()->CopyResource(dstEntry->buffer, srcEntry->buffer);
}

void D3D11CommandList::Draw(u32 vertexCount, u32 firstVertex) {
    device_.GetD3DContext()->Draw(vertexCount, firstVertex);
}

void D3D11CommandList::DrawIndexed(u32 indexCount, u32 firstIndex, i32 baseVertex) {
    device_.GetD3DContext()->DrawIndexed(indexCount, firstIndex, baseVertex);
}

void D3D11CommandList::DrawIndexedInstanced(u32 indexCount, u32 instanceCount, u32 firstIndex,
                                            i32 baseVertex, u32 firstInstance) {
    device_.GetD3DContext()->DrawIndexedInstanced(indexCount, instanceCount, firstIndex, baseVertex,
                                                  firstInstance);
}

void D3D11CommandList::Dispatch(u32 gx, u32 gy, u32 gz) {
    device_.GetD3DContext()->Dispatch(gx, gy, gz);
}

} // namespace whiteout::flakes::gfx::d3d11

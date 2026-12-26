#include "renderer/ribbon/wow_ribbon_service.h"

#include "compiled_shaders.h"
#include "renderer/bls/bls_pso_builder.h"

#include <cstddef>
#include <cstdio>

namespace whiteout::flakes::renderer::ribbon {

namespace {

struct WowRibbonVsCb {
    Matrix44f view;
    Matrix44f projection;
    Vector4f viewAxis;
    Vector4f layer[3];
    Vector4f colour;
};

struct WowRibbonPsCb {
    Vector4f params;
};

// Both constant buffers are written once per draw, so they need the deep ring
// other per-draw buffers get.
constexpr u32 kRingSlots = 1024;

bls::GxMatAlpha AlphaFor(WowRibbonBlend blend) {
    switch (blend) {
    case WowRibbonBlend::Add:
        return bls::GxMatAlpha::Add;
    case WowRibbonBlend::Premultiplied:
        return bls::GxMatAlpha::PremulBlend;
    case WowRibbonBlend::Blend:
        break;
    }
    return bls::GxMatAlpha::BlendKeepDst;
}

} // namespace

void WowRibbonService::Init(gfx::IGFXDevice& gfx, gfx::GfxApi api) {
    gfx_ = &gfx;

    using namespace whiteout::flakes::Shaders;
    const u8* vs = kWowRibbonVS;
    usize vsN = sizeof(kWowRibbonVS);
    const u8* ps = kWowRibbonPS;
    usize psN = sizeof(kWowRibbonPS);
    if (api == gfx::GfxApi::Vulkan) {
        vs = kWowRibbonVSSpv;
        vsN = sizeof(kWowRibbonVSSpv);
        ps = kWowRibbonPSSpv;
        psN = sizeof(kWowRibbonPSSpv);
    } else if (api == gfx::GfxApi::WebGPU) {
        vs = kWowRibbonVSWgsl;
        vsN = sizeof(kWowRibbonVSWgsl);
        ps = kWowRibbonPSWgsl;
        psN = sizeof(kWowRibbonPSWgsl);
    } else if (api == gfx::GfxApi::Metal) {
        vs = kWowRibbonVSMtl;
        vsN = sizeof(kWowRibbonVSMtl);
        ps = kWowRibbonPSMtl;
        psN = sizeof(kWowRibbonPSMtl);
    }
    if (vsN > 1 && psN > 1) {
        vs_ = gfx_->CreateShader(gfx::ShaderStage::Vertex, vs, vsN);
        ps_ = gfx_->CreateShader(gfx::ShaderStage::Pixel, ps, psN);
    }

    gfx::BufferDesc cb;
    cb.usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable;
    cb.ringSlotsHint = kRingSlots;
    cb.size = sizeof(WowRibbonVsCb);
    vsCb_ = gfx_->CreateBuffer(cb);
    cb.size = sizeof(WowRibbonPsCb);
    psCb_ = gfx_->CreateBuffer(cb);

    shadersReady_ = vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid;
    if (!shadersReady_)
        std::fprintf(stderr, "[wow-ribbon] disabled: missing shader (vs=%llu ps=%llu); ribbons draw "
                             "their first texture alone\n",
                     (unsigned long long)vs_, (unsigned long long)ps_);
}

void WowRibbonService::Shutdown() {
    if (!gfx_)
        return;
    for (auto& [key, pso] : psoCache_)
        if (pso != gfx::PipelineHandle::Invalid)
            gfx_->Destroy(pso);
    psoCache_.clear();
    for (gfx::ShaderHandle* s : {&vs_, &ps_}) {
        if (*s != gfx::ShaderHandle::Invalid)
            gfx_->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    for (gfx::BufferHandle* b : {&vsCb_, &psCb_}) {
        if (*b != gfx::BufferHandle::Invalid)
            gfx_->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    shadersReady_ = false;
    gfx_ = nullptr;
}

gfx::PipelineHandle WowRibbonService::GetOrBuildPso(WowRibbonBlend blend, const WowRibbonFrame& frame) {
    u64 key = static_cast<u64>(blend);
    key = key * 131 + static_cast<u64>(frame.rtvFormat);
    key = key * 131 + static_cast<u64>(frame.dsvFormat);
    key = key * 131 + frame.extraRtvCount;
    for (u32 i = 0; i < frame.extraRtvCount; ++i)
        key = key * 131 + static_cast<u64>(frame.extraRtvFormats[i]);
    if (const auto it = psoCache_.find(key); it != psoCache_.end())
        return it->second;

    static const gfx::InputElement kLayout[] = {
        {"POSITION", 0, gfx::Format::R32G32B32_FLOAT, offsetof(Vertex, position)},
        {"COLOR", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(Vertex, color)},
        {"TEXCOORD", 0, gfx::Format::R32G32_FLOAT, offsetof(Vertex, uv)},
    };

    gfx::GraphicsPipelineDesc d{};
    d.vs = vs_;
    d.ps = ps_;
    d.inputLayout = kLayout;
    d.inputSlotStrides[0] = sizeof(Vertex);
    d.topology = gfx::PrimitiveTopology::TriangleList;
    d.blend = bls::BlendFor(AlphaFor(blend));
    d.depthStencil.depthTest = true;
    d.depthStencil.depthWrite = false;
    d.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    // The client's own pipeline state, whatever the material's flags say.
    d.rasterizer.cull = gfx::CullMode::None;
    d.rasterizer.frontCCW = true;
    d.rtvFormat = frame.rtvFormat;
    // Declared, not written: every pipeline of a pass with several targets has
    // to name them all.
    d.extraRtvCount = frame.extraRtvCount;
    for (u32 i = 0; i < frame.extraRtvCount; ++i)
        d.extraRtvFormats[i] = frame.extraRtvFormats[i];
    d.extraColorWrite = false;
    d.dsvFormat = frame.dsvFormat;

    const gfx::PipelineHandle pso = gfx_->CreateGraphicsPipeline(d);
    psoCache_.emplace(key, pso);
    return pso;
}

void WowRibbonService::Draw(gfx::IGFXCommandList* cmd, const WowRibbonDraw& draw,
                            const WowRibbonFrame& frame) {
    if (!cmd || !IsReady() || draw.count <= 0)
        return;
    const gfx::PipelineHandle pso = GetOrBuildPso(draw.blend, frame);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    // The pipeline first: on D3D12 it sets the root signature, which drops
    // every binding made before it.
    cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, draw.vertices, sizeof(Vertex));

    if (void* p = gfx_->MapBuffer(vsCb_)) {
        auto* cb = static_cast<WowRibbonVsCb*>(p);
        cb->view = frame.view.transpose();
        cb->projection = frame.projection.transpose();
        cb->viewAxis = frame.viewAxis;
        for (u32 k = 0; k < 3; ++k)
            cb->layer[k] = {draw.uvScale[k].x, draw.uvScale[k].y, draw.uvOffset[k].x, draw.uvOffset[k].y};
        cb->colour = {draw.blend == WowRibbonBlend::Blend ? 0.0f : 1.0f,
                      draw.blend == WowRibbonBlend::Add ? 1.0f : 0.0f, 0.0f, 0.0f};
        gfx_->UnmapBuffer(vsCb_);
    }
    const bool fades = frame.depthCopy != gfx::TextureHandle::Invalid;
    if (void* p = gfx_->MapBuffer(psCb_)) {
        static_cast<WowRibbonPsCb*>(p)->params = {draw.threeTextures ? 1.0f : 0.0f, fades ? 1.0f : 0.0f,
                                                  frame.yardsPerUnit, 0.0f};
        gfx_->UnmapBuffer(psCb_);
    }
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, vsCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, psCb_);

    for (u32 k = 0; k < 3; ++k) {
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, k, draw.textures[k]);
        cmd->BindSampler(gfx::ShaderStage::Pixel, k, draw.samplers[k]);
    }
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 3, fades ? frame.depthCopy : frame.depthCopyFallback);

    cmd->Draw(static_cast<u32>(draw.count), static_cast<u32>(draw.first));
}

} // namespace whiteout::flakes::renderer::ribbon

#include "renderer/sc2/sc2_fxaa_service.h"

#include "compiled_shaders.h"

#include <cstdio>

namespace whiteout::flakes::renderer::sc2 {
namespace {

/// Mirrors Sc2FxaaCB in sc2_fxaa.slang.
struct Sc2FxaaConstants {
    f32 frame[4] = {};
    // What 0x1028306D0 sets, whatever the quality.
    f32 tune[4] = {0.4f, 0.05f, 0.75f, 0.75f};
};

template <class Handle>
void Drop(gfx::IGFXDevice& gfx, Handle& h) {
    if (h != Handle::Invalid)
        gfx.Destroy(h);
    h = Handle::Invalid;
}

} // namespace

void Sc2FxaaService::Init(gfx::IGFXDevice& gfx, gfx::GfxApi api) {
    gfx_ = &gfx;
    using namespace whiteout::flakes::Shaders;
    auto mk = [&](gfx::ShaderStage stage, const u8* dxbc, usize dxbcN, const u8* spv, usize spvN,
                  const u8* wgsl, usize wgslN, const u8* mtl, usize mtlN) {
        const u8* b = api == gfx::GfxApi::Vulkan   ? spv
                      : api == gfx::GfxApi::WebGPU ? wgsl
                      : api == gfx::GfxApi::Metal  ? mtl
                                                   : dxbc;
        const usize n = api == gfx::GfxApi::Vulkan   ? spvN
                        : api == gfx::GfxApi::WebGPU ? wgslN
                        : api == gfx::GfxApi::Metal  ? mtlN
                                                     : dxbcN;
        return n > 1 ? gfx_->CreateShader(stage, b, n) : gfx::ShaderHandle::Invalid;
    };
#define WDX_SC2_FXAA_BLOB(name)                                                                    \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_SC2_FXAA_BLOB(Sc2FxaaVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_SC2_FXAA_BLOB(Sc2FxaaPS));
#undef WDX_SC2_FXAA_BLOB
    cb_ = gfx_->CreateBuffer({
        .size = sizeof(Sc2FxaaConstants),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    gfx::SamplerDesc s;
    s.minFilter = s.magFilter = gfx::Filter::Linear;
    s.addressU = s.addressV = s.addressW = gfx::AddressMode::Clamp;
    linear_ = gfx_->CreateSampler(s);
    if (vs_ == gfx::ShaderHandle::Invalid || ps_ == gfx::ShaderHandle::Invalid)
        std::fprintf(stderr, "[sc2] anti-aliasing disabled: missing shader\n");
}

void Sc2FxaaService::Shutdown() {
    if (!gfx_)
        return;
    for (auto& [format, pso] : psos_)
        Drop(*gfx_, pso);
    psos_.clear();
    Drop(*gfx_, picture_);
    Drop(*gfx_, vs_);
    Drop(*gfx_, ps_);
    Drop(*gfx_, cb_);
    Drop(*gfx_, linear_);
    width_ = height_ = 0;
    gfx_ = nullptr;
}

gfx::TextureHandle Sc2FxaaService::Picture(i32 width, i32 height) {
    if (!gfx_ || vs_ == gfx::ShaderHandle::Invalid || ps_ == gfx::ShaderHandle::Invalid || width <= 0 ||
        height <= 0)
        return gfx::TextureHandle::Invalid;
    if (width != width_ || height != height_ || picture_ == gfx::TextureHandle::Invalid) {
        Drop(*gfx_, picture_);
        picture_ = gfx_->CreateColorTarget(width, height, kPictureFormat);
        width_ = width;
        height_ = height;
    }
    return picture_;
}

void Sc2FxaaService::Run(gfx::IGFXCommandList* cmd, gfx::TextureHandle dst, gfx::Format format,
                         gfx::Format depthFormat, bool encodes) {
    gfx::PipelineHandle pso = gfx::PipelineHandle::Invalid;
    for (const auto& [made, handle] : psos_)
        if (made == format)
            pso = handle;
    if (pso == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc d;
        d.vs = vs_;
        d.ps = ps_;
        d.topology = gfx::PrimitiveTopology::TriangleList;
        d.blend.enable = false;
        d.depthStencil.depthTest = false;
        d.depthStencil.depthWrite = false;
        d.rasterizer.cull = gfx::CullMode::None;
        d.rasterizer.frontCCW = true;
        d.rtvFormat = format;
        d.dsvFormat = depthFormat;
        pso = gfx_->CreateGraphicsPipeline(d);
        psos_.emplace_back(format, pso);
    }
    if (auto* c = static_cast<Sc2FxaaConstants*>(gfx_->MapBuffer(cb_))) {
        *c = Sc2FxaaConstants{};
        c->frame[0] = 1.0f / static_cast<f32>(width_);
        c->frame[1] = 1.0f / static_cast<f32>(height_);
        c->frame[2] = encodes ? 1.0f : 0.0f;
        gfx_->UnmapBuffer(cb_);
    }
    const f32 clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    cmd->BeginRenderPass(dst, gfx::TextureHandle::Invalid, clear, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(width_), static_cast<f32>(height_), 0, 1});
    cmd->BindPipeline(pso);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, picture_);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, linear_);
    cmd->Draw(3, 0);
    cmd->EndRenderPass();
}

} // namespace whiteout::flakes::renderer::sc2

#include "renderer/profiles/wow/wow_shadow_mask.h"

#include "compiled_shaders.h"

#include <cstdio>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::wow {
namespace {

// Mirrors ShadowMaskCB in wow_shadow_mask.slang.
struct ShadowMaskConstants {
    f32 cb1[50][4] = {};
    f32 cb2[5][4] = {};
    f32 ray[4] = {};
};
static_assert(sizeof(ShadowMaskConstants) == 56 * 16, "ShadowMaskConstants must match ShadowMaskCB");

} // namespace

void WowShadowMaskService::Init(gfx::IGFXDevice& gfx, gfx::GfxApi api) {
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
#define WDX_SHADOW_MASK_BLOB(name)                                                                 \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_SHADOW_MASK_BLOB(WowShadowMaskVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_SHADOW_MASK_BLOB(WowShadowMaskPS));
#undef WDX_SHADOW_MASK_BLOB
    cb_ = gfx_->CreateBuffer({
        .size = sizeof(ShadowMaskConstants),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    if (vs_ == gfx::ShaderHandle::Invalid || ps_ == gfx::ShaderHandle::Invalid)
        std::fprintf(stderr, "[wow] shadow mask disabled: missing shader\n");
}

void WowShadowMaskService::Shutdown() {
    if (!gfx_)
        return;
    if (pso_ != gfx::PipelineHandle::Invalid)
        gfx_->Destroy(pso_);
    pso_ = gfx::PipelineHandle::Invalid;
    for (gfx::ShaderHandle* s : {&vs_, &ps_}) {
        if (*s != gfx::ShaderHandle::Invalid)
            gfx_->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    if (cb_ != gfx::BufferHandle::Invalid)
        gfx_->Destroy(cb_);
    cb_ = gfx::BufferHandle::Invalid;
    gfx_ = nullptr;
}

bool WowShadowMaskService::Run(gfx::IGFXCommandList* cmd, const WowShadowMaskView& view,
                               gfx::TextureHandle dst) {
    if (!cmd || !gfx_ || vs_ == gfx::ShaderHandle::Invalid || ps_ == gfx::ShaderHandle::Invalid ||
        dst == gfx::TextureHandle::Invalid || view.normals == gfx::TextureHandle::Invalid ||
        view.depthCopy == gfx::TextureHandle::Invalid ||
        view.cascades == gfx::TextureHandle::Invalid)
        return false;
    if (pso_ == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc d{};
        d.vs = vs_;
        d.ps = ps_;
        d.topology = gfx::PrimitiveTopology::TriangleList;
        d.blend.enable = false;
        d.depthStencil.depthTest = false;
        d.depthStencil.depthWrite = false;
        d.rasterizer.cull = gfx::CullMode::None;
        d.rasterizer.frontCCW = true;
        d.rtvFormat = kFormat;
        pso_ = gfx_->CreateGraphicsPipeline(d);
        if (pso_ == gfx::PipelineHandle::Invalid)
            return false;
    }

    if (auto* c = static_cast<ShadowMaskConstants*>(gfx_->MapBuffer(cb_))) {
        *c = ShadowMaskConstants{};
        for (usize r = 0; r < view.block.row.size(); ++r) {
            const Vector4f& v = view.block.row[r];
            c->cb1[r][0] = v.x;
            c->cb1[r][1] = v.y;
            c->cb1[r][2] = v.z;
            c->cb1[r][3] = v.w;
        }
        for (usize r = 0; r < view.clouds.size(); ++r) {
            const Vector4f& v = view.clouds[r];
            c->cb2[r][0] = v.x;
            c->cb2[r][1] = v.y;
            c->cb2[r][2] = v.z;
            c->cb2[r][3] = v.w;
        }
        c->ray[0] = view.tanHalfFovX;
        c->ray[1] = view.tanHalfFovY;
        c->ray[2] = view.unitsPerYard;
        gfx_->UnmapBuffer(cb_);
    }

    const f32 white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    cmd->BeginRenderPass(dst, gfx::TextureHandle::Invalid, white, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(view.width), static_cast<f32>(view.height), 0, 1});
    cmd->BindPipeline(pso_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, cb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
    const auto orFallback = [&](gfx::TextureHandle t) {
        return t != gfx::TextureHandle::Invalid ? t : view.fallback;
    };
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, view.normals);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1, view.depthCopy);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 2, orFallback(view.ambientOcclusion));
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 3, view.cascades);
    for (u32 i = 0; i < 3; ++i)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 4 + i, orFallback(view.cloudTextures[i]));
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, view.compare);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 1, view.cloudSampler);
    cmd->Draw(3, 0);
    for (u32 slot = 0; slot < 7; ++slot)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot, gfx::TextureHandle::Invalid);
    cmd->EndRenderPass();
    return true;
}

} // namespace whiteout::flakes::renderer::profiles::wow

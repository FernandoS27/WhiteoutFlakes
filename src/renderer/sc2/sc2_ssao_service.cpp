#include "renderer/sc2/sc2_ssao_service.h"

#include "compiled_shaders.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace whiteout::flakes::renderer::sc2 {
namespace {

// 0x102835860: a light's radius is in this many game units, and p_fSSAOLimiter.
constexpr f32 kRadiusScale = 0.15f;
constexpr f32 kScreenLimit = 0.05f;

/// @p count directions spread evenly over a hemisphere. The shader turns each
/// to the surface's side, so an opposite pair would be one sample twice.
void SpreadDirections(f32 (*out)[4], u32 count) {
    constexpr f32 kGoldenAngle = 2.39996323f;
    for (u32 i = 0; i < count; ++i) {
        const f32 z = 1.0f - (static_cast<f32>(i) + 0.5f) / static_cast<f32>(count);
        const f32 r = std::sqrt(1.0f - z * z);
        const f32 a = kGoldenAngle * static_cast<f32>(i);
        out[i][0] = r * std::cos(a);
        out[i][1] = r * std::sin(a);
        out[i][2] = z;
        out[i][3] = 0.0f;
    }
}

} // namespace

Sc2SsaoConstants BuildSc2SsaoConstants(const Sc2SsaoView& view) {
    const Sc2SsaoLight& l = view.light;
    const f32 toGame = 1.0f / std::max(view.worldScale, 1e-6f);
    // A light that names no range between the two blocks up to one and stops.
    const auto range = [](f32 full, f32 none) { return std::max(none - full, 1e-5f); };
    const u32 coarse = l.separateDetail ? kSc2SsaoSamples * 3 / 4 : kSc2SsaoSamples;
    Sc2SsaoConstants c{
        .unproject = {view.lens.x, view.lens.y, view.lens.reach * toGame, toGame},
        .size = {static_cast<f32>(view.width), static_cast<f32>(view.height), static_cast<f32>(coarse), kScreenLimit},
        .coarse = {l.radius * kRadiusScale, l.fullOcclusion, range(l.fullOcclusion, l.noOcclusion), l.power},
        .detail = {l.detailRadius * kRadiusScale, l.detailFullOcclusion,
                   range(l.detailFullOcclusion, l.detailNoOcclusion), l.detailPower},
    };
    SpreadDirections(c.points, coarse);
    SpreadDirections(c.points + coarse, kSc2SsaoSamples - coarse);
    return c;
}

void Sc2SsaoService::Init(gfx::IGFXDevice& gfx, gfx::GfxApi api) {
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
#define WDX_SC2_SSAO_BLOB(name)                                                                    \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_SC2_SSAO_BLOB(Sc2SsaoVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_SC2_SSAO_BLOB(Sc2SsaoPS));
    psBlur_ = mk(gfx::ShaderStage::Pixel, WDX_SC2_SSAO_BLOB(Sc2SsaoBlurPS));
#undef WDX_SC2_SSAO_BLOB
    cb_ = gfx_->CreateBuffer({
        .size = sizeof(Sc2SsaoConstants),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    if (vs_ == gfx::ShaderHandle::Invalid || ps_ == gfx::ShaderHandle::Invalid ||
        psBlur_ == gfx::ShaderHandle::Invalid)
        std::fprintf(stderr, "[sc2] ambient occlusion disabled: missing shader\n");
}

void Sc2SsaoService::Shutdown() {
    if (!gfx_)
        return;
    for (gfx::PipelineHandle* p : {&pso_, &psoBlur_}) {
        if (*p != gfx::PipelineHandle::Invalid)
            gfx_->Destroy(*p);
        *p = gfx::PipelineHandle::Invalid;
    }
    for (gfx::ShaderHandle* s : {&vs_, &ps_, &psBlur_}) {
        if (*s != gfx::ShaderHandle::Invalid)
            gfx_->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    if (cb_ != gfx::BufferHandle::Invalid)
        gfx_->Destroy(cb_);
    cb_ = gfx::BufferHandle::Invalid;
    format_ = gfx::Format::Unknown;
    gfx_ = nullptr;
}

gfx::PipelineHandle Sc2SsaoService::MakePipeline(gfx::ShaderHandle ps, gfx::Format format) {
    gfx::GraphicsPipelineDesc d{};
    d.vs = vs_;
    d.ps = ps;
    d.topology = gfx::PrimitiveTopology::TriangleList;
    d.blend.enable = false;
    d.depthStencil.depthTest = false;
    d.depthStencil.depthWrite = false;
    d.rasterizer.cull = gfx::CullMode::None;
    d.rasterizer.frontCCW = true;
    d.rtvFormat = format;
    // The depth buffer WebGPU gives a clearing pass (PostProcessService).
    d.dsvFormat = gfx::Format::D24_UNORM_S8_UINT;
    return gfx_->CreateGraphicsPipeline(d);
}

bool Sc2SsaoService::Run(gfx::IGFXCommandList* cmd, const Sc2SsaoView& view, gfx::TextureHandle dst) {
    constexpr auto kNone = gfx::TextureHandle::Invalid;
    if (!cmd || !gfx_ || vs_ == gfx::ShaderHandle::Invalid || ps_ == gfx::ShaderHandle::Invalid ||
        psBlur_ == gfx::ShaderHandle::Invalid || dst == kNone || view.linearDepth == kNone ||
        view.normals == kNone || view.scratch[0] == kNone || view.scratch[1] == kNone)
        return false;
    if (format_ != view.format) {
        for (gfx::PipelineHandle* p : {&pso_, &psoBlur_}) {
            if (*p != gfx::PipelineHandle::Invalid)
                gfx_->Destroy(*p);
        }
        pso_ = MakePipeline(ps_, view.format);
        psoBlur_ = MakePipeline(psBlur_, view.format);
        format_ = view.format;
    }
    if (pso_ == gfx::PipelineHandle::Invalid || psoBlur_ == gfx::PipelineHandle::Invalid)
        return false;
    if (auto* c = static_cast<Sc2SsaoConstants*>(gfx_->MapBuffer(cb_))) {
        *c = BuildSc2SsaoConstants(view);
        gfx_->UnmapBuffer(cb_);
    }
    const auto draw = [&](gfx::PipelineHandle pipeline, gfx::TextureHandle from, gfx::TextureHandle to) {
        const f32 open[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        cmd->BeginRenderPass(to, kNone, open, 1.0f, 0);
        cmd->SetViewport({0, 0, static_cast<f32>(view.width), static_cast<f32>(view.height), 0, 1});
        cmd->BindPipeline(pipeline);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, view.linearDepth);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1, view.normals);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 2, from);
        cmd->Draw(3, 0);
        for (u32 slot = 0; slot < 3; ++slot)
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot, kNone);
        cmd->EndRenderPass();
    };
    // SSAOBlurPasses 2.
    draw(pso_, kNone, view.scratch[0]);
    draw(psoBlur_, view.scratch[0], view.scratch[1]);
    draw(psoBlur_, view.scratch[1], dst);
    return true;
}

} // namespace whiteout::flakes::renderer::sc2

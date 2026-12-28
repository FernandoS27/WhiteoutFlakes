#include "renderer/sc2/sc2_dof_service.h"

#include "compiled_shaders.h"

#include <algorithm>
#include <cstdio>
#include <initializer_list>
#include <utility>

namespace whiteout::flakes::renderer::sc2 {
namespace {

constexpr auto kNone = gfx::TextureHandle::Invalid;
// p_fCorrectDepthDOFBias, in game units.
constexpr f32 kDepthBias = 0.01f;

} // namespace

Sc2DofConstants BuildSc2DofConstants(const Sc2DofView& view) {
    const CameraFocus& f = view.focus;
    const f32 toGame = 1.0f / std::max(view.worldScale, 1e-6f);
    Sc2DofConstants c{
        .lens = {f.distance * toGame, kDepthBias, toGame, 0.0f},
        .ramp = {0.5f, 0.25f, 0.25f, 0.0f},
        .size = {static_cast<f32>(view.width), static_cast<f32>(view.height),
                 static_cast<f32>(std::max(1, view.width / 4)), static_cast<f32>(std::max(1, view.height / 4))},
    };
    if (f.kind == CameraFocus::Kind::Soft) {
        c.ramp[0] = c.ramp[1] = 0.125f;
        c.ramp[2] = 0.75f;
    }
    if (f.amount <= 0.0f)
        return c;
    const auto ramp = [&](f32 start, f32 end, f32* out) {
        out[0] = f.amount / std::max((end - start) * toGame, 1.1920929e-7f);
        out[1] = -start * toGame * out[0];
    };
    ramp(f.farStart, f.farEnd, c.window);
    if (f.nearStart > 0.0f)
        ramp(f.nearStart, f.nearEnd, c.window + 2);
    else
        std::copy_n(c.window, 2, c.window + 2);
    return c;
}

gfx::Format Sc2DofService::FormatOf(Target target) {
    if (target <= LargeB)
        return gfx::Format::R16G16B16A16_FLOAT;
    return target <= CocB ? gfx::Format::R16_FLOAT : gfx::Format::R32_FLOAT;
}

void Sc2DofService::Init(gfx::IGFXDevice& gfx, gfx::GfxApi api) {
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
#define WDX_SC2_DOF_BLOB(name)                                                                     \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_SC2_DOF_BLOB(Sc2DofVS));
    ps_[Scene] = mk(gfx::ShaderStage::Pixel, WDX_SC2_DOF_BLOB(Sc2DofScenePS));
    ps_[Coc] = mk(gfx::ShaderStage::Pixel, WDX_SC2_DOF_BLOB(Sc2DofCocPS));
    ps_[Depth] = mk(gfx::ShaderStage::Pixel, WDX_SC2_DOF_BLOB(Sc2DofDepthPS));
    ps_[CocBlur] = mk(gfx::ShaderStage::Pixel, WDX_SC2_DOF_BLOB(Sc2DofCocBlurPS));
    ps_[DepthBlur] = mk(gfx::ShaderStage::Pixel, WDX_SC2_DOF_BLOB(Sc2DofDepthBlurPS));
    ps_[Medium] = mk(gfx::ShaderStage::Pixel, WDX_SC2_DOF_BLOB(Sc2DofMediumPS));
    ps_[Large] = mk(gfx::ShaderStage::Pixel, WDX_SC2_DOF_BLOB(Sc2DofLargePS));
    ps_[Blend] = mk(gfx::ShaderStage::Pixel, WDX_SC2_DOF_BLOB(Sc2DofPS));
    ps_[Copy] = mk(gfx::ShaderStage::Pixel, WDX_SC2_DOF_BLOB(Sc2DofCopyPS));
#undef WDX_SC2_DOF_BLOB
    cb_ = gfx_->CreateBuffer({
        .size = sizeof(Sc2DofConstants),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    gfx::SamplerDesc s;
    s.minFilter = s.magFilter = gfx::Filter::Linear;
    s.addressU = s.addressV = s.addressW = gfx::AddressMode::Clamp;
    linear_ = gfx_->CreateSampler(s);
    if (vs_ == gfx::ShaderHandle::Invalid ||
        std::ranges::find(ps_, gfx::ShaderHandle::Invalid) != ps_.end())
        std::fprintf(stderr, "[sc2] depth of field disabled: missing shader\n");
}

void Sc2DofService::DestroyTargets() {
    for (gfx::TextureHandle& t : targets_) {
        if (t != kNone)
            gfx_->Destroy(t);
        t = kNone;
    }
    if (scratch_ != kNone)
        gfx_->Destroy(scratch_);
    scratch_ = kNone;
    width_ = height_ = 0;
}

void Sc2DofService::DestroyPipelines() {
    for (gfx::PipelineHandle& p : pso_) {
        if (p != gfx::PipelineHandle::Invalid)
            gfx_->Destroy(p);
        p = gfx::PipelineHandle::Invalid;
    }
    format_ = gfx::Format::Unknown;
}

void Sc2DofService::Shutdown() {
    if (!gfx_)
        return;
    DestroyTargets();
    DestroyPipelines();
    for (gfx::ShaderHandle& s : ps_) {
        if (s != gfx::ShaderHandle::Invalid)
            gfx_->Destroy(s);
        s = gfx::ShaderHandle::Invalid;
    }
    if (vs_ != gfx::ShaderHandle::Invalid)
        gfx_->Destroy(vs_);
    vs_ = gfx::ShaderHandle::Invalid;
    if (cb_ != gfx::BufferHandle::Invalid)
        gfx_->Destroy(cb_);
    cb_ = gfx::BufferHandle::Invalid;
    if (linear_ != gfx::SamplerHandle::Invalid)
        gfx_->Destroy(linear_);
    linear_ = gfx::SamplerHandle::Invalid;
    gfx_ = nullptr;
}

bool Sc2DofService::Ensure(const Sc2DofView& view) {
    if (vs_ == gfx::ShaderHandle::Invalid || std::ranges::find(ps_, gfx::ShaderHandle::Invalid) != ps_.end())
        return false;
    if (format_ != view.format) {
        DestroyPipelines();
        DestroyTargets();
        const auto formatOf = [&](Pass pass) {
            switch (pass) {
            case Coc:
            case CocBlur:
                return FormatOf(CocA);
            case Depth:
            case DepthBlur:
                return FormatOf(DepthA);
            case Blend:
            case Copy:
                return view.format;
            default:
                return FormatOf(SceneA);
            }
        };
        for (u32 i = 0; i < PassCount; ++i) {
            gfx::GraphicsPipelineDesc d{};
            d.vs = vs_;
            d.ps = ps_[i];
            d.topology = gfx::PrimitiveTopology::TriangleList;
            d.blend.enable = false;
            d.depthStencil.depthTest = false;
            d.depthStencil.depthWrite = false;
            d.rasterizer.cull = gfx::CullMode::None;
            d.rasterizer.frontCCW = true;
            d.rtvFormat = formatOf(static_cast<Pass>(i));
            // The depth buffer WebGPU gives a clearing pass (PostProcessService).
            d.dsvFormat = gfx::Format::D24_UNORM_S8_UINT;
            pso_[i] = gfx_->CreateGraphicsPipeline(d);
        }
        format_ = view.format;
    }
    if (width_ != view.width || height_ != view.height) {
        DestroyTargets();
        for (u32 i = 0; i < TargetCount; ++i)
            targets_[i] = gfx_->CreateColorTarget(std::max(1, view.width / 4), std::max(1, view.height / 4),
                                                  FormatOf(static_cast<Target>(i)));
        scratch_ = gfx_->CreateColorTarget(view.width, view.height, view.format);
        width_ = view.width;
        height_ = view.height;
    }
    return std::ranges::find(pso_, gfx::PipelineHandle::Invalid) == pso_.end() &&
           std::ranges::find(targets_, kNone) == targets_.end() && scratch_ != kNone;
}

bool Sc2DofService::Run(gfx::IGFXCommandList* cmd, const Sc2DofView& view, gfx::TextureHandle scene) {
    if (!cmd || !gfx_ || view.width <= 0 || view.height <= 0 || scene == kNone ||
        view.linearDepth == kNone || view.focus.kind == CameraFocus::Kind::None || view.focus.amount <= 0.0f ||
        !Ensure(view))
        return false;
    if (auto* c = static_cast<Sc2DofConstants*>(gfx_->MapBuffer(cb_))) {
        *c = BuildSc2DofConstants(view);
        gfx_->UnmapBuffer(cb_);
    }
    using Slots = std::initializer_list<std::pair<u32, gfx::TextureHandle>>;
    const auto draw = [&](Pass pass, gfx::TextureHandle to, Slots reads) {
        const bool whole = pass == Blend || pass == Copy;
        const f32 clear[4] = {};
        cmd->BeginRenderPass(to, kNone, clear, 1.0f, 0);
        cmd->SetViewport({0, 0, static_cast<f32>(whole ? view.width : std::max(1, view.width / 4)),
                          static_cast<f32>(whole ? view.height : std::max(1, view.height / 4)), 0, 1});
        cmd->BindPipeline(pso_[pass]);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 0, linear_);
        for (const auto& [slot, texture] : reads)
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot, texture);
        cmd->Draw(3, 0);
        for (const auto& [slot, texture] : reads)
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot, kNone);
        cmd->EndRenderPass();
    };
    const auto& t = targets_;
    const gfx::TextureHandle depth = view.linearDepth;
    draw(Scene, t[SceneA], {{0, scene}});
    draw(Coc, t[CocA], {{1, depth}});
    draw(CocBlur, t[CocB], {{4, t[CocA]}});
    draw(CocBlur, t[CocA], {{4, t[CocB]}});
    draw(CocBlur, t[CocB], {{4, t[CocA]}});
    draw(CocBlur, t[CocA], {{4, t[CocB]}});
    draw(Medium, t[SceneB], {{0, t[SceneA]}, {1, depth}});
    // The large starts from the medium's first pass.
    draw(Large, t[LargeA], {{0, t[SceneB]}, {4, t[CocA]}});
    draw(Large, t[LargeB], {{0, t[LargeA]}, {4, t[CocA]}});
    draw(Medium, t[SceneA], {{0, t[SceneB]}, {1, depth}});
    draw(Depth, t[DepthA], {{1, depth}});
    draw(DepthBlur, t[DepthB], {{5, t[DepthA]}});
    draw(Blend, scratch_,
         {{0, scene}, {1, depth}, {2, t[SceneA]}, {3, t[LargeB]}, {4, t[CocA]}, {5, t[DepthB]}});
    draw(Copy, scene, {{0, scratch_}});
    return true;
}

} // namespace whiteout::flakes::renderer::sc2

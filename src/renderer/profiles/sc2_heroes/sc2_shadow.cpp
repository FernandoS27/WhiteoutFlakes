#include "sc2_shadow.h"

#include "compiled_shaders.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace whiteout::flakes::renderer::profiles::sc2_heroes {
namespace {

// Mirrors Sc2ScreenMaskCB in sc2_screen_mask.slang.
struct ScreenMaskConstants {
    Matrix44f viewToShadow;
    f32 unproject[4] = {};
    f32 kernel[4] = {};
    f32 lens[4] = {};
};
static_assert(sizeof(ScreenMaskConstants) == 112, "ScreenMaskConstants must match Sc2ScreenMaskCB");

gfx::TextureHandle MakeDepth(gfx::IGFXDevice& gfx, i32 size) {
    gfx::TextureDesc td{};
    td.width = size;
    td.height = size;
    td.arraySize = 1;
    td.format = gfx::Format::D32_FLOAT;
    td.usage = gfx::TextureUsage::DepthStencil | gfx::TextureUsage::ShaderResource;
    return gfx.CreateTexture(td, nullptr);
}

} // namespace

Sc2ShadowFrame Sc2KeyShadowFrame(const Vector3f& center, f32 radius, const Vector3f& keyDir, const f32* ground) {
    Vector3f l = keyDir;
    const f32 len = std::sqrt(l.x * l.x + l.y * l.y + l.z * l.z);
    l = len > 1e-6f ? Vector3f{l.x / len, l.y / len, l.z / len} : Vector3f{0.0f, 0.0f, -1.0f};
    const f32 r = radius > 1.0f ? radius : 1.0f;
    const Vector3f eye{center.x - l.x * 2.0f * r, center.y - l.y * 2.0f * r, center.z - l.z * 2.0f * r};
    const Vector3f up = std::abs(l.z) < 0.95f ? Vector3f{0.0f, 0.0f, 1.0f} : Vector3f{0.0f, 1.0f, 0.0f};

    Sc2ShadowFrame f;
    f.view = Matrix44f::look_at_lh_sgcompat(eye, center, up);
    f.halfExtent = r;
    // Orthographic over the sphere, from the eye to past its far side.
    Matrix44f p{};
    f32 depth = 4.0f * r;
    if (ground && l.z < -1e-3f)
        depth = std::clamp((eye.z + r - *ground) / -l.z, depth, 16.0f * r);
    f.depthRange = depth;
    p.data[0][0] = 1.0f / r;
    p.data[1][1] = 1.0f / r;
    p.data[2][2] = 1.0f / depth;
    p.data[3][3] = 1.0f;
    f.proj = p;
    return f;
}

f32 Sc2KeyShadowRadius(f32 penumbra, f32 viewWidth, f32 halfExtent) {
    constexpr f32 texel = 1.0f / static_cast<f32>(Sc2ScreenMaskService::kShadowResolution);
    const f32 width = 2.0f * std::max(halfExtent, 1e-3f);
    const f32 radius = std::min(penumbra, viewWidth * kSc2ShadowMaxTexels * texel) / width;
    return std::max(radius, 1.5f * texel);
}

Sc2ShadowFrame Sc2SpotShadowFrame(const Vector3f& position, const Vector3f& direction, f32 coneCosFall, f32 end,
                                  f32 worldScale) {
    const Vector3f up = std::abs(direction.z) < 0.95f ? Vector3f{0.0f, 0.0f, 1.0f} : Vector3f{0.0f, 1.0f, 0.0f};
    // A cone as wide as a half space has no projection; 170 degrees of it does.
    const f32 half = std::min(std::acos(std::clamp(coneCosFall, -1.0f, 1.0f)), 1.4835f);
    const f32 tangent = std::max(std::tan(half), 1e-3f);
    const f32 n = 0.1f * worldScale;
    const f32 f = std::max(end, 2.0f * n);

    Sc2ShadowFrame out;
    out.view = Matrix44f::look_at_lh_sgcompat(position, position + direction, up);
    out.halfExtent = tangent;
    Matrix44f p{};
    p.data[0][0] = 1.0f / tangent;
    p.data[1][1] = 1.0f / tangent;
    p.data[2][2] = f / (f - n);
    p.data[2][3] = 1.0f;
    p.data[3][2] = -n * f / (f - n);
    out.proj = p;
    return out;
}

void Sc2ScreenMaskService::Init(gfx::IGFXDevice& gfx, gfx::GfxApi api) {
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
#define WDX_SC2_MASK_BLOB(name)                                                                    \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_SC2_MASK_BLOB(Sc2ScreenMaskVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_SC2_MASK_BLOB(Sc2ScreenMaskPS));
#undef WDX_SC2_MASK_BLOB
    cb_ = gfx_->CreateBuffer({
        .size = sizeof(ScreenMaskConstants),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    fallbackDepth_ = MakeDepth(gfx, 1);
    if (vs_ == gfx::ShaderHandle::Invalid || ps_ == gfx::ShaderHandle::Invalid)
        std::fprintf(stderr, "[sc2] screen mask disabled: missing shader\n");
}

void Sc2ScreenMaskService::Shutdown() {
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
    for (gfx::TextureHandle* t : {&shadowMap_, &spotMap_, &transparentDepth_, &transparentColor_, &fallbackDepth_}) {
        if (*t != gfx::TextureHandle::Invalid)
            gfx_->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    if (cb_ != gfx::BufferHandle::Invalid)
        gfx_->Destroy(cb_);
    cb_ = gfx::BufferHandle::Invalid;
    gfx_ = nullptr;
}

gfx::TextureHandle Sc2ScreenMaskService::ShadowMap() {
    if (shadowMap_ == gfx::TextureHandle::Invalid && gfx_)
        shadowMap_ = MakeDepth(*gfx_, kShadowResolution);
    return shadowMap_;
}

gfx::TextureHandle Sc2ScreenMaskService::SpotShadowMap() {
    if (spotMap_ == gfx::TextureHandle::Invalid && gfx_)
        spotMap_ = MakeDepth(*gfx_, kShadowResolution);
    return spotMap_;
}

gfx::TextureHandle Sc2ScreenMaskService::TransparentShadowDepth() {
    if (transparentDepth_ == gfx::TextureHandle::Invalid && gfx_)
        transparentDepth_ = MakeDepth(*gfx_, kShadowResolution);
    return transparentDepth_;
}

gfx::TextureHandle Sc2ScreenMaskService::TransparentShadowColor() {
    if (transparentColor_ == gfx::TextureHandle::Invalid && gfx_)
        transparentColor_ = gfx_->CreateColorTarget(kShadowResolution, kShadowResolution, kTransparentColorFormat);
    return transparentColor_;
}

bool Sc2ScreenMaskService::Run(gfx::IGFXCommandList* cmd, const Sc2ScreenMaskView& view,
                               gfx::TextureHandle dst) {
    if (!cmd || !gfx_ || vs_ == gfx::ShaderHandle::Invalid || ps_ == gfx::ShaderHandle::Invalid ||
        dst == gfx::TextureHandle::Invalid || view.linearDepth == gfx::TextureHandle::Invalid)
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
        // The depth buffer WebGPU gives a clearing pass (PostProcessService).
        d.dsvFormat = gfx::Format::D24_UNORM_S8_UINT;
        pso_ = gfx_->CreateGraphicsPipeline(d);
        if (pso_ == gfx::PipelineHandle::Invalid)
            return false;
    }

    if (auto* c = static_cast<ScreenMaskConstants*>(gfx_->MapBuffer(cb_))) {
        *c = ScreenMaskConstants{};
        c->viewToShadow = view.viewToShadow.transpose();
        c->unproject[0] = view.lens.x;
        c->unproject[1] = view.lens.y;
        c->lens[0] = view.lens.reach;
        c->unproject[2] = view.shadows ? 1.0f : 0.0f;
        c->unproject[3] = view.ao ? 1.0f : 0.0f;
        c->kernel[0] = view.tapRadius;
        c->kernel[1] = view.depthBias;
        c->kernel[2] = 1.0f / static_cast<f32>(kShadowResolution);
        c->kernel[3] = view.shadows && view.transparentDepth != gfx::TextureHandle::Invalid &&
                               view.transparentColor != gfx::TextureHandle::Invalid
                           ? 1.0f
                           : 0.0f;
        gfx_->UnmapBuffer(cb_);
    }

    const auto orFallback = [](gfx::TextureHandle t, gfx::TextureHandle f) {
        return t != gfx::TextureHandle::Invalid ? t : f;
    };
    const f32 white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    cmd->BeginRenderPass(dst, gfx::TextureHandle::Invalid, white, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(view.width), static_cast<f32>(view.height), 0, 1});
    cmd->BindPipeline(pso_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, cb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, view.linearDepth);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1, orFallback(view.ambientOcclusion, view.fallback));
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 2, orFallback(view.shadowMap, view.fallbackDepth));
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 4, orFallback(view.transparentDepth, view.fallbackDepth));
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 5, orFallback(view.transparentColor, view.fallback));
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, view.compare);
    cmd->Draw(3, 0);
    for (u32 slot = 0; slot < 6; ++slot)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot, gfx::TextureHandle::Invalid);
    cmd->EndRenderPass();
    return true;
}

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes

#include "renderer/assao/assao_service.h"

#include "compiled_shaders.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes::renderer::assao {
namespace {

// The reciprocals' guard in `ASSAO_UpdateConstants`: 2^-30.
constexpr f32 kEpsilon = 9.3132257e-10f;

constexpr gfx::Format kHalfDepthFormat = gfx::Format::R16_FLOAT;
constexpr gfx::Format kResultFormat = gfx::Format::R8G8_UNORM;
constexpr gfx::Format kImportanceFormat = gfx::Format::R8_UNORM;
constexpr gfx::Format kLoadFormat = gfx::Format::R32_UINT;
// 12.1's BGRA8Unorm, in the viewer's channel order.
constexpr gfx::Format kMagicNormalFormat = gfx::Format::R8G8B8A8_UNORM;
constexpr u32 kHalfDepthMips = 4;
constexpr usize kMaxTargets = 4;

f32 Clamp(f32 v, f32 lo, f32 hi) {
    return std::min(std::max(v, lo), hi);
}

} // namespace

AssaoSizes AssaoSizesFor(i32 width, i32 height, i32 quality) {
    AssaoSizes s;
    s.width = width;
    s.height = height;
    s.halfWidth = (width + 1) / 2;
    s.halfHeight = (height + 1) / 2;
    s.quarterWidth = (s.halfWidth + 1) / 2;
    s.quarterHeight = (s.halfHeight + 1) / 2;
    s.halfDepthWidth = quality > 1 ? std::max(s.halfWidth, 8) : s.halfWidth;
    s.halfDepthHeight = quality > 1 ? std::max(s.halfHeight, 8) : s.halfHeight;
    return s;
}

AssaoConstants BuildAssaoConstants(const AssaoSettings& s, const AssaoSizes& sizes, f32 p0, f32 p5,
                                   u32 pass, f32 depthScale) {
    AssaoConstants c;
    const f32 w = static_cast<f32>(sizes.width);
    const f32 h = static_cast<f32>(sizes.height);
    c.viewportPixelSize[0] = 1.0f / w;
    c.viewportPixelSize[1] = 1.0f / h;
    c.halfViewportPixelSize[0] = 1.0f / static_cast<f32>(sizes.halfWidth);
    c.halfViewportPixelSize[1] = 1.0f / static_cast<f32>(sizes.halfHeight);
    c.cameraTanHalfFov[0] = 1.0f / (p0 + kEpsilon);
    c.cameraTanHalfFov[1] = 1.0f / (p5 + kEpsilon);
    c.ndcToViewMul[0] = 2.0f / (p0 + kEpsilon);
    c.ndcToViewMul[1] = -2.0f / (p5 + kEpsilon);
    c.ndcToViewAdd[0] = -1.0f / (p0 + kEpsilon);
    c.ndcToViewAdd[1] = 1.0f / (p5 + kEpsilon);
    const i32 px = static_cast<i32>(pass % 2);
    const i32 py = static_cast<i32>(pass / 2);
    c.perPassFullResCoordOffset[0] = px;
    c.perPassFullResCoordOffset[1] = py;
    c.perPassFullResUVOffset[0] = static_cast<f32>(px) / w;
    c.perPassFullResUVOffset[1] = static_cast<f32>(py) / h;
    c.viewport2xPixelSize[0] = 2.0f / w;
    c.viewport2xPixelSize[1] = 2.0f / h;
    c.viewport2xPixelSize_x_025[0] = 0.5f / w;
    c.viewport2xPixelSize_x_025[1] = 0.5f / h;

    f32 radius = s.radius < 0.01f ? 0.01f : std::min(s.radius, 100000.0f);
    if (s.quality < 0)
        radius *= 0.8f;
    c.effectRadius = radius;
    c.effectShadowStrength = Clamp(s.shadowMultiplier * 4.3f, 0.0f, 10.0f);
    c.effectShadowPow = Clamp(s.shadowPower, 0.0f, 10.0f);
    c.effectShadowClamp = Clamp(s.shadowClamp, 0.0f, 1.0f);
    c.effectFadeOutAdd = 1.0f;
    if (s.fade) {
        const f32 fadeRange = (s.fadeOutTo - s.fadeOutFrom) + kEpsilon;
        c.effectFadeOutMul = -1.0f / fadeRange;
        c.effectFadeOutAdd = s.fadeOutFrom / fadeRange + 1.0f;
    }
    c.effectHorizonAngleThreshold = Clamp(s.horizonAngleThreshold, 0.0f, 1.0f);
    // The raw setting, not the clamped radius.
    c.effectSamplingRadiusNearLimitRec =
        1.0f / ((p5 + kEpsilon) * s.radius * 1.2f * (s.quality <= 0 ? 1.5f : 1.0f) + kEpsilon);
    u32 precision = 0x3F7FCB92u; // 0.9992
    std::memcpy(&c.depthPrecisionOffsetMod, &precision, sizeof(precision));
    c.negRecEffectRadius = -1.0f / (radius + kEpsilon);
    c.loadCounterAvgDiv = static_cast<f32>(
        9.0 / (static_cast<double>(sizes.quarterWidth * sizes.quarterHeight) * 255.0));
    c.adaptiveSampleCountLimit = s.adaptiveQualityLimit;
    c.invSharpness = Clamp(1.0f - s.sharpness, 0.0f, 1.0f);
    c.passIndex = static_cast<i32>(pass);
    c.quarterResPixelSize[0] = 1.0f / static_cast<f32>(sizes.quarterWidth);
    c.quarterResPixelSize[1] = 1.0f / static_cast<f32>(sizes.quarterHeight);

    // Five rotations per pass, turned a quarter per pass and scaled around 1.
    constexpr f32 kSubPassAngle[5] = {0.0f, 0.31415927f, 1.2566371f, 0.94247788f, 0.62831855f};
    constexpr f32 kSubPassScale[5] = {0.972f, 0.986f, 1.028f, 1.014f, 1.0f};
    for (u32 sub = 0; sub < 5; ++sub) {
        const f32 angle = (static_cast<f32>(pass) * 1.5707964f + kSubPassAngle[sub]) + s.temporalAngleOffset;
        const f32 scale =
            ((static_cast<f32>(pass) - 1.5f) * 0.07f + kSubPassScale[sub]) * s.temporalRadiusOffset;
        const f32 sa = std::sin(angle);
        const f32 ca = std::cos(angle);
        c.patternRotScaleMatrices[sub][0] = scale * ca;
        c.patternRotScaleMatrices[sub][1] = -scale * sa;
        c.patternRotScaleMatrices[sub][2] = -scale * sa;
        c.patternRotScaleMatrices[sub][3] = -scale * ca;
    }
    c.normalsUnpackMul = 2.0f;
    c.normalsUnpackAdd = -1.0f;
    c.detailAoStrength = s.detailShadowStrength;
    c.depthScale = depthScale;
    return c;
}

SsaoNormalsConstants BuildSsaoNormalsConstants(i32 width, i32 height, f32 p0, f32 p5) {
    SsaoNormalsConstants c;
    c.viewRay[0] = 2.0f / (static_cast<f32>(width) * p0);
    c.viewRay[1] = -2.0f / (static_cast<f32>(height) * p5);
    c.viewRay[2] = -1.0f / p0;
    c.viewRay[3] = 1.0f / p5;
    // `ssaoMagicThresholdLow` 25 and `ssaoMagicThresholdHigh` 50, in degrees.
    const f32 low = std::cos(25.0f * 0.017453292f);
    const f32 high = std::cos(50.0f * 0.017453292f);
    c.blend[0] = 1.0f / (low - high);
    c.blend[1] = -high / (low - high);
    return c;
}

void AssaoService::Init(gfx::IGFXDevice& gfx, gfx::GfxApi api) {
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
#define WDX_ASSAO_BLOB(name)                                                                       \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_ASSAO_BLOB(AssaoVS));
    const auto ps = [&](Program p, gfx::ShaderHandle h) { ps_[p] = h; };
    ps(kSsaoNormals, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(SsaoNormalsPS)));
    ps(kPrepareDepths, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoPrepareDepthsPS)));
    ps(kPrepareDepthsHalf, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoPrepareDepthsHalfPS)));
    ps(kPrepareDepthMip, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoPrepareDepthMipPS)));
    ps(kPrepareDepthMipWeighted,
       mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoPrepareDepthMipWeightedPS)));
    ps(kGenerateQ0, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoGenerateQ0PS)));
    ps(kGenerateQ1, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoGenerateQ1PS)));
    ps(kGenerateQ3Base, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoGenerateQ3BasePS)));
    ps(kGenerateQ3, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoGenerateQ3PS)));
    ps(kSmartBlur, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoSmartBlurPS)));
    ps(kNonSmartBlur, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoNonSmartBlurPS)));
    ps(kApply, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoApplyPS)));
    ps(kNonSmartApply, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoNonSmartApplyPS)));
    ps(kNonSmartHalfApply, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoNonSmartHalfApplyPS)));
    ps(kImportanceMap, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoImportanceMapPS)));
    ps(kImportanceMapA, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoImportanceMapAPS)));
    ps(kImportanceMapB, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoImportanceMapBPS)));
    ps(kLoadCounter, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(AssaoLoadCounterPS)));
#undef WDX_ASSAO_BLOB

    cb_ = gfx_->CreateBuffer({
        .size = sizeof(AssaoConstants),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        // Mapped once per pass: up to nine a view, and a frame has several views.
        .ringSlotsHint = 128,
    });
    magicCb_ = gfx_->CreateBuffer({
        .size = sizeof(SsaoNormalsConstants),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });

    gfx::SamplerDesc sd{};
    sd.minFilter = sd.magFilter = gfx::Filter::Point;
    sd.addressU = sd.addressV = sd.addressW = gfx::AddressMode::Clamp;
    pointClamp_ = gfx_->CreateSampler(sd);
    sd.minFilter = sd.magFilter = gfx::Filter::Linear;
    linearClamp_ = gfx_->CreateSampler(sd);
    sd.minFilter = sd.magFilter = gfx::Filter::Point;
    sd.addressU = sd.addressV = sd.addressW = gfx::AddressMode::Mirror;
    pointMirror_ = gfx_->CreateSampler(sd);

    if (vs_ == gfx::ShaderHandle::Invalid)
        std::fprintf(stderr, "[assao] disabled: no vertex shader\n");
    for (u32 p = 0; p < kProgramCount; ++p) {
        if (ps_[p] == gfx::ShaderHandle::Invalid)
            std::fprintf(stderr, "[assao] disabled: no pixel program %u\n", p);
    }
}

void AssaoService::Shutdown() {
    if (!gfx_)
        return;
    for (Targets& t : targets_)
        Destroy(t);
    targets_.clear();
    for (const ApplyPipeline& a : applies_) {
        if (a.pipeline != gfx::PipelineHandle::Invalid)
            gfx_->Destroy(a.pipeline);
    }
    applies_.clear();
    for (gfx::PipelineHandle& p : pso_) {
        if (p != gfx::PipelineHandle::Invalid)
            gfx_->Destroy(p);
        p = gfx::PipelineHandle::Invalid;
    }
    for (gfx::ShaderHandle& s : ps_) {
        if (s != gfx::ShaderHandle::Invalid)
            gfx_->Destroy(s);
        s = gfx::ShaderHandle::Invalid;
    }
    if (vs_ != gfx::ShaderHandle::Invalid)
        gfx_->Destroy(vs_);
    vs_ = gfx::ShaderHandle::Invalid;
    for (gfx::BufferHandle* b : {&cb_, &magicCb_}) {
        if (*b != gfx::BufferHandle::Invalid)
            gfx_->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    for (gfx::SamplerHandle* s : {&pointClamp_, &linearClamp_, &pointMirror_}) {
        if (*s != gfx::SamplerHandle::Invalid)
            gfx_->Destroy(*s);
        *s = gfx::SamplerHandle::Invalid;
    }
    gfx_ = nullptr;
}

void AssaoService::Destroy(Targets& t) {
    const auto drop = [&](gfx::TextureHandle& h) {
        if (h != gfx::TextureHandle::Invalid)
            gfx_->Destroy(h);
        h = gfx::TextureHandle::Invalid;
    };
    for (gfx::TextureHandle& h : t.halfDepths)
        drop(h);
    for (gfx::TextureHandle& h : t.pingPong)
        drop(h);
    for (gfx::TextureHandle& h : t.importance)
        drop(h);
    drop(t.finals);
    drop(t.loads);
    drop(t.loadCounter);
    drop(t.magicNormals);
}

AssaoService::Targets* AssaoService::Ensure(const AssaoSizes& sizes, i32 quality, bool magicNormals) {
    ++runs_;
    for (Targets& t : targets_) {
        if (t.sizes.width == sizes.width && t.sizes.height == sizes.height && t.quality == quality &&
            (t.magicNormals != gfx::TextureHandle::Invalid) == magicNormals) {
            t.lastUse = runs_;
            return &t;
        }
    }
    const gfx::TextureUsage rt = gfx::TextureUsage::RenderTarget | gfx::TextureUsage::ShaderResource;
    bool ok = true;
    const auto make = [&](i32 w, i32 h, gfx::Format f, i32 mips = 1, i32 layers = 1) {
        gfx::TextureDesc d{};
        d.width = w;
        d.height = h;
        d.mipLevels = mips;
        d.arraySize = layers;
        d.format = f;
        d.usage = rt;
        const gfx::TextureHandle made = gfx_->CreateTexture(d);
        ok = ok && made != gfx::TextureHandle::Invalid;
        return made;
    };
    Targets t;
    t.sizes = sizes;
    t.quality = quality;
    t.lastUse = runs_;
    const i32 mips = quality > 1 ? static_cast<i32>(kHalfDepthMips) : 1;
    for (gfx::TextureHandle& h : t.halfDepths)
        h = make(sizes.halfDepthWidth, sizes.halfDepthHeight, kHalfDepthFormat, mips);
    for (gfx::TextureHandle& h : t.pingPong)
        h = make(sizes.halfWidth, sizes.halfHeight, kResultFormat);
    t.finals = make(sizes.halfWidth, sizes.halfHeight, kResultFormat, 1, 4);
    if (quality == 3) {
        for (gfx::TextureHandle& h : t.importance)
            h = make(sizes.quarterWidth, sizes.quarterHeight, kImportanceFormat);
        t.loads = make(sizes.quarterWidth, sizes.quarterHeight, kLoadFormat);
        t.loadCounter = make(1, 1, kLoadFormat);
    }
    if (magicNormals)
        t.magicNormals = make(sizes.width, sizes.height, kMagicNormalFormat);
    if (!ok) {
        Destroy(t);
        return nullptr;
    }
    if (targets_.size() >= kMaxTargets) {
        const auto oldest = std::min_element(targets_.begin(), targets_.end(),
                                             [](const Targets& a, const Targets& b) { return a.lastUse < b.lastUse; });
        Destroy(*oldest);
        *oldest = t;
        return &*oldest;
    }
    targets_.push_back(t);
    return &targets_.back();
}

gfx::PipelineHandle AssaoService::Pipeline(Program p) {
    if (pso_[p] == gfx::PipelineHandle::Invalid)
        pso_[p] = Create(p, nullptr);
    return pso_[p];
}

gfx::PipelineHandle AssaoService::ApplyTo(Program p, const AssaoOutput& out) {
    for (const ApplyPipeline& a : applies_) {
        if (a.program == p && a.format == out.format && a.multiply == out.multiply)
            return a.pipeline;
    }
    applies_.push_back({p, out.format, out.multiply, Create(p, &out)});
    return applies_.back().pipeline;
}

gfx::PipelineHandle AssaoService::Create(Program p, const AssaoOutput* out) {
    gfx::GraphicsPipelineDesc d{};
    d.vs = vs_;
    d.ps = ps_[p];
    d.topology = gfx::PrimitiveTopology::TriangleList;
    d.blend.enable = false;
    d.depthStencil.depthTest = false;
    d.depthStencil.depthWrite = false;
    d.rasterizer.cull = gfx::CullMode::None;
    d.rasterizer.frontCCW = true;
    // Every pass is colour-only (BeginColorSubresourcePass), so no depth format;
    // the MRT programs write every target.
    d.dsvFormat = gfx::Format::Unknown;
    d.extraColorWrite = true;
    switch (p) {
    case kSsaoNormals:
        d.rtvFormat = kMagicNormalFormat;
        break;
    case kPrepareDepths:
    case kPrepareDepthMip:
    case kPrepareDepthMipWeighted:
        d.rtvFormat = kHalfDepthFormat;
        d.extraRtvCount = 3;
        d.extraRtvFormats[0] = d.extraRtvFormats[1] = d.extraRtvFormats[2] = kHalfDepthFormat;
        break;
    case kPrepareDepthsHalf:
        d.rtvFormat = kHalfDepthFormat;
        d.extraRtvCount = 1;
        d.extraRtvFormats[0] = kHalfDepthFormat;
        break;
    case kApply:
    case kNonSmartApply:
    case kNonSmartHalfApply:
        d.rtvFormat = out->format;
        if (out->multiply) {
            d.blend.enable = true;
            d.blend.srcColor = gfx::BlendFactor::Zero;
            d.blend.dstColor = gfx::BlendFactor::SrcColor;
            d.blend.srcAlpha = gfx::BlendFactor::Zero;
            d.blend.dstAlpha = gfx::BlendFactor::One;
        }
        break;
    case kImportanceMap:
    case kImportanceMapA:
        d.rtvFormat = kImportanceFormat;
        break;
    case kImportanceMapB:
        d.rtvFormat = kImportanceFormat;
        d.extraRtvCount = 1;
        d.extraRtvFormats[0] = kLoadFormat;
        break;
    case kLoadCounter:
        d.rtvFormat = kLoadFormat;
        break;
    default:
        d.rtvFormat = kResultFormat;
        break;
    }
    return gfx_->CreateGraphicsPipeline(d);
}

void AssaoService::Draw(gfx::IGFXCommandList* cmd, gfx::PipelineHandle pipeline, i32 width, i32 height) {
    cmd->SetViewport({0, 0, static_cast<f32>(width), static_cast<f32>(height), 0, 1});
    cmd->BindPipeline(pipeline);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, pointClamp_);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 1, linearClamp_);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 2, pointMirror_);
    cmd->Draw(3, 0);
    for (u32 slot = 0; slot < 7; ++slot)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot, gfx::TextureHandle::Invalid);
}

void AssaoService::Constants(const AssaoView& view, const AssaoSizes& sizes, u32 pass) {
    if (auto* c = static_cast<AssaoConstants*>(gfx_->MapBuffer(cb_))) {
        *c = BuildAssaoConstants(view.settings, sizes, view.p0, view.p5, pass, view.depthScale);
        gfx_->UnmapBuffer(cb_);
    }
}

bool AssaoService::Run(gfx::IGFXCommandList* cmd, const AssaoView& view, const AssaoOutput& out) {
    if (!cmd || !gfx_ || out.texture == gfx::TextureHandle::Invalid ||
        view.depth == gfx::TextureHandle::Invalid || view.normals == gfx::TextureHandle::Invalid ||
        view.width <= 0 || view.height <= 0 || vs_ == gfx::ShaderHandle::Invalid ||
        std::any_of(ps_.begin(), ps_.end(), [](gfx::ShaderHandle h) { return h == gfx::ShaderHandle::Invalid; }))
        return false;
    const i32 q = view.settings.quality;
    const AssaoSizes sizes = AssaoSizesFor(view.width, view.height, q);
    Targets* set = Ensure(sizes, q, view.magicNormals);
    if (!set)
        return false;
    Targets& t = *set;
    const auto P = gfx::ShaderStage::Pixel;
    const f32 zero[4][4] = {};
    const f32 white[4][4] = {{1, 1, 1, 1}, {1, 1, 1, 1}, {1, 1, 1, 1}, {1, 1, 1, 1}};

    // What `ASSAO_Draw` clears when it has just made the set: the depths' every
    // mip, ping-pong A white, B black, the passes' slices white, the maps black.
    if (t.clearPending) {
        for (u32 mip = 0; mip < (q > 1 ? kHalfDepthMips : 1u); ++mip) {
            if (cmd->BeginColorSubresourcePass(t.halfDepths.data(), 4, mip, 0, zero))
                cmd->EndRenderPass();
        }
        if (!cmd->BeginColorSubresourcePass(&t.pingPong[0], 1, 0, 0, white))
            return false;
        cmd->EndRenderPass();
        if (!cmd->BeginColorSubresourcePass(&t.pingPong[1], 1, 0, 0, zero))
            return false;
        cmd->EndRenderPass();
        for (u32 slice = 0; slice < 4; ++slice) {
            if (cmd->BeginColorSubresourcePass(&t.finals, 1, 0, slice, white))
                cmd->EndRenderPass();
        }
        for (const gfx::TextureHandle& h : t.importance) {
            if (h == gfx::TextureHandle::Invalid)
                continue;
            if (!cmd->BeginColorSubresourcePass(&h, 1, 0, 0, zero))
                return false;
            cmd->EndRenderPass();
        }
        t.clearPending = false;
    }

    // The magic normals: the prepass normal where it agrees with the depth.
    if (view.magicNormals) {
        if (auto* c = static_cast<SsaoNormalsConstants*>(gfx_->MapBuffer(magicCb_))) {
            *c = BuildSsaoNormalsConstants(view.width, view.height, view.p0, view.p5);
            gfx_->UnmapBuffer(magicCb_);
        }
        if (!cmd->BeginColorSubresourcePass(&t.magicNormals, 1, 0, 0, zero))
            return false;
        cmd->BindConstantBuffer(P, 1, magicCb_);
        cmd->BindShaderResource(P, 0, view.depth);
        cmd->BindShaderResource(P, 1, view.normals);
        Draw(cmd, Pipeline(kSsaoNormals), sizes.width, sizes.height);
        cmd->EndRenderPass();
    }
    const gfx::TextureHandle normals = view.magicNormals ? t.magicNormals : view.normals;

    // The half-res depths, deinterleaved, cleared to 0 every frame.
    Constants(view, sizes, 0);
    const gfx::TextureHandle quarterPair[2] = {t.halfDepths[0], t.halfDepths[3]};
    if (!cmd->BeginColorSubresourcePass(q < 0 ? quarterPair : t.halfDepths.data(), q < 0 ? 2 : 4, 0, 0,
                                        zero))
        return false;
    cmd->BindShaderResource(P, 0, view.depth);
    Draw(cmd, Pipeline(q < 0 ? kPrepareDepthsHalf : kPrepareDepths), sizes.halfDepthWidth,
         sizes.halfDepthHeight);
    cmd->EndRenderPass();
    if (q > 1) {
        for (u32 mip = 1; mip < kHalfDepthMips; ++mip) {
            if (!cmd->BeginColorSubresourcePass(t.halfDepths.data(), 4, mip, 0, nullptr))
                return false;
            for (u32 i = 0; i < 4; ++i)
                cmd->BindShaderResourceMip(P, i, t.halfDepths[i], mip - 1);
            Draw(cmd, Pipeline(view.weightedDepthMips ? kPrepareDepthMipWeighted : kPrepareDepthMip),
                 std::max(1, sizes.halfDepthWidth >> mip), std::max(1, sizes.halfDepthHeight >> mip));
            cmd->EndRenderPass();
        }
    }

    if (q == 3) {
        // The base AO, 5 taps a pass, straight into the passes' slices.
        for (u32 pass = 0; pass < 4; ++pass) {
            Constants(view, sizes, pass);
            if (!cmd->BeginColorSubresourcePass(&t.finals, 1, 0, pass, nullptr))
                return false;
            cmd->BindShaderResource(P, 0, t.halfDepths[pass]);
            cmd->BindShaderResource(P, 1, normals);
            Draw(cmd, Pipeline(kGenerateQ3Base), sizes.halfWidth, sizes.halfHeight);
            cmd->EndRenderPass();
        }
        // Where the base AO varies, smoothed twice; the second pass also
        // writes each counted texel's load.
        if (!cmd->BeginColorSubresourcePass(&t.importance[0], 1, 0, 0, zero))
            return false;
        cmd->BindShaderResource(P, 4, t.finals);
        Draw(cmd, Pipeline(kImportanceMap), sizes.quarterWidth, sizes.quarterHeight);
        cmd->EndRenderPass();
        if (!cmd->BeginColorSubresourcePass(&t.importance[1], 1, 0, 0, zero))
            return false;
        cmd->BindShaderResource(P, 3, t.importance[0]);
        Draw(cmd, Pipeline(kImportanceMapA), sizes.quarterWidth, sizes.quarterHeight);
        cmd->EndRenderPass();
        const gfx::TextureHandle importanceB[2] = {t.importance[0], t.loads};
        if (!cmd->BeginColorSubresourcePass(importanceB, 2, 0, 0, zero))
            return false;
        cmd->BindShaderResource(P, 3, t.importance[1]);
        Draw(cmd, Pipeline(kImportanceMapB), sizes.quarterWidth, sizes.quarterHeight);
        cmd->EndRenderPass();
        // 12.1's atomic sum of those loads, in one texel.
        if (!cmd->BeginColorSubresourcePass(&t.loadCounter, 1, 0, 0, zero))
            return false;
        cmd->BindShaderResource(P, 6, t.loads);
        Draw(cmd, Pipeline(kLoadCounter), 1, 1);
        cmd->EndRenderPass();
    }

    // The passes: quality −1 draws 0 and 3 alone.
    const Program generate = q <= 0 ? kGenerateQ0 : (q == 3 ? kGenerateQ3 : kGenerateQ1);
    for (u32 pass = 0; pass < 4; ++pass) {
        if (q < 0 && (pass == 1 || pass == 2))
            continue;
        Constants(view, sizes, pass);
        if (!cmd->BeginColorSubresourcePass(&t.pingPong[0], 1, 0, 0, white))
            return false;
        cmd->BindShaderResource(P, 0, t.halfDepths[pass]);
        cmd->BindShaderResource(P, 1, normals);
        if (q == 3) {
            cmd->BindShaderResource(P, 5, t.loadCounter);
            cmd->BindShaderResource(P, 3, t.importance[0]);
            cmd->BindShaderResource(P, 4, t.finals);
        }
        Draw(cmd, Pipeline(generate), sizes.halfWidth, sizes.halfHeight);
        cmd->EndRenderPass();
        if (q <= 0) {
            if (!cmd->BeginColorSubresourcePass(&t.finals, 1, 0, pass, nullptr))
                return false;
            cmd->BindShaderResource(P, 2, t.pingPong[0]);
            Draw(cmd, Pipeline(kNonSmartBlur), sizes.halfWidth, sizes.halfHeight);
            cmd->EndRenderPass();
            continue;
        }
        // The smart blurs: from one target to the other, the last into the
        // pass's slice.
        const i32 blurs = std::max(view.settings.blurPassCount, 1);
        for (i32 blur = 0; blur < blurs; ++blur) {
            const bool last = blur == blurs - 1;
            const gfx::TextureHandle from = t.pingPong[blur % 2];
            const gfx::TextureHandle to = last ? t.finals : t.pingPong[(blur + 1) % 2];
            if (!cmd->BeginColorSubresourcePass(&to, 1, 0, last ? pass : 0, last ? nullptr : zero))
                return false;
            cmd->BindShaderResource(P, 2, from);
            Draw(cmd, Pipeline(kSmartBlur), sizes.halfWidth, sizes.halfHeight);
            cmd->EndRenderPass();
        }
    }

    // The four passes back to full size, into the AO 12.1 clears to white or
    // the scene Warcraft III multiplies.
    if (!cmd->BeginColorSubresourcePass(&out.texture, 1, 0, 0, out.multiply ? nullptr : white))
        return false;
    cmd->BindShaderResource(P, 4, t.finals);
    Draw(cmd, ApplyTo(q < 0 ? kNonSmartHalfApply : (q == 0 ? kNonSmartApply : kApply), out), sizes.width,
         sizes.height);
    cmd->EndRenderPass();
    return true;
}

} // namespace whiteout::flakes::renderer::assao

#include "renderer/profiles/wow/wow_assao.h"

#include "compiled_shaders.h"
#include "renderer/profiles/wow/wow_shadow.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::wow {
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

f32 Clamp(f32 v, f32 lo, f32 hi) {
    return std::min(std::max(v, lo), hi);
}

} // namespace

WowAssaoSettings WowAssaoSettingsFor(u32 ssao, const WowZoneLight& light) {
    WowAssaoSettings s;
    s.quality = WowAssaoQuality(ssao);
    if (light.hasSsao) {
        s.radius = light.ssaoRadius;
        s.shadowMultiplier = light.ssaoShadowMult;
        s.shadowPower = light.ssaoShadowPower;
        s.shadowClamp = light.ssaoShadowClamp;
    }
    return s;
}

WowAssaoSizes WowAssaoSizesFor(i32 width, i32 height, i32 quality) {
    WowAssaoSizes s;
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

WowAssaoConstants WowBuildAssaoConstants(const WowAssaoSettings& s, const WowAssaoSizes& sizes, f32 p0,
                                         f32 p5, u32 pass, f32 yardsPerUnit) {
    WowAssaoConstants c;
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
    const f32 fadeRange = (s.fadeOutTo - s.fadeOutFrom) + kEpsilon;
    c.effectFadeOutMul = -1.0f / fadeRange;
    c.effectFadeOutAdd = s.fadeOutFrom / fadeRange + 1.0f;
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
    c.yardsPerUnit = yardsPerUnit;
    return c;
}

WowSsaoNormalsConstants WowBuildSsaoNormalsConstants(i32 width, i32 height, f32 p0, f32 p5) {
    WowSsaoNormalsConstants c;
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

void WowAssaoService::Init(gfx::IGFXDevice& gfx, gfx::GfxApi api) {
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
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_ASSAO_BLOB(WowAssaoVS));
    const auto ps = [&](Program p, gfx::ShaderHandle h) { ps_[p] = h; };
    ps(kSsaoNormals, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowSsaoNormalsPS)));
    ps(kPrepareDepths, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoPrepareDepthsPS)));
    ps(kPrepareDepthsHalf, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoPrepareDepthsHalfPS)));
    ps(kPrepareDepthMip, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoPrepareDepthMipPS)));
    ps(kGenerateQ0, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoGenerateQ0PS)));
    ps(kGenerateQ1, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoGenerateQ1PS)));
    ps(kGenerateQ3Base, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoGenerateQ3BasePS)));
    ps(kGenerateQ3, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoGenerateQ3PS)));
    ps(kSmartBlur, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoSmartBlurPS)));
    ps(kNonSmartBlur, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoNonSmartBlurPS)));
    ps(kApply, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoApplyPS)));
    ps(kNonSmartApply, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoNonSmartApplyPS)));
    ps(kNonSmartHalfApply, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoNonSmartHalfApplyPS)));
    ps(kImportanceMap, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoImportanceMapPS)));
    ps(kImportanceMapA, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoImportanceMapAPS)));
    ps(kImportanceMapB, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoImportanceMapBPS)));
    ps(kLoadCounter, mk(gfx::ShaderStage::Pixel, WDX_ASSAO_BLOB(WowAssaoLoadCounterPS)));
#undef WDX_ASSAO_BLOB

    cb_ = gfx_->CreateBuffer({
        .size = sizeof(WowAssaoConstants),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        // Mapped once per pass, and up to nine passes a frame.
        .ringSlotsHint = 32,
    });
    magicCb_ = gfx_->CreateBuffer({
        .size = sizeof(WowSsaoNormalsConstants),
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
        std::fprintf(stderr, "[wow] ASSAO disabled: no vertex shader\n");
    for (u32 p = 0; p < kProgramCount; ++p) {
        if (ps_[p] == gfx::ShaderHandle::Invalid)
            std::fprintf(stderr, "[wow] ASSAO disabled: no pixel program %u\n", p);
    }
}

void WowAssaoService::Shutdown() {
    if (!gfx_)
        return;
    DestroyTextures();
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

void WowAssaoService::DestroyTextures() {
    auto drop = [&](gfx::TextureHandle& t) {
        if (t != gfx::TextureHandle::Invalid)
            gfx_->Destroy(t);
        t = gfx::TextureHandle::Invalid;
    };
    for (gfx::TextureHandle& t : halfDepths_)
        drop(t);
    for (gfx::TextureHandle& t : pingPong_)
        drop(t);
    for (gfx::TextureHandle& t : importance_)
        drop(t);
    drop(finals_);
    drop(loads_);
    drop(loadCounter_);
    drop(magicNormals_);
    sizes_ = {};
    quality_ = -2;
}

bool WowAssaoService::Ensure(const WowAssaoSizes& sizes, i32 quality) {
    if (sizes_.width == sizes.width && sizes_.height == sizes.height && quality_ == quality)
        return true;
    DestroyTextures();
    const gfx::TextureUsage rt = gfx::TextureUsage::RenderTarget | gfx::TextureUsage::ShaderResource;
    auto make = [&](i32 w, i32 h, gfx::Format f, i32 mips = 1, i32 layers = 1) {
        gfx::TextureDesc d{};
        d.width = w;
        d.height = h;
        d.mipLevels = mips;
        d.arraySize = layers;
        d.format = f;
        d.usage = rt;
        return gfx_->CreateTexture(d);
    };
    const i32 mips = quality > 1 ? static_cast<i32>(kHalfDepthMips) : 1;
    for (gfx::TextureHandle& t : halfDepths_)
        t = make(sizes.halfDepthWidth, sizes.halfDepthHeight, kHalfDepthFormat, mips);
    for (gfx::TextureHandle& t : pingPong_)
        t = make(sizes.halfWidth, sizes.halfHeight, kResultFormat);
    finals_ = make(sizes.halfWidth, sizes.halfHeight, kResultFormat, 1, 4);
    if (quality == 3) {
        for (gfx::TextureHandle& t : importance_)
            t = make(sizes.quarterWidth, sizes.quarterHeight, kImportanceFormat);
        loads_ = make(sizes.quarterWidth, sizes.quarterHeight, kLoadFormat);
        loadCounter_ = make(1, 1, kLoadFormat);
    }
    magicNormals_ = make(sizes.width, sizes.height, kMagicNormalFormat);
    bool ok = finals_ != gfx::TextureHandle::Invalid && magicNormals_ != gfx::TextureHandle::Invalid;
    for (gfx::TextureHandle t : halfDepths_)
        ok = ok && t != gfx::TextureHandle::Invalid;
    for (gfx::TextureHandle t : pingPong_)
        ok = ok && t != gfx::TextureHandle::Invalid;
    if (quality == 3) {
        for (gfx::TextureHandle t : importance_)
            ok = ok && t != gfx::TextureHandle::Invalid;
        ok = ok && loads_ != gfx::TextureHandle::Invalid && loadCounter_ != gfx::TextureHandle::Invalid;
    }
    if (!ok) {
        DestroyTextures();
        return false;
    }
    sizes_ = sizes;
    quality_ = quality;
    clearPending_ = true;
    return true;
}

gfx::PipelineHandle WowAssaoService::Pipeline(Program p) {
    if (pso_[p] != gfx::PipelineHandle::Invalid)
        return pso_[p];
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
        d.rtvFormat = kFormat;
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
    pso_[p] = gfx_->CreateGraphicsPipeline(d);
    return pso_[p];
}

void WowAssaoService::Draw(gfx::IGFXCommandList* cmd, Program p, i32 width, i32 height) {
    cmd->SetViewport({0, 0, static_cast<f32>(width), static_cast<f32>(height), 0, 1});
    cmd->BindPipeline(Pipeline(p));
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, pointClamp_);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 1, linearClamp_);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 2, pointMirror_);
    cmd->Draw(3, 0);
    for (u32 slot = 0; slot < 7; ++slot)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot, gfx::TextureHandle::Invalid);
}

void WowAssaoService::Constants(const WowAssaoView& view, const WowAssaoSizes& sizes, u32 pass) {
    if (auto* c = static_cast<WowAssaoConstants*>(gfx_->MapBuffer(cb_))) {
        *c = WowBuildAssaoConstants(view.settings, sizes, view.p0, view.p5, pass,
                                    1.0f / view.unitsPerYard);
        gfx_->UnmapBuffer(cb_);
    }
}

bool WowAssaoService::Run(gfx::IGFXCommandList* cmd, const WowAssaoView& view, gfx::TextureHandle ao) {
    if (!cmd || !gfx_ || ao == gfx::TextureHandle::Invalid ||
        view.depthCopy == gfx::TextureHandle::Invalid || view.normals == gfx::TextureHandle::Invalid ||
        view.width <= 0 || view.height <= 0 || vs_ == gfx::ShaderHandle::Invalid ||
        std::any_of(ps_.begin(), ps_.end(), [](gfx::ShaderHandle h) { return h == gfx::ShaderHandle::Invalid; }))
        return false;
    const i32 q = view.settings.quality;
    const WowAssaoSizes sizes = WowAssaoSizesFor(view.width, view.height, q);
    if (!Ensure(sizes, q))
        return false;
    const auto P = gfx::ShaderStage::Pixel;
    const f32 zero[4][4] = {};
    const f32 white[4][4] = {{1, 1, 1, 1}, {1, 1, 1, 1}, {1, 1, 1, 1}, {1, 1, 1, 1}};

    // What `ASSAO_Draw` clears when it has just made the set: the depths' every
    // mip, ping-pong A white, B black, the passes' slices white, the maps black.
    if (clearPending_) {
        for (u32 mip = 0; mip < (q > 1 ? kHalfDepthMips : 1u); ++mip) {
            if (cmd->BeginColorSubresourcePass(halfDepths_.data(), 4, mip, 0, zero))
                cmd->EndRenderPass();
        }
        if (!cmd->BeginColorSubresourcePass(&pingPong_[0], 1, 0, 0, white))
            return false;
        cmd->EndRenderPass();
        if (!cmd->BeginColorSubresourcePass(&pingPong_[1], 1, 0, 0, zero))
            return false;
        cmd->EndRenderPass();
        for (u32 slice = 0; slice < 4; ++slice) {
            if (cmd->BeginColorSubresourcePass(&finals_, 1, 0, slice, white))
                cmd->EndRenderPass();
        }
        for (gfx::TextureHandle t : importance_) {
            if (t == gfx::TextureHandle::Invalid)
                continue;
            if (!cmd->BeginColorSubresourcePass(&t, 1, 0, 0, zero))
                return false;
            cmd->EndRenderPass();
        }
        clearPending_ = false;
    }

    // The magic normals: the prepass normal where it agrees with the depth.
    if (auto* c = static_cast<WowSsaoNormalsConstants*>(gfx_->MapBuffer(magicCb_))) {
        *c = WowBuildSsaoNormalsConstants(view.width, view.height, view.p0, view.p5);
        gfx_->UnmapBuffer(magicCb_);
    }
    if (!cmd->BeginColorSubresourcePass(&magicNormals_, 1, 0, 0, zero))
        return false;
    cmd->BindConstantBuffer(P, 1, magicCb_);
    cmd->BindShaderResource(P, 0, view.depthCopy);
    cmd->BindShaderResource(P, 1, view.normals);
    Draw(cmd, kSsaoNormals, sizes.width, sizes.height);
    cmd->EndRenderPass();

    // The half-res depths, deinterleaved, cleared to 0 every frame.
    Constants(view, sizes, 0);
    const gfx::TextureHandle quarterPair[2] = {halfDepths_[0], halfDepths_[3]};
    if (!cmd->BeginColorSubresourcePass(q < 0 ? quarterPair : halfDepths_.data(), q < 0 ? 2 : 4, 0, 0,
                                        zero))
        return false;
    cmd->BindShaderResource(P, 0, view.depthCopy);
    Draw(cmd, q < 0 ? kPrepareDepthsHalf : kPrepareDepths, sizes.halfDepthWidth, sizes.halfDepthHeight);
    cmd->EndRenderPass();
    if (q > 1) {
        for (u32 mip = 1; mip < kHalfDepthMips; ++mip) {
            if (!cmd->BeginColorSubresourcePass(halfDepths_.data(), 4, mip, 0, nullptr))
                return false;
            for (u32 i = 0; i < 4; ++i)
                cmd->BindShaderResourceMip(P, i, halfDepths_[i], mip - 1);
            Draw(cmd, kPrepareDepthMip, std::max(1, sizes.halfDepthWidth >> mip),
                 std::max(1, sizes.halfDepthHeight >> mip));
            cmd->EndRenderPass();
        }
    }

    if (q == 3) {
        // The base AO, 5 taps a pass, straight into the passes' slices.
        for (u32 pass = 0; pass < 4; ++pass) {
            Constants(view, sizes, pass);
            if (!cmd->BeginColorSubresourcePass(&finals_, 1, 0, pass, nullptr))
                return false;
            cmd->BindShaderResource(P, 0, halfDepths_[pass]);
            cmd->BindShaderResource(P, 1, magicNormals_);
            Draw(cmd, kGenerateQ3Base, sizes.halfWidth, sizes.halfHeight);
            cmd->EndRenderPass();
        }
        // Where the base AO varies, smoothed twice; the second pass also
        // writes each counted texel's load.
        if (!cmd->BeginColorSubresourcePass(&importance_[0], 1, 0, 0, zero))
            return false;
        cmd->BindShaderResource(P, 4, finals_);
        Draw(cmd, kImportanceMap, sizes.quarterWidth, sizes.quarterHeight);
        cmd->EndRenderPass();
        if (!cmd->BeginColorSubresourcePass(&importance_[1], 1, 0, 0, zero))
            return false;
        cmd->BindShaderResource(P, 3, importance_[0]);
        Draw(cmd, kImportanceMapA, sizes.quarterWidth, sizes.quarterHeight);
        cmd->EndRenderPass();
        const gfx::TextureHandle importanceB[2] = {importance_[0], loads_};
        if (!cmd->BeginColorSubresourcePass(importanceB, 2, 0, 0, zero))
            return false;
        cmd->BindShaderResource(P, 3, importance_[1]);
        Draw(cmd, kImportanceMapB, sizes.quarterWidth, sizes.quarterHeight);
        cmd->EndRenderPass();
        // 12.1's atomic sum of those loads, in one texel.
        if (!cmd->BeginColorSubresourcePass(&loadCounter_, 1, 0, 0, zero))
            return false;
        cmd->BindShaderResource(P, 6, loads_);
        Draw(cmd, kLoadCounter, 1, 1);
        cmd->EndRenderPass();
    }

    // The passes: quality −1 draws 0 and 3 alone.
    const Program generate = q <= 0 ? kGenerateQ0 : (q == 3 ? kGenerateQ3 : kGenerateQ1);
    for (u32 pass = 0; pass < 4; ++pass) {
        if (q < 0 && (pass == 1 || pass == 2))
            continue;
        Constants(view, sizes, pass);
        if (!cmd->BeginColorSubresourcePass(&pingPong_[0], 1, 0, 0, white))
            return false;
        cmd->BindShaderResource(P, 0, halfDepths_[pass]);
        cmd->BindShaderResource(P, 1, magicNormals_);
        if (q == 3) {
            cmd->BindShaderResource(P, 5, loadCounter_);
            cmd->BindShaderResource(P, 3, importance_[0]);
            cmd->BindShaderResource(P, 4, finals_);
        }
        Draw(cmd, generate, sizes.halfWidth, sizes.halfHeight);
        cmd->EndRenderPass();
        if (q <= 0) {
            if (!cmd->BeginColorSubresourcePass(&finals_, 1, 0, pass, nullptr))
                return false;
            cmd->BindShaderResource(P, 2, pingPong_[0]);
            Draw(cmd, kNonSmartBlur, sizes.halfWidth, sizes.halfHeight);
            cmd->EndRenderPass();
            continue;
        }
        // Two smart blurs: A into B, then B into the pass's slice.
        if (!cmd->BeginColorSubresourcePass(&pingPong_[1], 1, 0, 0, zero))
            return false;
        cmd->BindShaderResource(P, 2, pingPong_[0]);
        Draw(cmd, kSmartBlur, sizes.halfWidth, sizes.halfHeight);
        cmd->EndRenderPass();
        if (!cmd->BeginColorSubresourcePass(&finals_, 1, 0, pass, nullptr))
            return false;
        cmd->BindShaderResource(P, 2, pingPong_[1]);
        Draw(cmd, kSmartBlur, sizes.halfWidth, sizes.halfHeight);
        cmd->EndRenderPass();
    }

    // The four passes back to full size, into the AO 12.1 clears to white.
    if (!cmd->BeginColorSubresourcePass(&ao, 1, 0, 0, white))
        return false;
    cmd->BindShaderResource(P, 4, finals_);
    Draw(cmd, q < 0 ? kNonSmartHalfApply : (q == 0 ? kNonSmartApply : kApply), sizes.width, sizes.height);
    cmd->EndRenderPass();
    return true;
}

} // namespace whiteout::flakes::renderer::profiles::wow

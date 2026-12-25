#include "renderer/profiles/diablo4/d4_game_lights.h"

#include "gfx/gfx_native.h"
#include "renderer/effects/d4_effect_light.h"
#include "renderer/profiles/diablo4/d4_game_constants.h"
#include "renderer/profiles/diablo4/d4_game_gbuffer.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/profiles/diablo4/d4_retail_programs.h"
#include "renderer/profiles/diablo4/d4_sky_cube.h"

#include "compiled_shaders.h"

#include <whiteout/common_types.h>
#include <whiteout/vector_types.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {

constexpr u32 kRegStatic = 0, kRegCommon = 1, kRegOther = 4, kRegLights = 7;
// The module's (types/cbuffers.slang, D4_TARGET_FLAKES): the view's, the
// draw's (b1 and b4 in it), the lights'.
constexpr u32 kModuleStatic = 0, kModuleDraw = 1, kModuleLights = 2;
// The most texture registers a frame program reads (the sun's t0-t9).
constexpr u32 kModuleTextures = 10;
// One map a light draw; a frame draws a few dozen.
constexpr u32 kCbRingSlots = 256;

// The engine texture slots the light programs read (§10.2 §0, §5).
constexpr i32 kSlotRt0 = 1, kSlotRt1 = 6, kSlotRt2 = 4, kSlotRt3 = 5, kSlotDepth = 39, kSlotProbe = 9,
              kSlotSplitSum = 19, kSlotCascade = 22;

// The stencil bits (§10.2 §4): a light's, the probes', a hero's, a monster's.
constexpr u8 kBitLight = 0x01, kBitProbe = 0x02, kBitHero = 0x20, kBitMonster = 0x80;

constexpr i32 kSplitSumSize = 256;
constexpr u32 kHammersley = 1024;
constexpr gfx::Format kSkyFormat = gfx::Format::R16G16B16A16_FLOAT;
constexpr i32 kSkySampler = 4; // the engine's trilinear clamp

// The game's sampler compares the receiver to the map LESS_EQUAL [inferred];
// route A's casters keep a slope bias, and its receivers a normal offset this
// program has no room for, so the depth gives way by three texels' depth
// along a ray square to the map [inferred].
constexpr f32 kCascadeBiasTexels = 3.0f;

Vector3f TimesRotation(const Vector3f& v, const Matrix44f& m) {
    return {v.x * m.data[0][0] + v.y * m.data[1][0] + v.z * m.data[2][0],
            v.x * m.data[0][1] + v.y * m.data[1][1] + v.z * m.data[2][1],
            v.x * m.data[0][2] + v.y * m.data[1][2] + v.z * m.data[2][2]};
}

Vector3f Normalized(const Vector3f& v) {
    const f32 l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return l > 1e-12f ? Vector3f{v.x / l, v.y / l, v.z / l} : Vector3f{0.0f, 0.0f, 1.0f};
}

Vector4f Xyzw(const Vector3f& v, f32 w) {
    return {v.x, v.y, v.z, w};
}

f32 AsFloat(u32 bits) {
    f32 f;
    std::memcpy(&f, &bits, 4);
    return f;
}

u32 Half(f32 v) {
    return f16::from_float(v).raw;
}

// Rows first..first + 3 = mᵀ: row k is m's column k.
template <size_t N>
void PutTransposed(std::array<Vector4f, N>& cb, u32 first, const Matrix44f& m) {
    for (u32 k = 0; k < 4; ++k)
        cb[first + k] = {m.data[0][k], m.data[1][k], m.data[2][k], m.data[3][k]};
}

} // namespace

D4LightKind D4PackLight(D4CbLights& cb, const effects::D4WorldLight& l, const Matrix44f& view, u32 index) {
    const effects::D4LightParams& p = l.params;
    if (p.radius <= 0.0f || (p.color.x <= 0.0f && p.color.y <= 0.0f && p.color.z <= 0.0f))
        return D4LightKind::None;
    const f32 metres = 1.0f / std::max(l.unitsPerMetre, 1e-6f);
    const Vector3f at = whiteout::transform_point(l.position, view);
    const Vector4f place{at.x * metres, at.y * metres, at.z * metres, 1.0f / p.radius};
    const Vector3f axis = Normalized(TimesRotation(l.axis, view));
    const Vector4f color = Xyzw(p.color, 1.0f);
    switch (p.type) {
    case 2: { // spot
        const u32 r = 383 + 7 * index;
        cb[r] = {place.x, place.y, place.z, 0.0f};
        cb[r + 1] = Xyzw(axis, p.falloffBias);
        cb[r + 2] = {1.0f / p.radius, AsFloat(0xFFFFFFFFu), p.cosOuter, p.cosInner};
        cb[r + 3] = {p.sourceRadius, p.softRadius, 0.0f, 0.0f};
        cb[r + 4] = {0.0f, 0.0f, 0.0f, AsFloat(Half(p.exponent))};
        cb[r + 5] = color;
        return D4LightKind::Spot;
    }
    case 3: // capsule: the one the frame has
        cb[698] = place;
        cb[699] = Xyzw(axis, p.halfWidth);
        cb[700] = color;
        cb[701] = {p.falloffBias, 0.0f, 0.0f, 0.0f};
        return D4LightKind::Capsule;
    default: { // point
        const u32 r = 199 + 4 * index;
        cb[r] = place;
        cb[r + 1] = color;
        cb[r + 2] = {p.falloffBias, 0.0f, p.sourceRadius, p.softRadius};
        // The exponent in the high half, the model-4 specular factor in the low.
        cb[r + 3] = {0.0f, 0.0f, AsFloat(Half(p.exponent) << 16 | Half(1.0f)), 0.0f};
        return D4LightKind::Point;
    }
    }
}

D4GameLights::D4GameLights(std::function<gfx::IGFXDevice*()> device) : device_(std::move(device)) {}

D4GameLights::~D4GameLights() = default;

bool D4GameLights::Init(bool module) {
    if (initTried_)
        return cbLights_ != gfx::BufferHandle::Invalid;
    auto* dev = device_();
    if (!dev || (!module && !dev->NativeDxil()))
        return false;
    initTried_ = true;
    const auto ring = [&](usize size) {
        return dev->CreateBuffer({.size = static_cast<u32>(size),
                                  .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
                                  .ringSlotsHint = kCbRingSlots});
    };
    cbStatic_ = ring(sizeof(D4CbStatic));
    cbCommon_ = ring(sizeof(D4CbCommon));
    cbOther_ = ring(sizeof(D4CbOther));
    cbLights_ = ring(sizeof(D4CbLights));
    cbDraw_ = ring(sizeof(D4ModuleDrawCb));
    compositeCb_ =
        dev->CreateBuffer({.size = 3 * sizeof(Vector4f), .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable});
    skyCb_ = ring(2 * sizeof(Vector4f));
    using namespace whiteout::flakes::Shaders;
    vsScreen_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Vertex, WDX_D4_FLAKES_BLOBS(D4GameScreenVS));
    psMark_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameMarkPS));
    psDepthCopy_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameDepthCopyPS));
    psAmbient_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameAmbientPS));
    psComposite_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameCompositePS));
    psCompositeMrt_ =
        D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameCompositeMrtPS));
    psCompositeGround_ =
        D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameCompositeGroundPS));
    psSkyTurn_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameSkyTurnPS));

    gfx::TextureDesc td{};
    td.width = td.height = 1;
    td.format = gfx::Format::R32G32B32A32_FLOAT;
    const f32 one[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    white_ = dev->CreateTexture(td, one);
    td.format = gfx::Format::D32_FLOAT;
    td.usage = gfx::TextureUsage::DepthStencil | gfx::TextureUsage::ShaderResource;
    noCascade_ = dev->CreateTexture(td, nullptr);
    if (auto* cmd = dev->GetImmediateContext(); cmd->BeginDepthSlicePass(noCascade_, 0, 1.0f, 0))
        cmd->EndRenderPass();
    td.usage = gfx::TextureUsage::ShaderResource;
    // `Hammersley1024`, texel i: (the radical inverse, (i + 0.5) / 1024).
    std::vector<f32> seq(2 * kHammersley);
    for (u32 i = 0; i < kHammersley; ++i) {
        u32 r = 0;
        for (u32 b = 0; b < 10; ++b)
            r |= ((i >> b) & 1u) << (9 - b);
        seq[2 * i] = static_cast<f32>(r) / static_cast<f32>(kHammersley);
        seq[2 * i + 1] = (static_cast<f32>(i) + 0.5f) / static_cast<f32>(kHammersley);
    }
    td.width = static_cast<i32>(kHammersley);
    td.format = gfx::Format::R32G32_FLOAT;
    hammersley_ = dev->CreateTexture(td, seq.data());
    return true;
}

void D4GameLights::DestroyTargets() {
    auto* dev = device_();
    for (gfx::TextureHandle* t : {&light_, &ambient_, &depthCopy_}) {
        if (dev)
            dev->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    width_ = height_ = 0;
}

void D4GameLights::MakeTargets(i32 width, i32 height) {
    if (width == width_ && height == height_ && light_ != gfx::TextureHandle::Invalid)
        return;
    DestroyTargets();
    auto* dev = device_();
    light_ = dev->CreateColorTarget(width, height, kLightFormat);
    ambient_ = dev->CreateColorTarget(width, height, kLightFormat);
    depthCopy_ = dev->CreateColorTarget(width, height, gfx::Format::R32_FLOAT);
    width_ = width;
    height_ = height;
}

void D4GameLights::ReleaseGpu() {
    auto* dev = device_();
    if (!dev || !initTried_)
        return;
    DestroyTargets();
    for (auto& [which, pso] : pipelines_)
        dev->Destroy(pso);
    pipelines_.clear();
    for (auto& [which, shaders] : programShaders_) {
        dev->Destroy(shaders.first);
        dev->Destroy(shaders.second);
    }
    programShaders_.clear();
    for (auto& [key, pso] : flakesPipelines_)
        dev->Destroy(pso);
    flakesPipelines_.clear();
    for (auto& [id, s] : samplers_)
        dev->Destroy(s);
    samplers_.clear();
    for (gfx::TextureHandle* t : {&splitSum_, &hammersley_, &sky_, &environment_, &white_, &noCascade_}) {
        dev->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    for (gfx::BufferHandle* b : {&cbStatic_, &cbCommon_, &cbOther_, &cbLights_, &cbDraw_, &compositeCb_, &skyCb_}) {
        dev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    for (gfx::ShaderHandle* s : {&vsScreen_, &psMark_, &psDepthCopy_, &psAmbient_, &psComposite_, &psCompositeMrt_,
                                 &psCompositeGround_, &psSkyTurn_}) {
        dev->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    skyOf_ = nullptr;
    environmentScale_ = {-1.0f, -1.0f, -1.0f};
    builtFor_ = nullptr;
    module_ = nullptr;
    builtModule_ = false;
    drawn_ = false;
    initTried_ = false;
}

gfx::SamplerHandle D4GameLights::SamplerFor(i32 engineId) {
    if (const auto it = samplers_.find(engineId); it != samplers_.end())
        return it->second;
    return samplers_[engineId] = device_()->CreateSampler(D4SamplerDesc(engineId));
}

gfx::PipelineHandle D4GameLights::PipelineFor(Program which, const D4GameScreenProgram& p) {
    if (const auto it = pipelines_.find(which); it != pipelines_.end())
        return it->second;
    auto* dev = device_();
    gfx::GraphicsPipelineDesc desc{};
    if (module_) {
        D4RetailPrograms::Pair pair;
        if (const D4RetailMiss miss = module_->Find(D4ProgramId(p.vs), D4ProgramId(p.ps), pair);
            miss != D4RetailMiss::None) {
            std::fprintf(stderr, "[d4] module: light program %d: %s\n", static_cast<int>(which),
                         D4RetailMissName(miss));
            return pipelines_[which] = gfx::PipelineHandle::Invalid;
        }
        desc.vs = pair.vsShader;
        desc.ps = pair.psShader;
    } else {
        auto& shaders = programShaders_[which];
        shaders.first = dev->CreateShader(gfx::ShaderStage::Vertex, p.vs.data(), p.vs.size());
        shaders.second = dev->CreateShader(gfx::ShaderStage::Pixel, p.ps.data(), p.ps.size());
        desc.vs = shaders.first;
        desc.ps = shaders.second;
    }
    // Every pass: cull none, depth off (§10.2 §4).
    desc.rasterizer.cull = gfx::CullMode::None;
    desc.depthStencil.depthTest = false;
    desc.depthStencil.depthWrite = false;
    desc.rtvFormat = kLightFormat;
    desc.dsvFormat = D4GameGBuffer::kDepthFormat;
    // Each tests its bits and keeps them: the marks stand for every light's
    // volume at once.
    desc.depthStencil.stencilTest = which != Program::SplitSum;
    desc.depthStencil.stencilCompare = gfx::CompareOp::Equal;
    desc.depthStencil.stencilWriteMask = 0;
    switch (which) {
    case Program::SplitSum:
        desc.dsvFormat = gfx::Format::Unknown;
        break;
    case Program::IblEnv:
    case Program::IblEnvSh:
        // rgb = src dstA + dst (1 - dstA), a = dstA (1 - srcA): the alpha the
        // clear leaves is the weight for the global probe.
        desc.depthStencil.stencilReadMask = kBitProbe;
        desc.blend = {.enable = true,
                      .srcColor = gfx::BlendFactor::DstAlpha,
                      .dstColor = gfx::BlendFactor::InvDstAlpha,
                      .srcAlpha = gfx::BlendFactor::Zero,
                      .dstAlpha = gfx::BlendFactor::InvSrcAlpha};
        break;
    default:
        desc.depthStencil.stencilReadMask = which == Program::Character   ? kBitLight | kBitHero
                                             : which == Program::Monster ? kBitLight | kBitMonster
                                                                         : kBitLight;
        desc.blend = {.enable = true, .srcColor = gfx::BlendFactor::One, .dstColor = gfx::BlendFactor::One,
                      .srcAlpha = gfx::BlendFactor::One, .dstAlpha = gfx::BlendFactor::One, .alphaWrite = false};
        break;
    }
    const gfx::PipelineHandle pso =
        module_ ? dev->CreateGraphicsPipeline(desc) : dev->NativeDxil()->CreateNativeGraphicsPipeline(desc);
    if (pso == gfx::PipelineHandle::Invalid)
        std::fprintf(stderr, "[d4] %s: no pipeline for light program %d\n", module_ ? "module" : "route B",
                     static_cast<int>(which));
    return pipelines_[which] = pso;
}

// variant: 0 the depth copy and the sky's turn, 1 the stencil mark, 2 the ambient's add, 3 the
// composite, 4 the composite with route A's MRT, 5 and 6 the ground's under
// each (CompositePipeline).
gfx::PipelineHandle D4GameLights::FlakesPipeline(gfx::ShaderHandle ps, gfx::Format color, u32 variant) {
    const auto key = std::make_tuple(ps, color, variant);
    if (const auto it = flakesPipelines_.find(key); it != flakesPipelines_.end())
        return it->second;
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vsScreen_;
    desc.ps = ps;
    desc.rasterizer.cull = gfx::CullMode::None;
    desc.depthStencil.depthTest = false;
    desc.depthStencil.depthWrite = false;
    desc.rtvFormat = color;
    desc.dsvFormat = gfx::Format::Unknown;
    switch (variant) {
    case 1:
        desc.blend.colorWrite = desc.blend.alphaWrite = false;
        desc.dsvFormat = D4GameGBuffer::kDepthFormat;
        desc.depthStencil.depthTest = true;
        desc.depthStencil.depthCompare = gfx::CompareOp::Greater;
        desc.depthStencil.stencilTest = true;
        desc.depthStencil.stencilWriteMask = kBitLight | kBitProbe;
        desc.depthStencil.stencilCompare = gfx::CompareOp::Always;
        desc.depthStencil.stencilPass = gfx::StencilOp::Replace;
        break;
    case 2:
        desc.dsvFormat = D4GameGBuffer::kDepthFormat;
        desc.blend = {.enable = true, .srcColor = gfx::BlendFactor::One, .dstColor = gfx::BlendFactor::One,
                      .srcAlpha = gfx::BlendFactor::One, .dstAlpha = gfx::BlendFactor::One};
        break;
    default:
        break;
    }
    const gfx::PipelineHandle pso = device_()->CreateGraphicsPipeline(desc);
    return flakesPipelines_[key] = pso;
}

bool D4GameLights::MakeSplitSum(const D4GameScreenProgram& p) {
    if (splitSum_ != gfx::TextureHandle::Invalid)
        return true;
    auto* dev = device_();
    const gfx::PipelineHandle pso = PipelineFor(Program::SplitSum, p);
    if (pso == gfx::PipelineHandle::Invalid)
        return false;
    // The game's is R16G16_FLOAT; the same halves in two more channels.
    splitSum_ = dev->CreateColorTarget(kSplitSumSize, kSplitSumSize, gfx::Format::R16G16B16A16_FLOAT);
    auto* cmd = dev->GetImmediateContext();
    const f32 clear[4] = {0, 0, 0, 0};
    cmd->BeginRenderPass(splitSum_, gfx::TextureHandle::Invalid, clear, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(kSplitSumSize), static_cast<f32>(kSplitSumSize), 0, 1});
    cmd->SetScissor({0, 0, kSplitSumSize, kSplitSumSize});
    cmd->BindPipeline(pso);
    if (module_) {
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, hammersley_);
        for (usize k = 0; k < p.samplers.size(); ++k)
            cmd->BindSampler(gfx::ShaderStage::Pixel, static_cast<u32>(k), SamplerFor(p.samplers[k]));
        cmd->Draw(3);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, gfx::TextureHandle::Invalid);
    } else {
        auto* native = cmd->NativeDxil();
        native->Reset();
        native->SetTexture(0, hammersley_);
        for (usize k = 0; k < p.samplers.size() && k < gfx::NativeDxilLimits::kSamplers; ++k)
            native->SetSampler(static_cast<u32>(k), SamplerFor(p.samplers[k]));
        cmd->Draw(3);
        native->Reset();
    }
    cmd->EndRenderPass();
    return true;
}

void D4GameLights::MakeEnvironment(const D4LightRig& rig) {
    auto* dev = device_();
    // A rig with no sky takes the last one's light out of the cube.
    if (!rig.sky && environment_ == gfx::TextureHandle::Invalid)
        return;
    gfx::TextureDesc td{};
    td.width = td.height = D4SkyCube::kSize;
    td.mipLevels = D4SkyCube::kMips;
    td.arraySize = 6;
    td.isCube = true;
    td.format = kSkyFormat;
    if (rig.sky && skyOf_ != rig.sky) {
        dev->Destroy(sky_);
        sky_ = dev->CreateTexture(td, rig.sky->texels.data());
        skyOf_ = rig.sky;
        environmentScale_ = {-1.0f, -1.0f, -1.0f};
    }
    if (environment_ == gfx::TextureHandle::Invalid) {
        td.usage = gfx::TextureUsage::RenderTarget | gfx::TextureUsage::ShaderResource;
        environment_ = dev->CreateTexture(td, nullptr);
    }
    const Vector3f k = rig.sky ? rig.skyScale : Vector3f{0.0f, 0.0f, 0.0f};
    if (rig.skyTurn == environmentTurn_ && k.x == environmentScale_.x && k.y == environmentScale_.y &&
        k.z == environmentScale_.z)
        return;
    environmentTurn_ = rig.skyTurn;
    environmentScale_ = k;
    auto* cmd = dev->GetImmediateContext();
    const gfx::PipelineHandle pso = FlakesPipeline(psSkyTurn_, kSkyFormat, 0);
    for (i32 mip = 0; mip < D4SkyCube::kMips; ++mip)
        for (i32 face = 0; face < 6; ++face) {
            auto* c = static_cast<Vector4f*>(dev->MapBuffer(skyCb_));
            if (!c)
                return;
            c[0] = {std::cos(-rig.skyTurn), std::sin(-rig.skyTurn), static_cast<f32>(face), static_cast<f32>(mip)};
            c[1] = {k.x, k.y, k.z, 0.0f};
            dev->UnmapBuffer(skyCb_);
            if (!cmd->BeginColorSubresourcePass(&environment_, 1, static_cast<u32>(mip), static_cast<u32>(face), nullptr))
                return;
            cmd->BindPipeline(pso);
            cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, skyCb_);
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, sky_);
            cmd->BindSampler(gfx::ShaderStage::Pixel, 0, SamplerFor(kSkySampler));
            cmd->Draw(3);
            cmd->EndRenderPass();
        }
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, gfx::TextureHandle::Invalid);
}

bool D4GameLights::Draw(const D4GameGBuffer& gbuffer, const D4GameLightPrograms& programs, const Frame& frame,
                        D4RetailPrograms* module) {
    drawn_ = false;
    const D4GameGBuffer::Frame& view = gbuffer.CurrentFrame();
    if (view.width <= 0 || view.height <= 0 || gbuffer.DepthStencil() == gfx::TextureHandle::Invalid ||
        !Init(module != nullptr))
        return false;
    auto* dev = device_();
    module_ = module;
    if (builtFor_ != &programs || builtModule_ != (module != nullptr)) {
        // Another install's programs, or the other route's: their pipelines go with them.
        for (auto& [which, pso] : pipelines_)
            dev->Destroy(pso);
        pipelines_.clear();
        for (auto& [which, shaders] : programShaders_) {
            dev->Destroy(shaders.first);
            dev->Destroy(shaders.second);
        }
        programShaders_.clear();
        dev->Destroy(splitSum_);
        splitSum_ = gfx::TextureHandle::Invalid;
        builtFor_ = &programs;
        builtModule_ = module != nullptr;
    }
    MakeTargets(view.width, view.height);
    if (!MakeSplitSum(programs.splitSum))
        return false;
    MakeEnvironment(frame.rig);

    auto* cmd = dev->GetImmediateContext();
    auto* native = module ? nullptr : cmd->NativeDxil();
    const auto resetNative = [&] {
        if (native)
            native->Reset();
    };
    const gfx::Viewport viewport{0, 0, static_cast<f32>(view.width), static_cast<f32>(view.height), 0, 1};
    const gfx::Scissor scissor{0, 0, view.width, view.height};
    const gfx::TextureHandle depth = gbuffer.DepthStencil();
    const Matrix44f viewToWorld = Matrix44f::inverse(view.view);
    const f32 clearLight[4] = {0.0f, 0.0f, 0.0f, 1.0f};

    // The device depth the programs read at t4.
    {
        const gfx::PipelineHandle copy = FlakesPipeline(psDepthCopy_, gfx::Format::R32_FLOAT, 0);
        const f32 far[4] = {1.0f, 0.0f, 0.0f, 0.0f};
        cmd->BeginRenderPass(depthCopy_, gfx::TextureHandle::Invalid, far, 1.0f, 0);
        cmd->SetViewport(viewport);
        cmd->SetScissor(scissor);
        cmd->BindPipeline(copy);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, depth);
        cmd->Draw(3);
        cmd->EndRenderPass();
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, gfx::TextureHandle::Invalid);
    }

    const auto texture = [&](i32 slot) {
        switch (slot) {
        case kSlotRt0: return gbuffer.Target(0);
        case kSlotRt1: return gbuffer.Target(1);
        case kSlotRt2: return gbuffer.Target(2);
        case kSlotRt3: return gbuffer.Target(3);
        case kSlotDepth: return depthCopy_;
        case kSlotProbe: return environment_;
        case kSlotSplitSum: return splitSum_;
        case kSlotCascade: return frame.shadowMap != gfx::TextureHandle::Invalid ? frame.shadowMap : noCascade_;
        default: return white_; // the cloud layers, which cb0[53].z = 0 skips
        }
    };
    // One draw of @p which with its rows, its textures by slot.
    const auto draw = [&](Program which, const D4GameScreenProgram& p, const D4CbStatic& b0, const D4CbCommon& b1,
                          const D4CbOther& b4, const D4CbLights& b7, u8 ref) {
        const gfx::PipelineHandle pso = PipelineFor(which, p);
        if (pso == gfx::PipelineHandle::Invalid)
            return;
        const auto put = [&](gfx::BufferHandle b, const void* rows, usize size) {
            void* dst = dev->MapBuffer(b);
            if (!dst)
                return false;
            std::memcpy(dst, rows, size);
            dev->UnmapBuffer(b);
            return true;
        };
        if (module) {
            D4ModuleDrawCb rows{};
            rows.common = b1;
            rows.other = b4;
            if (!put(cbStatic_, b0.data(), sizeof(b0)) || !put(cbDraw_, &rows, sizeof(rows)) ||
                !put(cbLights_, b7.data(), sizeof(b7)))
                return;
            cmd->BindPipeline(pso);
            cmd->SetStencilRef(ref);
            cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, kModuleStatic, cbStatic_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, kModuleDraw, cbDraw_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, kModuleLights, cbLights_);
            for (usize t = 0; t < p.slots.size() && t < kModuleTextures; ++t)
                cmd->BindShaderResource(gfx::ShaderStage::Pixel, static_cast<u32>(t), texture(p.slots[t]));
            for (usize k = 0; k < p.samplers.size(); ++k)
                cmd->BindSampler(gfx::ShaderStage::Pixel, static_cast<u32>(k), SamplerFor(p.samplers[k]));
            cmd->Draw(3);
            return;
        }
        if (!put(cbStatic_, b0.data(), sizeof(b0)) || !put(cbCommon_, b1.data(), sizeof(b1)) ||
            !put(cbOther_, b4.data(), sizeof(b4)) || !put(cbLights_, b7.data(), sizeof(b7)))
            return;
        cmd->BindPipeline(pso);
        cmd->SetStencilRef(ref);
        native->SetConstants(kRegStatic, cbStatic_);
        native->SetConstants(kRegCommon, cbCommon_);
        native->SetConstants(kRegOther, cbOther_);
        native->SetConstants(kRegLights, cbLights_);
        for (u32 t = 0; t < gfx::NativeDxilLimits::kTextures; ++t)
            native->SetTexture(t, t < p.slots.size() ? texture(p.slots[t]) : gfx::TextureHandle::Invalid);
        for (usize k = 0; k < p.samplers.size() && k < gfx::NativeDxilLimits::kSamplers; ++k)
            native->SetSampler(static_cast<u32>(k), SamplerFor(p.samplers[k]));
        cmd->Draw(3);
    };

    // The rows most draws share: the view's, the SH, view -> world.
    const bool shadowed = frame.shadowMap != gfx::TextureHandle::Invalid && frame.shadowResolution > 0;
    D4CbStatic statics{};
    const D4GameView unprojected{view.view, view.projection, view.view, view.projection};
    FillD4GameLightStatic(statics, unprojected, 1.0f, shadowed, programs.lightSettings);
    D4CbCommon common{};
    FillD4GameAmbientSh(common, frame.rig);
    D4CbOther other{};
    PutTransposed(other, 6, viewToWorld);
    D4CbLights lights{};

    // Opens @p target over the depth-stencil, cleared to (0,0,0,1).
    const auto open = [&](gfx::TextureHandle target) {
        cmd->BeginRenderPass(target, gfx::TextureHandle::Invalid, clearLight, 1.0f, 0);
        cmd->EndRenderPass();
        cmd->BeginRenderPassLoad(target, depth, 1.0f, 0, /*loadDepth=*/true);
        cmd->SetViewport(viewport);
        cmd->SetScissor(scissor);
        resetNative();
    };
    // Closes the open pass, its program's textures unbound.
    const auto close = [&] {
        resetNative();
        if (module)
            for (u32 t = 0; t < kModuleTextures; ++t)
                cmd->BindShaderResource(gfx::ShaderStage::Pixel, t, gfx::TextureHandle::Invalid);
        cmd->EndRenderPass();
    };

    // The ambient, into its own target: `ibl_env` takes the alpha the light
    // buffer's clear leaves (§10.2 §3).
    open(ambient_);
    cmd->BindPipeline(FlakesPipeline(psMark_, kLightFormat, 1));
    cmd->SetStencilRef(kBitLight | kBitProbe);
    cmd->Draw(3);
    draw(Program::IblEnvSh, programs.iblEnvSh, statics, common, other, lights, kBitProbe);
    close();

    open(light_);
    draw(Program::IblEnv, programs.iblEnv, statics, common, other, lights, kBitProbe);
    resetNative();
    if (module)
        for (u32 t = 0; t < kModuleTextures; ++t)
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, t, gfx::TextureHandle::Invalid);
    {
        // `PostFX Ambient Upscale` at full resolution.
        cmd->BindPipeline(FlakesPipeline(psAmbient_, kLightFormat, 2));
        const gfx::TextureHandle in[4] = {ambient_, gbuffer.Target(1), gbuffer.Target(2), gbuffer.Target(3)};
        for (u32 i = 0; i < 4; ++i)
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, i, in[i]);
        cmd->Draw(3);
        for (u32 i = 0; i < 4; ++i)
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, i, gfx::TextureHandle::Invalid);
    }

    // The sun: one cascade, its fade window open (§10.2 §6).
    {
        D4CbCommon b1 = common;
        D4CbOther b4 = other;
        D4CbLights b7{};
        const Vector3f dir = Normalized(TimesRotation(frame.rig.sunDir, view.view));
        b7[0] = Xyzw({-dir.x, -dir.y, -dir.z}, 0.0f);
        b7[2] = Xyzw(frame.rig.sunColor, 1.0f);
        b1[0] = {-1e9f, 1.0f, 0.0f, 0.0f};
        const f32 res = shadowed ? static_cast<f32>(frame.shadowResolution) : 1.0f;
        b1[1] = {res, res, 1.0f / res, 1.0f / res};
        if (shadowed) {
            // View -> the map's uv and depth: its NDC with y down, the depth
            // eased by the bias.
            const f32 depthRange = 4.0f * std::max(frame.shadowHalfExtent, 1e-6f);
            const f32 bias = kCascadeBiasTexels * 2.0f * frame.shadowHalfExtent / res / depthRange;
            Matrix44f toUv{};
            toUv.data[0][0] = 0.5f;
            toUv.data[1][1] = -0.5f;
            toUv.data[2][2] = 1.0f;
            toUv.data[3][0] = 0.5f;
            toUv.data[3][1] = 0.5f;
            toUv.data[3][2] = -bias;
            toUv.data[3][3] = 1.0f;
            PutTransposed(b4, 6, viewToWorld * frame.worldToShadow * toUv);
            // The skin's transmission in world units [inferred: the game's is per cascade].
            b4[1].y = 1.0f / depthRange;
        }
        draw(Program::Sun, programs.sun, statics, b1, b4, b7, kBitLight);
    }

    // The heroes' lights and the monsters': directional, their cylinder
    // unbounded (§10.2 §5.5), each on the pixels its kind marked.
    if (frame.actorLights) {
        const auto direct = [&](const std::array<D4LightRig::Direct, 2>& pair, Program which, u8 bit) {
            for (const D4LightRig::Direct& l : pair) {
                if (l.color.x < 1e-6f && l.color.y < 1e-6f && l.color.z < 1e-6f)
                    continue;
                D4CbLights b7{};
                const Vector3f dir = Normalized(TimesRotation(l.dir, view.view));
                b7[743] = {0.0f, 0.0f, 0.0f, 0.0f};
                b7[744] = Xyzw({-dir.x, -dir.y, -dir.z}, 0.0f);
                b7[745] = Xyzw(l.color, 1.0f);
                b7[746] = {1e9f, 2e9f, 1e9f, 2e9f};
                draw(which, programs.character, statics, common, other, b7, kBitLight | bit);
            }
        };
        direct(frame.rig.hero, Program::Character, kBitHero);
        direct(frame.rig.monster, Program::Monster, kBitMonster);
    }

    // The effects' lights, as their packers write them (§10.2 §5.2-5.4), in
    // the game's metres.
    for (const effects::D4WorldLight& l : frame.locals) {
        D4CbLights b7{};
        const D4LightKind kind = D4PackLight(b7, l, view.view, 0);
        if (kind == D4LightKind::None)
            continue;
        D4CbStatic b0{};
        FillD4GameLightStatic(b0, unprojected, 1.0f / std::max(l.unitsPerMetre, 1e-6f), shadowed,
                              programs.lightSettings);
        if (kind == D4LightKind::Spot)
            draw(Program::Spot, programs.spot, b0, common, other, b7, kBitLight);
        else if (kind == D4LightKind::Capsule)
            draw(Program::Capsule, programs.capsule, b0, common, other, b7, kBitLight);
        else
            draw(Program::Point, programs.point, b0, common, other, b7, kBitLight);
    }
    close();
    drawn_ = true;
    return true;
}

gfx::PipelineHandle D4GameLights::CompositePipeline(const SceneTarget& target, bool ground) {
    const bool mrt = target.extraCount == 2;
    const auto key = std::make_tuple(ground ? psCompositeGround_ : mrt ? psCompositeMrt_ : psComposite_, target.color,
                                     (ground ? 5u : 3u) + (mrt ? 1u : 0u));
    gfx::PipelineHandle& pso = flakesPipelines_[key];
    if (pso == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc desc{};
        desc.vs = vsScreen_;
        desc.ps = std::get<0>(key);
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.depthStencil.depthTest = true;
        desc.depthStencil.depthWrite = !ground;
        desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
        if (ground)
            desc.blend = {.enable = true, .srcColor = gfx::BlendFactor::SrcAlpha,
                          .dstColor = gfx::BlendFactor::InvSrcAlpha, .alphaWrite = false};
        desc.rtvFormat = target.color;
        desc.dsvFormat = target.depth;
        if (mrt) {
            desc.extraRtvFormats[0] = target.extra[0];
            desc.extraRtvFormats[1] = target.extra[1];
            desc.extraRtvCount = 2;
            desc.extraColorWrite = !ground;
        }
        pso = device_()->CreateGraphicsPipeline(desc);
    }
    return pso;
}

bool D4GameLights::Composite(const D4GameGBuffer& gbuffer, const SceneTarget& target,
                             const Matrix44f& sceneProjection) {
    if (!drawn_ || light_ == gfx::TextureHandle::Invalid || (target.extraCount != 0 && target.extraCount != 2))
        return false;
    auto* dev = device_();
    const gfx::PipelineHandle pso = CompositePipeline(target, false);
    if (pso == gfx::PipelineHandle::Invalid)
        return false;
    const bool ground = gbuffer.GroundCover() != gfx::TextureHandle::Invalid;
    const Matrix44f& b = gbuffer.CurrentFrame().projection;
    const Matrix44f& s = sceneProjection;
    if (auto* c = static_cast<Vector4f*>(dev->MapBuffer(compositeCb_))) {
        c[0] = {b.data[2][2], b.data[3][2], b.data[2][3], b.data[3][3]};
        c[1] = {s.data[2][2], s.data[3][2], s.data[2][3], s.data[3][3]};
        c[2] = {AsFloat(ground ? 1u : 0u), 0.0f, 0.0f, 0.0f};
        dev->UnmapBuffer(compositeCb_);
    }
    auto* cmd = dev->GetImmediateContext();
    cmd->BindPipeline(pso);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, compositeCb_);
    const gfx::TextureHandle in[4] = {light_, depthCopy_, gbuffer.Target(1),
                                      ground ? gbuffer.GroundCover() : gbuffer.Target(1)};
    for (u32 i = 0; i < 4; ++i)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, i, in[i]);
    cmd->Draw(3);
    if (const gfx::PipelineHandle over = ground ? CompositePipeline(target, true) : gfx::PipelineHandle::Invalid;
        over != gfx::PipelineHandle::Invalid) {
        cmd->BindPipeline(over);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, compositeCb_);
        for (u32 i = 0; i < 4; ++i)
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, i, in[i]);
        cmd->Draw(3);
    }
    for (u32 i = 0; i < 4; ++i)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, i, gfx::TextureHandle::Invalid);
    return true;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

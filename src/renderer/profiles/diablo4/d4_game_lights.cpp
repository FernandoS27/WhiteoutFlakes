#include "renderer/profiles/diablo4/d4_game_lights.h"

#include "gfx/gfx_native.h"
#include "renderer/effects/d4_effect_light.h"
#include "renderer/profiles/diablo4/d4_game_constants.h"
#include "renderer/profiles/diablo4/d4_game_gbuffer.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/profiles/diablo4/d4_retail_programs.h"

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

// Renderer_InitDeviceResources_CBTables' sizes, in rows (§9 P10).
constexpr u32 kCbOtherRows = 104;  // b4
constexpr u32 kCbLightsRows = 747; // b7
using D4CbOther = std::array<Vector4f, kCbOtherRows>;
using D4CbLights = std::array<Vector4f, kCbLightsRows>;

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

// The stencil bits (§10.2 §4): a light's, the probes', a hero's.
constexpr u8 kBitLight = 0x01, kBitProbe = 0x02, kBitHero = 0x20;

constexpr i32 kSplitSumSize = 256;
constexpr u32 kHammersley = 1024;
// The hemisphere's cube, one mip: route A reads it unfiltered at any roughness.
constexpr i32 kEnvironmentSize = 32;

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

// CBStatic's rows the lights read (§10.2 §5.1). View positions come out of
// device depth through rows 49 and 50 in @p metresPerUnit's units, the
// game's metres for an effect's light.
void FillLightStatic(D4CbStatic& cb, const Matrix44f& view, const Matrix44f& p, f32 metresPerUnit, bool shadowed) {
    cb = {};
    FillD4GameStatic(cb, {view, p, view, p});
    // The diffuse, specular and transmission scales: xmmword_142933470.
    cb[2] = {1.0f, 1.0f, 1.0f, 1.0f};
    // The ambient scale; the skin wrap and the split sum's n.v bias off (their
    // debug byte's and lighting+1132's defaults unread [inferred]).
    cb[3] = {1.0f, 0.0f, 0.0f, 0.0f};
    // Hair: row 6 the code's; 7..9 runtime settings, unread, as neutral
    // values with no empty range [inferred].
    cb[6] = {1.0f, 1.0f, 1.0f, 1.0f};
    cb[7] = {1.0f, 0.0f, 1.0f, 0.0f};
    cb[8] = {1.0f, 1.0f, 1.0f, 1.0f};
    cb[9] = {1.0f, 1.0f, 0.0f, 0.0f};
    const f32 s = metresPerUnit;
    cb[49] = {-p.data[3][2] * s, -p.data[2][2], 1.0f / p.data[0][0], 1.0f / p.data[1][1]};
    cb[50] = {p.data[2][3], p.data[3][3] * s, p.data[2][0], p.data[2][1]};
    // 1 - the shadow's strength: none without a map. No cloud layers.
    cb[53] = {0.0f, shadowed ? 0.0f : 1.0f, 0.0f, 0.0f};
}

// The rig's sky/ground hemisphere as the global SH (CBCommon 45..47, row c =
// (L0, L1y, L1z, L1x)): `ibl_env_sh` evaluates dot((0.886228, -1.02333 n.y,
// 1.02333 n.z, -1.02333 n.x), row) and divides by pi, so the hemisphere's
// radiance times pi, linear in n.z.
void FillHemisphereSh(D4CbCommon& cb, const D4LightRig& rig) {
    constexpr f32 kPi = 3.14159265f;
    const f32 sky[3] = {rig.skyColor.x, rig.skyColor.y, rig.skyColor.z};
    const f32 ground[3] = {rig.groundColor.x, rig.groundColor.y, rig.groundColor.z};
    for (u32 c = 0; c < 3; ++c)
        cb[45 + c] = {kPi * 0.5f * (sky[c] + ground[c]) / 0.886228f, 0.0f,
                      kPi * 0.5f * (sky[c] - ground[c]) / 1.02333f, 0.0f};
}

} // namespace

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
        dev->CreateBuffer({.size = 2 * sizeof(Vector4f), .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable});
    using namespace whiteout::flakes::Shaders;
    vsScreen_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Vertex, WDX_D4_FLAKES_BLOBS(D4GameScreenVS));
    psMark_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameMarkPS));
    psDepthCopy_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameDepthCopyPS));
    psAmbient_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameAmbientPS));
    psComposite_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameCompositePS));
    psCompositeMrt_ =
        D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameCompositeMrtPS));

    gfx::TextureDesc td{};
    td.width = td.height = 1;
    td.format = gfx::Format::R32G32B32A32_FLOAT;
    const f32 one[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    white_ = dev->CreateTexture(td, one);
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
    for (gfx::TextureHandle* t : {&splitSum_, &hammersley_, &environment_, &white_}) {
        dev->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    for (gfx::BufferHandle* b : {&cbStatic_, &cbCommon_, &cbOther_, &cbLights_, &cbDraw_, &compositeCb_}) {
        dev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    for (gfx::ShaderHandle* s : {&vsScreen_, &psMark_, &psDepthCopy_, &psAmbient_, &psComposite_, &psCompositeMrt_}) {
        dev->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    environmentSky_ = environmentGround_ = {-1.0f, -1.0f, -1.0f};
    builtFor_ = nullptr;
    module_ = nullptr;
    builtModule_ = false;
    drawn_ = false;
    initTried_ = false;
}

gfx::SamplerHandle D4GameLights::SamplerFor(i32 engineId) {
    if (const auto it = samplers_.find(engineId); it != samplers_.end())
        return it->second;
    const D4EngineSampler s = D4EngineSamplerOf(engineId);
    gfx::SamplerDesc desc{};
    desc.minFilter = desc.magFilter = s.point ? gfx::Filter::Point : gfx::Filter::Linear;
    desc.addressU = s.clampU ? gfx::AddressMode::Clamp : gfx::AddressMode::Wrap;
    desc.addressV = s.clampV ? gfx::AddressMode::Clamp : gfx::AddressMode::Wrap;
    desc.addressW = gfx::AddressMode::Clamp;
    desc.comparison = s.comparison;
    desc.comparisonFunc = gfx::CompareOp::LessEqual;
    return samplers_[engineId] = device_()->CreateSampler(desc);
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
        desc.depthStencil.stencilReadMask = which == Program::Character ? kBitLight | kBitHero : kBitLight;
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

// variant: 0 the depth copy, 1 the stencil mark, 2 the ambient's add, 3 the
// composite, 4 the composite with route A's MRT.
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
    const auto same = [](const Vector3f& a, const Vector3f& b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    if (environment_ != gfx::TextureHandle::Invalid && same(rig.skyColor, environmentSky_) &&
        same(rig.groundColor, environmentGround_))
        return;
    auto* dev = device_();
    dev->Destroy(environment_);
    // D3D's faces +X, -X, +Y, -Y, +Z, -Z; the direction's z alone matters.
    constexpr i32 n = kEnvironmentSize;
    std::vector<f32> texels(6 * n * n * 4);
    f32* out = texels.data();
    for (i32 face = 0; face < 6; ++face)
        for (i32 y = 0; y < n; ++y)
            for (i32 x = 0; x < n; ++x) {
                const f32 u = 2.0f * (static_cast<f32>(x) + 0.5f) / n - 1.0f;
                const f32 v = 2.0f * (static_cast<f32>(y) + 0.5f) / n - 1.0f;
                const f32 z[6] = {-u, u, v, -v, 1.0f, -1.0f};
                const f32 t = 0.5f * z[face] / std::sqrt(1.0f + u * u + v * v) + 0.5f;
                *out++ = rig.groundColor.x + (rig.skyColor.x - rig.groundColor.x) * t;
                *out++ = rig.groundColor.y + (rig.skyColor.y - rig.groundColor.y) * t;
                *out++ = rig.groundColor.z + (rig.skyColor.z - rig.groundColor.z) * t;
                *out++ = 1.0f;
            }
    gfx::TextureDesc td{};
    td.width = td.height = n;
    td.arraySize = 6;
    td.isCube = true;
    td.format = gfx::Format::R32G32B32A32_FLOAT;
    environment_ = dev->CreateTexture(td, texels.data());
    environmentSky_ = rig.skyColor;
    environmentGround_ = rig.groundColor;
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
        case kSlotCascade: return frame.shadowMap != gfx::TextureHandle::Invalid ? frame.shadowMap : white_;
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
    FillLightStatic(statics, view.view, view.projection, 1.0f, shadowed);
    D4CbCommon common{};
    FillHemisphereSh(common, frame.rig);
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

    // The hero lights: directional, their cylinder unbounded (§10.2 §5.5).
    if (frame.heroLights) {
        const std::pair<Vector3f, Vector3f> heroes[2] = {{frame.rig.heroDir, frame.rig.heroColor},
                                                         {frame.rig.hero2Dir, frame.rig.hero2Color}};
        for (const auto& [toLight, color] : heroes) {
            if (color.x < 1e-6f && color.y < 1e-6f && color.z < 1e-6f)
                continue;
            D4CbLights b7{};
            const Vector3f dir = Normalized(TimesRotation(toLight, view.view));
            b7[743] = {0.0f, 0.0f, 0.0f, 0.0f};
            b7[744] = Xyzw({-dir.x, -dir.y, -dir.z}, 0.0f);
            b7[745] = Xyzw(color, 1.0f);
            b7[746] = {1e9f, 2e9f, 1e9f, 2e9f};
            draw(Program::Character, programs.character, statics, common, other, b7, kBitLight | kBitHero);
        }
    }

    // The effects' lights, as their packers write them (§10.2 §5.2-5.4), in
    // the game's metres.
    for (const effects::D4WorldLight& l : frame.locals) {
        const effects::D4LightParams& p = l.params;
        if (p.radius <= 0.0f || (p.color.x <= 0.0f && p.color.y <= 0.0f && p.color.z <= 0.0f))
            continue;
        const f32 metres = 1.0f / std::max(l.unitsPerMetre, 1e-6f);
        D4CbStatic b0{};
        FillLightStatic(b0, view.view, view.projection, metres, shadowed);
        const Vector3f at = whiteout::transform_point(l.position, view.view);
        const Vector4f place{at.x * metres, at.y * metres, at.z * metres, 1.0f / p.radius};
        const Vector3f axis = Normalized(TimesRotation(l.axis, view.view));
        const Vector4f color = Xyzw(p.color, 1.0f);
        D4CbLights b7{};
        switch (p.type) {
        case 2: // spot
            b7[383] = {place.x, place.y, place.z, 0.0f};
            b7[384] = Xyzw(axis, p.falloffBias);
            b7[385] = {1.0f / p.radius, AsFloat(0xFFFFFFFFu), p.cosOuter, p.cosInner};
            b7[386] = {p.sourceRadius, p.softRadius, 0.0f, 0.0f};
            b7[387] = {0.0f, 0.0f, 0.0f, AsFloat(Half(p.exponent))};
            b7[388] = color;
            draw(Program::Spot, programs.spot, b0, common, other, b7, kBitLight);
            break;
        case 3: // capsule
            b7[698] = place;
            b7[699] = Xyzw(axis, p.halfWidth);
            b7[700] = color;
            b7[701] = {p.falloffBias, 0.0f, 0.0f, 0.0f};
            draw(Program::Capsule, programs.capsule, b0, common, other, b7, kBitLight);
            break;
        default: // point
            b7[199] = place;
            b7[200] = color;
            b7[201] = {p.falloffBias, 0.0f, p.sourceRadius, p.softRadius};
            // The exponent in the high half, the model-4 specular factor in the low.
            b7[202] = {0.0f, 0.0f, AsFloat(Half(p.exponent) << 16 | Half(1.0f)), 0.0f};
            draw(Program::Point, programs.point, b0, common, other, b7, kBitLight);
            break;
        }
    }
    close();
    drawn_ = true;
    return true;
}

bool D4GameLights::Composite(const D4GameGBuffer& gbuffer, const SceneTarget& target,
                             const Matrix44f& sceneProjection) {
    if (!drawn_ || light_ == gfx::TextureHandle::Invalid || (target.extraCount != 0 && target.extraCount != 2))
        return false;
    auto* dev = device_();
    const bool mrt = target.extraCount == 2;
    const auto key = std::make_tuple(mrt ? psCompositeMrt_ : psComposite_, target.color, mrt ? 4u : 3u);
    gfx::PipelineHandle& pso = flakesPipelines_[key];
    if (pso == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc desc{};
        desc.vs = vsScreen_;
        desc.ps = std::get<0>(key);
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.depthStencil.depthTest = true;
        desc.depthStencil.depthWrite = true;
        desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
        desc.rtvFormat = target.color;
        desc.dsvFormat = target.depth;
        if (mrt) {
            desc.extraRtvFormats[0] = target.extra[0];
            desc.extraRtvFormats[1] = target.extra[1];
            desc.extraRtvCount = 2;
            desc.extraColorWrite = true;
        }
        pso = dev->CreateGraphicsPipeline(desc);
    }
    if (pso == gfx::PipelineHandle::Invalid)
        return false;
    const Matrix44f& b = gbuffer.CurrentFrame().projection;
    const Matrix44f& s = sceneProjection;
    if (auto* c = static_cast<Vector4f*>(dev->MapBuffer(compositeCb_))) {
        c[0] = {b.data[2][2], b.data[3][2], b.data[2][3], b.data[3][3]};
        c[1] = {s.data[2][2], s.data[3][2], s.data[2][3], s.data[3][3]};
        dev->UnmapBuffer(compositeCb_);
    }
    auto* cmd = dev->GetImmediateContext();
    cmd->BindPipeline(pso);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, compositeCb_);
    const gfx::TextureHandle in[3] = {light_, depthCopy_, gbuffer.Target(1)};
    for (u32 i = 0; i < 3; ++i)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, i, in[i]);
    cmd->Draw(3);
    for (u32 i = 0; i < 3; ++i)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, i, gfx::TextureHandle::Invalid);
    return true;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

#include "renderer/profiles/diablo4/d4_antialiasing.h"

#include "renderer/profiles/diablo4/d4_retail_programs.h"
#include "renderer/render_target.h"

#include "compiled_shaders.h"

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {

// d4_taa.slang's D4TaaCB, matrices transposed.
struct alignas(16) D4TaaCb {
    Vector4f metrics;
    Vector4f projection;
    Vector4f gameProjection;
    Vector4f params;
    Vector4f jitter;
    Vector4f weights;
    Matrix44f invViewProj;
    Matrix44f prevViewProj;
};

constexpr gfx::Format kWeightFormat = gfx::Format::R16_FLOAT;
// The game's scene's; the profile's R11G11B10 would drift, resolved again and again.
constexpr gfx::Format kHistoryFormat = gfx::Format::R16G16B16A16_FLOAT;

// `PostFX TemporalAA Type Weight`'s stencil bits: an actor's draws and the
// transparent layers' leave the first, a pixel to keep as drawn the second,
// whose weight leaves nothing of the last result.
constexpr u8 kBitTransparent = 0x40;
constexpr u8 kBitNoAa = 0x10;
constexpr f32 kNoAaWeight = 120.0f;
// [my call] The most a pixel that moves by none weighs, the game's from one
// pixel a frame up. At an actor's 1.75 one in fifty of a still picture's
// pixels keeps changing with the jitter; at this one in several thousand.
constexpr f32 kRestWeight = 0.25f;

// The bias the pixel itself leads by over its neighbours, in metres.
constexpr f32 kLeadBias = 0.01f;

f32 Halton(u32 index, u32 base) {
    f32 f = 1.0f, r = 0.0f;
    for (; index > 0; index /= base) {
        f /= static_cast<f32>(base);
        r += f * static_cast<f32>(index % base);
    }
    return r;
}

} // namespace

Vector2f D4JitterPixels(u32 phase) {
    const u32 i = phase % kD4JitterPhases + 1;
    return {Halton(i, 2) - 0.5f, Halton(i, 3) - 0.5f};
}

Vector2f D4JitterNdc(u32 phase, i32 width, i32 height) {
    const Vector2f j = D4JitterPixels(phase);
    return {width > 0 ? 2.0f * j.x / static_cast<f32>(width) : 0.0f,
            height > 0 ? 2.0f * j.y / static_cast<f32>(height) : 0.0f};
}

bool D4Antialiasing::Init() {
    if (initTried_)
        return vs_ != gfx::ShaderHandle::Invalid &&
               std::none_of(std::begin(ps_), std::end(ps_),
                            [](gfx::ShaderHandle s) { return s == gfx::ShaderHandle::Invalid; });
    auto* dev = device_();
    if (!dev)
        return false;
    initTried_ = true;
    using namespace whiteout::flakes::Shaders;
    vs_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Vertex, WDX_D4_FLAKES_BLOBS(D4TaaVS));
    const auto pixel = [&](Program p, const D4FlakesBlobs& blobs) {
        ps_[static_cast<usize>(p)] = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, blobs);
    };
    pixel(Program::WeightTransparent, WDX_D4_FLAKES_BLOBS(D4TaaWeightTransparentPS));
    pixel(Program::WeightNone, WDX_D4_FLAKES_BLOBS(D4TaaWeightNonePS));
    pixel(Program::Resolve, WDX_D4_FLAKES_BLOBS(D4TaaResolvePS));
    pixel(Program::Copy, WDX_D4_FLAKES_BLOBS(D4TaaCopyPS));
    cb_ = dev->CreateBuffer(
        {.size = sizeof(D4TaaCb), .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable});
    gfx::SamplerDesc sd{};
    sd.addressU = sd.addressV = sd.addressW = gfx::AddressMode::Clamp;
    linear_ = dev->CreateSampler(sd);
    if (!Init()) {
        std::fprintf(stderr, "[d4] the temporal anti-aliasing's programs did not build\n");
        return false;
    }
    return true;
}

void D4Antialiasing::ReleaseGpu() {
    auto* dev = device_();
    if (!dev || !initTried_)
        return;
    for (auto& [key, pso] : pipelines_)
        dev->Destroy(pso);
    pipelines_.clear();
    dev->Destroy(vs_);
    vs_ = gfx::ShaderHandle::Invalid;
    for (gfx::ShaderHandle& s : ps_) {
        dev->Destroy(s);
        s = gfx::ShaderHandle::Invalid;
    }
    dev->Destroy(cb_);
    cb_ = gfx::BufferHandle::Invalid;
    dev->Destroy(linear_);
    linear_ = gfx::SamplerHandle::Invalid;
    initTried_ = false;
}

bool D4Antialiasing::EnsureTargets(RenderTarget& target) {
    auto& s = target.d4Taa;
    if (s.width == target.width && s.height == target.height && s.weight != gfx::TextureHandle::Invalid)
        return true;
    auto* dev = device_();
    s.Release(*dev);
    s.weight = dev->CreateColorTarget(target.width, target.height, kWeightFormat);
    for (gfx::TextureHandle& h : s.history)
        h = dev->CreateColorTarget(target.width, target.height, kHistoryFormat);
    s.width = target.width;
    s.height = target.height;
    return s.weight != gfx::TextureHandle::Invalid && s.history[0] != gfx::TextureHandle::Invalid &&
           s.history[1] != gfx::TextureHandle::Invalid;
}

gfx::PipelineHandle D4Antialiasing::PipelineFor(Program program, gfx::Format color, gfx::Format depth) {
    gfx::PipelineHandle& pso = pipelines_[{program, {color, depth}}];
    if (pso != gfx::PipelineHandle::Invalid)
        return pso;
    gfx::GraphicsPipelineDesc d{};
    d.vs = vs_;
    d.ps = ps_[static_cast<usize>(program)];
    d.rasterizer.cull = gfx::CullMode::None;
    d.depthStencil.depthTest = false;
    d.depthStencil.depthWrite = false;
    if (program == Program::WeightTransparent || program == Program::WeightNone) {
        d.depthStencil.stencilTest = true;
        d.depthStencil.stencilWriteMask = 0;
        d.depthStencil.stencilReadMask =
            program == Program::WeightNone ? kBitNoAa : static_cast<u8>(kBitNoAa | kBitTransparent);
        d.depthStencil.stencilCompare = gfx::CompareOp::Equal;
    }
    d.rtvFormat = color;
    d.dsvFormat = depth;
    pso = device_()->CreateGraphicsPipeline(d);
    return pso;
}

void D4Antialiasing::DrawWeights(gfx::IGFXCommandList& cmd, const RenderTarget& target, const Frame& frame) {
    const gfx::TextureHandle weight = target.d4Taa.weight;
    const f32 opaque[4] = {frame.opaqueWeight, 0.0f, 0.0f, 0.0f};
    cmd.BeginRenderPass(weight, gfx::TextureHandle::Invalid, opaque, 1.0f, 0);
    cmd.EndRenderPass();
    // The opaque draws' bits are the G-buffer's, the transparent layers' the scene's.
    const auto mark = [&](gfx::TextureHandle depth, gfx::Format format) {
        if (depth == gfx::TextureHandle::Invalid)
            return;
        const gfx::PipelineHandle transparent = PipelineFor(Program::WeightTransparent, kWeightFormat, format);
        const gfx::PipelineHandle none = PipelineFor(Program::WeightNone, kWeightFormat, format);
        if (transparent == gfx::PipelineHandle::Invalid || none == gfx::PipelineHandle::Invalid)
            return;
        cmd.BeginRenderPassLoad(weight, depth, 1.0f, 0, /*loadDepth=*/true);
        cmd.SetViewport({0, 0, static_cast<f32>(target.width), static_cast<f32>(target.height), 0, 1});
        cmd.SetScissor({0, 0, target.width, target.height});
        for (const auto& [pso, ref] : {std::pair(transparent, kBitTransparent), std::pair(none, kBitNoAa)}) {
            cmd.BindPipeline(pso);
            cmd.SetStencilRef(ref);
            cmd.BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
            cmd.Draw(3);
        }
        cmd.SetStencilRef(0);
        cmd.EndRenderPass();
    };
    mark(frame.gameDepth, frame.gameDepthFormat);
    mark(target.depth, frame.sceneDepthFormat);
}

bool D4Antialiasing::Run(gfx::IGFXCommandList& cmd, RenderTarget& target, const Frame& frame) {
    if (frame.mode == RenderSettings::D4Antialiasing::Off || target.hdrColor == gfx::TextureHandle::Invalid ||
        target.width <= 0 || target.height <= 0 || !Init() || !EnsureTargets(target))
        return false;
    auto* dev = device_();
    // A cleared pass gets WebGPU's transient depth; a loaded one none.
    const gfx::PipelineHandle resolve =
        PipelineFor(Program::Resolve, kHistoryFormat, gfx::Format::D24_UNORM_S8_UINT);
    const gfx::PipelineHandle copy = PipelineFor(Program::Copy, target.hdrColorFormat, gfx::Format::Unknown);
    if (resolve == gfx::PipelineHandle::Invalid || copy == gfx::PipelineHandle::Invalid)
        return false;

    auto& s = target.d4Taa;
    const bool history = s.run > 0;
    const bool game = frame.velocity != gfx::TextureHandle::Invalid && frame.gameDepth != gfx::TextureHandle::Invalid;
    auto* c = static_cast<D4TaaCb*>(dev->MapBuffer(cb_));
    if (!c)
        return false;
    const f32 w = static_cast<f32>(target.width), h = static_cast<f32>(target.height);
    const auto depthRow = [](const Matrix44f& p) {
        return Vector4f{p.data[2][2], p.data[3][2], p.data[2][3], p.data[3][3]};
    };
    c->metrics = {1.0f / w, 1.0f / h, w, h};
    c->projection = depthRow(frame.projection);
    c->gameProjection = depthRow(frame.gameProjection);
    c->params = {kLeadBias * frame.units, game ? 1.0f : 0.0f,
                 frame.mode == RenderSettings::D4Antialiasing::Low ? 1.0f : 0.0f, history ? 1.0f : 0.0f};
    c->jitter = {frame.jitter.x, frame.jitter.y, 0.0f, 0.0f};
    c->weights = {frame.transparentWeight, kNoAaWeight, kRestWeight, 0.0f};
    c->invViewProj = Matrix44f::inverse(frame.viewProj).transpose();
    c->prevViewProj = (history ? s.prevViewProj : frame.viewProjUnjittered).transpose();
    dev->UnmapBuffer(cb_);

    if (history)
        DrawWeights(cmd, target, frame);

    const u32 cur = s.frame & 1, prev = cur ^ 1;
    const auto draw = [&](gfx::PipelineHandle pso, std::initializer_list<gfx::TextureHandle> textures) {
        cmd.SetViewport({0, 0, w, h, 0, 1});
        cmd.SetScissor({0, 0, target.width, target.height});
        cmd.BindPipeline(pso);
        cmd.BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
        cmd.BindSampler(gfx::ShaderStage::Pixel, 0, linear_);
        u32 t = 0;
        for (const gfx::TextureHandle h : textures)
            cmd.BindShaderResource(gfx::ShaderStage::Pixel, t++, h);
        cmd.Draw(3);
        cmd.EndRenderPass();
        while (t > 0)
            cmd.BindShaderResource(gfx::ShaderStage::Pixel, --t, gfx::TextureHandle::Invalid);
    };
    // Every register is read by the program, so each has something of its kind.
    const f32 clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    cmd.BeginRenderPass(s.history[cur], gfx::TextureHandle::Invalid, clear, 1.0f, 0);
    draw(resolve, {target.hdrColor, history ? s.history[prev] : target.hdrColor, s.weight,
                   game ? frame.velocity : target.hdrColor, target.depth, game ? frame.gameDepth : target.depth});
    cmd.BeginRenderPassLoad(target.hdrColor, gfx::TextureHandle::Invalid, 1.0f, 0);
    draw(copy, {gfx::TextureHandle::Invalid, s.history[cur]});

    s.prevViewProj = frame.viewProjUnjittered;
    ++s.frame;
    ++s.run;
    return true;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

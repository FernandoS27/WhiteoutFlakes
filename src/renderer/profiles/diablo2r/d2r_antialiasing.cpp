#include "renderer/profiles/diablo2r/d2r_antialiasing.h"

#include "io/d2r/d2r_asset_cache.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/render_target.h"
#include "compiled_shaders.h"

#include <cstdio>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::diablo2r {

namespace {

// d2r_smaa.slang's D2rSmaaCB, matrices transposed.
struct alignas(16) D2rSmaaCb {
    Vector4f metrics;
    Vector4f scale;
    Vector4f invScale;
    Vector4f view51;
    Vector4f view53;
    Matrix44f invViewProj;
    Matrix44f prevViewProj;
    Vector4f depthAxis;
};

// The game's table at 0x141D02190 (sub_140991B10, kind 2), indexed by the
// frame counter's low bit.
constexpr f32 kJitter[2][2] = {{-0.25f, 0.25f}, {0.25f, -0.25f}};

// `smaa/smaa_texture.dds`: the area and search tables in one RGBA8 image.
constexpr const char* kAreaPath = "data/hd/global/textures/smaa/smaa_texture.dds";
constexpr i32 kAreaWidth = 80;
constexpr i32 kAreaHeight = 196;

constexpr gfx::Format kEdgesFormat = gfx::Format::R8G8_UNORM;
constexpr gfx::Format kNeighbourFormat = gfx::Format::R16G16B16A16_FLOAT;
constexpr gfx::Format kVelocityFormat = gfx::Format::R32G32_FLOAT;
constexpr gfx::Format kDepthFormat = gfx::Format::R32_FLOAT;
constexpr gfx::Format kLumaFormat = gfx::Format::R16_FLOAT;

u32 ReadU32(const std::vector<u8>& b, usize at) {
    u32 v;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}

} // namespace

Vector2f D2rSmaaJitterPixels(u32 frame) {
    return {kJitter[frame & 1][0], kJitter[frame & 1][1]};
}

Vector2f D2rSmaaJitterNdc(u32 frame, i32 width, i32 height) {
    const Vector2f j = D2rSmaaJitterPixels(frame);
    return {width > 0 ? 2.0f * j.x / static_cast<f32>(width) : 0.0f,
            height > 0 ? 2.0f * j.y / static_cast<f32>(height) : 0.0f};
}

D2rAntialiasing::~D2rAntialiasing() = default;

void D2rAntialiasing::Init() {
    if (initTried_)
        return;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    initTried_ = true;

    using namespace whiteout::flakes::Shaders;
    const gfx::GfxApi api = gfxDev->GetApi();
    auto mk = [&](gfx::ShaderStage stage, const u8* dxbc, usize dxbcN, const u8* spv, usize spvN,
                  const u8* wgsl, usize wgslN, const u8* mtl, usize mtlN) {
        switch (api) {
        case gfx::GfxApi::Vulkan:
            return gfxDev->CreateShader(stage, spv, spvN);
        case gfx::GfxApi::WebGPU:
            return gfxDev->CreateShader(stage, wgsl, wgslN);
        case gfx::GfxApi::Metal:
            return gfxDev->CreateShader(stage, mtl, mtlN);
        default:
            return gfxDev->CreateShader(stage, dxbc, dxbcN);
        }
    };
#define WDX_D2R_BLOB(name)                                                                         \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_D2R_BLOB(D2rSmaaVS));
    velocityPs_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_BLOB(D2rSmaaVelocityPS));
    edgesPs_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_BLOB(D2rSmaaEdgesPS));
    blendPs_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_BLOB(D2rSmaaBlendPS));
    resolvePs_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_BLOB(D2rSmaaResolvePS));
    copyPs_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_BLOB(D2rSmaaCopyPS));
#undef WDX_D2R_BLOB

    cb_ = gfxDev->CreateBuffer({
        .size = sizeof(D2rSmaaCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    gfx::SamplerDesc sd;
    sd.addressU = sd.addressV = sd.addressW = gfx::AddressMode::Clamp;
    linear_ = gfxDev->CreateSampler(sd);
}

void D2rAntialiasing::ReleaseGpu() {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (gfxDev) {
        for (gfx::PipelineHandle* p : {&velocityPso_, &edgesPso_, &blendPso_, &resolvePso_, &copyPso_}) {
            if (*p != gfx::PipelineHandle::Invalid)
                gfxDev->Destroy(*p);
        }
        for (gfx::ShaderHandle* s : {&vs_, &velocityPs_, &edgesPs_, &blendPs_, &resolvePs_, &copyPs_}) {
            if (*s != gfx::ShaderHandle::Invalid)
                gfxDev->Destroy(*s);
        }
        if (cb_ != gfx::BufferHandle::Invalid)
            gfxDev->Destroy(cb_);
        if (linear_ != gfx::SamplerHandle::Invalid)
            gfxDev->Destroy(linear_);
        if (area_ != gfx::TextureHandle::Invalid)
            gfxDev->Destroy(area_);
    }
    for (gfx::PipelineHandle* p : {&velocityPso_, &edgesPso_, &blendPso_, &resolvePso_, &copyPso_})
        *p = gfx::PipelineHandle::Invalid;
    for (gfx::ShaderHandle* s : {&vs_, &velocityPs_, &edgesPs_, &blendPs_, &resolvePs_, &copyPs_})
        *s = gfx::ShaderHandle::Invalid;
    cb_ = gfx::BufferHandle::Invalid;
    linear_ = gfx::SamplerHandle::Invalid;
    area_ = gfx::TextureHandle::Invalid;
    psoSceneFormat_ = gfx::Format::Unknown;
    initTried_ = false;
    areaTried_ = false;
}

bool D2rAntialiasing::EnsureArea() {
    if (area_ != gfx::TextureHandle::Invalid)
        return true;
    if (areaTried_)
        return false;
    areaTried_ = true;
    const auto bytes = rs_.Loader().D2rCache().ReadBytes(kAreaPath);
    // An uncompressed RGBA8 DDS of the table's size: the bytes follow the
    // 128-byte header.
    const usize size = static_cast<usize>(kAreaWidth) * kAreaHeight * 4;
    if (!bytes || bytes->size() < 128 + size || std::memcmp(bytes->data(), "DDS ", 4) != 0 ||
        ReadU32(*bytes, 12) != static_cast<u32>(kAreaHeight) ||
        ReadU32(*bytes, 16) != static_cast<u32>(kAreaWidth) || ReadU32(*bytes, 88) != 32 ||
        ReadU32(*bytes, 92) != 0xFFu) {
        std::fprintf(stderr, "[d2r] '%s' is not shipped or not the SMAA table: no anti-aliasing\n", kAreaPath);
        return false;
    }
    gfx::TextureDesc d;
    d.width = kAreaWidth;
    d.height = kAreaHeight;
    d.format = gfx::Format::R8G8B8A8_UNORM;
    area_ = rs_.Pipeline().Gfx()->CreateTexture(d, bytes->data() + 128);
    return area_ != gfx::TextureHandle::Invalid;
}

gfx::PipelineHandle D2rAntialiasing::Pso(gfx::ShaderHandle ps, std::initializer_list<gfx::Format> formats,
                                         bool blend, bool load) {
    gfx::GraphicsPipelineDesc d;
    d.vs = vs_;
    d.ps = ps;
    d.topology = gfx::PrimitiveTopology::TriangleList;
    d.depthStencil.depthTest = false;
    d.depthStencil.depthWrite = false;
    d.rasterizer.cull = gfx::CullMode::None;
    d.rasterizer.frontCCW = true;
    auto it = formats.begin();
    d.rtvFormat = *it++;
    for (; it != formats.end(); ++it)
        d.extraRtvFormats[d.extraRtvCount++] = *it;
    d.extraColorWrite = true;
    if (blend) {
        // The blend pass's output is the neighbour and its weight.
        d.blend.enable = true;
        d.blend.srcColor = gfx::BlendFactor::SrcAlpha;
        d.blend.dstColor = gfx::BlendFactor::InvSrcAlpha;
        d.blend.srcAlpha = gfx::BlendFactor::Zero;
        d.blend.dstAlpha = gfx::BlendFactor::One;
    }
    // A cleared pass gets WebGPU's transient depth; a loaded one none.
    d.dsvFormat = load ? gfx::Format::Unknown : gfx::Format::D24_UNORM_S8_UINT;
    return rs_.Pipeline().Gfx()->CreateGraphicsPipeline(d);
}

void D2rAntialiasing::EnsureTargets(RenderTarget& target) {
    auto& s = target.d2rSmaa;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (s.width == target.width && s.height == target.height && s.edges != gfx::TextureHandle::Invalid)
        return;
    s.Release(*gfxDev);
    const i32 w = target.width, h = target.height;
    s.edges = gfxDev->CreateColorTarget(w, h, kEdgesFormat);
    s.neighbour = gfxDev->CreateColorTarget(w, h, kNeighbourFormat);
    s.output = gfxDev->CreateColorTarget(w, h, target.hdrColorFormat);
    for (u32 i = 0; i < 2; ++i) {
        s.velocity[i] = gfxDev->CreateColorTarget(w, h, kVelocityFormat);
        s.depth[i] = gfxDev->CreateColorTarget(w, h, kDepthFormat);
        s.history[i] = gfxDev->CreateColorTarget(w, h, target.hdrColorFormat);
    }
    auto* cmd = gfxDev->GetImmediateContext();
    constexpr f32 kZero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (gfx::TextureHandle& l : s.luma) {
        l = gfxDev->CreateColorTarget(w, h, kLumaFormat);
        cmd->BeginRenderPass(l, gfx::TextureHandle::Invalid, kZero, 1.0f, 0);
        cmd->EndRenderPass();
    }
    s.width = w;
    s.height = h;
}

bool D2rAntialiasing::Run(gfx::IGFXCommandList& cmd, RenderTarget& target, const Frame& frame) {
    using Mode = RenderSettings::D2rAntialiasing;
    if (frame.mode == Mode::Off || target.hdrColor == gfx::TextureHandle::Invalid ||
        target.width <= 0 || target.height <= 0)
        return false;
    Init();
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev || vs_ == gfx::ShaderHandle::Invalid || edgesPs_ == gfx::ShaderHandle::Invalid ||
        blendPs_ == gfx::ShaderHandle::Invalid || resolvePs_ == gfx::ShaderHandle::Invalid ||
        velocityPs_ == gfx::ShaderHandle::Invalid || copyPs_ == gfx::ShaderHandle::Invalid ||
        cb_ == gfx::BufferHandle::Invalid || !EnsureArea())
        return false;
    const gfx::Format sceneFmt = target.hdrColorFormat;
    if (psoSceneFormat_ != sceneFmt) {
        for (gfx::PipelineHandle* p : {&velocityPso_, &edgesPso_, &blendPso_, &resolvePso_, &copyPso_}) {
            if (*p != gfx::PipelineHandle::Invalid)
                gfxDev->Destroy(*p);
        }
        velocityPso_ = Pso(velocityPs_, {kVelocityFormat, kDepthFormat}, false, false);
        edgesPso_ = Pso(edgesPs_, {kEdgesFormat, kNeighbourFormat}, false, false);
        blendPso_ = Pso(blendPs_, {sceneFmt}, true, true);
        resolvePso_ = Pso(resolvePs_, {sceneFmt, kLumaFormat, sceneFmt}, false, false);
        copyPso_ = Pso(copyPs_, {sceneFmt}, false, true);
        psoSceneFormat_ = sceneFmt;
    }
    if (edgesPso_ == gfx::PipelineHandle::Invalid || blendPso_ == gfx::PipelineHandle::Invalid ||
        velocityPso_ == gfx::PipelineHandle::Invalid || resolvePso_ == gfx::PipelineHandle::Invalid ||
        copyPso_ == gfx::PipelineHandle::Invalid)
        return false;
    EnsureTargets(target);
    auto& s = target.d2rSmaa;
    const bool temporal = frame.mode == Mode::SmaaT2x;
    // The history was written only by a temporal frame just before this one.
    const bool history = temporal && s.run > 0;

    if (auto* c = static_cast<D2rSmaaCb*>(gfxDev->MapBuffer(cb_))) {
        const f32 w = static_cast<f32>(target.width), h = static_cast<f32>(target.height);
        c->metrics = {1.0f / w, 1.0f / h, w, h};
        // No dynamic resolution: every frame's scale is 1.
        c->scale = {1.0f, 1.0f, 1.0f, 1.0f};
        c->invScale = {1.0f, 1.0f, 1.0f, 1.0f};
        // An SDR display: the square-root encoding, as the game's 0 here.
        c->view51 = {0.0f, 0.0f, 0.0f, 0.0f};
        // The depths are already view depth: d * 1 + 0.
        c->view53 = {1.0f, 1.0f, 0.0f, 0.0f};
        c->invViewProj = Matrix44f::inverse(frame.viewProj).transpose();
        c->prevViewProj = (history ? s.prevViewProj : frame.viewProjUnjittered).transpose();
        c->depthAxis = frame.depthAxis;
        gfxDev->UnmapBuffer(cb_);
    }
    const gfx::Viewport viewport{0, 0, static_cast<f32>(target.width), static_cast<f32>(target.height), 0, 1};
    const f32 clears[3][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}};
    const auto begin = [&](gfx::PipelineHandle pso) {
        cmd.SetViewport(viewport);
        cmd.BindPipeline(pso);
        cmd.BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
        cmd.BindSampler(gfx::ShaderStage::Pixel, 0, linear_);
    };
    const u32 cur = s.frame & 1, prev = cur ^ 1;

    if (temporal) {
        const gfx::TextureHandle rts[2] = {s.velocity[cur], s.depth[cur]};
        cmd.BeginRenderPass(rts, 2, gfx::TextureHandle::Invalid, clears, 1.0f, 0);
        begin(velocityPso_);
        cmd.BindShaderResource(gfx::ShaderStage::Pixel, 0, target.linearDepth);
        cmd.Draw(3, 0);
        cmd.EndRenderPass();
    }
    {
        const gfx::TextureHandle rts[2] = {s.edges, s.neighbour};
        cmd.BeginRenderPass(rts, 2, gfx::TextureHandle::Invalid, clears, 1.0f, 0);
        begin(edgesPso_);
        cmd.BindShaderResource(gfx::ShaderStage::Pixel, 0, target.hdrColor);
        cmd.Draw(3, 0);
        cmd.EndRenderPass();
    }
    {
        cmd.BeginRenderPassLoad(target.hdrColor, gfx::TextureHandle::Invalid, 1.0f, 0);
        begin(blendPso_);
        cmd.BindShaderResource(gfx::ShaderStage::Pixel, 0, area_);
        cmd.BindShaderResource(gfx::ShaderStage::Pixel, 1, s.edges);
        cmd.BindShaderResource(gfx::ShaderStage::Pixel, 2, s.neighbour);
        cmd.Draw(3, 0);
        cmd.EndRenderPass();
    }
    if (!temporal)
        return true;

    {
        const gfx::TextureHandle rts[3] = {s.output, s.luma[s.frame & 3], s.history[cur]};
        cmd.BeginRenderPass(rts, 3, gfx::TextureHandle::Invalid, clears, 1.0f, 0);
        begin(resolvePso_);
        // Without a history this frame stands in for the last one.
        const auto last = [&](gfx::TextureHandle older, gfx::TextureHandle now) { return history ? older : now; };
        cmd.BindShaderResource(gfx::ShaderStage::Pixel, 0, target.hdrColor);
        cmd.BindShaderResource(gfx::ShaderStage::Pixel, 1, last(s.history[prev], target.hdrColor));
        cmd.BindShaderResource(gfx::ShaderStage::Pixel, 2, s.velocity[cur]);
        cmd.BindShaderResource(gfx::ShaderStage::Pixel, 3, s.depth[cur]);
        cmd.BindShaderResource(gfx::ShaderStage::Pixel, 4, last(s.depth[prev], s.depth[cur]));
        cmd.BindShaderResource(gfx::ShaderStage::Pixel, 5, last(s.velocity[prev], s.velocity[cur]));
        for (u32 k = 1; k <= 3; ++k)
            cmd.BindShaderResource(gfx::ShaderStage::Pixel, 5 + k, s.luma[(s.frame - k) & 3]);
        cmd.Draw(3, 0);
        cmd.EndRenderPass();
    }
    {
        cmd.BeginRenderPassLoad(target.hdrColor, gfx::TextureHandle::Invalid, 1.0f, 0);
        begin(copyPso_);
        cmd.BindShaderResource(gfx::ShaderStage::Pixel, 0, s.output);
        cmd.Draw(3, 0);
        cmd.EndRenderPass();
    }
    s.prevViewProj = frame.viewProjUnjittered;
    ++s.frame;
    ++s.run;
    return true;
}

} // namespace whiteout::flakes::renderer::profiles::diablo2r

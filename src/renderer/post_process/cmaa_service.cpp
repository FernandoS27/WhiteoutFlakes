#include "renderer/post_process/cmaa_service.h"

#include "compiled_shaders.h"
#include "renderer/bls/bls_shader_cache.h"

#include <cstdio>
#include <cstring>

namespace whiteout::flakes::renderer::post_process {
namespace {

// The programs declare one normalised channel and replicate it over four. Four
// bytes on every backend: the SPIR-V names that format.
constexpr gfx::Format kEdgeFormat = gfx::Format::R8G8B8A8_UNORM;
constexpr gfx::Format kPackedFormat = gfx::Format::R8G8B8A8_UINT;
constexpr gfx::Format kMarkerFormat = gfx::Format::D32_FLOAT;
constexpr f32 kZero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
constexpr u32 kStride = sizeof(f32) * 5;

gfx::Format WorkFormat(const gfx::IGFXDevice& gfx) {
    for (gfx::Format f : {gfx::Format::R11G11B10_FLOAT, gfx::Format::R16G16B16A16_FLOAT}) {
        if (gfx.SupportsPixelStorage(f))
            return f;
    }
    return gfx::Format::Unknown;
}

bool Loaded(const bls::BlsShader* s) {
    return s && s->PermuteCount() > 0;
}

} // namespace

bool CmaaService::Supported(const gfx::IGFXDevice& gfx) {
    return WorkFormat(gfx) != gfx::Format::Unknown && gfx.SupportsPixelStorage(kEdgeFormat);
}

void CmaaService::Init(gfx::IGFXDevice& gfx, bls::BlsShaderCache& cache) {
    Shutdown();
    gfx_ = &gfx;
    if (!Supported(gfx))
        return;
    workFormat_ = WorkFormat(gfx);
    vs_ = cache.Acquire(gfx::ShaderStage::Vertex, "sprite");
    ps_ = {cache.Acquire(gfx::ShaderStage::Pixel, "ffxcmaaedge0"),
           cache.Acquire(gfx::ShaderStage::Pixel, "ffxcmaaedge1"),
           cache.Acquire(gfx::ShaderStage::Pixel, "ffxcmaaedgecombine"),
           cache.Acquire(gfx::ShaderStage::Pixel, "ffxcmaaprocessandapply")};
    ready_ = Loaded(vs_);
    for (const bls::BlsShader* s : ps_)
        ready_ = ready_ && Loaded(s);
    if (!ready_) {
        std::fprintf(stderr, "[cmaa] the shader pack has no CMAA programs: no anti-aliasing\n");
        return;
    }

    using namespace whiteout::flakes::Shaders;
    switch (gfx.GetApi()) {
    case gfx::GfxApi::Vulkan:
        blitVs_ = gfx.CreateShader(gfx::ShaderStage::Vertex, kBlitVSSpv, sizeof(kBlitVSSpv));
        blitPs_ = gfx.CreateShader(gfx::ShaderStage::Pixel, kBlitPSSpv, sizeof(kBlitPSSpv));
        break;
    case gfx::GfxApi::WebGPU:
        blitVs_ = gfx.CreateShader(gfx::ShaderStage::Vertex, kBlitVSWgsl, sizeof(kBlitVSWgsl));
        blitPs_ = gfx.CreateShader(gfx::ShaderStage::Pixel, kBlitPSWgsl, sizeof(kBlitPSWgsl));
        break;
    case gfx::GfxApi::Metal:
        blitVs_ = gfx.CreateShader(gfx::ShaderStage::Vertex, kBlitVSMtl, sizeof(kBlitVSMtl));
        blitPs_ = gfx.CreateShader(gfx::ShaderStage::Pixel, kBlitPSMtl, sizeof(kBlitPSMtl));
        break;
    default:
        blitVs_ = gfx.CreateShader(gfx::ShaderStage::Vertex, kBlitVS, sizeof(kBlitVS));
        blitPs_ = gfx.CreateShader(gfx::ShaderStage::Pixel, kBlitPS, sizeof(kBlitPS));
        break;
    }

    // Half way in: past the marker's 0 and in front of its 1.
    static constexpr f32 kTriangle[15] = {-1.0f, -1.0f, 0.5f, 0.0f,  1.0f, //
                                          3.0f,  -1.0f, 0.5f, 2.0f,  1.0f, //
                                          -1.0f, 3.0f,  0.5f, 0.0f,  -1.0f};
    triangle_ = gfx.CreateBuffer({.size = sizeof(kTriangle), .usage = gfx::BufferUsage::Vertex}, kTriangle);
    cb_ = gfx.CreateBuffer({
        .size = sizeof(f32) * 4,
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    gfx::SamplerDesc sd;
    sd.addressU = sd.addressV = sd.addressW = gfx::AddressMode::Clamp;
    linear_ = gfx.CreateSampler(sd);
    sd.minFilter = sd.magFilter = gfx::Filter::Point;
    point_ = gfx.CreateSampler(sd);
}

void CmaaService::Shutdown() {
    if (!gfx_)
        return;
    ReleasePipelines();
    ReleaseTargets();
    for (gfx::ShaderHandle* s : {&blitVs_, &blitPs_}) {
        if (*s != gfx::ShaderHandle::Invalid)
            gfx_->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    for (gfx::BufferHandle* b : {&triangle_, &cb_}) {
        if (*b != gfx::BufferHandle::Invalid)
            gfx_->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    for (gfx::SamplerHandle* s : {&point_, &linear_}) {
        if (*s != gfx::SamplerHandle::Invalid)
            gfx_->Destroy(*s);
        *s = gfx::SamplerHandle::Invalid;
    }
    vs_ = nullptr;
    ps_ = {};
    ready_ = false;
    gfx_ = nullptr;
}

void CmaaService::ReleasePipelines() {
    for (gfx::PipelineHandle& p : pso_) {
        if (p != gfx::PipelineHandle::Invalid)
            gfx_->Destroy(p);
        p = gfx::PipelineHandle::Invalid;
    }
    for (gfx::PipelineHandle* p : {&toOutput_, &toScene_}) {
        if (*p != gfx::PipelineHandle::Invalid)
            gfx_->Destroy(*p);
        *p = gfx::PipelineHandle::Invalid;
    }
    sceneFormat_ = gfx::Format::Unknown;
}

void CmaaService::ReleaseTargets() {
    for (gfx::TextureHandle* t : {&work_, &output_, &packed_, &refined_, &combined_, &marker_}) {
        if (*t != gfx::TextureHandle::Invalid)
            gfx_->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    width_ = height_ = 0;
}

bool CmaaService::EnsurePipelines(gfx::Format sceneFormat) {
    if (sceneFormat != sceneFormat_) {
        ReleasePipelines();
        static constexpr gfx::InputElement kSprite[] = {
            {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0},
            {"ATTR", 3, gfx::Format::R32G32_FLOAT, 12},
        };
        gfx::GraphicsPipelineDesc d{};
        d.topology = gfx::PrimitiveTopology::TriangleList;
        d.rasterizer.cull = gfx::CullMode::None;
        d.rasterizer.frontCCW = true;
        d.depthStencil.depthTest = false;
        d.depthStencil.depthWrite = false;
        d.vs = blitVs_;
        d.ps = blitPs_;
        d.dsvFormat = gfx::Format::Unknown;
        d.rtvFormat = workFormat_;
        toOutput_ = gfx_->CreateGraphicsPipeline(d);
        d.rtvFormat = sceneFormat;
        toScene_ = gfx_->CreateGraphicsPipeline(d);

        d.vs = vs_->Handle(0);
        d.inputLayout = kSprite;
        d.pixelStorage = true;
        d.dsvFormat = kMarkerFormat;
        d.depthStencil.depthTest = true;
        for (usize i = 0; i < PassCount; ++i) {
            // Edge0 and Combine set the marker, the other two obey it.
            const bool marks = i == Edge0 || i == Combine;
            d.ps = ps_[i]->Handle(0);
            d.rtvFormat = i == Edge0 ? kPackedFormat : gfx::Format::Unknown;
            d.depthStencil.depthWrite = marks;
            d.depthStencil.depthCompare = marks ? gfx::CompareOp::Always : gfx::CompareOp::LessEqual;
            pso_[i] = gfx_->CreateGraphicsPipeline(d);
        }
        sceneFormat_ = sceneFormat;
    }
    for (gfx::PipelineHandle p : pso_) {
        if (p == gfx::PipelineHandle::Invalid)
            return false;
    }
    return toOutput_ != gfx::PipelineHandle::Invalid && toScene_ != gfx::PipelineHandle::Invalid;
}

bool CmaaService::EnsureTargets(i32 width, i32 height) {
    if (width != width_ || height != height_) {
        ReleaseTargets();
        gfx::TextureDesc d;
        d.width = width;
        d.height = height;
        d.usage = gfx::TextureUsage::ShaderResource | gfx::TextureUsage::RenderTarget |
                  gfx::TextureUsage::Storage;
        d.format = workFormat_;
        work_ = gfx_->CreateTexture(d);
        output_ = gfx_->CreateTexture(d);
        d.format = kEdgeFormat;
        refined_ = gfx_->CreateTexture(d);
        combined_ = gfx_->CreateTexture(d);
        const i32 hw = (width + 1) / 2, hh = (height + 1) / 2;
        packed_ = gfx_->CreateColorTarget(hw, hh, kPackedFormat);
        marker_ = gfx_->CreateDepthTarget(hw, hh, kMarkerFormat);
        width_ = width;
        height_ = height;
    }
    for (gfx::TextureHandle t : {work_, output_, packed_, refined_, combined_, marker_}) {
        if (t == gfx::TextureHandle::Invalid)
            return false;
    }
    return true;
}

void CmaaService::Blit(gfx::IGFXCommandList* cmd, gfx::PipelineHandle pso, gfx::TextureHandle from,
                       gfx::TextureHandle to) {
    cmd->BeginRenderPass(to, gfx::TextureHandle::Invalid, kZero, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(width_), static_cast<f32>(height_), 0, 1});
    cmd->BindPipeline(pso);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, from);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, point_);
    cmd->Draw(3, 0);
    cmd->EndRenderPass();
}

void CmaaService::DrawPass(gfx::IGFXCommandList* cmd, Pass pass, gfx::TextureHandle colour,
                           gfx::TextureHandle edges) {
    cmd->SetViewport({0, 0, static_cast<f32>((width_ + 1) / 2), static_cast<f32>((height_ + 1) / 2), 0, 1});
    cmd->BindPipeline(pso_[pass]);
    cmd->BindVertexBuffer(0, triangle_, kStride);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
    if (colour != gfx::TextureHandle::Invalid)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, colour);
    if (edges != gfx::TextureHandle::Invalid)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 3, edges);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, linear_);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 3, point_);
    cmd->Draw(3, 0);
    cmd->EndRenderPass();
}

bool CmaaService::Run(gfx::IGFXCommandList* cmd, gfx::TextureHandle scene, gfx::Format sceneFormat, i32 width,
                      i32 height) {
    if (!cmd || !ready_ || scene == gfx::TextureHandle::Invalid || width <= 0 || height <= 0 ||
        !EnsurePipelines(sceneFormat) || !EnsureTargets(width, height))
        return false;
    if (void* m = gfx_->MapBuffer(cb_)) {
        const f32 texel[4] = {1.0f / static_cast<f32>(width), 1.0f / static_cast<f32>(height), 0.0f, 0.0f};
        std::memcpy(m, texel, sizeof(texel));
        gfx_->UnmapBuffer(cb_);
    }
    constexpr gfx::TextureHandle kNone = gfx::TextureHandle::Invalid;

    // The last pass writes only the pixels it changes.
    Blit(cmd, toOutput_, scene, output_);

    // Each quad's edges, and the colours the blend will read.
    {
        const gfx::TextureHandle writes[2] = {kNone, work_};
        cmd->SetPassStorage(writes);
        cmd->BeginRenderPass(packed_, marker_, kZero, 0.0f, 0);
        DrawPass(cmd, Edge0, scene, kNone);
    }
    // The edges that stand out among their neighbours.
    {
        cmd->BeginRenderPass(refined_, kNone, kZero, 1.0f, 0);
        cmd->EndRenderPass();
        cmd->SetPassStorage({&refined_, 1});
        cmd->BeginRenderPassLoad(kNone, marker_, 1.0f, 0, /*loadDepth=*/true);
        DrawPass(cmd, Edge1, kNone, packed_);
    }
    // Every pixel's four sides, and the quads with a corner among them.
    {
        const gfx::TextureHandle writes[3] = {kNone, kNone, combined_};
        cmd->SetPassStorage(writes);
        cmd->BeginRenderPassLoad(kNone, marker_, 1.0f, 0, /*loadDepth=*/true);
        DrawPass(cmd, Combine, kNone, refined_);
    }
    // The shapes those corners belong to, blended along.
    {
        const gfx::TextureHandle writes[2] = {kNone, output_};
        cmd->SetPassStorage(writes);
        cmd->BeginRenderPassLoad(kNone, marker_, 1.0f, 0, /*loadDepth=*/true);
        DrawPass(cmd, Process, work_, combined_);
    }
    Blit(cmd, toScene_, output_, scene);
    return true;
}

} // namespace whiteout::flakes::renderer::post_process

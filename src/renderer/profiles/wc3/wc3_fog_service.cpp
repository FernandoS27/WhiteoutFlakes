#include "renderer/profiles/wc3/wc3_fog_service.h"

#include "renderer/bls/bls_cb_layout.h"
#include "renderer/bls/bls_shader_cache.h"
#include "renderer/bls/scoped_cb.h"

namespace whiteout::flakes::renderer::profiles::wc3 {
namespace {

constexpr i32 kVolumetric = 4;
constexpr u32 kSpriteStride = sizeof(f32) * 5;

bool Has(const bls::BlsShader* s, u32 permute) {
    return s && s->PermuteCount() > permute;
}

} // namespace

void Wc3FogService::Init(gfx::IGFXDevice& gfx, bls::BlsShaderCache& cache, gfx::BufferHandle spriteVb,
                         gfx::Format sceneFormat) {
    gfx_ = &gfx;
    sceneFormat_ = sceneFormat;
    spriteVb_ = spriteVb;
    spriteVs_ = cache.Acquire(gfx::ShaderStage::Vertex, "sprite");
    fogPs_ = cache.Acquire(gfx::ShaderStage::Pixel, "fog");
    volumetricVs_ = cache.Acquire(gfx::ShaderStage::Vertex, "volumetricfog");
    volumetricPs_ = cache.Acquire(gfx::ShaderStage::Pixel, "volumetricfog");

    static constexpr f32 kClipTriangle[9] = {-1.0f, -1.0f, 0.0f, 3.0f, -1.0f, 0.0f, -1.0f, 3.0f, 0.0f};
    clipVb_ = gfx_->CreateBuffer({.size = sizeof(kClipTriangle), .usage = gfx::BufferUsage::Vertex},
                                 kClipTriangle);
    cb_ = gfx_->CreateBuffer({
        .size = sizeof(bls::HdPsCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    gfx::SamplerDesc sd;
    sd.minFilter = sd.magFilter = gfx::Filter::Point;
    sd.addressU = sd.addressV = sd.addressW = gfx::AddressMode::Clamp;
    pointClamp_ = gfx_->CreateSampler(sd);
}

void Wc3FogService::Shutdown() {
    if (!gfx_)
        return;
    for (gfx::PipelineHandle& p : pso_) {
        if (p != gfx::PipelineHandle::Invalid)
            gfx_->Destroy(p);
        p = gfx::PipelineHandle::Invalid;
    }
    for (gfx::BufferHandle* b : {&clipVb_, &cb_}) {
        if (*b != gfx::BufferHandle::Invalid)
            gfx_->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    if (pointClamp_ != gfx::SamplerHandle::Invalid)
        gfx_->Destroy(pointClamp_);
    pointClamp_ = gfx::SamplerHandle::Invalid;
    spriteVb_ = gfx::BufferHandle::Invalid;
    spriteVs_ = fogPs_ = volumetricVs_ = volumetricPs_ = nullptr;
    gfx_ = nullptr;
}

bool Wc3FogService::Draws(const bls::FogParams& fog) const {
    if (!gfx_ || fog.mode <= 0 || fog.mode >= static_cast<i32>(pso_.size()))
        return false;
    if (fog.mode == kVolumetric)
        return Has(volumetricVs_, 0) && Has(volumetricPs_, 0);
    return Has(spriteVs_, 0) && Has(fogPs_, static_cast<u32>(fog.mode)) && spriteVb_ != gfx::BufferHandle::Invalid;
}

gfx::PipelineHandle Wc3FogService::Pipeline(i32 mode) {
    gfx::PipelineHandle& pso = pso_[static_cast<usize>(mode)];
    if (pso != gfx::PipelineHandle::Invalid)
        return pso;
    static constexpr gfx::InputElement kSprite[] = {
        {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0},
        {"ATTR", 3, gfx::Format::R32G32_FLOAT, 12},
    };
    static constexpr gfx::InputElement kClip[] = {{"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0}};
    const bool volumetric = mode == kVolumetric;
    gfx::GraphicsPipelineDesc d{};
    d.vs = volumetric ? volumetricVs_->Handle(0) : spriteVs_->Handle(0);
    d.ps = volumetric ? volumetricPs_->Handle(0) : fogPs_->Handle(static_cast<u32>(mode));
    d.inputLayout = volumetric ? std::span<const gfx::InputElement>(kClip) : std::span<const gfx::InputElement>(kSprite);
    d.topology = gfx::PrimitiveTopology::TriangleList;
    d.blend.enable = true;
    d.blend.srcColor = gfx::BlendFactor::SrcAlpha;
    d.blend.dstColor = gfx::BlendFactor::InvSrcAlpha;
    d.blend.srcAlpha = gfx::BlendFactor::Zero;
    d.blend.dstAlpha = gfx::BlendFactor::One;
    d.depthStencil.depthTest = false;
    d.depthStencil.depthWrite = false;
    d.rasterizer.cull = gfx::CullMode::None;
    d.rasterizer.frontCCW = true;
    d.rtvFormat = sceneFormat_;
    // What the WebGPU backend attaches to a pass without a depth of its own.
    d.dsvFormat = gfx::Format::D24_UNORM_S8_UINT;
    pso = gfx_->CreateGraphicsPipeline(d);
    return pso;
}

void Wc3FogService::Run(gfx::IGFXCommandList* cmd, const Wc3FogView& view, gfx::TextureHandle scene) {
    if (!cmd || !Draws(view.fog) || scene == gfx::TextureHandle::Invalid ||
        view.linearDepth == gfx::TextureHandle::Invalid)
        return;
    const gfx::PipelineHandle pso = Pipeline(view.fog.mode);
    if (pso == gfx::PipelineHandle::Invalid)
        return;
    const bool volumetric = view.fog.mode == kVolumetric;
    if (auto cb = bls::ScopedCb<bls::HdPsCb>(gfx_, cb_)) {
        bls::FrameInputs in;
        in.view = view.viewLh;
        in.projection = view.projectionLh;
        in.fog = view.fog;
        // Row 3.z is this pass's strength too: `MaxLinearDensity`, 1 in the
        // game's TerrainZFog and nothing a host sets for the plain styles.
        if (!volumetric)
            in.fog.radialStrength = 1.0f;
        bls::BuildHdPsCb(*cb, in, bls::MatParams{});
    }
    cmd->BeginRenderPassLoad(scene, gfx::TextureHandle::Invalid, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(view.width), static_cast<f32>(view.height), 0, 1});
    cmd->BindPipeline(pso);
    if (volumetric)
        cmd->BindVertexBuffer(0, clipVb_, sizeof(f32) * 3);
    else
        cmd->BindVertexBuffer(0, spriteVb_, kSpriteStride);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 2, cb_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, view.linearDepth);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, pointClamp_);
    cmd->Draw(3, 0);
    cmd->EndRenderPass();
}

} // namespace whiteout::flakes::renderer::profiles::wc3

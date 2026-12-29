#include "renderer/debug/overlay_image_pass.h"

#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/core/render_profile.h"
#include "renderer/core/tonemap_math.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"

#include "compiled_shaders.h"

#include <algorithm>
#include <cstring>
#include <optional>

namespace whiteout::flakes::renderer::debug {

namespace {

struct ImageVertex {
    Vector3f position;
    Vector2f uv;
    Vector2f grid;
};
static_assert(sizeof(ImageVertex) == 28);

/// overlay_image.slang's `OverlayImageData`.
struct ImageCb {
    Matrix44f view;
    Matrix44f projection;
    f32 params[4];
    f32 gridColor[4];
    f32 lut[256][4];
};
static_assert(sizeof(ImageCb) == 64 * 2 + 16 * 2 + 4096);

constexpr f32 kGridLinePx = 1.0f;
/// The vertex buffer's smallest size: four sheets of two triangles.
constexpr i32 kVertexFloor = 24;
/// Anisotropic taps: a sheet seen at a slant in a perspective view.
constexpr u32 kAnisotropy = 8;

} // namespace

bool OverlayImagePass::Init() {
    if (initTried_)
        return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid &&
               cb_ != gfx::BufferHandle::Invalid;
    gfx::IGFXDevice* dev = rs_.Pipeline().Gfx();
    if (!dev)
        return false;
    initTried_ = true;

    using namespace whiteout::flakes::Shaders;
    const auto make = [&](gfx::ShaderStage stage, const u8* dx, usize dxSize, const u8* spv, usize spvSize,
                          const u8* wgsl, usize wgslSize, const u8* mtl, usize mtlSize) {
        switch (dev->GetApi()) {
        case gfx::GfxApi::Vulkan:
            return dev->CreateShader(stage, spv, spvSize);
        case gfx::GfxApi::WebGPU:
            return dev->CreateShader(stage, wgsl, wgslSize);
        case gfx::GfxApi::Metal:
            return dev->CreateShader(stage, mtl, mtlSize);
        default:
            return dev->CreateShader(stage, dx, dxSize);
        }
    };
    vs_ = make(gfx::ShaderStage::Vertex, kOverlayImageVS, sizeof(kOverlayImageVS), kOverlayImageVSSpv,
               sizeof(kOverlayImageVSSpv), kOverlayImageVSWgsl, sizeof(kOverlayImageVSWgsl), kOverlayImageVSMtl,
               sizeof(kOverlayImageVSMtl));
    ps_ = make(gfx::ShaderStage::Pixel, kOverlayImagePS, sizeof(kOverlayImagePS), kOverlayImagePSSpv,
               sizeof(kOverlayImagePSSpv), kOverlayImagePSWgsl, sizeof(kOverlayImagePSWgsl), kOverlayImagePSMtl,
               sizeof(kOverlayImagePSMtl));
    cb_ = dev->CreateBuffer({
        .size = sizeof(ImageCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 256,
    });
    return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid && cb_ != gfx::BufferHandle::Invalid;
}

void OverlayImagePass::EndFrame() {
    if (gfx::IGFXDevice* dev = rs_.Pipeline().Gfx()) {
        scene_.EndFrame(*dev);
        over_.EndFrame(*dev);
    }
}

void OverlayImagePass::Release() {
    gfx::IGFXDevice* dev = rs_.Pipeline().Gfx();
    if (dev) {
        for (const auto& [key, pso] : psos_)
            dev->Destroy(pso);
        dev->Destroy(vs_);
        dev->Destroy(ps_);
        dev->Destroy(cb_);
        scene_.Release(*dev);
        over_.Release(*dev);
    }
    psos_.clear();
    vs_ = gfx::ShaderHandle::Invalid;
    ps_ = gfx::ShaderHandle::Invalid;
    cb_ = gfx::BufferHandle::Invalid;
    initTried_ = false;
    tableBuilt_ = false;
}

gfx::PipelineHandle OverlayImagePass::Pso(const PsoKey& key) {
    for (const auto& [have, pso] : psos_)
        if (have == key)
            return pso;
    // The UV and the grid side by side, read as one TEXCOORD0 (the shader says why).
    static const gfx::InputElement kInput[] = {
        {"POSITION", 0, gfx::Format::R32G32B32_FLOAT, 0},
        {"TEXCOORD", 0, gfx::Format::R32G32B32A32_FLOAT, 12},
    };
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vs_;
    desc.ps = ps_;
    desc.inputLayout = kInput;
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    // Premultiplied by the shader, the grid laid in already.
    desc.blend.enable = true;
    desc.blend.srcColor = gfx::BlendFactor::One;
    desc.blend.dstColor = gfx::BlendFactor::InvSrcAlpha;
    desc.blend.srcAlpha = gfx::BlendFactor::One;
    desc.blend.dstAlpha = gfx::BlendFactor::InvSrcAlpha;
    desc.blend.alphaWrite = !key.maskAlpha;
    // A `Front` sheet writes its depth, so what stands behind it is hidden and
    // the model before it is drawn over it; a `Behind` one writes none, so the
    // model is drawn over it wherever it stands. The host turns it to the eye,
    // so no face is culled.
    desc.depthStencil.depthTest = key.depthTest;
    desc.depthStencil.depthWrite = key.depthWrite;
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    desc.rasterizer.cull = gfx::CullMode::None;
    desc.rasterizer.frontCCW = true;
    desc.rtvFormat = key.rtv;
    for (u32 i = 0; i < key.extraCount; ++i)
        desc.extraRtvFormats[i] = key.extra[i];
    desc.extraRtvCount = key.extraCount;
    desc.extraColorWrite = false;
    desc.dsvFormat = key.dsv;
    const gfx::PipelineHandle pso = rs_.Pipeline().Gfx()->CreateGraphicsPipeline(desc);
    psos_.emplace_back(key, pso);
    return pso;
}

void OverlayImagePass::UpdateTable() {
    RenderPipeline& pipeline = rs_.Pipeline();
    const core::DisplayCurve curve = pipeline.FrameDisplayCurve();
    Table want;
    // The lines' rule (DebugRenderer::RenderSceneOverlay): a display colour as
    // it is, unless a tonemap follows.
    want.tonemapped = pipeline.SceneIsTonemapped() && curve.exposure > 0.0f;
    if (want.tonemapped) {
        want.kind = static_cast<u8>(curve.kind);
        want.exposure = curve.exposure;
        want.sc2Operator = curve.sc2Operator;
        want.sc2WhitePoint = curve.sc2WhitePoint;
        if (curve.sc2Grade)
            want.sc2Grade = curve.sc2Grade->grade;
        want.sc2SceneLinear = curve.sc2SceneLinear;
    }
    if (tableBuilt_ && want == table_)
        return;
    table_ = want;
    tableBuilt_ = true;
    for (u32 i = 0; i < 256; ++i) {
        f32 rgb[3] = {static_cast<f32>(i) / 255.0f, static_cast<f32>(i) / 255.0f, static_cast<f32>(i) / 255.0f};
        // Dimmed at the top as a mark is: white needs a scene value the bloom
        // takes for light.
        if (want.tonemapped)
            core::HdrMarkColorFor(curve, rgb);
        std::copy(rgb, rgb + 3, lut_[i]);
    }
}

void OverlayImagePass::Render(OverlayDepth depth) {
    const std::vector<OverlayImage>& images = rs_.Scene().Overlay().Images();
    std::vector<ImageVertex> vertices;
    std::vector<const OverlayImage*> drawn;
    const auto take = [&](OverlayDepth kind) {
        for (const OverlayImage& image : images) {
            if (image.depth != kind || image.texture == gfx::TextureHandle::Invalid)
                continue;
            // Two triangles, 0-1-2 and 0-2-3.
            for (const u32 c : {0u, 1u, 2u, 0u, 2u, 3u})
                vertices.push_back({image.corners[c], image.uv[c], image.grid[c]});
            drawn.push_back(&image);
        }
    };
    if (depth == OverlayDepth::Always) {
        take(OverlayDepth::Always);
    } else {
        take(OverlayDepth::Behind);
        take(OverlayDepth::Front);
    }
    if (drawn.empty() || !Init())
        return;

    RenderPipeline& pipeline = rs_.Pipeline();
    gfx::IGFXDevice* dev = pipeline.Gfx();
    gfx::IGFXCommandList* cmd = dev->GetImmediateContext();
    PsoKey key;
    key.rtv = pipeline.SceneTargetFormat();
    key.extraCount = pipeline.SceneExtraRtvFormats(key.extra);
    key.dsv = pipeline.DepthStencilFormat();
    key.maskAlpha = pipeline.ActiveProfile().Bloom() == core::BloomRule::D3;
    const auto psoOf = [&](OverlayDepth kind) {
        key.depthTest = kind != OverlayDepth::Always;
        key.depthWrite = kind == OverlayDepth::Front;
        return Pso(key);
    };
    UpdateTable();

    StreamVertexBuffer& buffer = depth == OverlayDepth::Always ? over_ : scene_;
    const auto copy = [&](ImageVertex* to) {
        std::memcpy(to, vertices.data(), sizeof(ImageVertex) * vertices.size());
    };
    if (!buffer.Upload<ImageVertex>(*dev, static_cast<i32>(vertices.size()), kVertexFloor, copy))
        return;

    const f32 aspect =
        pipeline.Height() > 0 ? static_cast<f32>(pipeline.Width()) / static_cast<f32>(pipeline.Height()) : 1.0f;
    const Matrix44f view = pipeline.FrameCamera().GetViewMatrix().transpose();
    const Matrix44f projection = pipeline.FrameCamera().ProjectionRH(aspect).transpose();
    const gfx::SamplerHandle sampler = rs_.Samplers().WrapVariant(static_cast<u32>(assets::WrapMode::ClampClamp), kAnisotropy);
    cmd->BindVertexBuffer(0, buffer.Handle(), sizeof(ImageVertex));
    std::optional<OverlayDepth> bound;
    for (usize i = 0; i < drawn.size(); ++i) {
        const OverlayImage& image = *drawn[i];
        if (bound != image.depth) {
            const gfx::PipelineHandle pso = psoOf(image.depth);
            if (pso == gfx::PipelineHandle::Invalid)
                break;
            cmd->BindPipeline(pso);
            bound = image.depth;
        }
        auto* cb = static_cast<ImageCb*>(dev->MapBuffer(cb_));
        if (!cb)
            break;
        cb->view = view;
        cb->projection = projection;
        cb->params[0] = std::clamp(image.opacity, 0.0f, 1.0f);
        cb->params[1] = static_cast<f32>(image.gridMajor);
        cb->params[2] = kGridLinePx;
        cb->params[3] = 0.0f;
        cb->gridColor[0] = image.gridColor.x;
        cb->gridColor[1] = image.gridColor.y;
        cb->gridColor[2] = image.gridColor.z;
        cb->gridColor[3] = image.gridColor.w;
        std::memcpy(cb->lut, lut_, sizeof(lut_));
        dev->UnmapBuffer(cb_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, cb_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, image.texture);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 0, sampler);
        cmd->Draw(6, static_cast<u32>(i * 6));
    }
}

} // namespace whiteout::flakes::renderer::debug

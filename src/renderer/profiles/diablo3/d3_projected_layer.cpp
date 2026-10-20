#include "renderer/profiles/diablo3/d3_projected_layer.h"
#include "compiled_shaders.h"
#include "io/d3/d3_types.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/profiles/diablo3/diablo3_profile.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"

#include <cmath>

namespace whiteout::flakes::renderer::profiles::diablo3 {

namespace {

// d3_projected.slang's D3ProjectedCB.
struct D3ProjectedCb {
    Matrix44f viewProj;
    Matrix44f layerViewProj;
    Vector4f centre;
    Vector4f halfRight;
    Vector4f halfUp;
};
static_assert(sizeof(D3ProjectedCb) == 176, "matches D3ProjectedCB");

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

} // namespace

D3Projector D3ProjectorAt(const Vector3f& focus, f32 groundZ) {
    constexpr f32 s = Diablo3Profile::kD3UnitsToRendererUnits;
    // W `dword_16CA220/224`: after the look-at the eye moves 10 back along both
    // axes (rotated by a yaw that is 0 outside two arenas), and the box with it.
    const Vector3f c = {focus.x - 10.0f * s, focus.y - 10.0f * s, groundZ};
    // `Mat44_LookAtRH` (W:0x54ECD0) down -Z with up (-h,-h,0), h = sqrt(1/2):
    // right = up x back, up' = back x right.
    const f32 h = std::sqrt(0.5f);
    const Vector3f back = {0.0f, 0.0f, 1.0f};
    const Vector3f right = {-h, h, 0.0f};
    const Vector3f up = {-h, -h, 0.0f};

    D3Projector p;
    p.eye = {c.x, c.y, c.z + 500.0f * s};
    Matrix44f& v = p.view;
    v = Matrix44f::identity();
    const Vector3f axes[3] = {right, up, back};
    for (u32 k = 0; k < 3; ++k) {
        v.data[0][k] = axes[k].x;
        v.data[1][k] = axes[k].y;
        v.data[2][k] = axes[k].z;
        v.data[3][k] = -Dot(axes[k], p.eye);
    }

    // `Mat44_OrthoRH` (W:0x54EB20): 144 high at aspect 1.25, the view's depth
    // -1000..+1000 onto 1..0 (m22 = -1/2000, m32 = 0.5 in the game's units).
    const f32 width = 144.0f * 1.25f * s;
    const f32 height = 144.0f * s;
    const f32 zn = -1000.0f * s;
    const f32 zf = 1000.0f * s;
    Matrix44f& o = p.projection;
    o = Matrix44f::identity();
    o.data[0][0] = 2.0f / width;
    o.data[1][1] = 2.0f / height;
    o.data[2][2] = 1.0f / (zn - zf);
    o.data[3][2] = zn / (zn - zf);

    p.centre = c;
    p.halfRight = {right.x * width * 0.5f, right.y * width * 0.5f, 0.0f};
    p.halfUp = {up.x * height * 0.5f, up.y * height * 0.5f, 0.0f};
    return p;
}

void D3ProjectedLayer::Init() {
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
#define WDX_D3PL_BLOB(name)                                                                        \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_D3PL_BLOB(D3ProjectedLayerVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_D3PL_BLOB(D3ProjectedLayerPS));
#undef WDX_D3PL_BLOB

    cb_ = gfxDev->CreateBuffer({
        .size = sizeof(D3ProjectedCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    // Engine format 0, the 8-bit colour the scene targets use.
    color_ = gfxDev->CreateTexture({
        .width = static_cast<i32>(kSize),
        .height = static_cast<i32>(kSize),
        .format = gfx::Format::R8G8B8A8_UNORM,
        .usage = gfx::TextureUsage::RenderTarget | gfx::TextureUsage::ShaderResource,
    });
}

void D3ProjectedLayer::ReleaseGpu() {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (gfxDev) {
        if (pso_ != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso_);
        for (gfx::ShaderHandle s : {vs_, ps_})
            if (s != gfx::ShaderHandle::Invalid)
                gfxDev->Destroy(s);
        if (cb_ != gfx::BufferHandle::Invalid)
            gfxDev->Destroy(cb_);
        for (gfx::TextureHandle t : {color_, depth_})
            if (t != gfx::TextureHandle::Invalid)
                gfxDev->Destroy(t);
    }
    pso_ = gfx::PipelineHandle::Invalid;
    vs_ = ps_ = gfx::ShaderHandle::Invalid;
    cb_ = gfx::BufferHandle::Invalid;
    color_ = depth_ = gfx::TextureHandle::Invalid;
    depthFormat_ = gfx::Format::Unknown;
    initTried_ = false;
}

bool D3ProjectedLayer::IsAvailable() const {
    return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid &&
           cb_ != gfx::BufferHandle::Invalid && color_ != gfx::TextureHandle::Invalid;
}

bool D3ProjectedLayer::Begin(gfx::IGFXCommandList* cmd, gfx::Format depthFormat) {
    Init();
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!cmd || !gfxDev || !IsAvailable())
        return false;
    if (depth_ == gfx::TextureHandle::Invalid || depthFormat_ != depthFormat) {
        if (depth_ != gfx::TextureHandle::Invalid)
            gfxDev->Destroy(depth_);
        depth_ = gfxDev->CreateTexture({
            .width = static_cast<i32>(kSize),
            .height = static_cast<i32>(kSize),
            .format = depthFormat,
            .usage = gfx::TextureUsage::DepthStencil,
        });
        depthFormat_ = depthFormat;
        if (depth_ == gfx::TextureHandle::Invalid)
            return false;
    }
    const f32 clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    cmd->BeginRenderPass(color_, depth_, clear, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(kSize), static_cast<f32>(kSize), 0, 1});
    return true;
}

void D3ProjectedLayer::End(gfx::IGFXCommandList* cmd) {
    if (cmd)
        cmd->EndRenderPass();
}

void D3ProjectedLayer::Composite(gfx::IGFXCommandList* cmd, const Matrix44f& viewProj,
                                 const D3Projector& p, gfx::Format rtv, u32 extraCount,
                                 const gfx::Format* extra, gfx::Format dsv) {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!cmd || !gfxDev || !IsAvailable())
        return;
    extraCount = extraCount > 3 ? 3 : extraCount;
    bool same = pso_ != gfx::PipelineHandle::Invalid && psoRtv_ == rtv && psoDsv_ == dsv &&
                psoExtraCount_ == extraCount;
    for (u32 i = 0; same && i < extraCount; ++i)
        same = psoExtra_[i] == extra[i];
    if (!same) {
        if (pso_ != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso_);
        gfx::GraphicsPipelineDesc d{};
        d.vs = vs_;
        d.ps = ps_;
        d.topology = gfx::PrimitiveTopology::TriangleList;
        // The composite's pass state: ADD of ONE and SRCALPHA, the alpha (the
        // bloom mask) left alone, LESSEQUAL with no depth write.
        d.blend.enable = true;
        d.blend.srcColor = gfx::BlendFactor::One;
        d.blend.dstColor = gfx::BlendFactor::SrcAlpha;
        d.blend.opColor = gfx::BlendOp::Add;
        d.blend.srcAlpha = gfx::BlendFactor::Zero;
        d.blend.dstAlpha = gfx::BlendFactor::One;
        d.blend.alphaWrite = false;
        d.extraColorWrite = false;
        d.depthStencil.depthTest = true;
        d.depthStencil.depthWrite = false;
        d.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
        d.rasterizer.cull = gfx::CullMode::None;
        // The engine redraws the floor's own triangles, so the test meets equal
        // depths; the grid is lines drawn through another matrix, so the box
        // is pulled just in front of it to stand in for the same surface.
        d.rasterizer.depthBias = -16;
        d.rasterizer.slopeScaledDepthBias = -2.0f;
        d.rtvFormat = rtv;
        d.extraRtvCount = extraCount;
        for (u32 i = 0; i < extraCount; ++i)
            d.extraRtvFormats[i] = extra[i];
        d.dsvFormat = dsv;
        pso_ = gfxDev->CreateGraphicsPipeline(d);
        psoRtv_ = rtv;
        psoDsv_ = dsv;
        psoExtraCount_ = extraCount;
        for (u32 i = 0; i < extraCount; ++i)
            psoExtra_[i] = extra[i];
        if (pso_ == gfx::PipelineHandle::Invalid)
            return;
    }
    if (auto* c = static_cast<D3ProjectedCb*>(gfxDev->MapBuffer(cb_))) {
        c->viewProj = viewProj.transpose();
        c->layerViewProj = (p.view * p.projection).transpose();
        c->centre = {p.centre.x, p.centre.y, p.centre.z, 1.0f};
        c->halfRight = {p.halfRight.x, p.halfRight.y, p.halfRight.z, 0.0f};
        c->halfUp = {p.halfUp.x, p.halfUp.y, p.halfUp.z, 0.0f};
        gfxDev->UnmapBuffer(cb_);
    }
    cmd->BindPipeline(pso_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, cb_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, color_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1, core_.Get(io::D3CoreTexture::PmaMask));
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, rs_.Samplers().WrapVariant(0u));
    cmd->BindSampler(gfx::ShaderStage::Pixel, 1, rs_.Samplers().WrapVariant(0x3u));
    cmd->Draw(6, 0);
    // The layer is a render target again next frame.
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, gfx::TextureHandle::Invalid);
}

} // namespace whiteout::flakes::renderer::profiles::diablo3

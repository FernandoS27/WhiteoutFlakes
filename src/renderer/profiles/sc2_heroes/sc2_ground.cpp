#include "sc2_ground.h"

#include "compiled_shaders.h"
#include "renderer/depth_copy/depth_copy_service.h"

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes::renderer::profiles::sc2_heroes {
namespace {

// Mirrors Sc2GroundCB in sc2_ground.slang.
struct GroundConstants {
    Matrix44f viewProj;
    Vector4f plane;
    Vector4f lens;
    Vector4f size;
    Vector4f normal;
    Vector4f ambient;
    Vector4f key;
    Vector4f rest;
};
static_assert(sizeof(GroundConstants) == 176, "GroundConstants must match Sc2GroundCB");

Vector4f Xyz0(const Vector3f& v) {
    return {v.x, v.y, v.z, 0.0f};
}

} // namespace

Vector4f Sc2GroundLens(const Matrix44f& view, const Matrix44f& proj, const Vector3f& eye, f32 height) {
    // How much the world's height changes along the view's right, its up and
    // its depth.
    const f32 right = view.data[2][0], up = view.data[2][1], depth = DepthCopyViewAxis(view, proj, eye).z;
    const f32 below = height - eye.z;
    const f32 px = proj.data[0][0], py = proj.data[1][1];
    if (proj.data[3][3] != 0.0f)
        return {-right / (px * depth), -up / (py * depth),
                (below + right * proj.data[3][0] / px + up * proj.data[3][1] / py) / depth, 1.0f};
    const f32 sign = proj.data[2][3];
    return {right / (px * below), up / (py * below),
            (depth - sign * (right * proj.data[2][0] / px + up * proj.data[2][1] / py)) / below, 0.0f};
}

void Sc2Ground::Init(gfx::IGFXDevice& gfx, gfx::GfxApi api) {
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
#define WDX_SC2_GROUND_BLOB(name)                                                                  \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_SC2_GROUND_BLOB(Sc2GroundVS));
    psPrepass_ = mk(gfx::ShaderStage::Pixel, WDX_SC2_GROUND_BLOB(Sc2GroundPrepassPS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_SC2_GROUND_BLOB(Sc2GroundPS));
#undef WDX_SC2_GROUND_BLOB
    cb_ = gfx_->CreateBuffer({
        .size = sizeof(GroundConstants),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    if (vs_ == gfx::ShaderHandle::Invalid || psPrepass_ == gfx::ShaderHandle::Invalid ||
        ps_ == gfx::ShaderHandle::Invalid)
        std::fprintf(stderr, "[sc2] ground disabled: missing shader\n");
}

void Sc2Ground::Shutdown() {
    if (!gfx_)
        return;
    for (Pipeline* p : {&prepass_, &scene_}) {
        if (p->pso != gfx::PipelineHandle::Invalid)
            gfx_->Destroy(p->pso);
        *p = {};
    }
    for (gfx::ShaderHandle* s : {&vs_, &psPrepass_, &ps_}) {
        if (*s != gfx::ShaderHandle::Invalid)
            gfx_->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    if (cb_ != gfx::BufferHandle::Invalid)
        gfx_->Destroy(cb_);
    cb_ = gfx::BufferHandle::Invalid;
    gfx_ = nullptr;
}

void Sc2Ground::DrawPrepass(gfx::IGFXCommandList* cmd, const Sc2GroundView& view, const Target& target) {
    DrawWith(cmd, view, target, prepass_, psPrepass_, false);
}

void Sc2Ground::Draw(gfx::IGFXCommandList* cmd, const Sc2GroundView& view, const Target& target) {
    DrawWith(cmd, view, target, scene_, ps_, true);
}

void Sc2Ground::DrawWith(gfx::IGFXCommandList* cmd, const Sc2GroundView& view, const Target& target, Pipeline& kept,
                         gfx::ShaderHandle ps, bool scene) {
    if (!cmd || !gfx_ || vs_ == gfx::ShaderHandle::Invalid || ps == gfx::ShaderHandle::Invalid)
        return;
    if (kept.pso == gfx::PipelineHandle::Invalid || !(kept.target == target)) {
        if (kept.pso != gfx::PipelineHandle::Invalid)
            gfx_->Destroy(kept.pso);
        gfx::GraphicsPipelineDesc d{};
        d.vs = vs_;
        d.ps = ps;
        d.topology = gfx::PrimitiveTopology::TriangleList;
        // Over the background as a factor. The other attachments never blend.
        if (scene)
            d.blend = {.enable = true,
                       .srcColor = gfx::BlendFactor::Zero,
                       .dstColor = gfx::BlendFactor::SrcColor,
                       .srcAlpha = gfx::BlendFactor::Zero,
                       .dstAlpha = gfx::BlendFactor::One};
        d.depthStencil.depthTest = true;
        d.depthStencil.depthWrite = true;
        d.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
        d.rasterizer.cull = gfx::CullMode::None;
        d.rtvFormat = target.color;
        d.extraRtvCount = target.extraCount;
        d.independentBlend = true; // Direct3D blends every target like the first otherwise
        for (u32 i = 0; i < 3; ++i)
            d.extraRtvFormats[i] = target.extra[i];
        d.dsvFormat = target.depth;
        kept.pso = gfx_->CreateGraphicsPipeline(d);
        kept.target = target;
        if (kept.pso == gfx::PipelineHandle::Invalid)
            return;
    }
    if (auto* c = static_cast<GroundConstants*>(gfx_->MapBuffer(cb_))) {
        c->viewProj = view.viewProj.transpose();
        c->plane = {view.center.x, view.center.y, view.center.z, view.halfExtent};
        c->lens = view.lens;
        c->size = {static_cast<f32>(view.width), static_cast<f32>(view.height), 0.0f, 0.0f};
        c->normal = view.normal;
        c->ambient = {view.ambient.x, view.ambient.y, view.ambient.z, std::max(view.aoDistance, 1e-3f)};
        c->key = Xyz0(view.key);
        c->rest = Xyz0(view.rest);
        gfx_->UnmapBuffer(cb_);
    }
    cmd->BindPipeline(kept.pso);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, cb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
    if (scene)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, view.mask);
    cmd->Draw(6, 0);
}

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes

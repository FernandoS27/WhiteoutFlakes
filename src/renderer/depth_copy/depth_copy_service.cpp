#include "renderer/depth_copy/depth_copy_service.h"

#include "compiled_shaders.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes::renderer {
namespace {

// Mirrors GroundMarkCB in depth_copy.slang.
struct GroundMarkConstants {
    Matrix44f viewProj;
    f32 plane[4] = {}; // .x height, .y half extent
    f32 color[4] = {};
};

// The terrain's stencil mark (M2_FLAGS_RE.md §5.1), and a plane wide enough to
// reach the far clip from any viewer camera.
constexpr u32 kGroundStencilMark = 0x02;
constexpr f32 kGroundMarkExtent = 1.0e6f;

} // namespace

Vector4f DepthCopyViewAxis(const Matrix44f& view, const Matrix44f& proj, const Vector3f& cameraPos) {
    // +z_view for a left-handed view, -z_view for a right-handed one.
    const f32 sign = proj.data[2][2] < 0.0f ? -1.0f : 1.0f;
    Vector3f f{view.data[0][2] * sign, view.data[1][2] * sign, view.data[2][2] * sign};
    const f32 len = std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z);
    if (len > 0.0f)
        f = {f.x / len, f.y / len, f.z / len};
    return {f.x, f.y, f.z, -(f.x * cameraPos.x + f.y * cameraPos.y + f.z * cameraPos.z)};
}

DepthCopyConstants MakeDepthCopyConstants(const Matrix44f& view, const Matrix44f& proj,
                                          const Vector3f& cameraPos, bool ground, f32 groundZ,
                                          i32 width, i32 height) {
    DepthCopyConstants c;
    c.proj[0] = proj.data[2][2];
    c.proj[1] = proj.data[3][2];
    c.proj[2] = proj.data[2][3];
    c.proj[3] = proj.data[3][3];
    c.invViewProj = Matrix44f::inverse(view * proj).transpose();
    const Vector4f axis = DepthCopyViewAxis(view, proj, cameraPos);
    const Vector3f f{axis.x, axis.y, axis.z};
    c.cameraPos[0] = cameraPos.x;
    c.cameraPos[1] = cameraPos.y;
    c.cameraPos[2] = cameraPos.z;
    c.cameraPos[3] = ground ? 1.0f : 0.0f;
    c.cameraForward[0] = f.x;
    c.cameraForward[1] = f.y;
    c.cameraForward[2] = f.z;
    c.cameraForward[3] = groundZ;
    c.viewport[0] = static_cast<f32>(width);
    c.viewport[1] = static_cast<f32>(height);
    return c;
}

f32 LinearDepthFromDevice(const DepthCopyConstants& c, f32 d) {
    return std::fabs((c.proj[1] - d * c.proj[3]) / (d * c.proj[2] - c.proj[0]));
}

void DepthCopyService::Init(gfx::IGFXDevice& gfx, gfx::GfxApi api) {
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
#define WDX_DEPTH_COPY_BLOB(name)                                                                  \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_DEPTH_COPY_BLOB(DepthCopyVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_DEPTH_COPY_BLOB(DepthCopyPS));
    markVs_ = mk(gfx::ShaderStage::Vertex, WDX_DEPTH_COPY_BLOB(GroundMarkVS));
    markPs_ = mk(gfx::ShaderStage::Pixel, WDX_DEPTH_COPY_BLOB(GroundMarkPS));
#undef WDX_DEPTH_COPY_BLOB
    cb_ = gfx_->CreateBuffer({
        .size = sizeof(DepthCopyConstants),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    markCb_ = gfx_->CreateBuffer({
        .size = sizeof(GroundMarkConstants),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    if (!IsReady())
        std::fprintf(stderr, "[depth-copy] disabled: missing shader, nothing will draw soft\n");
}

void DepthCopyService::Shutdown() {
    if (!gfx_)
        return;
    if (pso_ != gfx::PipelineHandle::Invalid)
        gfx_->Destroy(pso_);
    pso_ = gfx::PipelineHandle::Invalid;
    for (const MarkPso& m : markPsos_)
        gfx_->Destroy(m.pso);
    markPsos_.clear();
    for (const NormalPso& n : normalPsos_)
        gfx_->Destroy(n.pso);
    normalPsos_.clear();
    for (gfx::ShaderHandle* s : {&vs_, &ps_, &markVs_, &markPs_}) {
        if (*s != gfx::ShaderHandle::Invalid)
            gfx_->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    for (gfx::BufferHandle* b : {&cb_, &markCb_}) {
        if (*b != gfx::BufferHandle::Invalid)
            gfx_->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    gfx_ = nullptr;
}

bool DepthCopyService::Run(gfx::IGFXCommandList* cmd, gfx::TextureHandle depth,
                           gfx::TextureHandle dst, const DepthCopyConstants& constants) {
    if (!cmd || !IsReady() || depth == gfx::TextureHandle::Invalid ||
        dst == gfx::TextureHandle::Invalid)
        return false;
    if (pso_ == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc d{};
        d.vs = vs_;
        d.ps = ps_;
        d.topology = gfx::PrimitiveTopology::TriangleList;
        d.blend.enable = false;
        d.depthStencil.depthTest = false;
        d.depthStencil.depthWrite = false;
        d.rasterizer.cull = gfx::CullMode::None;
        d.rasterizer.frontCCW = true;
        // Its pass binds the copy alone: the depth is read, not attached.
        d.rtvFormat = gfx::Format::R32_FLOAT;
        pso_ = gfx_->CreateGraphicsPipeline(d);
        if (pso_ == gfx::PipelineHandle::Invalid)
            return false;
    }
    if (void* p = gfx_->MapBuffer(cb_)) {
        std::memcpy(p, &constants, sizeof(constants));
        gfx_->UnmapBuffer(cb_);
    }

    const f32 far[4] = {1.0e5f, 0.0f, 0.0f, 0.0f};
    cmd->BeginRenderPass(dst, gfx::TextureHandle::Invalid, far, 1.0f, 0);
    cmd->SetViewport({0, 0, constants.viewport[0], constants.viewport[1], 0, 1});
    cmd->BindPipeline(pso_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, depth);
    cmd->Draw(3, 0);
    // The depth goes straight back to being the scene's attachment.
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, gfx::TextureHandle::Invalid);
    cmd->EndRenderPass();
    return true;
}

void DepthCopyService::MarkGround(gfx::IGFXCommandList* cmd, const Matrix44f& viewProj,
                                  f32 groundZ, const DepthCopySceneTarget& target) {
    if (!cmd || !gfx_ || markVs_ == gfx::ShaderHandle::Invalid ||
        markPs_ == gfx::ShaderHandle::Invalid)
        return;
    gfx::PipelineHandle markPso = gfx::PipelineHandle::Invalid;
    for (const MarkPso& m : markPsos_)
        if (m.target == target)
            markPso = m.pso;
    if (markPso == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc d{};
        d.vs = markVs_;
        d.ps = markPs_;
        d.topology = gfx::PrimitiveTopology::TriangleList;
        d.blend.colorWrite = false;
        d.blend.alphaWrite = false;
        d.extraColorWrite = false;
        // Behind anything nearer, as the terrain's own depth test puts it, and
        // over whatever mark a surface under the ground left.
        d.depthStencil.depthTest = true;
        d.depthStencil.depthWrite = false;
        d.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
        d.depthStencil.stencilTest = true;
        d.depthStencil.stencilCompare = gfx::CompareOp::Always;
        d.depthStencil.stencilPass = gfx::StencilOp::Replace;
        d.rasterizer.cull = gfx::CullMode::None;
        d.rtvFormat = target.rtv;
        d.extraRtvCount = target.extraCount;
        for (u32 i = 0; i < 3; ++i)
            d.extraRtvFormats[i] = target.extra[i];
        d.dsvFormat = target.dsv;
        markPso = gfx_->CreateGraphicsPipeline(d);
        if (markPso == gfx::PipelineHandle::Invalid)
            return;
        markPsos_.push_back({target, markPso});
    }
    if (auto* c = static_cast<GroundMarkConstants*>(gfx_->MapBuffer(markCb_))) {
        *c = GroundMarkConstants{};
        c->viewProj = viewProj.transpose();
        c->plane[0] = groundZ;
        c->plane[1] = kGroundMarkExtent;
        gfx_->UnmapBuffer(markCb_);
    }
    cmd->BindPipeline(markPso);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, markCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, markCb_);
    cmd->SetStencilRef(kGroundStencilMark);
    cmd->Draw(6, 0);
}

void DepthCopyService::GroundNormal(gfx::IGFXCommandList* cmd, const Matrix44f& viewProj,
                                    f32 groundZ, const Vector4f& packed, gfx::Format rtv,
                                    gfx::Format dsv) {
    if (!cmd || !gfx_ || markVs_ == gfx::ShaderHandle::Invalid ||
        markPs_ == gfx::ShaderHandle::Invalid)
        return;
    gfx::PipelineHandle normalPso = gfx::PipelineHandle::Invalid;
    for (const NormalPso& n : normalPsos_)
        if (n.rtv == rtv && n.dsv == dsv)
            normalPso = n.pso;
    if (normalPso == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc d{};
        d.vs = markVs_;
        d.ps = markPs_;
        d.topology = gfx::PrimitiveTopology::TriangleList;
        // Over the models' normals wherever the ground is nearer, as the depth copy puts it.
        d.depthStencil.depthTest = true;
        d.depthStencil.depthWrite = false;
        d.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
        d.rasterizer.cull = gfx::CullMode::None;
        d.rtvFormat = rtv;
        d.dsvFormat = dsv;
        normalPso = gfx_->CreateGraphicsPipeline(d);
        if (normalPso == gfx::PipelineHandle::Invalid)
            return;
        normalPsos_.push_back({rtv, dsv, normalPso});
    }
    if (auto* c = static_cast<GroundMarkConstants*>(gfx_->MapBuffer(markCb_))) {
        c->viewProj = viewProj.transpose();
        c->plane[0] = groundZ;
        c->plane[1] = kGroundMarkExtent;
        c->color[0] = packed.x;
        c->color[1] = packed.y;
        c->color[2] = packed.z;
        c->color[3] = packed.w;
        gfx_->UnmapBuffer(markCb_);
    }
    cmd->BindPipeline(normalPso);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, markCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, markCb_);
    cmd->Draw(6, 0);
}

} // namespace whiteout::flakes::renderer

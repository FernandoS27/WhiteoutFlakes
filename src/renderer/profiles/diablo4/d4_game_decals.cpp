#include "renderer/profiles/diablo4/d4_game_decals.h"

#include "renderer/particle/output/particle_draw.h"
#include "renderer/profiles/diablo4/d4_game_gbuffer.h"
#include "renderer/profiles/diablo4/d4_retail_programs.h"

#include "compiled_shaders.h"

#include <cstring>
#include <tuple>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {

// A mark's two bits: 0 a decal's box holds the surface, 1 the mark's own.
constexpr u8 kInBox = 0x1, kSettled = 0x2;

struct GroundCb {
    Vector4f plane, projectionX, projectionY, projectionZ, size;
};

Matrix44f BoxToWorld(const particle::D4GameDecal& d) {
    Matrix44f m = Matrix44f::identity();
    for (u32 c = 0; c < 3; ++c) {
        m.data[0][c] = d.world[c].x;
        m.data[1][c] = d.world[c].y;
        m.data[2][c] = d.world[c].z;
        m.data[3][c] = d.world[c].w;
    }
    return m;
}

template <class T>
bool Write(gfx::IGFXDevice& dev, gfx::BufferHandle b, const T& rows) {
    void* p = dev.MapBuffer(b);
    if (!p)
        return false;
    std::memcpy(p, &rows, sizeof(rows));
    dev.UnmapBuffer(b);
    return true;
}

} // namespace

bool D4DecalBoxes::Key::operator<(const Key& o) const {
    const auto tie = [](const Key& k) {
        return std::tie(k.step, k.targets.rtv, k.targets.dsv, k.targets.extraCount, k.targets.extra[0],
                        k.targets.extra[1], k.targets.extra[2]);
    };
    return tie(*this) < tie(o);
}

bool D4DecalBoxes::Init() {
    if (initTried_)
        return cb_ != gfx::BufferHandle::Invalid && vsBox_ != gfx::ShaderHandle::Invalid;
    auto* dev = device_();
    if (!dev)
        return false;
    initTried_ = true;
    using namespace whiteout::flakes::Shaders;
    vsBox_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Vertex, WDX_D4_FLAKES_BLOBS(D4DecalBoxVS));
    vsScreen_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Vertex, WDX_D4_FLAKES_BLOBS(D4GameScreenVS));
    ps_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameMarkPS));
    // Corner k: x, y and z by its bits, the record's other elements zero.
    std::array<u8, 8 * kD4VertexStride> corners{};
    for (u32 k = 0; k < 8; ++k) {
        const f32 at[3] = {k & 1 ? 1.0f : -1.0f, k & 2 ? 1.0f : -1.0f, k & 4 ? 1.0f : -1.0f};
        std::memcpy(corners.data() + k * kD4VertexStride, at, sizeof(at));
    }
    constexpr u32 kFaces[kIndices] = {0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5, 0, 1, 5, 0, 5, 4,
                                      2, 6, 7, 2, 7, 3, 0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6};
    vb_ = dev->CreateBuffer({.size = corners.size(), .usage = gfx::BufferUsage::Vertex}, corners.data());
    ib_ = dev->CreateBuffer({.size = sizeof(kFaces), .usage = gfx::BufferUsage::Index}, kFaces);
    cb_ = dev->CreateBuffer({.size = sizeof(Matrix44f),
                             .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
                             .ringSlotsHint = 2048});
    return cb_ != gfx::BufferHandle::Invalid && vsBox_ != gfx::ShaderHandle::Invalid;
}

void D4DecalBoxes::ReleaseGpu() {
    auto* dev = device_();
    if (!dev || !initTried_)
        return;
    for (auto& [key, pso] : pipelines_)
        dev->Destroy(pso);
    pipelines_.clear();
    for (gfx::BufferHandle* b : {&vb_, &ib_, &cb_}) {
        dev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    for (gfx::ShaderHandle* s : {&vsBox_, &vsScreen_, &ps_}) {
        dev->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    initTried_ = false;
}

gfx::PipelineHandle D4DecalBoxes::PipelineFor(Step step, const D4ParticleTargets& targets) {
    const Key key{step, targets};
    if (const auto it = pipelines_.find(key); it != pipelines_.end())
        return it->second;
    const gfx::InputElement corner[] = {{.semantic = "POSITION", .format = gfx::Format::R32G32B32_FLOAT}};
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = step == Step::Clear ? vsScreen_ : vsBox_;
    desc.ps = ps_;
    if (step != Step::Clear) {
        desc.inputLayout = corner;
        desc.inputSlotStrides[0] = kD4VertexStride;
    }
    desc.rtvFormat = targets.rtv;
    desc.extraRtvCount = targets.extraCount;
    for (u32 i = 0; i < gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments; ++i)
        desc.extraRtvFormats[i] = targets.extra[i];
    desc.dsvFormat = targets.dsv;
    desc.blend.colorWrite = desc.blend.alphaWrite = false;
    // Both faces: each turns bit 0 over, so what is left is their parity.
    desc.rasterizer.cull = gfx::CullMode::None;
    gfx::DepthStencilDesc& ds = desc.depthStencil;
    ds.depthWrite = false;
    ds.stencilTest = true;
    switch (step) {
    case Step::Count:
    case Step::CountApart:
        // The count is odd where the depth lies between the two faces.
        ds.depthTest = true;
        ds.depthCompare = gfx::CompareOp::LessEqual;
        ds.stencilWriteMask = kInBox;
        ds.stencilDepthFail = gfx::StencilOp::IncrementWrap;
        // Past the first, not where an earlier box is settled.
        ds.stencilReadMask = kSettled;
        ds.stencilCompare = step == Step::Count ? gfx::CompareOp::Always : gfx::CompareOp::NotEqual;
        break;
    case Step::Settle:
        ds.depthTest = false;
        ds.stencilReadMask = kInBox;
        ds.stencilWriteMask = kInBox | kSettled;
        ds.stencilCompare = gfx::CompareOp::Equal;
        ds.stencilPass = gfx::StencilOp::Replace;
        break;
    case Step::Clear:
        ds.depthTest = false;
        ds.stencilWriteMask = kInBox | kSettled;
        ds.stencilCompare = gfx::CompareOp::Always;
        ds.stencilPass = gfx::StencilOp::Zero;
        break;
    }
    return pipelines_[key] = device_()->CreateGraphicsPipeline(desc);
}

bool D4DecalBoxes::BindBox(gfx::IGFXCommandList* cmd) {
    if (!Init())
        return false;
    cmd->BindVertexBuffer(0, vb_, kD4VertexStride);
    cmd->BindIndexBuffer(ib_, gfx::Format::R32_UINT);
    return true;
}

bool D4DecalBoxes::Mark(gfx::IGFXCommandList* cmd, std::span<const particle::D4GameDecal> boxes,
                        const Matrix44f& worldToClip, const D4ParticleTargets& targets) {
    if (!Init())
        return false;
    const gfx::PipelineHandle first = PipelineFor(Step::Count, targets), settle = PipelineFor(Step::Settle, targets),
                              next = PipelineFor(Step::CountApart, targets);
    for (const gfx::PipelineHandle pso : {first, settle, next})
        if (pso == gfx::PipelineHandle::Invalid)
            return false;
    const auto draw = [&](gfx::PipelineHandle pso, u32 ref) {
        cmd->BindPipeline(pso);
        cmd->SetStencilRef(ref);
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, cb_);
        BindBox(cmd);
        cmd->DrawIndexed(kIndices);
    };
    for (usize i = 0; i < boxes.size(); ++i) {
        if (!Write(*device_(), cb_, BoxToWorld(boxes[i]) * worldToClip))
            return false;
        // What the boxes before hold is settled where this one is drawn, so
        // where two meet stays in rather than turning back out.
        if (i > 0)
            draw(settle, kInBox | kSettled);
        draw(i > 0 ? next : first, i > 0 ? kSettled : 0);
    }
    return true;
}

void D4DecalBoxes::Clear(gfx::IGFXCommandList* cmd, const D4ParticleTargets& targets) {
    const gfx::PipelineHandle pso = Init() ? PipelineFor(Step::Clear, targets) : gfx::PipelineHandle::Invalid;
    if (pso == gfx::PipelineHandle::Invalid)
        return;
    cmd->BindPipeline(pso);
    cmd->SetStencilRef(0);
    cmd->Draw(3);
}

bool D4DecalGround::Init() {
    if (initTried_)
        return groundPso_ != gfx::PipelineHandle::Invalid && albedoPso_ != gfx::PipelineHandle::Invalid;
    auto* dev = device_();
    if (!dev)
        return false;
    initTried_ = true;
    using namespace whiteout::flakes::Shaders;
    vsScreen_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Vertex, WDX_D4_FLAKES_BLOBS(D4GameScreenVS));
    psGround_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4DecalGroundPS));
    psAlbedo_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4DecalAlbedoPS));
    cb_ = dev->CreateBuffer(
        {.size = sizeof(GroundCb), .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable});
    if (vsScreen_ == gfx::ShaderHandle::Invalid || psGround_ == gfx::ShaderHandle::Invalid ||
        psAlbedo_ == gfx::ShaderHandle::Invalid)
        return false;
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vsScreen_;
    desc.rasterizer.cull = gfx::CullMode::None;
    desc.ps = psAlbedo_;
    desc.depthStencil.depthTest = desc.depthStencil.depthWrite = false;
    desc.rtvFormat = D4GameGBuffer::kFormats[3];
    desc.dsvFormat = gfx::Format::Unknown;
    albedoPso_ = dev->CreateGraphicsPipeline(desc);

    desc.ps = psGround_;
    desc.rtvFormat = D4GameGBuffer::kFormats[0];
    desc.extraRtvCount = D4GameGBuffer::kTargets - 1;
    for (u32 i = 1; i < D4GameGBuffer::kTargets; ++i)
        desc.extraRtvFormats[i - 1] = D4GameGBuffer::kFormats[i];
    desc.extraColorWrite = true;
    desc.dsvFormat = D4GameGBuffer::kDepthFormat;
    desc.depthStencil.depthTest = desc.depthStencil.depthWrite = true;
    desc.depthStencil.depthCompare = gfx::CompareOp::Less;
    desc.depthStencil.stencilTest = true;
    desc.depthStencil.stencilPass = gfx::StencilOp::Replace;
    groundPso_ = dev->CreateGraphicsPipeline(desc);
    return groundPso_ != gfx::PipelineHandle::Invalid && albedoPso_ != gfx::PipelineHandle::Invalid;
}

void D4DecalGround::DestroyTargets() {
    auto* dev = device_();
    for (gfx::TextureHandle* t : {&cover_, &albedo_}) {
        if (dev)
            dev->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    width_ = height_ = 0;
}

void D4DecalGround::ReleaseGpu() {
    auto* dev = device_();
    if (!dev || !initTried_)
        return;
    DestroyTargets();
    dev->Destroy(cb_);
    cb_ = gfx::BufferHandle::Invalid;
    for (gfx::PipelineHandle* p : {&groundPso_, &albedoPso_}) {
        dev->Destroy(*p);
        *p = gfx::PipelineHandle::Invalid;
    }
    for (gfx::ShaderHandle* s : {&vsScreen_, &psGround_, &psAlbedo_}) {
        dev->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    initTried_ = false;
}

bool D4DecalGround::Begin(gfx::IGFXCommandList* cmd, i32 width, i32 height) {
    if (!Init())
        return false;
    if (width != width_ || height != height_ || cover_ == gfx::TextureHandle::Invalid) {
        DestroyTargets();
        cover_ = device_()->CreateColorTarget(width, height, D4GameGBuffer::kFormats[0]);
        albedo_ = device_()->CreateColorTarget(width, height, D4GameGBuffer::kFormats[3]);
        width_ = width;
        height_ = height;
    }
    if (cover_ == gfx::TextureHandle::Invalid || albedo_ == gfx::TextureHandle::Invalid)
        return false;
    const f32 whole[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    cmd->BeginRenderPass(cover_, gfx::TextureHandle::Invalid, whole, 1.0f, 0);
    cmd->EndRenderPass();
    return true;
}

void D4DecalGround::Lay(gfx::IGFXCommandList* cmd, const Matrix44f& view, const Matrix44f& projection, f32 height) {
    const auto& v = view.data;
    const auto& p = projection.data;
    GroundCb rows{};
    const f32 at[3] = {height * v[2][0] + v[3][0], height * v[2][1] + v[3][1], height * v[2][2] + v[3][2]};
    rows.plane = {v[2][0], v[2][1], v[2][2], -(v[2][0] * at[0] + v[2][1] * at[1] + v[2][2] * at[2])};
    rows.projectionX = {p[0][0], p[2][0], p[3][0], 0.0f};
    rows.projectionY = {p[1][1], p[2][1], p[3][1], 0.0f};
    rows.projectionZ = {p[2][2], p[3][2], p[2][3], p[3][3]};
    rows.size = {static_cast<f32>(width_), static_cast<f32>(height_), 0.0f, 0.0f};
    if (!Write(*device_(), cb_, rows))
        return;
    cmd->BindPipeline(groundPso_);
    cmd->SetStencilRef(kD4DecalReceivers);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
    cmd->Draw(3);
}

void D4DecalGround::Resolve(gfx::IGFXCommandList* cmd, gfx::TextureHandle albedo) {
    const f32 none[4] = {};
    cmd->BeginRenderPass(albedo_, gfx::TextureHandle::Invalid, none, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(width_), static_cast<f32>(height_), 0, 1});
    cmd->SetScissor({0, 0, width_, height_});
    cmd->BindPipeline(albedoPso_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, albedo);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1, cover_);
    cmd->Draw(3);
    cmd->EndRenderPass();
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, gfx::TextureHandle::Invalid);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1, gfx::TextureHandle::Invalid);
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

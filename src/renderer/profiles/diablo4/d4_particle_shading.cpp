#include "renderer/profiles/diablo4/d4_particle_shading.h"

#include "core/tonemap_math.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/depth_copy/depth_copy_service.h"
#include "renderer/model/model_instance.h"
#include "renderer/particle/output/particle_draw.h"
#include "renderer/profiles/diablo4/d4_standard_shading.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"

#include "compiled_shaders.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <tuple>

namespace whiteout::flakes::renderer::profiles::diablo4 {

using PassCb = D4StandardShading::D4PassCb;
using DrawCb = D4StandardShading::D4DrawCb;

bool D4ParticleShading::PsoKey::operator<(const PsoKey& o) const {
    const auto tie = [](const PsoKey& k) {
        return std::tie(k.targets.rtv, k.targets.dsv, k.targets.extraCount, k.targets.extra[0], k.targets.extra[1],
                        k.targets.extra[2], k.blend, k.depthWrite, k.twoSided, k.trail);
    };
    static_assert(gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments == 3);
    return tie(*this) < tie(o);
}

void D4ParticleShading::Init() {
    if (initTried_)
        return;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    initTried_ = true;

    using namespace whiteout::flakes::Shaders;
    switch (gfxDev->GetApi()) {
    case gfx::GfxApi::Vulkan:
        vs_ = gfxDev->CreateShader(gfx::ShaderStage::Vertex, kD4ParticleVSSpv, sizeof(kD4ParticleVSSpv));
        ps_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kD4ParticlePSSpv, sizeof(kD4ParticlePSSpv));
        trailVs_ = gfxDev->CreateShader(gfx::ShaderStage::Vertex, kD4TrailVSSpv, sizeof(kD4TrailVSSpv));
        trailPs_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kD4TrailPSSpv, sizeof(kD4TrailPSSpv));
        break;
    case gfx::GfxApi::WebGPU:
        vs_ = gfxDev->CreateShader(gfx::ShaderStage::Vertex, kD4ParticleVSWgsl, sizeof(kD4ParticleVSWgsl));
        ps_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kD4ParticlePSWgsl, sizeof(kD4ParticlePSWgsl));
        trailVs_ = gfxDev->CreateShader(gfx::ShaderStage::Vertex, kD4TrailVSWgsl, sizeof(kD4TrailVSWgsl));
        trailPs_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kD4TrailPSWgsl, sizeof(kD4TrailPSWgsl));
        break;
    case gfx::GfxApi::Metal:
        vs_ = gfxDev->CreateShader(gfx::ShaderStage::Vertex, kD4ParticleVSMtl, sizeof(kD4ParticleVSMtl));
        ps_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kD4ParticlePSMtl, sizeof(kD4ParticlePSMtl));
        trailVs_ = gfxDev->CreateShader(gfx::ShaderStage::Vertex, kD4TrailVSMtl, sizeof(kD4TrailVSMtl));
        trailPs_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kD4TrailPSMtl, sizeof(kD4TrailPSMtl));
        break;
    default:
        vs_ = gfxDev->CreateShader(gfx::ShaderStage::Vertex, kD4ParticleVS, sizeof(kD4ParticleVS));
        ps_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kD4ParticlePS, sizeof(kD4ParticlePS));
        trailVs_ = gfxDev->CreateShader(gfx::ShaderStage::Vertex, kD4TrailVS, sizeof(kD4TrailVS));
        trailPs_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kD4TrailPS, sizeof(kD4TrailPS));
        break;
    }
    // The pass and the draw once a frame; a material per draw.
    passCb_ = gfxDev->CreateBuffer({.size = sizeof(PassCb), .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable});
    drawCb_ = gfxDev->CreateBuffer({.size = sizeof(DrawCb), .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable});
    materialCb_ = gfxDev->CreateBuffer({
        .size = sizeof(D4MaterialData),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 2048,
    });
}

void D4ParticleShading::ReleaseGpu() {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    for (auto& [key, pso] : psos_)
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    psos_.clear();
    for (gfx::BufferHandle* b : {&passCb_, &drawCb_, &materialCb_}) {
        if (*b != gfx::BufferHandle::Invalid)
            gfxDev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    for (gfx::ShaderHandle* s : {&vs_, &ps_, &trailVs_, &trailPs_}) {
        if (*s != gfx::ShaderHandle::Invalid)
            gfxDev->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    vb_.Release(*gfxDev);
    frameReady_ = false;
    initTried_ = false;
}

bool D4ParticleShading::IsAvailable() const {
    return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid &&
           passCb_ != gfx::BufferHandle::Invalid && drawCb_ != gfx::BufferHandle::Invalid &&
           materialCb_ != gfx::BufferHandle::Invalid;
}

void D4ParticleShading::BeginFrame(std::span<const particle::D4ParticleVertex> vertices,
                                   const D4ParticleFrameInputs& frame) {
    frameReady_ = false;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev || vertices.empty() || !IsAvailable())
        return;
    frameReady_ = vb_.Upload<particle::D4ParticleVertex>(
        *gfxDev, static_cast<i32>(vertices.size()), 4096,
        [&](particle::D4ParticleVertex* dst) { std::memcpy(dst, vertices.data(), vertices.size_bytes()); });
    // The program reads the camera and the exposure; the lit one the sun and
    // the ambient too.
    if (auto* c = static_cast<PassCb*>(gfxDev->MapBuffer(passCb_))) {
        std::memset(c, 0, sizeof(PassCb));
        c->view = frame.view.transpose();
        c->projection = frame.projection.transpose();
        c->cameraPosWS = {frame.eye.x, frame.eye.y, frame.eye.z, 1.0f};
        c->depthAxis = DepthCopyViewAxis(frame.view, frame.projection, frame.eye);
        c->exposure = {rs_.Pipeline().FrameDisplayCurve().exposure, 0.0f, 0.0f, 0.0f};
        const auto xyz0 = [](const Vector3f& v) { return Vector4f{v.x, v.y, v.z, 0.0f}; };
        c->sunDir = xyz0(frame.rig.sunDir);
        c->sunColor = xyz0(frame.rig.sunColor);
        std::copy(frame.rig.ambient.begin(), frame.rig.ambient.end(), c->ambient);
        gfxDev->UnmapBuffer(passCb_);
    }
    // No actor's dye reaches a particle yet: its rows stay zero.
    if (auto* c = static_cast<DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        std::memset(c, 0, sizeof(DrawCb));
        c->world = Matrix44f::identity();
        c->params0 = {0.0f, 1.0f, 0.0f, 1.0f};
        gfxDev->UnmapBuffer(drawCb_);
    }
}

gfx::PipelineHandle D4ParticleShading::GetOrBuildPso(const PsoKey& key) {
    if (auto it = psos_.find(key); it != psos_.end())
        return it->second;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return gfx::PipelineHandle::Invalid;

    using V = particle::D4ParticleVertex;
    const gfx::InputElement elements[] = {
        {"POSITION", 0, gfx::Format::R32G32B32_FLOAT, offsetof(V, position), 0},
        {"NORMAL", 0, gfx::Format::R32G32B32_FLOAT, offsetof(V, normal), 0},
        {"COLOR", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(V, color), 0},
        {"TEXCOORD", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(V, uv), 0},
        {"TEXCOORDB", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(V, uv) + sizeof(Vector4f), 0},
        {"TEXCOORDC", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(V, uv) + 2 * sizeof(Vector4f), 0},
        {"TEXCOORDD", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(V, extra), 0},
        {"TEXCOORDE", 0, gfx::Format::R32_FLOAT, offsetof(V, dissolve), 0},
    };
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = key.trail ? trailVs_ : vs_;
    desc.ps = key.trail ? trailPs_ : ps_;
    if (desc.vs == gfx::ShaderHandle::Invalid || desc.ps == gfx::ShaderHandle::Invalid)
        return gfx::PipelineHandle::Invalid;
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = sizeof(V);
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = D4PassBlend(key.blend);
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = key.depthWrite;
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    // A quad faces along its normal: counter-clockwise toward the eye.
    desc.rasterizer.cull = key.twoSided ? gfx::CullMode::None : gfx::CullMode::Back;
    desc.rasterizer.frontCCW = true;
    desc.rtvFormat = key.targets.rtv;
    desc.dsvFormat = key.targets.dsv;
    for (u32 i = 0; i < gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments; ++i)
        desc.extraRtvFormats[i] = key.targets.extra[i];
    desc.extraRtvCount = key.targets.extraCount;
    desc.extraColorWrite = false;
    const gfx::PipelineHandle pso = gfxDev->CreateGraphicsPipeline(desc);
    psos_.emplace(key, pso);
    return pso;
}

bool D4ParticleShading::Draw(gfx::IGFXCommandList* cmd, const particle::EmitterDrawList& dl,
                             const D4ParticleTargets& targets, const model::Actor* owner) {
    const D4ParticleMaterial* m = dl.material.d4.get();
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!m || !cmd || !gfxDev || !frameReady_ || vb_.Handle() == gfx::BufferHandle::Invalid || dl.vertexCount <= 0)
        return false;

    PsoKey key;
    key.targets = targets;
    key.blend = m->block.blend;
    key.depthWrite = m->block.depthWrite;
    key.twoSided = m->block.cull == 1;
    key.trail = m->block.family == D4Family::VfxTrail;
    const gfx::PipelineHandle pso = GetOrBuildPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return false;

    // A binding whose texture has not landed reads its maps' constants.
    std::array<gfx::TextureHandle, kD4Bindings> handles;
    handles.fill(gfx::TextureHandle::Invalid);
    for (u32 b = 0; b < kD4Bindings; ++b)
        if (m->textures[b] >= 0 && owner && owner->render.textures)
            handles[b] = owner->render.textures->Get(m->textures[b]);
    if (auto* c = static_cast<D4MaterialData*>(gfxDev->MapBuffer(materialCb_))) {
        *c = m->block.data;
        MoveD4Maps(*c, m->block.uvSlots, dl.d4Motion);
        for (auto& row : c->binding)
            for (i32& b : row)
                if (b >= 0 && handles[static_cast<u32>(b)] == gfx::TextureHandle::Invalid)
                    b = -1;
        gfxDev->UnmapBuffer(materialCb_);
    }

    // Pipeline first: on D3D12 it resets the root signature.
    cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, vb_.Handle(), sizeof(particle::D4ParticleVertex));
    for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel}) {
        cmd->BindConstantBuffer(stage, 0, passCb_);
        cmd->BindConstantBuffer(stage, 1, drawCb_);
        cmd->BindConstantBuffer(stage, 3, materialCb_);
    }
    const auto& defaults = rs_.Textures().GetDefaults();
    for (u32 b = 0; b < kD4Bindings; ++b)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, b,
                                handles[b] != gfx::TextureHandle::Invalid ? handles[b] : defaults.White);
    // d4_standard's anisotropic wrap, then the game's trilinear wrap and clamp
    // and anisotropic clamp (d4_vfx.slang).
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, rs_.Samplers().WrapVariant(0x3u, rs_.Settings().TextureAnisotropy()));
    cmd->BindSampler(gfx::ShaderStage::Pixel, 1, rs_.Samplers().WrapVariant(0x3u));
    cmd->BindSampler(gfx::ShaderStage::Pixel, 2, rs_.Samplers().WrapVariant(0x0u));
    cmd->BindSampler(gfx::ShaderStage::Pixel, 3, rs_.Samplers().WrapVariant(0x0u, rs_.Settings().TextureAnisotropy()));
    cmd->Draw(dl.vertexCount, dl.vertexOffset);
    return true;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

#include "renderer/profiles/wow/wow_sun_query.h"

#include "compiled_shaders.h"
#include "renderer/profiles/wow/wow_zone_light.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace whiteout::flakes::renderer::profiles::wow {
namespace {

// Mirrors SunCountParams in wow_sun_count.slang.
struct SunCountParams {
    f32 edge[4][4] = {};
    i32 rect[4] = {};
    f32 far[4] = {};
};
static_assert(sizeof(SunCountParams) == 96, "SunCountParams must match the shader's");

Vector3f Normalized(const Vector3f& v) {
    const f32 len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return len > 0.0f ? Vector3f{v.x / len, v.y / len, v.z / len} : v;
}

} // namespace

WowSunQuad WowSunQuadFor(const Matrix44f& view, const Matrix44f& viewProj, const Vector3f& eye,
                         f32 unitsPerYard, const Vector3f& dir, f32 size, i32 width, i32 height) {
    WowSunQuad q;
    const f32 reach = kWowSunBodyDistance * unitsPerYard;
    const Vector3f centre = {eye.x + dir.x * reach, eye.y + dir.y * reach, eye.z + dir.z * reach};
    // 12.1's axes: the view's forward column, a horizontal right across it, and
    // the up that completes them.
    const Vector3f f = Normalized({view.data[0][2], view.data[1][2], view.data[2][2]});
    const Vector3f r = Normalized({-f.y, f.x, 0.0f});
    const Vector3f u = {r.z * f.y - r.y * f.z, r.x * f.z - r.z * f.x, r.y * f.x - r.x * f.y};
    const f32 half = 0.5f * size * unitsPerYard;
    constexpr f32 kSide[4][2] = {{-1.0f, 1.0f}, {1.0f, 1.0f}, {-1.0f, -1.0f}, {1.0f, -1.0f}};
    for (u32 i = 0; i < 4; ++i) {
        const f32 a = kSide[i][0] * half;
        const f32 b = kSide[i][1] * half;
        const Vector3f p = {centre.x + r.x * a + u.x * b, centre.y + r.y * a + u.y * b,
                            centre.z + r.z * a + u.z * b};
        const f32 cx = p.x * viewProj.data[0][0] + p.y * viewProj.data[1][0] + p.z * viewProj.data[2][0] +
                       viewProj.data[3][0];
        const f32 cy = p.x * viewProj.data[0][1] + p.y * viewProj.data[1][1] + p.z * viewProj.data[2][1] +
                       viewProj.data[3][1];
        const f32 cw = p.x * viewProj.data[0][3] + p.y * viewProj.data[1][3] + p.z * viewProj.data[2][3] +
                       viewProj.data[3][3];
        if (cw <= 0.0f)
            return q;
        q.corner[i] = {(cx / cw * 0.5f + 0.5f) * static_cast<f32>(width),
                       (0.5f - cy / cw * 0.5f) * static_cast<f32>(height)};
    }
    q.area = std::fabs((q.corner[1].x - q.corner[0].x) * (q.corner[2].y - q.corner[0].y));
    q.valid = true;
    return q;
}

f32 WowSunVisibilityOf(u32 passed, f32 area) {
    if (area <= 1.0f)
        return 0.0f;
    return std::min(static_cast<f32>(passed) / area, 1.0f);
}

void WowSunQueryService::Init(gfx::IGFXDevice& gfx, gfx::GfxApi api) {
    gfx_ = &gfx;
    using namespace whiteout::flakes::Shaders;
    const u8* cs = api == gfx::GfxApi::Vulkan   ? kWowSunCountCSSpv
                   : api == gfx::GfxApi::WebGPU ? kWowSunCountCSWgsl
                   : api == gfx::GfxApi::Metal  ? kWowSunCountCSMtl
                                                : kWowSunCountCS;
    const usize n = api == gfx::GfxApi::Vulkan   ? sizeof(kWowSunCountCSSpv)
                    : api == gfx::GfxApi::WebGPU ? sizeof(kWowSunCountCSWgsl)
                    : api == gfx::GfxApi::Metal  ? sizeof(kWowSunCountCSMtl)
                                                 : sizeof(kWowSunCountCS);
    cs_ = n > 1 ? gfx_->CreateShader(gfx::ShaderStage::Compute, cs, n) : gfx::ShaderHandle::Invalid;
    if (cs_ != gfx::ShaderHandle::Invalid) {
        gfx::ComputePipelineDesc d;
        d.cs = cs_;
        pso_ = gfx_->CreateComputePipeline(d);
    }
    params_ = gfx_->CreateBuffer({
        .size = sizeof(SunCountParams),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    count_ = gfx_->CreateBuffer({
        .size = 4,
        .elementStride = 4,
        .usage = gfx::BufferUsage::UnorderedAccess,
    });
    for (Slot& s : ring_)
        s.readback = gfx_->CreateBuffer({.size = 4, .usage = gfx::BufferUsage::CpuReadable});
    if (pso_ == gfx::PipelineHandle::Invalid)
        std::fprintf(stderr, "[wow] sun query disabled: no compute pipeline\n");
}

void WowSunQueryService::Shutdown() {
    if (!gfx_)
        return;
    if (pso_ != gfx::PipelineHandle::Invalid)
        gfx_->Destroy(pso_);
    if (cs_ != gfx::ShaderHandle::Invalid)
        gfx_->Destroy(cs_);
    for (gfx::BufferHandle* b : {&params_, &count_}) {
        if (*b != gfx::BufferHandle::Invalid)
            gfx_->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    for (Slot& s : ring_) {
        if (s.readback != gfx::BufferHandle::Invalid)
            gfx_->Destroy(s.readback);
        s = {};
    }
    pso_ = gfx::PipelineHandle::Invalid;
    cs_ = gfx::ShaderHandle::Invalid;
    gfx_ = nullptr;
}

f32 WowSunQueryService::Run(gfx::IGFXCommandList* cmd, const WowSunQuad& quad, gfx::TextureHandle depthCopy,
                            f32 farDepth, i32 width, i32 height) {
    if (!gfx_)
        return 0.0f;
    // The oldest count comes back before its slot takes this frame's.
    Slot& slot = ring_[cursor_];
    cursor_ = (cursor_ + 1) % kRing;
    f32 raw = 0.0f;
    if (slot.area > 0.0f) {
        if (const auto* p = static_cast<const u32*>(gfx_->MapBuffer(slot.readback))) {
            raw = WowSunVisibilityOf(*p, slot.area);
            gfx_->UnmapBuffer(slot.readback);
        }
    }
    slot.area = 0.0f;
    if (!cmd || pso_ == gfx::PipelineHandle::Invalid || !quad.valid || quad.area <= 1.0f ||
        depthCopy == gfx::TextureHandle::Invalid)
        return raw;

    f32 lo[2] = {quad.corner[0].x, quad.corner[0].y};
    f32 hi[2] = {lo[0], lo[1]};
    for (const Vector2f& c : quad.corner) {
        lo[0] = std::min(lo[0], c.x);
        lo[1] = std::min(lo[1], c.y);
        hi[0] = std::max(hi[0], c.x);
        hi[1] = std::max(hi[1], c.y);
    }
    SunCountParams params;
    params.rect[0] = std::clamp(static_cast<i32>(std::floor(lo[0])), 0, width);
    params.rect[1] = std::clamp(static_cast<i32>(std::floor(lo[1])), 0, height);
    params.rect[2] = std::clamp(static_cast<i32>(std::ceil(hi[0])), 0, width);
    params.rect[3] = std::clamp(static_cast<i32>(std::ceil(hi[1])), 0, height);
    // Off screen, nothing passes: the slot reads back as 0.
    if (params.rect[2] <= params.rect[0] || params.rect[3] <= params.rect[1])
        return raw;
    slot.area = quad.area;
    // The square's edges in order round it, facing in.
    const Vector2f ring[4] = {quad.corner[0], quad.corner[1], quad.corner[3], quad.corner[2]};
    const Vector2f mid = {(ring[0].x + ring[2].x) * 0.5f, (ring[0].y + ring[2].y) * 0.5f};
    for (u32 e = 0; e < 4; ++e) {
        const Vector2f& a = ring[e];
        const Vector2f& b = ring[(e + 1) % 4];
        f32 n[3] = {a.y - b.y, b.x - a.x, (b.y - a.y) * a.x - (b.x - a.x) * a.y};
        if (n[0] * mid.x + n[1] * mid.y + n[2] < 0.0f)
            for (f32& v : n)
                v = -v;
        params.edge[e][0] = n[0];
        params.edge[e][1] = n[1];
        params.edge[e][2] = n[2];
    }
    params.far[0] = farDepth;
    if (auto* p = static_cast<SunCountParams*>(gfx_->MapBuffer(params_))) {
        *p = params;
        gfx_->UnmapBuffer(params_);
    }
    cmd->BindPipeline(pso_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Compute, 0, params_);
    cmd->BindShaderResource(gfx::ShaderStage::Compute, 0, depthCopy);
    cmd->BindUnorderedAccess(0, count_);
    cmd->Dispatch(1, 1, 1);
    cmd->BindShaderResource(gfx::ShaderStage::Compute, 0, gfx::TextureHandle::Invalid);
    cmd->BindUnorderedAccess(0, gfx::BufferHandle::Invalid);
    cmd->CopyBuffer(slot.readback, count_);
    return raw;
}

} // namespace whiteout::flakes::renderer::profiles::wow

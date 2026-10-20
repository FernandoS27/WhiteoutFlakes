#include "renderer/profiles/diablo3/d3_retail_programs.h"

#include "renderer/bls/bls_shader_cache.h"
#include "renderer/profiles/diablo3/d3_light_rig.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::diablo3 {

namespace {

#include "renderer/profiles/diablo3/d3_retail_slots.inc"

static_assert(std::size(kD3RetailBundles) == 8, "the slot table names eight bundles");

const D3RetailHash* FindHash(std::span<const D3RetailHash> table, u32 hash) {
    auto it = std::lower_bound(table.begin(), table.end(), hash,
                               [](const D3RetailHash& e, u32 h) { return e.hash < h; });
    return (it != table.end() && it->hash == hash) ? &*it : nullptr;
}

} // namespace

const char* D3RetailMissName(D3RetailMiss miss) {
    switch (miss) {
    case D3RetailMiss::None: return "retail";
    case D3RetailMiss::NoPass: return "no pass";
    case D3RetailMiss::Unavailable: return "bundles not staged";
    case D3RetailMiss::PsHash: return "ps not ported";
    case D3RetailMiss::VsHash: return "vs not ported";
    case D3RetailMiss::Backend: return "not built for this backend";
    case D3RetailMiss::Texture: return "comparison or unbindable texture";
    case D3RetailMiss::Stream: return "non-mesh vertex stream";
    case D3RetailMiss::Shader: return "shader creation failed";
    case D3RetailMiss::Bones: return "bone stream mismatch";
    case D3RetailMiss::Pso: return "pipeline creation failed";
    case D3RetailMiss::MainPass: return "its main pass falls back";
    }
    return "?";
}

void D3FillNeutralMain(D3CBMain& out) {
    std::memset(&out, 0, sizeof(out));
    const Matrix44f id = Matrix44f::identity();
    out.matWorld = out.matView = out.matWorldView = out.matWorldViewProj = id;
    for (auto& m : out.matTex)
        m = id;
    out.matWorldIrrad = out.matProjection = id;
    out.matEffect1 = out.matEffect2 = out.matSSAOViewProj = out.matColorTransform = id;
    // Fog off: `(0, 1, 0, 0)` makes the fog factor exactly 1 (W:xmmword_139DE30).
    out.fogParams = {0.0f, 1.0f, 0.0f, 0.0f};
    // No player: the engine's own empty value.
    out.wpPlayer = {0.0f, 1.0f, 0.0f, 0.0f};
    out.viewport = {1.0f, 0.0f, 1.0f, 0.0f};
    out.MeshLighting = {1.0f, 1.0f, 1.0f, 1.0f};
    out.Factor = {1.0f, 1.0f, 1.0f, 1.0f};
    // No shadow: the floor `.x` is 1, so every shadow term is fully lit; `.y`
    // is the map size, which a divide reads.
    out.ShadowColor = {1.0f, 1024.0f, 1.0f, 1.0f};
    out.SpecularPower = {1.0f, 1.0f, 1.0f, 1.0f};
    out.appearanceFX = {1.0f, 0.0f, 0.0f, 0.0f};
    out.edgealphaParams = {1.0f, 1.0f, 0.0f, 0.0f};
    out.hitFlashColorAdd = {0.0f, 0.0f, 0.0f, 0.5f};
    out.hitFlashColorMul = {1.0f, 1.0f, 1.0f, 1.0f};
    out.normalMapScale = {1.0f, 1.0f, 1.0f, 1.0f};
    out.dbgReg0 = {1.0f, 0.0f, 0.0f, 0.0f};
    // A viewer's stand-ins for a world: no weather fade, and the wind sway at
    // its authored amplitude (the engine's sources are untraced, inputs.md).
    out.weatherIntensity = {1.0f, 1.0f, 1.0f, 1.0f};
    out.deformationScale = {1.0f, 1.0f, 1.0f, 1.0f};
}

D3RetailPrograms::~D3RetailPrograms() = default;

std::span<const D3RetailSlot> D3RetailPrograms::Slots() {
    return kD3RetailSlots;
}

u8 D3RetailPrograms::BackendBit() const {
    const auto* gfx = rs_.Pipeline().Gfx();
    if (!gfx)
        return 0;
    switch (gfx->GetApi()) {
    case gfx::GfxApi::D3D11: return kD3RetailBackendD3D11;
    case gfx::GfxApi::D3D12: return kD3RetailBackendD3D12;
    case gfx::GfxApi::Vulkan: return kD3RetailBackendVulkan;
    case gfx::GfxApi::WebGPU: return kD3RetailBackendWebGPU;
    case gfx::GfxApi::Metal: return kD3RetailBackendMetal;
    default: return 0;
    }
}

bool D3RetailPrograms::EnsureLoaded() {
    if (loadTried_)
        return available_;
    auto* gfx = rs_.Pipeline().Gfx();
    auto* cache = rs_.Pipeline().ShaderCache();
    if (!gfx || !cache)
        return false;
    loadTried_ = true;
    if (BackendBit() == 0)
        return false;
    for (usize b = 0; b < std::size(kD3RetailBundles); ++b) {
        const auto& bundle = kD3RetailBundles[b];
        bundles_[b] = cache->Acquire(bundle.vertex ? gfx::ShaderStage::Vertex
                                                   : gfx::ShaderStage::Pixel,
                                     bundle.name);
    }
    mainCb_ = gfx->CreateBuffer({
        .size = sizeof(D3CBMain),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 2048,
    });
    lightsCb_ = gfx->CreateBuffer({
        .size = sizeof(D3CBLights),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 2048,
    });
    available_ = mainCb_ != gfx::BufferHandle::Invalid && lightsCb_ != gfx::BufferHandle::Invalid;
    for (const auto* b : bundles_)
        available_ = available_ && b != nullptr;
    if (!available_)
        std::fprintf(stderr, "[d3] retail programs unavailable: bundles not staged for this "
                             "backend; every pass draws through D3StandardShading\n");
    return available_;
}

void D3RetailPrograms::ReleaseGpu() {
    auto* gfx = rs_.Pipeline().Gfx();
    if (auto* cache = rs_.Pipeline().ShaderCache()) {
        for (auto*& b : bundles_) {
            if (b)
                cache->Release(b);
            b = nullptr;
        }
    }
    if (gfx) {
        if (mainCb_ != gfx::BufferHandle::Invalid)
            gfx->Destroy(mainCb_);
        if (lightsCb_ != gfx::BufferHandle::Invalid)
            gfx->Destroy(lightsCb_);
    }
    mainCb_ = lightsCb_ = gfx::BufferHandle::Invalid;
    loadTried_ = available_ = false;
}

D3RetailMiss D3RetailPrograms::Find(const io::D3ProgramKey& key, Pair& out, u8 stream) {
    if (key.psHash == 0 && key.vsHash == 0)
        return D3RetailMiss::NoPass;
    if (!EnsureLoaded())
        return D3RetailMiss::Unavailable;
    const D3RetailHash* ps = FindHash(kD3RetailPsHashes, key.psHash);
    const D3RetailHash* vs = FindHash(kD3RetailVsHashes, key.vsHash);
    if (!ps)
        return D3RetailMiss::PsHash;
    if (!vs)
        return D3RetailMiss::VsHash;
    const D3RetailSlot& p = kD3RetailSlots[ps->slot];
    const D3RetailSlot& v = kD3RetailSlots[vs->slot];
    const u8 backend = BackendBit();
    if ((p.backends & backend) == 0 || (v.backends & backend) == 0)
        return D3RetailMiss::Backend;
    if ((p.flags & (kD3RetailComparison | kD3RetailOddTexture)) != 0)
        return D3RetailMiss::Texture;
    if ((v.flags & kD3RetailStreamMask) != stream)
        return D3RetailMiss::Stream;
    if (Shader(ps->slot) == gfx::ShaderHandle::Invalid || Shader(vs->slot) == gfx::ShaderHandle::Invalid)
        return D3RetailMiss::Shader;
    out.ps = &p;
    out.vs = &v;
    out.psIndex = ps->slot;
    out.vsIndex = vs->slot;
    return D3RetailMiss::None;
}

std::string D3RetailPrograms::SlotName(u32 index) {
    if (index >= std::size(kD3RetailSlots))
        return "?";
    const D3RetailSlot& s = kD3RetailSlots[index];
    return std::string(kD3RetailBundles[s.bundle].name) + "#" + std::to_string(s.slot);
}

gfx::ShaderHandle D3RetailPrograms::Shader(u32 index) {
    if (index >= std::size(kD3RetailSlots) || !EnsureLoaded())
        return gfx::ShaderHandle::Invalid;
    const D3RetailSlot& s = kD3RetailSlots[index];
    const bls::BlsShader* b = bundles_[s.bundle];
    if (!b || s.slot >= b->permuteHandles.size())
        return gfx::ShaderHandle::Invalid;
    return b->permuteHandles[s.slot];
}

} // namespace whiteout::flakes::renderer::profiles::diablo3

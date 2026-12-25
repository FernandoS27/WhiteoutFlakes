#include "renderer/profiles/diablo4/d4_retail_programs.h"

#include "renderer/bls/bls_shader_cache.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"

#include <algorithm>
#include <cstdio>
#include <string_view>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {

#include "renderer/profiles/diablo4/d4_retail_slots.inc"


const D4RetailProgram* FindProgram(std::span<const D4RetailProgram> table, u64 program) {
    auto it = std::lower_bound(table.begin(), table.end(), program,
                               [](const D4RetailProgram& e, u64 p) { return e.program < p; });
    return (it != table.end() && it->program == program) ? &*it : nullptr;
}

} // namespace

bool D4RetailReadsMeshUvs(u64 vsProgram) {
    const D4RetailProgram* vs = FindProgram(kD4RetailVsPrograms, vsProgram);
    return vs && (kD4RetailSlots[vs->slot].flags & kD4RetailReadsMeshUvs) != 0;
}

bool D4RetailReadsTree(u64 vsProgram) {
    const D4RetailProgram* vs = FindProgram(kD4RetailVsPrograms, vsProgram);
    return vs && (kD4RetailSlots[vs->slot].flags & kD4RetailReadsTree) != 0;
}

bool D4RetailCarries(u64 vsProgram, u64 psProgram) {
    return FindProgram(kD4RetailVsPrograms, vsProgram) && FindProgram(kD4RetailPsPrograms, psProgram);
}

const char* D4RetailMissName(D4RetailMiss miss) {
    switch (miss) {
    case D4RetailMiss::None: return "module";
    case D4RetailMiss::Unavailable: return "bundles not staged";
    case D4RetailMiss::PsProgram: return "pixel program not ported";
    case D4RetailMiss::VsProgram: return "vertex program not ported";
    case D4RetailMiss::Backend: return "not built for this backend";
    case D4RetailMiss::Shader: return "shader creation failed";
    }
    return "?";
}

D4RetailPrograms::~D4RetailPrograms() = default;

u8 D4RetailPrograms::BackendBit() const {
    const auto* dev = device_();
    if (!dev)
        return 0;
    switch (dev->GetApi()) {
    case gfx::GfxApi::D3D12: return kD4RetailBackendD3D12;
    case gfx::GfxApi::Vulkan: return kD4RetailBackendVulkan;
    case gfx::GfxApi::WebGPU: return kD4RetailBackendWebGPU;
    case gfx::GfxApi::Metal: return kD4RetailBackendMetal;
    default: return 0;
    }
}

bool D4RetailPrograms::Available() {
    if (loadTried_)
        return available_;
    auto* cache = cache_();
    if (!device_() || !cache)
        return false;
    loadTried_ = true;
    // D3D11 has no build: asking would only log the misses.
    if (BackendBit() == 0)
        return false;
    available_ = true;
    bundles_.assign(std::size(kD4RetailBundles), nullptr);
    for (usize b = 0; b < std::size(kD4RetailBundles); ++b) {
        const D4RetailBundle& bundle = kD4RetailBundles[b];
        bundles_[b] =
            cache->Acquire(bundle.vertex ? gfx::ShaderStage::Vertex : gfx::ShaderStage::Pixel, bundle.name);
        available_ = available_ && bundles_[b] != nullptr;
    }
    if (!available_)
        std::fprintf(stderr, "[d4] module programs unavailable: bundles not staged for this backend\n");
    return available_;
}

void D4RetailPrograms::ReleaseGpu() {
    if (auto* cache = cache_()) {
        for (bls::BlsShader*& b : bundles_) {
            if (b)
                cache->Release(b);
            b = nullptr;
        }
    }
    bundles_.clear();
    loadTried_ = available_ = false;
}

bool D4RetailPrograms::FrameAvailable() {
    if (!Available())
        return false;
    const u8 backend = BackendBit();
    // WebGPU and Metal have no volume textures yet and bind no shadow map as
    // depth (P21's open items): their frame, and so their G-buffer, stays route A's.
    if ((backend & (kD4RetailBackendD3D12 | kD4RetailBackendVulkan)) == 0)
        return false;
    bool any = false;
    for (const D4RetailSlot& s : kD4RetailSlots) {
        if (!std::string_view(kD4RetailBundles[s.bundle].name).starts_with("d4/frame"))
            continue;
        any = true;
        if ((s.backends & backend) == 0)
            return false;
    }
    return any;
}

gfx::ShaderHandle D4RetailPrograms::Shader(u16 index) {
    const D4RetailSlot& s = kD4RetailSlots[index];
    const bls::BlsShader* b = s.bundle < bundles_.size() ? bundles_[s.bundle] : nullptr;
    return b ? b->Handle(s.slot) : gfx::ShaderHandle::Invalid;
}

D4RetailMiss D4RetailPrograms::Find(u64 vsProgram, u64 psProgram, Pair& out) {
    if (!Available())
        return D4RetailMiss::Unavailable;
    const D4RetailProgram* ps = FindProgram(kD4RetailPsPrograms, psProgram);
    if (!ps)
        return D4RetailMiss::PsProgram;
    const D4RetailProgram* vs = FindProgram(kD4RetailVsPrograms, vsProgram);
    if (!vs)
        return D4RetailMiss::VsProgram;
    const u8 backend = BackendBit();
    if ((kD4RetailSlots[ps->slot].backends & backend) == 0 || (kD4RetailSlots[vs->slot].backends & backend) == 0)
        return D4RetailMiss::Backend;
    if (backend == kD4RetailBackendWebGPU &&
        ((kD4RetailSlots[ps->slot].flags | kD4RetailSlots[vs->slot].flags) & kD4RetailWideInterStage) &&
        device_()->MaxInterStageVariables() < kD4RetailWideLocations)
        return D4RetailMiss::Backend;
    out.vsShader = Shader(vs->slot);
    out.psShader = Shader(ps->slot);
    if (out.vsShader == gfx::ShaderHandle::Invalid || out.psShader == gfx::ShaderHandle::Invalid)
        return D4RetailMiss::Shader;
    out.vs = &kD4RetailSlots[vs->slot];
    out.ps = &kD4RetailSlots[ps->slot];
    out.vsIndex = vs->slot;
    out.psIndex = ps->slot;
    return D4RetailMiss::None;
}

gfx::SamplerDesc D4SamplerDesc(i32 engineId, u32 anisotropy) {
    const D4EngineSampler s = D4EngineSamplerOf(engineId);
    gfx::SamplerDesc desc{};
    desc.minFilter = desc.magFilter = s.point ? gfx::Filter::Point : gfx::Filter::Linear;
    desc.addressU = s.clampU ? gfx::AddressMode::Clamp : gfx::AddressMode::Wrap;
    desc.addressV = s.clampV ? gfx::AddressMode::Clamp : gfx::AddressMode::Wrap;
    desc.addressW = gfx::AddressMode::Clamp;
    desc.maxAnisotropy = s.anisotropic ? std::max<u32>(1, anisotropy) : 1;
    desc.comparison = s.comparison;
    desc.comparisonFunc = gfx::CompareOp::LessEqual;
    return desc;
}

gfx::ShaderHandle D4CreateFlakesShader(gfx::IGFXDevice& dev, gfx::ShaderStage stage, const D4FlakesBlobs& blobs) {
    const gfx::GfxApi api = dev.GetApi();
    const std::span<const u8> b = api == gfx::GfxApi::Vulkan   ? blobs.spirv
                                  : api == gfx::GfxApi::WebGPU ? blobs.wgsl
                                  : api == gfx::GfxApi::Metal  ? blobs.metal
                                                               : blobs.dxbc;
    // A one-byte blob stands for a backend the build compiled none for.
    return b.size() > 1 ? dev.CreateShader(stage, b.data(), b.size()) : gfx::ShaderHandle::Invalid;
}

gfx::TextureHandle D4MakeBlueNoise(gfx::IGFXDevice& dev, const D4GameLightPrograms& programs) {
    if (programs.blueNoise.empty())
        return gfx::TextureHandle::Invalid;
    gfx::TextureDesc td{};
    td.width = td.height = kD4BlueNoiseSize;
    td.format = gfx::Format::R8G8B8A8_UNORM;
    return dev.CreateTexture(td, programs.blueNoise.data());
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

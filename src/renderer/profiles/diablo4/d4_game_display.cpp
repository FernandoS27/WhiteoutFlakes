#include "renderer/profiles/diablo4/d4_game_display.h"

#include "core/d4_display.h"
#include "gfx/gfx_native.h"
#include "renderer/profiles/diablo4/d4_game_constants.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/profiles/diablo4/d4_retail_programs.h"
#include "renderer/profiles/diablo4/d4_weather_light.h"

#include "compiled_shaders.h"

#include <array>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {

constexpr u32 kCbOtherRows = 104; // b4
using D4CbOther = std::array<Vector4f, kCbOtherRows>;
constexpr u32 kRegStatic = 0, kRegCommon = 1, kRegOther = 4;
// The module's (types/cbuffers.slang, D4_TARGET_FLAKES): the view's, the draw's.
constexpr u32 kModuleStatic = 0, kModuleDraw = 1;
// The engine's own row of the CLUT's pixel build: the slice it draws
// (roots/frame/build_clut.slang).
constexpr u32 kClutSliceRow = 79;
// The CLUT's 64 slice draws and a map, a frame or two in flight.
constexpr u32 kDrawRingSlots = 256;

constexpr i32 kClutSize = core::kD4ClutSize;
// numthreads (4, 4, 4): one thread a texel.
constexpr u32 kClutGroups = kClutSize / 4;

// DisplayMap's engine slots (§10.3 program 3): the scene, the exposure, the
// CLUT; the bloom and the blue noise read black.
constexpr i32 kSlotScene = 1, kSlotExposure = 15, kSlotClut = 16;
// The CLUT builder's two grading tables.
constexpr i32 kSlotGradingA = 11, kSlotGradingB = 12;

template <class Rows>
bool Put(gfx::IGFXDevice& dev, gfx::BufferHandle b, const Rows& rows) {
    void* dst = dev.MapBuffer(b);
    if (!dst)
        return false;
    std::memcpy(dst, rows.data(), sizeof(rows));
    dev.UnmapBuffer(b);
    return true;
}

bool PutDraw(gfx::IGFXDevice& dev, gfx::BufferHandle b, const D4CbCommon& common, const D4CbOther& other) {
    D4ModuleDrawCb rows{};
    rows.common = common;
    rows.other = other;
    void* dst = dev.MapBuffer(b);
    if (!dst)
        return false;
    std::memcpy(dst, &rows, sizeof(rows));
    dev.UnmapBuffer(b);
    return true;
}

// The SDR defaults (§10.3 program 1): brightness 1, knee 0.5, hue preserve
// 0.66, exposure factor 1, the colour-blind block at mode 0's identity rows;
// both grading tables the weather's of the hour, so any lerp.
void FillClutRows(D4CbCommon& b1, D4CbOther& b4) {
    b1 = {};
    b1[0] = {0.0001f, 1000.0f, 250.0f, 1.0f};
    b1[1] = {0.5f, 0.66f, 1.0f, 1.0f};
    b4 = {};
    b4[0] = {0.0f, 0.0f, 1.0f, 0.0f};
    b4[18] = {1.0f, 0.0f, 0.0f, 0.0f};
    b4[19] = {0.0f, 1.0f, 0.0f, 0.0f};
    b4[20] = {0.0f, 0.0f, 1.0f, 0.0f};
    b4[21] = {0.0f, 0.0f, 0.0f, 1.0f};
}

// The weather's white level and route A's bloom-preserve colour; the chromatic aberration's
// weights the defaults' at strength 0; the dither, the bloom and the vignette
// off (§10.3 Q4).
void FillMapRows(D4CbCommon& b1, D4CbOther& b4, f32 whiteLevel) {
    b1 = {};
    b1[1] = {0.0f, 0.0f, core::kD4BloomPreserve, 0.0f};
    b1[45] = {0.0f, 0.0f, 1.0f, 0.0f};
    b1[46] = {0.0f, 1.0f, 0.0f, 0.0f};
    b1[47] = {1.0f, 0.0f, 0.0f, 0.0f};
    b4 = {};
    b4[1] = {1.0f, 1.0f, 1.0f, whiteLevel};
    b4[2] = {0.5f, 0.5f, 0.0f, 1.0f};
}

} // namespace

D4GameDisplay::D4GameDisplay(std::function<gfx::IGFXDevice*()> device) : device_(std::move(device)) {}

D4GameDisplay::~D4GameDisplay() = default;

bool D4GameDisplay::Init(bool module) {
    if (initTried_)
        return presentCb_ != gfx::BufferHandle::Invalid;
    auto* dev = device_();
    if (!dev || (!module && !dev->NativeDxil()))
        return false;
    initTried_ = true;
    const auto cb = [&](u32 size) {
        return dev->CreateBuffer({.size = size, .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable});
    };
    cbStatic_ = cb(sizeof(D4CbStatic));
    cbCommon_ = cb(sizeof(D4CbCommon));
    cbOther_ = cb(sizeof(D4CbOther));
    cbDraw_ = dev->CreateBuffer({.size = sizeof(D4ModuleDrawCb),
                                 .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
                                 .ringSlotsHint = kDrawRingSlots});
    gfx::TextureDesc td{};
    td.width = td.height = 1;
    td.format = gfx::Format::R32G32B32A32_FLOAT;
    const f32 zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    black_ = dev->CreateTexture(td, zero);
    using namespace whiteout::flakes::Shaders;
    presentVs_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Vertex, WDX_D4_FLAKES_BLOBS(D4GameDisplayVS));
    presentPs_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameDisplayPS));
    presentCb_ = cb(sizeof(Vector4f));
    return true;
}

void D4GameDisplay::ReleaseGpu() {
    auto* dev = device_();
    if (!dev || !initTried_)
        return;
    for (gfx::TextureHandle* t : {&mapped_, &grading_, &clut_, &exposure_, &black_}) {
        dev->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    for (gfx::BufferHandle* b : {&cbStatic_, &cbCommon_, &cbOther_, &cbDraw_, &presentCb_}) {
        dev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    for (gfx::PipelineHandle* p : {&clutPso_, &mapPso_}) {
        dev->Destroy(*p);
        *p = gfx::PipelineHandle::Invalid;
    }
    for (auto& [format, pso] : presentPsos_)
        dev->Destroy(pso);
    presentPsos_.clear();
    for (gfx::ShaderHandle* s : {&clutCs_, &mapVs_, &mapPs_, &presentVs_, &presentPs_}) {
        dev->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    for (auto& [id, s] : samplers_)
        dev->Destroy(s);
    samplers_.clear();
    builtFor_ = nullptr;
    gradedBy_ = nullptr;
    builtModule_ = false;
    width_ = height_ = 0;
    exposureValue_ = -1.0f;
    initTried_ = false;
}

gfx::SamplerHandle D4GameDisplay::SamplerFor(i32 engineId) {
    if (const auto it = samplers_.find(engineId); it != samplers_.end())
        return it->second;
    return samplers_[engineId] = device_()->CreateSampler(D4SamplerDesc(engineId));
}

bool D4GameDisplay::MakeClut(const D4GameLightPrograms& programs, const std::shared_ptr<const D4Grading>& grading,
                             D4RetailPrograms* module) {
    if (builtFor_ == &programs && builtModule_ == (module != nullptr) && gradedBy_ == grading)
        return clut_ != gfx::TextureHandle::Invalid && mapPso_ != gfx::PipelineHandle::Invalid;
    auto* dev = device_();
    for (gfx::TextureHandle* t : {&grading_, &clut_}) {
        dev->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    gfx::VolumeTextureDesc vd{.width = kClutSize, .height = kClutSize, .depth = kClutSize,
                              .format = gfx::Format::R16G16B16A16_FLOAT};
    const void* table = grading ? static_cast<const void*>(grading->table.data()) : programs.identityLut.data();
    grading_ = dev->CreateVolumeTexture(vd, table);
    // The game's compute program writes the table; the module's pixel build draws it.
    vd.storage = !module;
    vd.renderTarget = module != nullptr;
    clut_ = dev->CreateVolumeTexture(vd, nullptr);
    gradedBy_ = grading;
    if (!MakePipelines(programs, module) || grading_ == gfx::TextureHandle::Invalid ||
        clut_ == gfx::TextureHandle::Invalid)
        return false;
    return module ? BuildClutSlices(programs) : DispatchClut(programs);
}

bool D4GameDisplay::MakePipelines(const D4GameLightPrograms& programs, D4RetailPrograms* module) {
    if (builtFor_ == &programs && builtModule_ == (module != nullptr))
        return clutPso_ != gfx::PipelineHandle::Invalid && mapPso_ != gfx::PipelineHandle::Invalid;
    auto* dev = device_();
    // Another install's programs, or the other route's: theirs go with them.
    for (gfx::PipelineHandle* p : {&clutPso_, &mapPso_}) {
        dev->Destroy(*p);
        *p = gfx::PipelineHandle::Invalid;
    }
    for (gfx::ShaderHandle* s : {&clutCs_, &mapVs_, &mapPs_}) {
        dev->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    builtFor_ = &programs;
    builtModule_ = module != nullptr;

    gfx::GraphicsPipelineDesc desc{};
    // The pass state: cull none, no depth, blend off.
    desc.rasterizer.cull = gfx::CullMode::None;
    desc.depthStencil.depthTest = false;
    desc.depthStencil.depthWrite = false;
    desc.rtvFormat = kMappedFormat;
    desc.dsvFormat = gfx::Format::Unknown;
    if (module) {
        // The CLUT's pixel build draws with the display map's screen program.
        const u64 screenVs = D4ProgramId(programs.display.vs);
        D4RetailPrograms::Pair clut, map;
        const D4RetailMiss clutMiss = module->Find(screenVs, D4ProgramId(programs.clut.cs), clut);
        const D4RetailMiss mapMiss = module->Find(screenVs, D4ProgramId(programs.display.ps), map);
        if (clutMiss != D4RetailMiss::None || mapMiss != D4RetailMiss::None) {
            std::fprintf(stderr, "[d4] module: the display map's slots: %s, %s\n", D4RetailMissName(clutMiss),
                         D4RetailMissName(mapMiss));
            return false;
        }
        desc.vs = clut.vsShader;
        desc.ps = clut.psShader;
        desc.rtvFormat = gfx::Format::R16G16B16A16_FLOAT;
        clutPso_ = dev->CreateGraphicsPipeline(desc);
        desc.vs = map.vsShader;
        desc.ps = map.psShader;
        desc.rtvFormat = kMappedFormat;
        mapPso_ = dev->CreateGraphicsPipeline(desc);
    } else {
        auto* native = dev->NativeDxil();
        clutCs_ = dev->CreateShader(gfx::ShaderStage::Compute, programs.clut.cs.data(), programs.clut.cs.size());
        clutPso_ = native->CreateNativeComputePipeline({.cs = clutCs_});
        mapVs_ = dev->CreateShader(gfx::ShaderStage::Vertex, programs.display.vs.data(), programs.display.vs.size());
        mapPs_ = dev->CreateShader(gfx::ShaderStage::Pixel, programs.display.ps.data(), programs.display.ps.size());
        desc.vs = mapVs_;
        desc.ps = mapPs_;
        mapPso_ = native->CreateNativeGraphicsPipeline(desc);
    }
    if (clutPso_ == gfx::PipelineHandle::Invalid || mapPso_ == gfx::PipelineHandle::Invalid) {
        std::fprintf(stderr, "[d4] %s: the display map's programs did not make pipelines\n",
                     module ? "module" : "route B");
        return false;
    }
    return true;
}

bool D4GameDisplay::DispatchClut(const D4GameLightPrograms& programs) {
    auto* dev = device_();
    D4CbStatic b0{};
    D4CbCommon b1{};
    D4CbOther b4{};
    FillClutRows(b1, b4);
    if (!Put(*dev, cbStatic_, b0) || !Put(*dev, cbCommon_, b1) || !Put(*dev, cbOther_, b4))
        return false;
    auto* cmd = dev->GetImmediateContext();
    auto* bind = cmd->NativeDxil();
    cmd->BindPipeline(clutPso_);
    bind->Reset();
    bind->SetConstants(kRegStatic, cbStatic_);
    bind->SetConstants(kRegCommon, cbCommon_);
    bind->SetConstants(kRegOther, cbOther_);
    for (usize t = 0; t < programs.clut.slots.size() && t < gfx::NativeDxilLimits::kTextures; ++t) {
        const i32 slot = programs.clut.slots[t];
        bind->SetTexture(static_cast<u32>(t), slot == kSlotGradingA || slot == kSlotGradingB ? grading_ : black_);
    }
    for (usize k = 0; k < programs.clut.samplers.size() && k < gfx::NativeDxilLimits::kSamplers; ++k)
        bind->SetSampler(static_cast<u32>(k), SamplerFor(programs.clut.samplers[k]));
    bind->SetStorage(0, clut_);
    cmd->Dispatch(kClutGroups, kClutGroups, kClutGroups);
    bind->Reset();
    return true;
}

// The table a slice a draw: the compute program's texels, its thread's z the
// slice row's.
bool D4GameDisplay::BuildClutSlices(const D4GameLightPrograms& programs) {
    auto* dev = device_();
    auto* cmd = dev->GetImmediateContext();
    D4CbStatic b0{};
    D4CbCommon b1{};
    D4CbOther b4{};
    FillClutRows(b1, b4);
    if (!Put(*dev, cbStatic_, b0))
        return false;
    // The grading tables at the two registers the program reads, as the
    // game's slots name them.
    gfx::TextureHandle grading[2] = {black_, black_};
    for (usize t = 0; t < 2 && t < programs.clut.slots.size(); ++t) {
        const i32 slot = programs.clut.slots[t];
        if (slot == kSlotGradingA || slot == kSlotGradingB)
            grading[t] = grading_;
    }
    for (i32 z = 0; z < kClutSize; ++z) {
        b1[kClutSliceRow].x = static_cast<f32>(z);
        if (!PutDraw(*dev, cbDraw_, b1, b4) ||
            !cmd->BeginColorSubresourcePass(&clut_, 1, 0, static_cast<u32>(z), nullptr))
            return false;
        cmd->SetScissor({0, 0, kClutSize, kClutSize});
        cmd->BindPipeline(clutPso_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, kModuleStatic, cbStatic_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, kModuleDraw, cbDraw_);
        for (u32 t = 0; t < 2; ++t)
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, t, grading[t]);
        for (usize k = 0; k < programs.clut.samplers.size(); ++k)
            cmd->BindSampler(gfx::ShaderStage::Pixel, static_cast<u32>(k), SamplerFor(programs.clut.samplers[k]));
        cmd->Draw(3);
        cmd->EndRenderPass();
    }
    for (u32 t = 0; t < 2; ++t)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, t, gfx::TextureHandle::Invalid);
    return true;
}

bool D4GameDisplay::Map(const D4GameLightPrograms& programs, gfx::TextureHandle scene, i32 width, i32 height,
                        const Tone& tone, D4RetailPrograms* module) {
    if (width <= 0 || height <= 0 || scene == gfx::TextureHandle::Invalid || !Init(module != nullptr) ||
        !MakeClut(programs, tone.grading, module))
        return false;
    auto* dev = device_();
    if (width != width_ || height != height_ || mapped_ == gfx::TextureHandle::Invalid) {
        dev->Destroy(mapped_);
        mapped_ = dev->CreateColorTarget(width, height, kMappedFormat);
        width_ = width;
        height_ = height;
    }
    const f32 exposure = tone.exposure;
    if (exposure != exposureValue_ || exposure_ == gfx::TextureHandle::Invalid) {
        // What `PostFX AutoExposure` writes with auto off: 2^EV / 8.
        dev->Destroy(exposure_);
        gfx::TextureDesc td{};
        td.width = td.height = 1;
        td.format = gfx::Format::R32G32B32A32_FLOAT;
        const f32 e[4] = {exposure, exposure, exposure, 1.0f};
        exposure_ = dev->CreateTexture(td, e);
        exposureValue_ = exposure;
    }
    if (mapped_ == gfx::TextureHandle::Invalid || exposure_ == gfx::TextureHandle::Invalid)
        return false;

    D4CbStatic b0{};
    D4CbCommon b1{};
    D4CbOther b4{};
    FillMapRows(b1, b4, tone.whiteLevel);
    if (!Put(*dev, cbStatic_, b0))
        return false;
    if (module ? !PutDraw(*dev, cbDraw_, b1, b4) : (!Put(*dev, cbCommon_, b1) || !Put(*dev, cbOther_, b4)))
        return false;
    const auto texture = [&](i32 slot) {
        return slot == kSlotScene ? scene : slot == kSlotExposure ? exposure_ : slot == kSlotClut ? clut_ : black_;
    };
    auto* cmd = dev->GetImmediateContext();
    const f32 clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    cmd->BeginRenderPass(mapped_, gfx::TextureHandle::Invalid, clear, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(width), static_cast<f32>(height), 0, 1});
    cmd->SetScissor({0, 0, width, height});
    cmd->BindPipeline(mapPso_);
    if (module) {
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, kModuleStatic, cbStatic_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, kModuleDraw, cbDraw_);
        for (usize t = 0; t < programs.display.slots.size(); ++t)
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, static_cast<u32>(t), texture(programs.display.slots[t]));
        for (usize k = 0; k < programs.display.samplers.size(); ++k)
            cmd->BindSampler(gfx::ShaderStage::Pixel, static_cast<u32>(k), SamplerFor(programs.display.samplers[k]));
        cmd->Draw(3);
        for (usize t = 0; t < programs.display.slots.size(); ++t)
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, static_cast<u32>(t), gfx::TextureHandle::Invalid);
    } else {
        auto* bind = cmd->NativeDxil();
        bind->Reset();
        bind->SetConstants(kRegStatic, cbStatic_);
        bind->SetConstants(kRegCommon, cbCommon_);
        bind->SetConstants(kRegOther, cbOther_);
        for (usize t = 0; t < programs.display.slots.size() && t < gfx::NativeDxilLimits::kTextures; ++t)
            bind->SetTexture(static_cast<u32>(t), texture(programs.display.slots[t]));
        for (usize k = 0; k < programs.display.samplers.size() && k < gfx::NativeDxilLimits::kSamplers; ++k)
            bind->SetSampler(static_cast<u32>(k), SamplerFor(programs.display.samplers[k]));
        cmd->Draw(3);
        bind->Reset();
    }
    cmd->EndRenderPass();
    return true;
}

bool D4GameDisplay::Present(gfx::Format format, bool encodesOnWrite, f32 sharpen) {
    if (mapped_ == gfx::TextureHandle::Invalid || presentCb_ == gfx::BufferHandle::Invalid)
        return false;
    auto* dev = device_();
    gfx::PipelineHandle& pso = presentPsos_[format];
    if (pso == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc desc{};
        desc.vs = presentVs_;
        desc.ps = presentPs_;
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.depthStencil.depthTest = false;
        desc.depthStencil.depthWrite = false;
        desc.rtvFormat = format;
        desc.dsvFormat = gfx::Format::Unknown;
        pso = dev->CreateGraphicsPipeline(desc);
    }
    if (pso == gfx::PipelineHandle::Invalid)
        return false;
    if (auto* c = static_cast<Vector4f*>(dev->MapBuffer(presentCb_))) {
        *c = {encodesOnWrite ? 1.0f : 0.0f, sharpen, 0.0f, 0.0f};
        dev->UnmapBuffer(presentCb_);
    }
    auto* cmd = dev->GetImmediateContext();
    cmd->BindPipeline(pso);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, presentCb_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, mapped_);
    cmd->Draw(3);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, gfx::TextureHandle::Invalid);
    return true;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

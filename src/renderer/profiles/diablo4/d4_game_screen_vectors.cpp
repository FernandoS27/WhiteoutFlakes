#include "renderer/profiles/diablo4/d4_game_screen_vectors.h"

#include "renderer/profiles/diablo4/d4_game_constants.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/profiles/diablo4/d4_retail_programs.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <utility>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {

// The bit every layer-4 shader's pass 0 marks, and the PostFX passes test.
constexpr u8 kDistortionMark = 0x1;
constexpr gfx::Format kMotionFormat = gfx::Format::R16G16_FLOAT;
// The engine slots the programs read: what they move, and what by.
constexpr i32 kSlotSource = 1, kSlotVectors = 6;
// ShaderParam 54: a surface's motion is a second's, and it smears over a
// sixtieth of one (half that in the game's higher frame rate modes).
constexpr f32 kShutter = 1.0f / 60.0f;
// Two frames' steps in flight.
constexpr u32 kDrawRingSlots = 16;

constexpr usize Index(D4VectorLayer layer) {
    return static_cast<usize>(layer);
}

} // namespace

D4GameScreenVectors::D4GameScreenVectors(std::function<gfx::IGFXDevice*()> device, D4RetailPrograms& module)
    : device_(std::move(device)), module_(module) {}

D4GameScreenVectors::~D4GameScreenVectors() = default;

bool D4GameScreenVectors::Init() {
    if (initTried_)
        return cbDraw_ != gfx::BufferHandle::Invalid;
    auto* dev = device_();
    if (!dev || !module_.Available())
        return false;
    initTried_ = true;
    // No program here reads the frame's rows; the module's layout binds them.
    const D4CbStatic zero{};
    cbStatic_ = dev->CreateBuffer({.size = sizeof(D4CbStatic), .usage = gfx::BufferUsage::Constant}, &zero);
    cbDraw_ = dev->CreateBuffer({.size = sizeof(D4ModuleDrawCb),
                                 .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
                                 .ringSlotsHint = kDrawRingSlots});
    return cbDraw_ != gfx::BufferHandle::Invalid;
}

void D4GameScreenVectors::ReleaseGpu() {
    auto* dev = device_();
    if (!dev || !initTried_)
        return;
    for (auto& [key, pso] : pipelines_)
        dev->Destroy(pso);
    pipelines_.clear();
    for (auto& [id, s] : samplers_)
        dev->Destroy(s);
    samplers_.clear();
    for (gfx::TextureHandle* t : {&distortion_, &motion_, &ping_, &dilate_, &dilatePing_}) {
        dev->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    for (gfx::BufferHandle* b : {&cbStatic_, &cbDraw_}) {
        dev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    width_ = height_ = 0;
    pingFormat_ = gfx::Format::Unknown;
    drawn_ = {};
    initTried_ = false;
}

// The game's distortion is R8G8_SNORM, which the same eighths in two more
// channels hold; WebGPU renders to neither.
gfx::Format D4GameScreenVectors::VectorFormat(D4VectorLayer layer) const {
    return layer == D4VectorLayer::Distortion && device_()->GetApi() != gfx::GfxApi::WebGPU
               ? gfx::Format::R8G8B8A8_SNORM
               : kMotionFormat;
}

bool D4GameScreenVectors::MakeTargets(const Scene& scene) {
    if (scene.width <= 0 || scene.height <= 0 || scene.color == gfx::TextureHandle::Invalid ||
        scene.depth == gfx::TextureHandle::Invalid || !Init())
        return false;
    if (scene.width != width_ || scene.height != height_ || scene.colorFormat != pingFormat_) {
        auto* dev = device_();
        for (gfx::TextureHandle* t : {&distortion_, &motion_, &ping_, &dilate_, &dilatePing_})
            dev->Destroy(*t);
        width_ = scene.width;
        height_ = scene.height;
        pingFormat_ = scene.colorFormat;
        distortion_ = dev->CreateColorTarget(width_, height_, VectorFormat(D4VectorLayer::Distortion));
        motion_ = dev->CreateColorTarget(width_, height_, kMotionFormat);
        ping_ = dev->CreateColorTarget(width_, height_, pingFormat_);
        dilate_ = dev->CreateColorTarget(std::max(width_ / 2, 1), std::max(height_ / 2, 1), kMotionFormat);
        dilatePing_ = dev->CreateColorTarget(std::max(width_ / 2, 1), std::max(height_ / 2, 1), kMotionFormat);
    }
    const gfx::TextureHandle all[] = {distortion_, motion_, ping_, dilate_, dilatePing_};
    return std::none_of(std::begin(all), std::end(all),
                        [](gfx::TextureHandle t) { return t == gfx::TextureHandle::Invalid; });
}

gfx::SamplerHandle D4GameScreenVectors::SamplerFor(i32 engineId) {
    if (const auto it = samplers_.find(engineId); it != samplers_.end())
        return it->second;
    return samplers_[engineId] = device_()->CreateSampler(D4SamplerDesc(engineId));
}

const D4GameScreenProgram& D4GameScreenVectors::ProgramOf(Step step, const D4GameLightPrograms& programs) {
    switch (step) {
    case Step::Distort: return programs.distortion;
    case Step::Copy: return programs.distortionCopy;
    case Step::Dilate: return programs.motionBlurDilate;
    default: return programs.motionBlur;
    }
}

bool D4GameScreenVectors::Carries(D4VectorLayer layer, const D4GameLightPrograms& programs) {
    const auto carried = [&](Step step) {
        const D4GameScreenProgram& p = ProgramOf(step, programs);
        D4RetailPrograms::Pair pair;
        return !p.ps.empty() &&
               module_.Find(D4ProgramId(p.vs), D4ProgramId(p.ps), pair) == D4RetailMiss::None;
    };
    // The copy serves both: the lone blur moves a copy of the scene too.
    return layer != D4VectorLayer::None && carried(Step::Copy) &&
           (layer == D4VectorLayer::Distortion ? carried(Step::Distort)
                                               : carried(Step::Dilate) && carried(Step::Blur));
}

gfx::PipelineHandle D4GameScreenVectors::PipelineFor(Step step, Mark mark, const D4GameLightPrograms& programs,
                                                     gfx::Format color, gfx::Format depth) {
    const PsoKey key{step, mark, color, depth};
    if (const auto it = pipelines_.find(key); it != pipelines_.end())
        return it->second;
    const D4GameScreenProgram& p = ProgramOf(step, programs);
    D4RetailPrograms::Pair pair;
    if (module_.Find(D4ProgramId(p.vs), D4ProgramId(p.ps), pair) != D4RetailMiss::None)
        return pipelines_[key] = gfx::PipelineHandle::Invalid;
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = pair.vsShader;
    desc.ps = pair.psShader;
    // The passes' states: cull none, no depth, blend off, the mark.
    desc.rasterizer.cull = gfx::CullMode::None;
    desc.depthStencil.depthTest = false;
    desc.depthStencil.depthWrite = false;
    desc.rtvFormat = color;
    desc.dsvFormat = depth;
    if (mark != Mark::Ignored) {
        desc.depthStencil.stencilTest = true;
        desc.depthStencil.stencilReadMask = desc.depthStencil.stencilWriteMask = kDistortionMark;
        desc.depthStencil.stencilCompare =
            mark == Mark::Consumed ? gfx::CompareOp::Equal : gfx::CompareOp::NotEqual;
        desc.depthStencil.stencilPass = mark == Mark::Consumed ? gfx::StencilOp::Zero : gfx::StencilOp::Keep;
    }
    return pipelines_[key] = device_()->CreateGraphicsPipeline(desc);
}

void D4GameScreenVectors::Open(gfx::TextureHandle target, gfx::TextureHandle depth, i32 width, i32 height) {
    auto* cmd = device_()->GetImmediateContext();
    cmd->BeginRenderPassLoad(target, depth, 1.0f, 0, /*loadDepth=*/true);
    cmd->SetViewport({0, 0, static_cast<f32>(width), static_cast<f32>(height), 0, 1});
    cmd->SetScissor({0, 0, width, height});
}

bool D4GameScreenVectors::Begin(D4VectorLayer layer, const Scene& scene) {
    if (layer == D4VectorLayer::None || !MakeTargets(scene))
        return false;
    const gfx::TextureHandle target = Vectors(layer);
    auto* cmd = device_()->GetImmediateContext();
    // On its own: a pass that clears its colour clears its depth.
    const f32 none[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    cmd->BeginRenderPass(target, gfx::TextureHandle::Invalid, none, 1.0f, 0);
    cmd->EndRenderPass();
    Open(target, scene.depth, width_, height_);
    targets_ = {};
    targets_.rtv = VectorFormat(layer);
    targets_.dsv = scene.depthFormat;
    drawn_[Index(layer)] = true;
    return true;
}

void D4GameScreenVectors::End() {
    device_()->GetImmediateContext()->EndRenderPass();
}

bool D4GameScreenVectors::Draw(Step step, Mark mark, const D4GameLightPrograms& programs, const Scene& scene,
                               gfx::Format color, gfx::TextureHandle source, gfx::TextureHandle vectors,
                               const Vector4f& row) {
    auto* dev = device_();
    auto* cmd = dev->GetImmediateContext();
    const gfx::PipelineHandle pso = PipelineFor(
        step, mark, programs, color, mark == Mark::Ignored ? gfx::Format::Unknown : scene.depthFormat);
    void* const rows = pso != gfx::PipelineHandle::Invalid ? dev->MapBuffer(cbDraw_) : nullptr;
    if (!rows)
        return false;
    D4ModuleDrawCb draw{};
    draw.common[0] = row;
    std::memcpy(rows, &draw, sizeof(draw));
    dev->UnmapBuffer(cbDraw_);

    const D4GameScreenProgram& p = ProgramOf(step, programs);
    cmd->BindPipeline(pso);
    for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel}) {
        cmd->BindConstantBuffer(stage, 0, cbStatic_);
        cmd->BindConstantBuffer(stage, 1, cbDraw_);
    }
    for (usize t = 0; t < p.slots.size(); ++t)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, static_cast<u32>(t),
                                p.slots[t] == kSlotVectors ? vectors : source);
    for (usize k = 0; k < p.samplers.size(); ++k)
        cmd->BindSampler(gfx::ShaderStage::Pixel, static_cast<u32>(k), SamplerFor(p.samplers[k]));
    if (mark != Mark::Ignored)
        cmd->SetStencilRef(kDistortionMark);
    cmd->Draw(3);
    for (usize t = 0; t < p.slots.size(); ++t)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, static_cast<u32>(t), gfx::TextureHandle::Invalid);
    return true;
}

// `sub_140C15D80`: across from the full-size motion, then down.
void D4GameScreenVectors::Dilate(const D4GameLightPrograms& programs, const Scene& scene) {
    auto* cmd = device_()->GetImmediateContext();
    const i32 w = std::max(width_ / 2, 1), h = std::max(height_ / 2, 1);
    const Vector4f across{0.5f / static_cast<f32>(w), 0.0f, 0.0f, 0.0f};
    const Vector4f down{0.0f, 1.0f / static_cast<f32>(h), 0.0f, 0.0f};
    Open(dilatePing_, gfx::TextureHandle::Invalid, w, h);
    Draw(Step::Dilate, Mark::Ignored, programs, scene, kMotionFormat, motion_, gfx::TextureHandle::Invalid, across);
    cmd->EndRenderPass();
    Open(dilate_, gfx::TextureHandle::Invalid, w, h);
    Draw(Step::Dilate, Mark::Ignored, programs, scene, kMotionFormat, dilatePing_, gfx::TextureHandle::Invalid, down);
    cmd->EndRenderPass();
}

void D4GameScreenVectors::Apply(const D4GameLightPrograms& programs, const Scene& scene) {
    const bool distorts = drawn_[Index(D4VectorLayer::Distortion)] && Carries(D4VectorLayer::Distortion, programs);
    const bool blurs = drawn_[Index(D4VectorLayer::MotionBlur)] && Carries(D4VectorLayer::MotionBlur, programs);
    drawn_ = {};
    if ((!distorts && !blurs) || !MakeTargets(scene))
        return;
    auto* cmd = device_()->GetImmediateContext();
    if (blurs)
        Dilate(programs, scene);

    // The scene goes to its other half and comes back. Both effects move it on
    // the way: the distortion's copy leaves the marked pixels to the
    // distortion, and the blur reads the two. One moves it on the way back.
    const bool both = distorts && blurs;
    Open(ping_, both ? scene.depth : gfx::TextureHandle::Invalid, width_, height_);
    Draw(Step::Copy, both ? Mark::Excluded : Mark::Ignored, programs, scene, pingFormat_, scene.color,
         gfx::TextureHandle::Invalid, {});
    if (both)
        Draw(Step::Distort, Mark::Consumed, programs, scene, pingFormat_, scene.color, distortion_, {});
    cmd->EndRenderPass();

    Open(scene.color, blurs ? gfx::TextureHandle::Invalid : scene.depth, width_, height_);
    if (blurs)
        Draw(Step::Blur, Mark::Ignored, programs, scene, scene.colorFormat, ping_, dilate_,
             {kShutter, 0.0f, 0.0f, 0.0f});
    else
        Draw(Step::Distort, Mark::Consumed, programs, scene, scene.colorFormat, ping_, distortion_, {});
    cmd->EndRenderPass();
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

#include "renderer/imgui/flat_layer.h"

#include "compiled_shaders.h"
#include "renderer/imgui/flat_layer_pass.h"

#include <imgui.h>

#include <algorithm>
#include <cstring>

namespace whiteout::flakes::renderer::dear_imgui {

namespace {

/// flat_layer.slang's `FlatLayerData`.
struct FlatCb {
    f32 view[4];
    f32 clip[4];
    f32 scale[4];
    u32 ctl[4];
    f32 hatch[4];
    f32 color[kFlatInks][4];
    f32 shape[kFlatInks][4];
};
static_assert(sizeof(FlatCb) == 16 * (5 + 2 * kFlatInks));

/// Pixels between a hatched triangle's lines.
constexpr f32 kHatchStep = 6.0f;
/// The vertex stage's slots for the three arrays (flat_layer.slang).
constexpr u32 kPointsSlot = 16;
constexpr u32 kElementsSlot = 17;
constexpr u32 kMarksSlot = 18;

void Unpack(u32 color, f32 (&out)[4]) {
    for (u32 i = 0; i < 4; ++i)
        out[i] = static_cast<f32>((color >> (8 * i)) & 0xFFu) / 255.0f;
}

void Run(const ImDrawList*, const ImDrawCmd* command) {
    const auto* target = static_cast<const FlatTarget*>(ImGui::GetPlatformIO().Renderer_RenderState);
    if (!target)
        return;
    // ImGui keeps the bytes and not their alignment.
    FlatDraw draw;
    std::memcpy(static_cast<void*>(&draw), command->UserCallbackData, sizeof(draw));
    target->pass.Draw(*target, draw);
}

void Ask(ImDrawList* list, FlatDraw draw) {
    if (list && draw.count != 0)
        list->AddCallback(Run, &draw, sizeof(draw));
}

u32 ElementCount(const FlatShape& shape) {
    if (!shape.points || shape.points->Count() == 0)
        return 0;
    if (shape.kind == FlatKind::Dots)
        return shape.points->Count();
    return shape.elements ? shape.elements->Count() / (shape.kind == FlatKind::Triangles ? 3u : 2u) : 0;
}

} // namespace

// ---- The arrays ---------------------------------------------------------------

void FlatArray::Write(gfx::IGFXDevice& device, const void* data, u32 count, u32 stride, bool again) {
    // One far too large goes too, so a dense mesh's is not kept for a cube's.
    const bool fits = buffer_ != gfx::BufferHandle::Invalid && again && again_ && count <= capacity_ &&
                      count >= capacity_ / 4;
    count_ = count;
    if (!fits) {
        Release(device);
        if (count == 0)
            return;
        capacity_ = again ? count + count / 4 : count;
        gfx::BufferDesc desc;
        desc.size = static_cast<u64>(capacity_) * stride;
        desc.elementStride = stride;
        desc.usage = gfx::BufferUsage::ShaderResource;
        if (again)
            desc.usage = desc.usage | gfx::BufferUsage::CpuWritable;
        // A write a frame, and one more so no frame in flight reads it.
        desc.ringSlotsHint = again ? 4 : 0;
        buffer_ = device.CreateBuffer(desc, again ? nullptr : data);
        count_ = buffer_ != gfx::BufferHandle::Invalid ? count : 0;
        again_ = again;
        if (!again || count_ == 0)
            return;
    }
    if (count == 0)
        return;
    if (void* mapped = device.MapBuffer(buffer_)) {
        std::memcpy(mapped, data, static_cast<usize>(count) * stride);
        device.UnmapBuffer(buffer_);
    }
}

void FlatArray::Release(gfx::IGFXDevice& device) {
    if (buffer_ != gfx::BufferHandle::Invalid)
        device.Destroy(buffer_);
    buffer_ = gfx::BufferHandle::Invalid;
    count_ = 0;
    capacity_ = 0;
}

// ---- Asking for a draw --------------------------------------------------------

void DrawFlat(ImDrawList* list, const FlatShape& shape, const FlatView& view, const FlatArray& marks,
              std::span<const FlatInk> inks, u32 hatch) {
    FlatDraw draw;
    draw.shape = shape;
    draw.view = view;
    draw.marks = &marks;
    draw.holds = FlatDraw::Marks::Inks;
    draw.count = std::min(ElementCount(shape), marks.Count());
    draw.hatch = hatch;
    draw.inkCount = static_cast<u32>(std::min<usize>(inks.size(), std::size(draw.inks)));
    std::copy_n(inks.begin(), draw.inkCount, draw.inks);
    Ask(list, draw);
}

void DrawFlat(ImDrawList* list, const FlatShape& shape, const FlatView& view, const FlatArray& which, u32 first,
              u32 count, const FlatInk& ink) {
    FlatDraw draw;
    draw.shape = shape;
    draw.view = view;
    draw.marks = &which;
    draw.holds = FlatDraw::Marks::Elements;
    draw.first = first;
    draw.count = ElementCount(shape) != 0 ? count : 0;
    draw.inkCount = 1;
    draw.inks[0] = ink;
    Ask(list, draw);
}

void DrawFlat(ImDrawList* list, const FlatShape& shape, const FlatView& view, const FlatInk& ink) {
    FlatDraw draw;
    draw.shape = shape;
    draw.view = view;
    draw.count = ElementCount(shape);
    draw.inkCount = 1;
    draw.inks[0] = ink;
    Ask(list, draw);
}

// ---- Drawing it ---------------------------------------------------------------

FlatLayerPass::~FlatLayerPass() {
    for (const auto& [format, pipeline] : pipelines_)
        device_.Destroy(pipeline);
    if (vs_ != gfx::ShaderHandle::Invalid)
        device_.Destroy(vs_);
    if (ps_ != gfx::ShaderHandle::Invalid)
        device_.Destroy(ps_);
    if (cb_ != gfx::BufferHandle::Invalid)
        device_.Destroy(cb_);
}

bool FlatLayerPass::Init() {
    if (!initTried_) {
        initTried_ = true;
        using namespace whiteout::flakes::Shaders;
        switch (device_.GetApi()) {
        case gfx::GfxApi::Vulkan:
            vs_ = device_.CreateShader(gfx::ShaderStage::Vertex, kFlatLayerVSSpv, sizeof(kFlatLayerVSSpv));
            ps_ = device_.CreateShader(gfx::ShaderStage::Pixel, kFlatLayerPSSpv, sizeof(kFlatLayerPSSpv));
            break;
        case gfx::GfxApi::WebGPU:
            vs_ = device_.CreateShader(gfx::ShaderStage::Vertex, kFlatLayerVSWgsl, sizeof(kFlatLayerVSWgsl));
            ps_ = device_.CreateShader(gfx::ShaderStage::Pixel, kFlatLayerPSWgsl, sizeof(kFlatLayerPSWgsl));
            break;
        case gfx::GfxApi::Metal:
            vs_ = device_.CreateShader(gfx::ShaderStage::Vertex, kFlatLayerVSMtl, sizeof(kFlatLayerVSMtl));
            ps_ = device_.CreateShader(gfx::ShaderStage::Pixel, kFlatLayerPSMtl, sizeof(kFlatLayerPSMtl));
            break;
        default:
            vs_ = device_.CreateShader(gfx::ShaderStage::Vertex, kFlatLayerVS, sizeof(kFlatLayerVS));
            ps_ = device_.CreateShader(gfx::ShaderStage::Pixel, kFlatLayerPS, sizeof(kFlatLayerPS));
            break;
        }
        // Mapped once a draw: a few draws a mesh.
        cb_ = device_.CreateBuffer({
            .size = sizeof(FlatCb),
            .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
            .ringSlotsHint = 2048,
        });
    }
    return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid &&
           cb_ != gfx::BufferHandle::Invalid;
}

gfx::PipelineHandle FlatLayerPass::Pipeline(gfx::Format rtv, gfx::Format dsv) {
    if (const auto it = pipelines_.find(rtv); it != pipelines_.end())
        return it->second;
    // ImGui's own fixed state (ImGuiRenderer::SetRtvFormat).
    gfx::GraphicsPipelineDesc desc;
    desc.vs = vs_;
    desc.ps = ps_;
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend.enable = true;
    desc.blend.srcColor = gfx::BlendFactor::SrcAlpha;
    desc.blend.dstColor = gfx::BlendFactor::InvSrcAlpha;
    desc.blend.opColor = gfx::BlendOp::Add;
    desc.blend.srcAlpha = gfx::BlendFactor::One;
    desc.blend.dstAlpha = gfx::BlendFactor::InvSrcAlpha;
    desc.blend.opAlpha = gfx::BlendOp::Add;
    desc.depthStencil.depthTest = false;
    desc.depthStencil.depthWrite = false;
    desc.rasterizer.cull = gfx::CullMode::None;
    desc.rasterizer.frontCCW = true;
    desc.rasterizer.scissorEnable = true;
    desc.rtvFormat = rtv;
    desc.dsvFormat = dsv;
    return pipelines_.emplace(rtv, device_.CreateGraphicsPipeline(desc)).first->second;
}

void FlatLayerPass::Draw(const FlatTarget& target, const FlatDraw& draw) {
    if (!Init())
        return;
    const gfx::PipelineHandle pipeline = Pipeline(target.rtv, target.dsv);
    // Each slot is bound whether the draw reads it or not, by one that stands in.
    const gfx::BufferHandle points = draw.shape.points->Handle();
    const gfx::BufferHandle elements = draw.shape.kind == FlatKind::Dots ? points : draw.shape.elements->Handle();
    const gfx::BufferHandle marks = draw.marks ? draw.marks->Handle() : elements;
    if (pipeline == gfx::PipelineHandle::Invalid || points == gfx::BufferHandle::Invalid ||
        elements == gfx::BufferHandle::Invalid || marks == gfx::BufferHandle::Invalid)
        return;
    auto* cb = static_cast<FlatCb*>(device_.MapBuffer(cb_));
    if (!cb)
        return;
    FlatCb data{};
    data.view[0] = draw.view.originX;
    data.view[1] = draw.view.originY;
    data.view[2] = draw.view.scaleX;
    data.view[3] = draw.view.scaleY;
    std::copy_n(target.clip, 4, data.clip);
    data.scale[0] = target.pixelScale;
    data.scale[1] = kHatchStep;
    data.ctl[0] = static_cast<u32>(draw.shape.kind);
    data.ctl[1] = static_cast<u32>(draw.holds);
    data.ctl[2] = draw.first;
    data.ctl[3] = target.srgb ? 1u : 0u;
    Unpack(draw.hatch, data.hatch);
    for (u32 i = 0; i < draw.inkCount; ++i) {
        const FlatInk& ink = draw.inks[i];
        Unpack(ink.color, data.color[i + 1]);
        data.shape[i + 1][0] = ink.size;
        data.shape[i + 1][1] = ink.dash;
        data.shape[i + 1][2] = ink.ring;
        data.shape[i + 1][3] = ink.ownColor ? 1.0f : 0.0f;
    }
    std::memcpy(cb, &data, sizeof(data));
    device_.UnmapBuffer(cb_);

    gfx::IGFXCommandList& cmd = target.cmd;
    cmd.BindPipeline(pipeline);
    cmd.BindConstantBuffer(gfx::ShaderStage::Vertex, 0, cb_);
    cmd.BindShaderResource(gfx::ShaderStage::Vertex, kPointsSlot, points);
    cmd.BindShaderResource(gfx::ShaderStage::Vertex, kElementsSlot, elements);
    cmd.BindShaderResource(gfx::ShaderStage::Vertex, kMarksSlot, marks);
    cmd.Draw(draw.count * (draw.shape.kind == FlatKind::Triangles ? 3u : 6u));
}

} // namespace whiteout::flakes::renderer::dear_imgui

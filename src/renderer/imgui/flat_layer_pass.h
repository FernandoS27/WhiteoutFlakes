#pragma once

// What draws a flat layer's callbacks (flat_layer.h): the shaders, a pipeline
// per target format and the constants. ImGuiRenderer owns one and hands it to
// the callbacks it runs.

#include "gfx/gfx.h"
#include "renderer/imgui/flat_layer.h"

#include <map>

namespace whiteout::flakes::renderer::dear_imgui {

/// The frame a draw callback runs in, which ImGuiRenderer::Render puts at
/// ImGui::GetPlatformIO().Renderer_RenderState. The scissor is the command's.
struct FlatTarget {
    gfx::IGFXCommandList& cmd;
    class FlatLayerPass& pass;
    /// ImGui's pixels to clip space: a scale and an offset each way.
    f32 clip[4] = {};
    /// Framebuffer pixels per ImGui pixel.
    f32 pixelScale = 1.0f;
    gfx::Format rtv = gfx::Format::Unknown;
    gfx::Format dsv = gfx::Format::Unknown;
    bool srgb = false;
};

/// One draw, as it waits in the draw list.
struct FlatDraw {
    FlatShape shape;
    FlatView view;
    const FlatArray* marks = nullptr;
    /// What `marks` holds (flat_layer.slang's kFlatMarks*).
    enum class Marks : u32 { Inks, Elements, None } holds = Marks::None;
    u32 first = 0;
    u32 count = 0;
    u32 hatch = 0;
    u32 inkCount = 0;
    FlatInk inks[kFlatInks - 1];
};

class FlatLayerPass {
public:
    explicit FlatLayerPass(gfx::IGFXDevice& device) : device_(device) {}
    ~FlatLayerPass();
    FlatLayerPass(const FlatLayerPass&) = delete;
    FlatLayerPass& operator=(const FlatLayerPass&) = delete;

    void Draw(const FlatTarget& target, const FlatDraw& draw);

private:
    /// On the first draw, so a session that never shows a layer makes nothing.
    bool Init();
    gfx::PipelineHandle Pipeline(gfx::Format rtv, gfx::Format dsv);

    gfx::IGFXDevice& device_;
    bool initTried_ = false;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    std::map<gfx::Format, gfx::PipelineHandle> pipelines_;
};

} // namespace whiteout::flakes::renderer::dear_imgui

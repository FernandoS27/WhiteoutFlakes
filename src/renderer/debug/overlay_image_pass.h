#pragma once

// ============================================================================
// The images of the active scene's overlay (scene_overlay.h): each a textured
// quad through overlay_image.slang, inside the scene pass. A pipeline per shape
// of that pass, as the line pipelines have, and the table that turns a display
// value into what this frame's target holds, built again only when the frame's
// tonemap changes.
// ============================================================================

#include "core/sc2_display.h"
#include "gfx/gfx.h"
#include "renderer/stream_vertex_buffer.h"
#include "whiteout/flakes/types.h"

#include <utility>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
enum class OverlayDepth : u8;
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes::renderer::debug {

/// The slots of an overlay's kept buffers: a list is written once a view, and
/// a frame can draw two views (a workspace's stage or camera beside the main
/// one) with three frames in flight.
inline constexpr u32 kOverlaySlots = 8;

class OverlayImagePass {
public:
    explicit OverlayImagePass(RenderService& rs) noexcept : rs_(rs) {}

    /// Before the model, @p depth `Front`: the `Behind` images, under all the
    /// scene draws next, then the `Front` ones, hidden by what is in front of
    /// them and hiding what is behind. After it, `Always`: those over everything.
    void Render(OverlayDepth depth);
    /// The frame is over: a buffer nothing needs any more goes.
    void EndFrame();
    /// Must run while the device is alive.
    void Release();

private:
    struct PsoKey {
        gfx::Format rtv = gfx::Format::Unknown;
        gfx::Format extra[3] = {};
        u32 extraCount = 0;
        gfx::Format dsv = gfx::Format::Unknown;
        bool depthTest = true;
        bool depthWrite = true;
        bool maskAlpha = false;
        bool operator==(const PsoKey&) const = default;
    };
    struct Table {
        bool tonemapped = false;
        u8 kind = 0;
        f32 exposure = 0.0f;
        u8 sc2Operator = 0;
        f32 sc2WhitePoint = 0.0f;
        core::Sc2Grade sc2Grade;
        bool sc2SceneLinear = false;
        bool operator==(const Table&) const = default;
    };

    bool Init();
    gfx::PipelineHandle Pso(const PsoKey& key);
    void UpdateTable();

    RenderService& rs_;
    bool initTried_ = false;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    /// The sheets under and around the model, and those over it: a view draws
    /// the two at different times.
    StreamVertexBuffer scene_{kOverlaySlots};
    StreamVertexBuffer over_{kOverlaySlots};
    std::vector<std::pair<PsoKey, gfx::PipelineHandle>> psos_;
    Table table_;
    bool tableBuilt_ = false;
    f32 lut_[256][4] = {}; ///< A grey, a channel each: a colour map can tint it.
};

} // namespace whiteout::flakes::renderer::debug

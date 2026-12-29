#pragma once

#include "gfx/gfx.h"
#include "renderer/debug/overlay_image_pass.h"
#include "render_target.h"
#include "renderer/scene_overlay.h"
#include "renderer/stream_vertex_buffer.h"
#include "types.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <cstring>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::renderer::debug {

/// A line buffer's smallest size, in vertices.
inline constexpr i32 kLineFloor = 256;

/// @p lines through @p buffer, which is that list's own: one written for two
/// lists of a view would lose the first.
template <class LV>
void DrawWireLines(gfx::IGFXDevice* gfx, gfx::IGFXCommandList* cmd, gfx::BufferHandle cbPerFrame,
                   StreamVertexBuffer& buffer, const std::vector<LV>& lines,
                   std::span<const gfx::Viewport> repeats = {}) {
    if (lines.empty() || !gfx)
        return;
    const auto copy = [&](LV* to) { std::memcpy(to, lines.data(), sizeof(LV) * lines.size()); };
    if (!buffer.Upload<LV>(*gfx, static_cast<i32>(lines.size()), kLineFloor, copy))
        return;
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, cbPerFrame);
    cmd->BindVertexBuffer(0, buffer.Handle(), sizeof(LV));
    if (repeats.empty())
        cmd->Draw(static_cast<u32>(lines.size()), 0);
    for (const gfx::Viewport& at : repeats) {
        cmd->SetViewport(at);
        cmd->Draw(static_cast<u32>(lines.size()), 0);
    }
}

class DebugRenderer {
public:
    explicit DebugRenderer(RenderService& rs) noexcept : rs_(rs), images_(rs) {}

    bool CreateResources();
    void DestroyResources();
    /// The frame is over: the buffer of a list no longer drawn goes.
    void EndFrame();

    void RenderGrid();
    /// Plain collision primitives — MDX CLID shapes and anything else with no
    /// rigid body behind it.
    void RenderCollisions();
    /// Physics rig bodies, coloured by kind and filtered by the three
    /// `RenderSettings::ShowPhysics*` toggles.
    void RenderPhysicsBodies();
    /// The soft-body half: particles, the constraints between them, and the
    /// capsules they collide against. Its own toggle, and its own pass — a
    /// cloth shares no geometry with a rigid body.
    void RenderClothOverlay();
    void RenderLightMarkers();
    /// The host's own world-space lines (scene_overlay.h): whatever the active
    /// scene's `SceneOverlay` holds, depth-tested half first. Nothing here
    /// decides what they are — the node editor's rig is the first caller, and
    /// the renderer is not told that is what it is drawing.
    void RenderSceneOverlay();
    /// The same overlay's images under @p depth: `Front` after the ground
    /// grid, `Always` with the lines.
    void RenderSceneImages(OverlayDepth depth) {
        images_.Render(depth);
    }

private:
    /// A list of lines a view can draw, each with a buffer of its own.
    enum class LineList : u8 {
        Grid,
        Collisions,
        PhysicsBodies,
        Cloth,
        Lights,
        Front,
        FrontStrokes,
        Behind,
        BehindStrokes,
        Always,
        AlwaysStrokes,
        Count,
    };
    StreamVertexBuffer& BufferOf(LineList list) {
        return lineBuffers_[static_cast<usize>(list)];
    }

    bool CreateGridResources();
    /// Shared body of the two shape overlays: same geometry, different
    /// selection and colouring.
    void DrawCollisionShapes(bool physicsBodies);
    static std::array<StreamVertexBuffer, static_cast<usize>(LineList::Count)> MakeLineBuffers() {
        std::array<StreamVertexBuffer, static_cast<usize>(LineList::Count)> made;
        made.fill(StreamVertexBuffer(kOverlaySlots));
        return made;
    }

    RenderService& rs_;
    OverlayImagePass images_;
    std::array<StreamVertexBuffer, static_cast<usize>(LineList::Count)> lineBuffers_ = MakeLineBuffers();

    gfx::BufferHandle gridVB_ = gfx::BufferHandle::Invalid;
    i32 gridVertCount_ = 0;
    std::vector<OverlayVertex> gridLines_; ///< The same lines, for a curve that maps their colours.
    /// The axis colours the grid was built with (`RenderSettings`), so a
    /// change of them builds it again.
    u32 gridAxisX_ = 0;
    u32 gridAxisY_ = 0;
};

} // namespace whiteout::flakes::renderer::debug

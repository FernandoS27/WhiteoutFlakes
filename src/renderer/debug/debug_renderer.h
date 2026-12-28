#pragma once

#include "gfx/gfx.h"
#include "renderer/debug/overlay_image_pass.h"
#include "render_target.h"
#include "renderer/scene_overlay.h"
#include "types.h"
#include "whiteout/flakes/types.h"

#include <cstring>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::renderer::debug {

template <class LV>
void DrawWireLines(gfx::IGFXDevice* gfx, gfx::IGFXCommandList* cmd, gfx::BufferHandle cbPerFrame,
                   const std::vector<LV>& lines, std::span<const gfx::Viewport> repeats = {}) {
    if (lines.empty() || !gfx)
        return;
    gfx::BufferDesc bd;
    bd.size = static_cast<u32>(sizeof(LV) * lines.size());
    bd.usage = gfx::BufferUsage::Vertex | gfx::BufferUsage::CpuWritable;
    bd.ringSlotsHint = 4; // one-shot per debug draw
    gfx::BufferHandle tempVB = gfx->CreateBuffer(bd);
    if (tempVB == gfx::BufferHandle::Invalid)
        return;

    if (void* mapped = gfx->MapBuffer(tempVB)) {
        std::memcpy(mapped, lines.data(), sizeof(LV) * lines.size());
        gfx->UnmapBuffer(tempVB);

        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, cbPerFrame);
        cmd->BindVertexBuffer(0, tempVB, sizeof(LV));
        if (repeats.empty())
            cmd->Draw(static_cast<u32>(lines.size()), 0);
        for (const gfx::Viewport& at : repeats) {
            cmd->SetViewport(at);
            cmd->Draw(static_cast<u32>(lines.size()), 0);
        }
    }
    gfx->Destroy(tempVB);
}

class DebugRenderer {
public:
    explicit DebugRenderer(RenderService& rs) noexcept : rs_(rs), images_(rs) {}

    bool CreateResources();
    void DestroyResources();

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
    bool CreateGridResources();
    /// Shared body of the two shape overlays: same geometry, different
    /// selection and colouring.
    void DrawCollisionShapes(bool physicsBodies);

    RenderService& rs_;
    OverlayImagePass images_;

    gfx::BufferHandle gridVB_ = gfx::BufferHandle::Invalid;
    i32 gridVertCount_ = 0;
    std::vector<OverlayVertex> gridLines_; ///< The same lines, for a curve that maps their colours.
    /// The axis colours the grid was built with (`RenderSettings`), so a
    /// change of them builds it again.
    u32 gridAxisX_ = 0;
    u32 gridAxisY_ = 0;
};

} // namespace whiteout::flakes::renderer::debug

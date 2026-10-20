#pragma once

// Mesh overlay, GPU half: packs each geoset's element buffer and issues the
// face, edge and vertex draws (DEBUG_VIEW_DESIGN.md §9). A shading model calls
// Emit from inside its own draw, once its per-draw constants and palette are
// bound, naming the overlay vertex stage that skins the way its surface
// program does. Everything is created on first use, so a session that never
// shows a wireframe allocates nothing.

#include "core/debug_view.h"
#include "core/mesh_overlay.h"
#include "core/tonemap_math.h"
#include "core/surface_vocabulary.h"
#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <map>
#include <set>
#include <utility>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::renderer::render_detail {
struct RenderableView;
}

namespace whiteout::flakes::renderer::model {
struct RenderModel;
}

namespace whiteout::flakes::renderer::mesh_overlay {

// The attachments of the pass an overlay draw lands in; its PSO must match.
struct OverlayTarget {
    gfx::Format rtv = gfx::Format::Unknown;
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    u32 extraCount = 0;
    gfx::Format dsv = gfx::Format::Unknown;
    // The target's alpha is a channel the frame reads (Diablo III's bloom
    // mask), so the overlay leaves it as the surface wrote it.
    bool keepAlpha = false;
};

struct OverlayDraw {
    const render_detail::RenderableView* view = nullptr;
    i32 geoIdx = -1;
    // The product's overlay entry for this draw's skinning, and the vertex
    // constant-buffer slot it reads MeshOverlayData from.
    gfx::ShaderHandle vs = gfx::ShaderHandle::Invalid;
    u32 cbSlot = 3;
    OverlayTarget target;
    // A geoset the source hides, drawn as a ghost (render_detail::DrawItem).
    bool ghost = false;
};

class MeshOverlayRenderer {
public:
    explicit MeshOverlayRenderer(RenderService& rs) : rs_(rs) {}

    /// @brief Once per viewport, after the frame's debug view is resolved.
    void BeginFrame(const core::DebugFrame& frame, const core::DebugTargetInfo& target, i32 width,
                    i32 height, const Matrix44f& projection, u32 backgroundRgb);

    /// @brief Whether a model drawing into `pass` should emit at all.
    bool Wants(core::PassSlot pass) const;

    /// @brief Whether this geoset draws an overlay in `pass`: asked before a
    ///        product writes its overlay constants. Under a marks-only style
    ///        (a shaded view with marks up) only a marked geoset, one with a
    ///        marked element, or a ghost does.
    bool WantsGeoset(core::PassSlot pass, const render_detail::RenderableView& view, i32 geoIdx,
                     bool ghost) const;

    /// @brief One geoset's overlay, at most once per frame however many
    ///        surfaces the geoset draws.
    void Emit(gfx::IGFXCommandList* cmd, const OverlayDraw& draw);

    /// The two walks of See-Through's face pass (core::MeshOverlayStyle::nearest).
    enum class FacePass : u8 { None, Depth, Colour };

    /// @brief Whether this frame's faces want a pass of their own, before the
    ///        scene's: a colour target with alpha and a depth of its own,
    ///        which CompositeFaces then lays over the scene.
    bool WantsFacePass() const;

    /// @brief Every model is walked once per pass, and Emit draws the faces
    ///        alone, into @p target: their depth, then their colour where it
    ///        is the nearest, each pixel once. EndFacePass after the colour walk.
    void BeginFacePass(FacePass pass, const OverlayTarget& target);
    void EndFacePass();

    /// @brief The face pass's colour, premultiplied, over the scene pass.
    void CompositeFaces(gfx::IGFXCommandList* cmd, gfx::TextureHandle faces,
                        const OverlayTarget& target);

    /// @brief Destroy everything this owns while the device is alive.
    void Release();

private:
    void ReleaseSlots();

public:

private:
    struct PsoKey {
        u64 vs = 0;
        u32 pass = 0;
        bool occluded = false;
        bool markedOnly = false;
        bool translucent = false;
        FacePass facePass = FacePass::None;
        // The colour walk's faces blend each pixel once, so a face doubled
        // back to back at one depth adds no second layer.
        bool once = false;
        gfx::Format rtv = gfx::Format::Unknown;
        gfx::Format extra0 = gfx::Format::Unknown;
        gfx::Format extra1 = gfx::Format::Unknown;
        gfx::Format extra2 = gfx::Format::Unknown;
        u32 extraCount = 0;
        bool keepAlpha = false;
        gfx::Format dsv = gfx::Format::Unknown;
        auto operator<=>(const PsoKey&) const = default;
    };

    void Init();
    gfx::PipelineHandle Pso(const PsoKey& key);
    // The geoset's whole mark, and whether it carries anything a marks-only
    // style draws.
    u8 MarkOf(const render_detail::RenderableView& view, i32 geoIdx) const;
    bool Marked(const render_detail::RenderableView& view, i32 geoIdx) const;
    // Packs the geoset's element buffer when its states, its topology or its
    // deform moved. False when the geoset has nothing to draw from.
    bool Prepare(const render_detail::RenderableView& view, i32 geoIdx);
    // The weight views' slot table for this draw, uploaded when the actor's
    // has moved: the actor's on palette Path A, the geoset's on Path B, and a
    // table of zeroes for every draw with no weight view
    // (EDIT_MODE_SKIN_DESIGN.md §4.1). Never Invalid once the device is up, so
    // t18 is always bound.
    gfx::BufferHandle SlotTableFor(const render_detail::RenderableView& view, i32 geoIdx);

    RenderService& rs_;
    bool initTried_ = false;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    // What a draw with no weight view binds at t18: 1 KB of zeroes, made once.
    gfx::BufferHandle zeroSlots_ = gfx::BufferHandle::Invalid;
    std::map<PsoKey, gfx::PipelineHandle> psos_;
    // CompositeFaces: the full-screen blit, a PSO per scene layout (only the
    // target fields of the key are set).
    gfx::ShaderHandle blitVs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle blitPs_ = gfx::ShaderHandle::Invalid;
    std::map<PsoKey, gfx::PipelineHandle> composites_;

    core::DebugFrame frame_;
    bool targetEncodesSrgb_ = false;
    f32 halfViewport_[2] = {0, 0};
    f32 depthPull_ = 0.0f;
    f32 clipToView_[3] = {0, 0, 0};
    u32 background_ = 0;
    core::DisplayCurve curve_;
    // The host's mark colours this frame (RenderSettings::SetMeshMarkColors).
    u32 selected_ = core::kMeshMarkUnset;
    u32 hovered_ = core::kMeshMarkUnset;
    // The (actor, geoset) pairs emitted this frame.
    std::set<std::pair<const model::RenderModel*, i32>> emitted_;
    // The face pass under way, the pairs its walk has emitted, and those whose
    // faces its colour walk drew, which the scene's Emit then leaves out.
    FacePass facePass_ = FacePass::None;
    OverlayTarget faceTarget_;
    std::set<std::pair<const model::RenderModel*, i32>> facePassEmitted_;
    std::set<std::pair<const model::RenderModel*, i32>> facesDrawn_;
    // Deforming geosets packed this frame: under the face pass each is emitted
    // three times a frame, and its element buffer's ring holds four maps.
    std::set<std::pair<const model::RenderModel*, i32>> packed_;
};

} // namespace whiteout::flakes::renderer::mesh_overlay

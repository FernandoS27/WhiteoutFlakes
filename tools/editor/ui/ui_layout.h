#pragma once

// ============================================================================
// Where the chrome is, and therefore where the 3D view is.
//
// The ribbon, the mode rail, the document tab strip and the Nodes inspector all
// OVERLAY the render target rather than reflowing it — the scene fills the
// target and `Viewport` has no sub-rect — so "the viewport" is a rectangle
// nobody stores. It is these subtractions, and they live here because two
// callers have to agree on them: the inspector places itself against the right
// edge, and the view cube sits in the corner the inspector leaves.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <optional>

namespace whiteout::flakes {
class ViewerApp;
}

namespace whiteout::flakes::renderer {
class Camera;
}

namespace whiteout::flakes::ui {

struct Rect {
    ImVec2 min{0, 0};
    ImVec2 max{0, 0};
};

/// The strips above the 3D view: the ribbon, plus the document tab strip when
/// there is a document to tab between.
f32 ChromeTop(const ViewerApp& app);

/// What the right-edge panel takes off the view — the Nodes inspector, the
/// Materials panel, the Animations panel or Preview's wardrobe,
/// which share one frame — at the
/// width the user dragged it to, and zero while none is up, or while it floats
/// or is minimized (ui/workspace_layout.h).
f32 InspectorWidth(const ViewerApp& app);

/// What a left-hand window (ui::LeftPanel) takes off the view while it is up
/// and docked (ui/workspace_layout.h); zero otherwise.
f32 LeftPanelWidth(const ViewerApp& app);

/// The strip under the 3D view: the Animations workspace's timeline, the Skin
/// workspace's pose strip, the Nodes and Mesh transform bar, the Workshop's
/// layer strip while Anim Layers is up, Physics ▸ Simulate's strip, the Advanced
/// strip while it is on, and zero in every other workspace
/// (EDIT_MODE_ANIMATIONS_DESIGN.md §6.1).
f32 ChromeBottom(const ViewerApp& app);

/// The timeline's three rows, each derived from the frame height so they follow
/// the DPI scale the way the ribbon does.
struct TimelineRows {
    f32 slider = 0.0f;
    f32 ruler = 0.0f;
    f32 keys = 0.0f;
    f32 controls = 0.0f;
    f32 total() const {
        return slider + ruler + keys + controls;
    }
};
TimelineRows TimelineRowHeights();

/// The Animations timeline's dope sheet (EDIT_MODE_ANIMATION_NEXT_PLAN.md T3):
/// the rows it shows in place of the track bar's keys — `TimelineState::rows`,
/// held to what fits a third of the window — and a row's height. No rows is
/// the bar.
struct DopeStripRows {
    u32 rows = 0;
    f32 row = 0.0f;
};
DopeStripRows DopeStripHeights(const ViewerApp& app);
/// The whole strip: the timeline's rows, the keys traded for the dope sheet's.
f32 TimelineStripHeight(const ViewerApp& app);

/// Anim Layers' strip (ui/workspaces/workshop/anim_layers/layer_strip.h): its transport, its ruler, and one
/// row a bar — the output, the main and each layer — from three rows to as
/// many as fit a third of the window.
struct LayerStripRows {
    f32 controls = 0.0f;
    f32 ruler = 0.0f;
    f32 row = 0.0f;
    u32 rows = 0;
    f32 total() const {
        return controls + ruler + row * static_cast<f32>(rows);
    }
};
LayerStripRows LayerStripHeights(const ViewerApp& app);

/// The Advanced strip (ui/anim_track_strip.h), a mode of the animation the
/// ribbon plays: its controls, its columns' names (`ruler`), and as many rows as
/// its top edge was dragged to, two to a third of the window. Offered where the
/// ribbon has a transport, the model is an `.m3` and no strip of the
/// workspace's own is up; its height is not the rows' to change, so another
/// animation never moves the view.
bool TrackStripOffered(const ViewerApp& app);
bool TrackStripUp(const ViewerApp& app);
LayerStripRows TrackStripHeights(const ViewerApp& app);

/// The Soft Body tool's strip (ui/workspaces/workshop/soft_body/soft_strip.h), up while its panel is on a
/// body: its transport, its ruler, and a row an effect, from two rows to as
/// many as fit a third of the window.
using SoftStripRows = LayerStripRows;
bool SoftStripUp(const ViewerApp& app);
SoftStripRows SoftStripHeights(const ViewerApp& app);

/// Physics ▸ Simulate's strip (ui/workspaces/physics/physics_timeline.h): its controls, its
/// ruler and a lane a row, as many as it has or as its top edge was dragged
/// to, from three to a third of the window (EDIT_MODE_PHYSICS_BAKE_DESIGN.md
/// §5.1).
struct PhysicsStripRows {
    f32 controls = 0.0f;
    f32 ruler = 0.0f;
    f32 row = 0.0f;
    u32 rows = 0;
    f32 total() const {
        return controls + ruler + row * static_cast<f32>(rows);
    }
};
PhysicsStripRows PhysicsStripHeights(const ViewerApp& app);

/// The 3D view's screen rectangle: the main viewport, less the strips above and
/// below it, the rail and the UV window beside it and the inspector opposite.
Rect ViewportRect(const ViewerApp& app);
/// The same less the window tray along its bottom (imgui_window_chrome.h):
/// where a box pinned to the view's foot goes, so it never covers a minimized
/// window's button. Read after the tray is drawn.
Rect ViewportRectAboveTray(const ViewerApp& app);

/// Point the free camera at a RENDER-space box and pull it back far enough that
/// the box's sphere fills the narrower of the view's two angles: 3ds Max's Zoom
/// Extents Selected, which every workspace's Z key and the node wheel's two
/// Frame sectors mean. A model camera preset is dropped first, since the free
/// camera is what moves (C31), and an empty box (`lo > hi` on any axis) does
/// nothing. The view glides there (OrbitCameraInput::GlideFrom).
///
/// Here rather than in each overlay because three of them ask for it, and a
/// fourth that solved the field of view its own way would frame differently
/// from the other three.
void FrameWorldBounds(ViewerApp& app, const Vector3f& lo, const Vector3f& hi);
/// The same for @p camera: the Effects stage's, whose scene has no presets to
/// drop (@p clearPreset false).
void FrameWorldBounds(ViewerApp& app, renderer::Camera& camera, const Vector3f& lo, const Vector3f& hi,
                      bool clearPreset);

/// A RENDER-space box, `lo` to `hi`.
struct WorldBox {
    Vector3f lo{0.0f, 0.0f, 0.0f};
    Vector3f hi{0.0f, 0.0f, 0.0f};

    Vector3f Centre() const {
        return {(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    }
};

/// While one is alive, FrameWorldBounds moves no camera and keeps the box it
/// was asked to frame instead: what a workspace's Frame would frame, measured
/// for Orbit Around Selection without a second copy of each box's sums.
class FrameMeasure {
public:
    FrameMeasure();
    ~FrameMeasure();
    FrameMeasure(const FrameMeasure&) = delete;
    FrameMeasure& operator=(const FrameMeasure&) = delete;

    /// The last box asked for, or none.
    const std::optional<WorldBox>& Box() const {
        return box_;
    }

private:
    friend void FrameWorldBounds(ViewerApp&, renderer::Camera&, const Vector3f&, const Vector3f&, bool);
    FrameMeasure* outer_ = nullptr;
    std::optional<WorldBox> box_;
};

/// The box @p frame asks FrameWorldBounds for, into @p box, with no camera
/// moved: true when it asked for one.
template <class Frame>
bool MeasureFrame(WorldBox& box, Frame&& frame) {
    const FrameMeasure measure;
    frame();
    if (!measure.Box())
        return false;
    box = *measure.Box();
    return true;
}

} // namespace whiteout::flakes::ui

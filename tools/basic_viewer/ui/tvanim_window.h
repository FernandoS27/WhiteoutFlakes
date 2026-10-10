#pragma once

// The TVAnim Editor (EDIT_MODE_TVANIM_DESIGN.md §2, §4, §5): a material layer's
// texture animation, shown as the layer's whole UV set over its texture and
// keyed by moving, turning and scaling that set with the UV window's gizmo. A
// tool window of the Animations workspace, docked against the 3D view's left
// (ui/workspace_layout.h). It has no clock of its own: it shows the timeline's
// animation at the timeline's playhead.
//
// It holds no game's arithmetic. What a drag means in track values, where the
// gizmo's box stands and which layers are offered are `edit::TvGame`'s.

#include "edit/tvanim.h"
#include "ui/track_controls.h"
#include "ui/uv_canvas.h"
#include "ui/uv_gizmo_draw.h"

#include <imgui.h>

#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class AnimationManager;
class CurveEditor;
class ViewerApp;

namespace edit {
struct TvAnimState;
}

/// Whether the window takes its dock off the view's left now: the Animations
/// workspace, a profile the tool is written for, and the window open.
bool TvAnimWindowUp(const ViewerApp& app);

class TvAnimWindow {
public:
    TvAnimWindow(UiContext& ctx, CurveEditor& curves, AnimationManager& sequences);
    ~TvAnimWindow();

    void Build();
    /// The backdrop's decodes, after the frame asked for them.
    void EndFrame();

    /// The pointer is over the canvas, so the strip's keys are the window's.
    bool Hovered() const {
        return hovered_;
    }
    /// `W`, `E`, `R` narrow the gizmo to one, the same key again widens it;
    /// `Q` puts it away; `F` frames. True when a key was taken.
    bool HandleKeys();
    /// `F`: the set at the playhead, with the tile.
    void Frame() {
        frameNext_ = true;
    }
    /// Whether a drag is held: the track bar and the view follow it.
    bool Dragging() const;

private:
    /// The set's own UVs, read once per document state: its points, the edges
    /// that outline its islands, the ones inside them, and its faces as
    /// triangles.
    struct SetGeometry {
        u64 session = 0;
        u32 revision = ~0u;
        u32 slot = ~0u;
        u32 set = ~0u;
        std::vector<Vector2f> points;
        std::vector<u32> outline;
        std::vector<u32> wire;
        std::vector<u32> triangles;
        Vector2f low{0, 0};
        Vector2f high{1, 1};
    };

    /// What the header's buttons and the notice act on this frame.
    struct Frame_ {
        const edit::TvGame* game = nullptr;
        edit::TvSubject subject;
        std::vector<edit::TvLayer> layers;
        edit::TvValues values;
        edit::PoseTime when;
        u32 clip = ~0u;
        u32 ms = 0;
        bool playing = false;
    };

    void Choose(edit::EditSession& session, edit::TvAnimState& state, const edit::TvGame& game);
    void BuildHeader(edit::EditSession& session, edit::TvAnimState& state);
    void BuildToolStrip(edit::TvAnimState& state);
    void BuildCanvas(edit::EditSession& session, edit::TvAnimState& state, f32 below);
    void BuildRows(edit::EditSession& session);
    void BuildRow(edit::EditSession& session, edit::TvTrack track);
    void BuildNotice(edit::EditSession& session, edit::TvAnimState& state);
    void BuildRemoveConfirm(edit::EditSession& session);
    void BuildTyped(edit::EditSession& session, edit::TvAnimState& state);

    const SetGeometry& GeometryOf(edit::EditSession& session);
    void DrawSet(ImDrawList* dl, const SetGeometry& geometry, bool ghost);
    /// Where the gizmo stands this frame, its frame on screen and the handle
    /// under the pointer.
    void PlaceGizmo(edit::EditSession& session, const edit::TvAnimState& state, const SetGeometry& geometry);
    bool RunGizmo(ImDrawList* dl, edit::EditSession& session, edit::TvAnimState& state);
    void DrawGizmo(ImDrawList* dl);
    /// The pivot a turn or a scale works about, in the canvas's UV.
    Vector2f PivotOf(const edit::TvAnimState& state) const;
    /// Why a press on @p handle's kind of handle would not grab, or empty.
    std::string RefusalOf(edit::EditSession& session, const edit::TvAnimState& state, uv_gizmo::Mode mode) const;
    edit::TvGate GateOf(edit::EditSession& session, const edit::TvAnimState& state, uv_gizmo::Mode mode) const;
    std::string GateText(edit::EditSession& session, const edit::TvGate& gate) const;

    /// Opens a gesture on @p tracks; false where it is refused.
    bool OpenGesture(edit::EditSession& session, u8 tracks);
    /// One frame of it: @p values written, the view told.
    void TrackGesture(edit::EditSession& session, const edit::TvValues& values, f32 turned,
                      const Vector2f* about = nullptr);
    void EndGesture(edit::EditSession& session, bool keep);
    /// The drag, while the session's host slot still holds it: Undo cancels it
    /// and a command settles it without the window.
    bool GestureOpen(const edit::EditSession& session) const;

    UiContext& ctx_;
    CurveEditor& curves_;
    AnimationManager& sequences_;
    ui::UvImageBackdrop backdrop_;
    ui::UvCanvas canvas_;
    SetGeometry geometry_;
    Frame_ frame_;
    bool frameNext_ = true;
    bool hovered_ = false;
    /// The layer was chosen, or the window pressed: the timeline's track bar
    /// is this texture animation's from the next frame (§6.3).
    bool takeBar_ = false;
    /// The document the canvas was last framed for: another one frames again.
    u64 framedSession_ = 0;
    u32 framedSlot_ = ~0u;
    u32 framedOrdinal_ = ~0u;

    /// The gizmo this frame.
    bool gizmoShown_ = false;
    uv_gizmo::Layout gizmoLayout_;
    uv_gizmo::Frame gizmoFrame_;
    uv_gizmo::Hit gizmoHot_;
    /// A press on a handle, waiting to be a drag or a click.
    uv_gizmo::Hit armed_;
    ImVec2 pressAt_{0, 0};
    /// The drag, shared with the session's host gesture; null between drags.
    /// The press's frame and layout measure it: the box turns under a turn.
    std::shared_ptr<edit::TvGesture> gesture_;
    bool gizmoDrag_ = false;
    uv_gizmo::Hit dragHit_;
    uv_gizmo::Frame pressFrame_;
    uv_gizmo::Layout pressLayout_;
    Vector2f pressPivot_{0, 0};
    Vector2f pressLocal_{0, 0};
    Vector2f lastScreen_{0, 0};
    f32 turn_ = 0.0f;
    f32 dragTurn_ = 0.0f;
    Vector2f dragDelta_{0, 0};
    Vector2f dragScale_{1, 1};
    /// A value field's drag: its track, and for Rotation the angle the field
    /// has reached, which the track's own value cannot say past a whole turn.
    bool fieldDrag_ = false;
    edit::TvTrack fieldTrack_ = edit::TvTrack::Translation;
    f32 fieldAngle_ = 0.0f;

    track_ui::NoneConfirm noneConfirm_;
    bool removeAsked_ = false;
    edit::TvRemoveEffect removeEffect_;
    char typed_[48] = {};
};

} // namespace whiteout::flakes

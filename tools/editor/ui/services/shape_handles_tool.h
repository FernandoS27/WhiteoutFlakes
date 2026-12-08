#pragma once

// ============================================================================
// The Nodes view's size handles (EDIT_MODE_RIGGING_DESIGN.md §10): the
// selection's primary node's handles (edit/shape_handles.h) projected, picked,
// drawn and dragged beside the transform gizmo, which wins where the two meet.
// The node overlay runs it after the gizmo and before its own picks, so a
// press on a handle is the handle's and never a marquee's.
// ============================================================================

#include "edit/shape_handles.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {
class EditSession;
}
namespace whiteout::flakes::tools {
struct CameraProjection;
}

namespace whiteout::flakes {

/// Where the selection's transform gizmo stood on screen this frame: its
/// centre, its arms' tips, and its rings' radius when it rotates. Another
/// tool's handles give way to it there (EDIT_MODE_SC2_EFFECTS_DESIGN.md
/// §16.2), by where it is drawn, not by what the pointer is over.
struct GizmoPrint {
    ImVec2 centre{0, 0};
    ImVec2 tips[3];
    bool rings = false;
    f32 radius = 0.0f;
};

class ShapeHandlesTool {
public:
    /// What the overlay hands one frame.
    struct Frame {
        edit::EditSession* session = nullptr;
        const tools::CameraProjection* camera = nullptr;
        /// Every node as the view drew it, by node.
        std::span<const edit::BodyFrame> frames;
        /// The gizmo's print; null when none was drawn.
        const GizmoPrint* gizmo = nullptr;
        /// A press is free to land on a handle: nothing else holds the
        /// pointer, the gizmo is not under it, no panel is.
        bool offered = false;
        /// The gizmo's move snap, Ctrl already folded in, and its step.
        bool snap = false;
        f32 step = 0.0f;
    };
    /// One frame: the handles drawn, the one under the pointer lit, a press
    /// taken, a drag carried. True while a handle is under the pointer or in
    /// hand, when the markers under it take nothing.
    bool Run(ImDrawList* dl, const Frame& frame);

    bool Dragging() const {
        return gesture_.has_value();
    }
    /// The buffer the drag in hand was pressed in (`EditSession::Serial`).
    u64 Serial() const {
        return serial_;
    }
    /// A drag in hand put back in @p session, the buffer it was pressed in,
    /// with no entry; dropped where that buffer is gone (null).
    void Cancel(edit::EditSession* session);

private:
    /// The handles on the screen, and which of them stand in front of the eye.
    void Project(const tools::CameraProjection& camera);
    void Draw(ImDrawList* dl, i32 lit) const;
    /// The readout over the pointer: each value's name and size.
    void Readout(ImDrawList* dl, const edit::ShapeHandle& handle, f32 value, f32 second) const;
    void Release(edit::EditSession& session);

    std::vector<edit::ShapeHandle> handles_;
    std::vector<ImVec2> screen_;
    std::vector<u8> onScreen_;
    std::optional<edit::ShapeGesture> gesture_;
    u64 serial_ = 0;
    ImVec2 pressAt_{0, 0};
    bool moved_ = false;
    std::pair<f32, f32> grabTravel_{0.0f, 0.0f};
};

} // namespace whiteout::flakes

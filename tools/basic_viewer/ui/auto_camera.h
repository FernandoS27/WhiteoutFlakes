#pragma once

// ============================================================================
// Auto Animate Camera in the view (the Animations workspace's View ▸ row).
// While it is on and the view looks through one of the model's cameras, the
// mouse navigates that camera as it navigates the free one, and each move is
// keyed onto it at the playhead (edit/camera_animate.h): one undo step per
// drag, and per wheel turn once the wheel rests.
//
// The mouse steers a stand-in orbit, put where the camera is every frame, and
// what it moved is the move. The view is posed from the document's keys, so
// it shows each one as it is written, not when a rebuild brings it to the
// drawn model. While the timeline plays, the model's own animation poses it.
// A StarCraft II camera is posed from the document whenever Animations looks
// through it, on or off: the drawn model's camera is its rest alone.
// ============================================================================

#include "renderer/camera.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <string>

namespace whiteout::flakes {

class ExportWindow;
struct UiContext;
class ViewerApp;

namespace edit {
class EditSession;
struct PoseTime; // anim_sample.h
} // namespace edit

class AutoCamera {
public:
    /// It stands down while @p exportWindow is up: its preview and its
    /// recording look through the camera as the model plays it.
    AutoCamera(UiContext& ctx, const ExportWindow& exportWindow);
    ~AutoCamera();

    /// Once a frame, after the timeline and the viewport bar, before the
    /// overlays that read the view: the move the mouse made keyed, the view
    /// posed, the stand-in put where the camera now is.
    void Build();

    /// What the mouse steers in place of the document's camera, or null.
    renderer::Camera* Steered() {
        return steering_ ? &rig_ : nullptr;
    }

    /// Why the row cannot be ticked now, as a catalog key, or null: the view is
    /// the free camera's, or the camera is not one a move of the view keys.
    static const char* Blocked(const ViewerApp& app);
    /// Whether a move of the view keys the camera it looks through: the row is
    /// ticked, in Animations, and nothing blocks it.
    static bool On(const ViewerApp& app);

private:
    /// The move being keyed (auto_camera.cpp), which its session also holds
    /// (`HostGesture`): an undo cancels it, anything that settles journals it.
    struct Move;

    /// The view through @p node as the document has it at @p when, lens and all.
    void PoseView(const edit::EditSession& session, u32 node, const edit::PoseTime& when, const Matrix44f& toRender);
    /// The view through a camera aimed by its node, followed while nothing keys it.
    void Follow();
    void Open(edit::EditSession& session, u32 node, const edit::PoseTime& when);
    /// Journal the open move in the tab that holds it.
    void Settle();
    void DrawRefusal() const;

    UiContext& ctx_;
    const ExportWindow& exportWindow_;
    renderer::Camera rig_;
    bool steering_ = false;
    /// Where the stand-in was put last frame, as it reads back, and for which camera.
    bool placed_ = false;
    u32 placedNode_ = 0;
    Vector3f placedEye_{0, 0, 0};
    Vector3f placedTarget_{0, 0, 0};

    std::shared_ptr<Move> move_;
    /// A button was down during it, so letting go ends it; the wheel's ends
    /// when it rests.
    bool buttoned_ = false;
    f32 idle_ = 0.0f;
    /// Why the camera cannot be keyed here, said in the view.
    std::string refusal_;
};

} // namespace whiteout::flakes

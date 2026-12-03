#pragma once

// ============================================================================
// Mouse and scroll input steering the active scene's orbital camera:
//
//     right drag   orbit — a right CLICK is the node wheel's, so the first
//                  few pixels of a press are held back (EDIT_MODE_WHEEL_PLAN.md
//                  §1, C3) and applied at once when it turns out to be a drag
//     right held   the fly keys (hotkeys::kFly, WASD QE, Shift faster) move
//                  the eye and the target together; once they have, the drag
//                  turns the view about the eye instead of orbiting
//     left drag    pan — unless an editor has claimed the button, and then it
//                  is that editor's (selection, marquee, gizmo)
//     middle drag  pan
//     wheel        zoom toward the pointer; at the orbit's closest it carries
//                  on through the target instead of stopping
//
// And a Mac's trackpad, which has no buttons to hold (the host raises these
// there alone):
//
//     two fingers  orbit; with Shift pan, with Cmd zoom toward the pointer --
//                  unless trackpad navigation is off, and then it is the wheel
//     pinch        zoom toward the pointer
//
// Orbit is on the RIGHT button because the left one is the only button a
// selection can be made with, and an editor that has to fight the camera for it
// is an editor nobody can orbit. Pan is on both of the others, so the button
// that is free in Edit Mode does the thing the left one stopped doing.
//
// The buttons named here are the program's: Preferences ▸ Mouse decides which
// of the mouse's buttons reaches each (ui/mouse_setup.h).
//
// ImGui's GLFW backend already routes the same events into ImGui, so anything
// ImGui wants (a click in a panel, the ViewCube's invisible button) never
// reaches the camera. A live camera preset locks it.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer {
class Camera;
class RenderService;
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes {

class PlaybackController;

/// How fast each gesture moves the view, as a factor on its own pace: View ▸
/// Camera Sensitivity, one for every workspace. Orbit also turns the look
/// while flying; at 1, pan keeps what is under the pointer under it.
struct CameraSpeeds {
    f32 orbit = 1.0f;
    f32 pan = 1.0f;
    f32 zoom = 1.0f;
    f32 fly = 1.0f;

    bool operator==(const CameraSpeeds&) const = default;
};

class OrbitCameraInput {
public:
    OrbitCameraInput(renderer::RenderService& service, const PlaybackController& playback);

    /// @p button and @p action are GLFW's.
    void OnMouseButton(i32 button, i32 action, f64 x, f64 y);
    void OnCursorPos(f64 x, f64 y);
    void OnScroll(f64 yoffset);
    /// @p xoffset and @p yoffset in OnScroll's units. False when trackpad
    /// navigation is off: the scroll is then the wheel's.
    bool OnTrackpadScroll(f64 xoffset, f64 yoffset);
    /// @p amount is the share the fingers moved apart by.
    void OnMagnify(f64 amount);
    void SetTrackpadNavigation(bool on) {
        trackpadNavigation_ = on;
    }
    bool TrackpadNavigation() const {
        return trackpadNavigation_;
    }
    void SetSpeeds(const CameraSpeeds& speeds) {
        speeds_ = speeds;
    }
    const CameraSpeeds& Speeds() const {
        return speeds_;
    }
    /// Once a frame, after the ImGui frame: the clip planes for the orbit's
    /// distance, and the fly keys held with the right button, at a speed in
    /// step with that distance, like pan and zoom.
    void Update(f32 dt);

    /// The node editor owns the LEFT button this frame (EDIT_MODE_DESIGN.md
    /// §7.1). Published once per frame by the host; the callbacks that read it
    /// fire during `glfwPollEvents`, so it is the previous frame's answer — the
    /// same one-frame lag `WantCaptureMouse` already has here, and invisible at
    /// 60 Hz. The right and middle buttons are never claimed: orbit and pan must
    /// not be stolen by an editor that happens to have a node under the
    /// pointer.
    void SetEditorCapture(bool on) {
        editorCapture_ = on;
    }

    /// A tool is reading the WHEEL this frame (EDIT_MODE_MODELLING_UX_DESIGN.md
    /// §7.3): Connect's and Loop Cut's open previews take it as their segment
    /// count, which is Blender's and is what a hand already on the mouse
    /// expects. Published per frame like @ref SetEditorCapture, and only ever
    /// while one of those two previews is up -- the zoom keeps the wheel
    /// everywhere else.
    void SetEditorScroll(bool on) {
        editorScroll_ = on;
    }

    /// The camera steered in place of the active scene's — the Effects
    /// stage's (EDIT_MODE_EFFECTS_DESIGN.md §3.2), or Auto Animate Camera's
    /// stand-in for the model camera (ui/workspaces/animations/auto_camera.h) — or null. Published
    /// per frame; a model camera preset locks only the document's camera.
    void SetViewCamera(renderer::Camera* camera) {
        viewCamera_ = camera;
    }

private:
    renderer::Camera& ViewCam();
    bool Locked() const;
    /// Toward the pointer by @p notches of the wheel's.
    void Zoom(f64 notches);

    renderer::RenderService& service_;
    const PlaybackController& playback_;
    renderer::Camera* viewCamera_ = nullptr;
    bool editorCapture_ = false;
    bool editorScroll_ = false;
    bool trackpadNavigation_ = true;
    CameraSpeeds speeds_;
    bool lmbDown_ = false;
    bool rmbDown_ = false;
    bool mmbDown_ = false;
    f64 lastMouseX_ = 0.0;
    f64 lastMouseY_ = 0.0;
    /// The right button's dead zone (EDIT_MODE_WHEEL_PLAN.md C3): what the
    /// press has moved so far, and the rotation it is holding back until that
    /// passes the same few pixels a quick right click is allowed to wander.
    /// `Camera::Rotate` is a bare accumulation of the deltas, so holding them
    /// and applying the sum is exactly equivalent to applying each.
    f64 rmbDragX_ = 0.0;
    f64 rmbDragY_ = 0.0;
    bool rmbOrbiting_ = false;
    /// This right press has flown: the drag looks about the eye.
    bool rmbFlying_ = false;
};

} // namespace whiteout::flakes

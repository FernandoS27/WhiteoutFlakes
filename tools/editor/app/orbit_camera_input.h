#pragma once

// ============================================================================
// Mouse and scroll input steering the active scene's orbital camera:
//
//     right drag   orbit, or look about the eye where Preferences ▸ Mouse
//                  says so (mouse::ViewDrag); with Alt, the other. A right
//                  CLICK is the node wheel's, so the first few pixels of a
//                  press are held back (EDIT_MODE_WHEEL_PLAN.md §1, C3) and
//                  applied at once when it turns out to be a drag. An orbit
//                  turns about the pivot the host finds as it starts: the
//                  selection's middle, or the model's depth in the middle of
//                  the view, so it never swings round a point the zoom left
//                  behind
//     right held   the fly keys (hotkeys::kFly, WASD QE, Shift faster) move
//                  the eye and the target together; once they have, the drag
//                  turns the view about the eye instead of orbiting
//     left drag    pan — unless an editor has claimed the button, and then it
//                  is that editor's (selection, marquee, gizmo)
//     middle drag  pan
//     wheel        zoom toward the pointer, eased in over a few frames; at the
//                  orbit's closest it carries on through the target instead
//                  of stopping
//
// And a Mac's trackpad, which has no buttons to hold (the host raises these
// there alone):
//
//     two fingers  the right drag's turn; with Shift pan, with Cmd zoom toward
//                  the pointer -- unless trackpad navigation is off, and then
//                  it is the wheel
//     pinch        zoom toward the pointer
//
// The navigation strip's handles drive the same three moves from a drag on a
// button, and a host that jumps the view (Frame, the cube) hands the jump here
// to be eased: GlideFrom.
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

#include <functional>
#include <memory>
#include <optional>

namespace whiteout::flakes::renderer {
class Camera;
class RenderService;
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes {

class PlaybackController;

/// What an orbit turns about, as the host finds it when one starts.
struct OrbitPivot {
    Vector3f point{0.0f, 0.0f, 0.0f};
    /// The selection's middle: the view swings round it wherever it is on the
    /// screen. Else the model's, of which only the depth is taken: the target
    /// moves to it along the middle of the view, and the view does not move.
    bool selection = false;
};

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
    ~OrbitCameraInput();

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
    /// Orbit Around Selection (the navigation strip): an orbit turns about the
    /// selection's middle. One setting for every workspace, saved in `[Input]`.
    void SetOrbitSelection(bool on) {
        orbitSelection_ = on;
    }
    bool OrbitSelection() const {
        return orbitSelection_;
    }
    /// Asked as an orbit starts: what it turns about, or nothing to keep the
    /// target. Set once by the host. A camera steered in place of the
    /// document's (SetViewCamera) keeps the target it has: Auto Camera keys it.
    void SetPivotSource(std::function<std::optional<OrbitPivot>()> source) {
        pivotSource_ = std::move(source);
    }
    /// The point the orbit under way turns about, for the host to mark.
    std::optional<Vector3f> ActivePivot() const;

    /// The navigation strip's drag handles: @p dx and @p dy are the pointer's
    /// pixels this frame. An orbit finds its pivot on the drag's first frame
    /// (@p started), as the right button's does.
    enum class Handle : u8 { Orbit, Pan, Zoom };
    void DragHandle(Handle handle, f32 dx, f32 dy, bool started);
    void ReleaseHandle();

    /// @p cam, the camera steered, has just been put at a new pose; ease it
    /// there from @p before instead (Frame, Reset View, the cube's faces).
    /// Any move of the view's own stops it where it is. A frame with no time
    /// in it, the harness's, ends it at once.
    void GlideFrom(renderer::Camera& cam, const renderer::Camera& before);
    /// A glide under way, put where it ends: before its scene is closed or
    /// another tab's is shown.
    void SettleGlide();

    /// Once a frame, after the ImGui frame: a glide's and the wheel's easing,
    /// the clip planes for the orbit's distance, and the fly keys held with
    /// the right button, at a speed in step with that distance, like pan and
    /// zoom.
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
    struct Glide;

    renderer::Camera& ViewCam();
    bool Locked() const;
    /// Whether the wheel may zoom the view now.
    bool Zoomable() const;
    /// Toward the pointer by @p notches of the wheel's.
    void Zoom(f64 notches);
    /// The right drag's turn, by @p dx and @p dy pixels at the orbit's speed.
    void Turn(renderer::Camera& cam, f32 dx, f32 dy);
    /// An orbit's step about the pivot, found on the orbit's first.
    void OrbitBy(renderer::Camera& cam, f32 dx, f32 dy);
    void TakePivot(renderer::Camera& cam);
    void StopGlide();

    renderer::RenderService& service_;
    const PlaybackController& playback_;
    renderer::Camera* viewCamera_ = nullptr;
    bool editorCapture_ = false;
    bool editorScroll_ = false;
    bool trackpadNavigation_ = true;
    bool orbitSelection_ = true;
    CameraSpeeds speeds_;
    std::function<std::optional<OrbitPivot>()> pivotSource_;
    /// The orbit's pivot once taken: set for a selection's, empty for the
    /// target's.
    std::optional<Vector3f> pivot_;
    bool pivotTaken_ = false;
    /// What is orbiting now: the right drag, a handle, two fingers.
    bool orbiting_ = false;
    bool handleOrbit_ = false;
    f32 trackpadIdle_ = 0.0f;
    /// Wheel notches not yet zoomed by.
    f64 zoomPending_ = 0.0;
    std::unique_ptr<Glide> glide_;
    bool lmbDown_ = false;
    bool rmbDown_ = false;
    bool mmbDown_ = false;
    f64 lastMouseX_ = 0.0;
    f64 lastMouseY_ = 0.0;
    /// The right button's dead zone (EDIT_MODE_WHEEL_PLAN.md C3): what the
    /// press has moved so far, and the turn it is holding back until that
    /// passes the same few pixels a quick right click is allowed to wander.
    /// A turn is a bare accumulation of the deltas, so holding them and
    /// applying the sum is exactly equivalent to applying each.
    f64 rmbDragX_ = 0.0;
    f64 rmbDragY_ = 0.0;
    bool rmbTurning_ = false;
    /// This right press has flown: the drag looks about the eye.
    bool rmbFlying_ = false;
};

} // namespace whiteout::flakes

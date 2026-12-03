#include "app/orbit_camera_input.h"

#include "app/viewer_tuning.h"
#include "camera_project.h"
#include "documents/playback_controller.h"
#include "renderer/camera.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "thumbnail_framing.h"
#include "ui/hotkeys.h"
#include "ui/mouse_setup.h"
#include "ui/ui_metrics.h"

#include <imgui.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

namespace whiteout::flakes {

namespace {

bool ImGuiWantsMouse() {
    return ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse;
}

// The orbit distance a step is sized by: the distance itself, but never less
// than its value a share of the framed radius out (tuning::kZoomSlowestAt).
f32 StepDistance(const renderer::Camera& cam) {
    return (std::max)(cam.GetDistance(), cam.GetSubjectRadius() * tuning::kZoomSlowestAt);
}

// A pan that keeps what is under the pointer under it: the view's height in
// world units at the target's depth, per pixel of the window's.
void PanWithPointer(renderer::Camera& cam, f64 dx, f64 dy) {
    if (!ImGui::GetCurrentContext()) {
        cam.Pan(static_cast<i32>(-dx), static_cast<i32>(dy));
        return;
    }
    const ImVec2 size = ImGui::GetMainViewport()->Size;
    const f32 height = size.y > 1.0f ? size.y : 1.0f;
    const f32 halfHeight = cam.GetDistance() * std::tan(0.5f * cam.VerticalFovAt(size.x / height));
    const f32 perPixel = 2.0f * halfHeight / height;
    cam.PanBy(static_cast<f32>(-dx) * perPixel, static_cast<f32>(dy) * perPixel);
}

} // namespace

OrbitCameraInput::OrbitCameraInput(renderer::RenderService& service, const PlaybackController& playback)
    : service_(service), playback_(playback) {}

renderer::Camera& OrbitCameraInput::ViewCam() {
    return viewCamera_ ? *viewCamera_ : service_.Scene().Camera();
}

bool OrbitCameraInput::Locked() const {
    return !viewCamera_ && playback_.CameraLocked();
}

void OrbitCameraInput::OnMouseButton(i32 button, i32 action, f64 x, f64 y) {
    if (ImGuiWantsMouse()) {
        // Forget any drag in flight, so releasing the button outside a panel
        // does not snap the camera.
        lmbDown_ = rmbDown_ = mmbDown_ = false;
        hotkeys::SetFlying(false);
        return;
    }
    const bool pressed = action == GLFW_PRESS;
    if (button == GLFW_MOUSE_BUTTON_LEFT)
        lmbDown_ = pressed && !editorCapture_;
    else if (button == GLFW_MOUSE_BUTTON_RIGHT) {
        rmbDown_ = pressed;
        rmbDragX_ = rmbDragY_ = 0.0;
        rmbOrbiting_ = false;
        rmbFlying_ = false;
        hotkeys::SetFlying(pressed);
        // Kept past the release, which the wheel reads in the next ImGui frame.
        if (pressed)
            hotkeys::SetFlew(false);
    } else if (button == GLFW_MOUSE_BUTTON_MIDDLE)
        mmbDown_ = pressed;
    lastMouseX_ = x;
    lastMouseY_ = y;
}

void OrbitCameraInput::OnCursorPos(f64 x, f64 y) {
    const f64 dx = x - lastMouseX_;
    const f64 dy = y - lastMouseY_;
    lastMouseX_ = x;
    lastMouseY_ = y;

    if (Locked() || ImGuiWantsMouse())
        return;

    auto& cam = ViewCam();
    const f64 pan = speeds_.pan;
    const f32 orbit = speeds_.orbit;
    // Re-checked here as well as at the press: the editor can claim the button
    // mid-drag (the pointer crossing a marker), and a pan that kept running
    // under a gizmo would fight it.
    if (lmbDown_ && !editorCapture_)
        PanWithPointer(cam, dx * pan, dy * pan);
    if (rmbDown_) {
        // A press that has not yet wandered further than a click is allowed to
        // is still a click, and a click is the node wheel's: the wheel opens
        // where the button went down, and the view must not have crept while
        // the user was aiming at it. Once the press crosses the threshold the
        // whole accumulated motion is applied at once, so the orbit starts
        // exactly where it would have.
        rmbDragX_ += dx;
        rmbDragY_ += dy;
        if (rmbFlying_) {
            cam.LookBy(static_cast<f32>(dx) * orbit, static_cast<f32>(dy) * orbit);
        } else if (!rmbOrbiting_) {
            // The slop is the pointer's, whatever the orbit's speed.
            constexpr f64 kSlop = ui::kMarqueeThreshold;
            rmbOrbiting_ = rmbDragX_ * rmbDragX_ + rmbDragY_ * rmbDragY_ > kSlop * kSlop;
            if (rmbOrbiting_)
                cam.RotateBy(static_cast<f32>(rmbDragX_) * orbit, static_cast<f32>(rmbDragY_) * orbit);
        } else {
            cam.RotateBy(static_cast<f32>(dx) * orbit, static_cast<f32>(dy) * orbit);
        }
    }
    // The button the editor never takes, doing what the left one does when it
    // is free — so a pan is always reachable without letting go of anything.
    if (mmbDown_)
        PanWithPointer(cam, dx * pan, dy * pan);
}

void OrbitCameraInput::Update(f32 dt) {
    auto& cam = ViewCam();
    // The clip planes follow the zoom: a model zoomed out of is never cut by
    // the far plane, nor one zoomed into by a near plane sized for the whole.
    if (!Locked() && cam.GetMode() == renderer::Camera::Mode::Orbital)
        tools::FitOrbitClip(cam);
    if (!rmbDown_ || Locked() || ImGui::GetIO().WantTextInput)
        return;
    using hotkeys::Hotkey;
    const auto axis = [](Hotkey plus, Hotkey minus) {
        return (hotkeys::Down(plus) ? 1.0f : 0.0f) - (hotkeys::Down(minus) ? 1.0f : 0.0f);
    };
    const f32 right = axis(Hotkey::FlyRight, Hotkey::FlyLeft);
    const f32 forward = axis(Hotkey::FlyForward, Hotkey::FlyBack);
    const f32 up = axis(Hotkey::FlyUp, Hotkey::FlyDown);
    if (right == 0.0f && forward == 0.0f && up == 0.0f)
        return;
    rmbFlying_ = true;
    hotkeys::SetFlew(true);
    const f32 speed = StepDistance(cam) * tuning::kFlySpeed * speeds_.fly *
                      (ImGui::GetIO().KeyShift ? tuning::kFlyFast : 1.0f);
    // Orthographic, nothing is nearer for going forward: there it is a zoom.
    if (cam.IsOrthographic()) {
        cam.ZoomSmooth(forward * speed * dt);
        cam.Fly(right * speed * dt, 0.0f, up * speed * dt);
        return;
    }
    cam.Fly(right * speed * dt, forward * speed * dt, up * speed * dt);
}

void OrbitCameraInput::OnScroll(f64 yoffset) {
    // Preferences ▸ Mouse may reverse the wheel; a pinch is not a wheel.
    Zoom(mouse::ViewZoomReversed() ? -yoffset : yoffset);
}

void OrbitCameraInput::Zoom(f64 notches) {
    if (Locked() || ImGuiWantsMouse() || editorScroll_ || !ImGui::GetCurrentContext())
        return;
    auto& cam = ViewCam();
    if (cam.GetMode() != renderer::Camera::Mode::Orbital)
        return;
    // Toward what is under the pointer, fractional notches and all.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection projection = tools::MakeCameraProjection(cam, vp->Pos, vp->Size);
    const ImVec2 pointer(vp->Pos.x + static_cast<f32>(lastMouseX_), vp->Pos.y + static_cast<f32>(lastMouseY_));
    Vector3f rayOrigin;
    Vector3f rayDir;
    tools::ScreenToRay(projection, pointer, &rayOrigin, &rayDir);
    const f32 step = tuning::kScrollZoomShare * speeds_.zoom * static_cast<f32>(notches) * StepDistance(cam);
    tools::ZoomAlongRay(cam, rayOrigin, rayDir, projection.forward, step);
}

bool OrbitCameraInput::OnTrackpadScroll(f64 xoffset, f64 yoffset) {
    if (!trackpadNavigation_)
        return false;
    // A tool reading the wheel reads it from ImGui, and a panel scrolls itself:
    // taken either way, so neither also zooms.
    if (Locked() || ImGuiWantsMouse() || editorScroll_ || !ImGui::GetCurrentContext())
        return true;
    const ImGuiIO& io = ImGui::GetIO();
    // Dear ImGui's Ctrl is the Command key on a Mac.
    if (io.KeyCtrl) {
        OnScroll(yoffset);
        return true;
    }
    // GLFW hands a trackpad's points over as tenths.
    constexpr f64 kPoints = 10.0;
    auto& cam = ViewCam();
    if (io.KeyShift) {
        PanWithPointer(cam, xoffset * kPoints * speeds_.pan, yoffset * kPoints * speeds_.pan);
        return true;
    }
    cam.RotateBy(static_cast<f32>(xoffset * kPoints) * speeds_.orbit,
                 static_cast<f32>(yoffset * kPoints) * speeds_.orbit);
    return true;
}

void OrbitCameraInput::OnMagnify(f64 amount) {
    // In wheel notches: one zooms by kScrollZoomShare of the distance.
    Zoom(amount / tuning::kScrollZoomShare);
}

} // namespace whiteout::flakes

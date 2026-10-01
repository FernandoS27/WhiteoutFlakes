#include "app/orbit_camera_input.h"

#include "app/viewer_tuning.h"
#include "documents/playback_controller.h"
#include "renderer/camera.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/hotkeys.h"
#include "ui/ui_metrics.h"

#include <imgui.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

namespace whiteout::flakes {

namespace {

bool ImGuiWantsMouse() {
    return ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse;
}

} // namespace

OrbitCameraInput::OrbitCameraInput(renderer::RenderService& service, const PlaybackController& playback)
    : service_(service), playback_(playback) {}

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

    if (playback_.CameraLocked() || ImGuiWantsMouse())
        return;

    auto& cam = service_.Scene().Camera();
    // Re-checked here as well as at the press: the editor can claim the button
    // mid-drag (the pointer crossing a marker), and a pan that kept running
    // under a gizmo would fight it.
    if (lmbDown_ && !editorCapture_)
        cam.Pan(static_cast<i32>(-dx), static_cast<i32>(dy));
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
            cam.Look(static_cast<i32>(dx), static_cast<i32>(dy));
        } else if (!rmbOrbiting_) {
            constexpr f64 kSlop = ui::kMarqueeThreshold;
            rmbOrbiting_ = rmbDragX_ * rmbDragX_ + rmbDragY_ * rmbDragY_ > kSlop * kSlop;
            if (rmbOrbiting_)
                cam.Rotate(static_cast<i32>(rmbDragX_), static_cast<i32>(rmbDragY_));
        } else {
            cam.Rotate(static_cast<i32>(dx), static_cast<i32>(dy));
        }
    }
    // The button the editor never takes, doing what the left one does when it
    // is free — so a pan is always reachable without letting go of anything.
    if (mmbDown_)
        cam.Pan(static_cast<i32>(-dx), static_cast<i32>(dy));
}

void OrbitCameraInput::Update(f32 dt) {
    if (!rmbDown_ || playback_.CameraLocked() || ImGui::GetIO().WantTextInput)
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
    auto& cam = service_.Scene().Camera();
    const f32 speed = cam.GetDistance() * tuning::kFlySpeed * (ImGui::GetIO().KeyShift ? tuning::kFlyFast : 1.0f);
    cam.Fly(right * speed * dt, forward * speed * dt, up * speed * dt);
}

void OrbitCameraInput::OnScroll(f64 yoffset) {
    if (playback_.CameraLocked() || ImGuiWantsMouse() || editorScroll_)
        return;
    service_.Scene().Camera().Zoom(static_cast<i32>(yoffset * tuning::kScrollZoomStep));
}

} // namespace whiteout::flakes

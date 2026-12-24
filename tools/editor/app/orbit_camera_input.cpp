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

#include <cmath>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

namespace whiteout::flakes {

namespace {

bool ImGuiWantsMouse() {
    return ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse;
}

bool AltHeld() {
    return ImGui::GetCurrentContext() && ImGui::GetIO().KeyAlt;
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

struct OrbitCameraInput::Glide {
    renderer::Camera* camera = nullptr;
    renderer::Camera::OrbitPose from;
    renderer::Camera::OrbitPose to;
    f32 elapsed = 0.0f;
};

OrbitCameraInput::OrbitCameraInput(renderer::RenderService& service, const PlaybackController& playback)
    : service_(service), playback_(playback) {}

OrbitCameraInput::~OrbitCameraInput() = default;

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
        orbiting_ = false;
        hotkeys::SetFlying(false);
        return;
    }
    const bool pressed = action == GLFW_PRESS;
    if (button == GLFW_MOUSE_BUTTON_LEFT)
        lmbDown_ = pressed && !editorCapture_;
    else if (button == GLFW_MOUSE_BUTTON_RIGHT) {
        rmbDown_ = pressed;
        rmbDragX_ = rmbDragY_ = 0.0;
        rmbTurning_ = false;
        rmbFlying_ = false;
        orbiting_ = false;
        pivotTaken_ = false;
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
    // Re-checked here as well as at the press: the editor can claim the button
    // mid-drag (the pointer crossing a marker), and a pan that kept running
    // under a gizmo would fight it.
    if (lmbDown_ && !editorCapture_) {
        StopGlide();
        PanWithPointer(cam, dx * pan, dy * pan);
    }
    if (rmbDown_) {
        // A press that has not yet wandered further than a click is allowed to
        // is still a click, and a click is the node wheel's: the wheel opens
        // where the button went down, and the view must not have crept while
        // the user was aiming at it. Once the press crosses the threshold the
        // whole accumulated motion is applied at once, so the turn starts
        // exactly where it would have.
        rmbDragX_ += dx;
        rmbDragY_ += dy;
        if (!rmbTurning_) {
            // The slop is the pointer's, whatever the orbit's speed.
            const f64 kSlop = f32{ui::kMarqueeThreshold};
            rmbTurning_ = rmbDragX_ * rmbDragX_ + rmbDragY_ * rmbDragY_ > kSlop * kSlop;
            if (rmbTurning_) {
                StopGlide();
                Turn(cam, static_cast<f32>(rmbDragX_), static_cast<f32>(rmbDragY_));
            }
        } else {
            Turn(cam, static_cast<f32>(dx), static_cast<f32>(dy));
        }
    }
    // The button the editor never takes, doing what the left one does when it
    // is free — so a pan is always reachable without letting go of anything.
    if (mmbDown_) {
        StopGlide();
        PanWithPointer(cam, dx * pan, dy * pan);
    }
}

void OrbitCameraInput::Turn(renderer::Camera& cam, f32 dx, f32 dy) {
    const f32 x = dx * speeds_.orbit;
    const f32 y = dy * speeds_.orbit;
    // Once the fly keys have moved the eye, the drag looks from where it is
    // now; else the drag Preferences ▸ Mouse picked, and Alt the other. Read
    // at each step, so Alt can be pressed or let go mid-drag.
    const bool look = rmbFlying_ || (mouse::ViewDrag() == mouse::Drag::Look) != AltHeld();
    orbiting_ = !look;
    if (look) {
        // A turn back to the orbit finds its pivot again: the view has moved.
        pivotTaken_ = false;
        cam.LookBy(x, y);
        return;
    }
    OrbitBy(cam, x, y);
}

void OrbitCameraInput::OrbitBy(renderer::Camera& cam, f32 dx, f32 dy) {
    if (!pivotTaken_) {
        TakePivot(cam);
        pivotTaken_ = true;
    }
    if (pivot_)
        cam.OrbitAboutBy(*pivot_, dx, dy);
    else
        cam.RotateBy(dx, dy);
}

void OrbitCameraInput::TakePivot(renderer::Camera& cam) {
    pivot_.reset();
    if (viewCamera_ || !pivotSource_ || cam.GetMode() != renderer::Camera::Mode::Orbital)
        return;
    const std::optional<OrbitPivot> found = pivotSource_();
    if (!found)
        return;
    if (found->selection) {
        pivot_ = found->point;
        return;
    }
    // The model's depth, along the middle of the view: the zoom toward the
    // pointer, a fly or a look may have left the target anywhere, and an orbit
    // about a point well off the model swings the model out of the view.
    // Orthographic, the distance is the view's scale, and moving it would
    // zoom.
    if (cam.IsOrthographic())
        return;
    const Vector3f eye = cam.GetOrbitSource();
    Vector3f forward = cam.GetTarget() - eye;
    const f32 length = forward.length();
    if (length < 1e-6f)
        return;
    forward = forward * (1.0f / length);
    const f32 depth = (found->point - eye).dot(forward);
    // Behind the eye or out of the orbit's reach, the target stays.
    if (depth <= cam.GetMinDistance() || depth >= cam.GetMaxDistance())
        return;
    cam.SetTarget(eye + forward * depth);
    cam.SetDistance(depth);
}

std::optional<Vector3f> OrbitCameraInput::ActivePivot() const {
    if (!orbiting_ && !handleOrbit_)
        return std::nullopt;
    if (pivot_)
        return pivot_;
    const renderer::Camera& cam = viewCamera_ ? *viewCamera_ : service_.Scene().Camera();
    return cam.GetTarget();
}

void OrbitCameraInput::DragHandle(Handle handle, f32 dx, f32 dy, bool started) {
    if (Locked())
        return;
    auto& cam = ViewCam();
    StopGlide();
    switch (handle) {
    case Handle::Orbit:
        if (started)
            pivotTaken_ = false;
        handleOrbit_ = true;
        OrbitBy(cam, dx * speeds_.orbit, dy * speeds_.orbit);
        break;
    case Handle::Pan:
        PanWithPointer(cam, dx * speeds_.pan, dy * speeds_.pan);
        break;
    case Handle::Zoom: {
        if (cam.GetMode() != renderer::Camera::Mode::Orbital)
            break;
        // Up is nearer, along the middle of the view and on through the
        // target, as the wheel goes.
        const Vector3f eye = cam.GetOrbitSource();
        Vector3f forward = cam.GetTarget() - eye;
        const f32 length = forward.length();
        if (length < 1e-6f)
            break;
        forward = forward * (1.0f / length);
        const f32 step = -dy * tuning::kHandleZoomShare * speeds_.zoom * StepDistance(cam);
        tools::ZoomAlongRay(cam, eye, forward, forward, step);
        break;
    }
    }
}

void OrbitCameraInput::ReleaseHandle() {
    handleOrbit_ = false;
}

void OrbitCameraInput::GlideFrom(renderer::Camera& cam, const renderer::Camera& before) {
    using Mode = renderer::Camera::Mode;
    // A model camera's pose is not the orbit's: from or to one, it jumps. So
    // does a camera not on screen, which Update would never move on.
    if (&cam != &ViewCam() || cam.GetMode() != Mode::Orbital || before.GetMode() != Mode::Orbital)
        return;
    const renderer::Camera::OrbitPose from = before.GetOrbitPose();
    const renderer::Camera::OrbitPose to = cam.GetOrbitPose();
    if (from == to)
        return;
    // A glide under way starts the new one from where it stands, which is
    // what @p before holds. Wheel notches still to come would zoom off the
    // new view.
    glide_ = std::make_unique<Glide>(Glide{&cam, from, to, 0.0f});
    zoomPending_ = 0.0;
    cam.SetOrbitPose(from);
}

void OrbitCameraInput::SettleGlide() {
    if (glide_)
        glide_->camera->SetOrbitPose(glide_->to);
    glide_.reset();
}

void OrbitCameraInput::StopGlide() {
    glide_.reset();
}

void OrbitCameraInput::Update(f32 dt) {
    auto& cam = ViewCam();
    if (glide_) {
        // A glide whose view is no longer the one steered is dropped untouched:
        // its camera may have gone with its tab.
        if (glide_->camera != &cam || Locked()) {
            glide_.reset();
        } else {
            glide_->elapsed += dt;
            const f32 t = dt > 0.0f ? (std::min)(glide_->elapsed / tuning::kGlideSeconds, 1.0f) : 1.0f;
            const f32 rest = 1.0f - t;
            const f32 eased = 1.0f - rest * rest * rest;
            cam.SetOrbitPose(t >= 1.0f ? glide_->to
                                       : renderer::Camera::BlendOrbitPose(glide_->from, glide_->to, eased));
            if (t >= 1.0f)
                glide_.reset();
        }
    }
    if (zoomPending_ != 0.0) {
        if (!Zoomable()) {
            zoomPending_ = 0.0;
        } else {
            // A share of what is left each frame, so a notch eases in and a
            // run of them flows; a frame with no time in it takes it all.
            f64 take = dt > 0.0f ? zoomPending_ * (1.0 - std::exp(-dt / tuning::kZoomEaseSeconds)) : zoomPending_;
            if (std::abs(zoomPending_ - take) < 1e-3)
                take = zoomPending_;
            zoomPending_ -= take;
            Zoom(take);
        }
    }
    trackpadIdle_ += dt;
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
    StopGlide();
    rmbFlying_ = true;
    orbiting_ = false;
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
    if (!Zoomable())
        return;
    StopGlide();
    // Preferences ▸ Mouse may reverse the wheel; a pinch is not a wheel.
    zoomPending_ += mouse::ViewZoomReversed() ? -yoffset : yoffset;
}

bool OrbitCameraInput::Zoomable() const {
    return !Locked() && !ImGuiWantsMouse() && !editorScroll_ && ImGui::GetCurrentContext() != nullptr;
}

void OrbitCameraInput::Zoom(f64 notches) {
    if (!Zoomable())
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
    StopGlide();
    // GLFW hands a trackpad's points over as tenths.
    constexpr f64 kPoints = 10.0;
    auto& cam = ViewCam();
    if (io.KeyShift) {
        PanWithPointer(cam, xoffset * kPoints * speeds_.pan, yoffset * kPoints * speeds_.pan);
        return true;
    }
    // Fingers lifted a moment ago: a new gesture, and a new pivot.
    if (trackpadIdle_ > tuning::kTrackpadGestureGap)
        pivotTaken_ = false;
    trackpadIdle_ = 0.0f;
    Turn(cam, static_cast<f32>(xoffset * kPoints), static_cast<f32>(yoffset * kPoints));
    // No button to let go of: the gesture's pivot is not marked.
    orbiting_ = false;
    return true;
}

void OrbitCameraInput::OnMagnify(f64 amount) {
    StopGlide();
    // In wheel notches: one zooms by kScrollZoomShare of the distance.
    Zoom(amount / tuning::kScrollZoomShare);
}

} // namespace whiteout::flakes

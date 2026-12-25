// The UV window's gizmo: where it stands, how it draws and what a drag of it does.

#include "ui/workspaces/uv/uv_window.h"

#include "edit/profile_edits.h"
#include "imgui_theme.h"
#include "localization.h"
#include "ui/drag_select.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/pick_lists.h"
#include "ui/track_controls.h"
#include "ui/uv_gizmo_draw.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/uv/uv_overlay.h"

#include <imgui_internal.h>

#include <cmath>

namespace whiteout::flakes {

namespace {

constexpr f32 kPi = 3.14159265358979f;

Vector2f Vec(ImVec2 v) {
    return Vector2f{v.x, v.y};
}

uv_gizmo::Mode ModeOf(UvWindow::Gizmo gizmo) {
    return gizmo == UvWindow::Gizmo::Move     ? uv_gizmo::Mode::Move
           : gizmo == UvWindow::Gizmo::Rotate ? uv_gizmo::Mode::Rotate
           : gizmo == UvWindow::Gizmo::Scale  ? uv_gizmo::Mode::Scale
                                              : uv_gizmo::Mode::All;
}

} // namespace

void UvWindow::PlaceGizmo(edit::EditSession& session, const edit::ElementScope& scope, bool offered) {
    gizmoShown_ = false;
    gizmoHot_ = {};
    if (offered && gesture_) {
        gizmoShown_ = true;
        gizmoHot_ = dragHit_;
        gizmoLayout_ = DragLayout();
        return;
    }
    if (!offered || gizmo_ == Gizmo::None || !SelectionBox(session, scope, boxLow_, boxHigh_)) {
        armed_ = {};
        return;
    }
    gizmoShown_ = true;
    gizmoLayout_ =
        uv_gizmo::LayoutOf(Vec(ToScreen(boxLow_)), Vec(ToScreen(boxHigh_)), Vec(canvas_.size), ImGuiDpiScale(), Vec(canvas_.origin));
    // Rotate and Scale turn and grow about the 2D cursor when it is the pivot;
    // each island's own centre is drawn at the selection's.
    if (session.UvView().pivot == edit::UvPivot::Cursor)
        gizmoLayout_.pivot = Vec(ToScreen(session.UvView().cursor));
    if (armed_.handle != uv_gizmo::Handle::None)
        gizmoHot_ = armed_;
    else if (hovered_ && !drag_.Pressing() && !ImGui::IsMouseDown(ImGuiMouseButton_Middle))
        gizmoHot_ = uv_gizmo::HandleAt(gizmoLayout_, ModeOf(gizmo_), Vec(ImGui::GetIO().MousePos));
}

uv_gizmo::Layout UvWindow::DragLayout() const {
    uv_gizmo::Layout layout = uv_gizmo::LayoutOf(Vec(ToScreen(pressLow_)), Vec(ToScreen(pressHigh_)), Vec(canvas_.size),
                                                 ImGuiDpiScale(), Vec(canvas_.origin));
    const Vector2f pivot = Vec(ToScreen(gesture_->pivot));
    switch (uv_gizmo::ModeOf(dragHit_.handle)) {
    case uv_gizmo::Mode::Move: {
        const Vector2f by{dragDelta_.x * canvas_.zoom, dragDelta_.y * canvas_.zoom};
        layout.low = layout.low + by;
        layout.high = layout.high + by;
        layout.centre = layout.centre + by;
        layout.pivot = layout.centre;
        break;
    }
    case uv_gizmo::Mode::Rotate:
        layout.pivot = pivot;
        break;
    case uv_gizmo::Mode::Scale:
        // So the handle held stays under the pointer.
        layout.low = pivot + (layout.low - pivot) * dragScale_;
        layout.high = pivot + (layout.high - pivot) * dragScale_;
        layout.centre = (layout.low + layout.high) * 0.5f;
        layout.pivot = pivot;
        break;
    }
    return layout;
}

void UvWindow::DrawGizmo(ImDrawList* dl) {
    uv_gizmo::Paint paint;
    paint.hot = gizmoHot_;
    paint.tool = ModeOf(gizmo_);
    paint.dragging = gesture_ != nullptr;
    paint.drag = dragHit_;
    uv_gizmo::Draw(dl, gizmoLayout_, paint);
    if (gesture_)
        DrawDragFeedback(dl);
}

void UvWindow::DrawDragFeedback(ImDrawList* dl) {
    uv_gizmo::DragPaint paint;
    paint.drag = dragHit_;
    paint.pressLow = Vec(ToScreen(pressLow_));
    paint.pressHigh = Vec(ToScreen(pressHigh_));
    paint.pressCentre = Vec(ToScreen((pressLow_ + pressHigh_) * 0.5f));
    paint.canvasMin = Vec(canvas_.origin);
    paint.canvasMax = Vec(canvas_.Max());
    paint.grabbed = std::atan2(pressUv_.y - gesture_->pivot.y, pressUv_.x - gesture_->pivot.x);
    paint.turn = dragTurn_;
    const std::string text = uv_gizmo::DragText(dragHit_, dragDelta_, dragTurn_, dragScale_);
    paint.text = text.c_str();
    uv_gizmo::DrawDragFeedback(dl, gizmoLayout_, paint);
}

bool UvWindow::RunGizmo(ImDrawList* dl, edit::EditSession& session, const edit::ElementScope& scope) {
    if (!gizmoShown_)
        return false;
    const ImGuiIO& io = ImGui::GetIO();
    const auto open = [&](uv_gizmo::Hit hit) {
        auto gesture = std::make_shared<edit::UvTransformGesture>();
        if (edit::BeginTransform(scope, *gesture).Refused())
            return;
        // The session holds it (§4.1): Undo cancels it, a command settles it,
        // and the window only looks.
        edit::EditSession::HostGesture host;
        host.apply = [gesture](edit::EditSession& s) { edit::EndTransform(s, *gesture); };
        host.cancel = [gesture](edit::EditSession& s) { edit::CancelTransform(s, *gesture); };
        host.token = gesture.get();
        session.BeginHostGesture(std::move(host));
        gesture_ = std::move(gesture);
        dragHit_ = hit;
        pressUv_ = lastUv_ = ToUv(pressAt_);
        pressLow_ = boxLow_;
        pressHigh_ = boxHigh_;
        turn_ = 0.0f;
        dragDelta_ = Vector2f{0, 0};
        dragTurn_ = 0.0f;
        dragScale_ = Vector2f{1, 1};
    };
    if (armed_.handle != uv_gizmo::Handle::None) {
        // A click if it comes up where it went down, a drag once it leaves.
        const uv_gizmo::Hit hit = armed_;
        const f32 dx = io.MousePos.x - pressAt_.x;
        const f32 dy = io.MousePos.y - pressAt_.y;
        if (hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
            armed_ = {};
        } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            armed_ = {};
            if (hit.handle == uv_gizmo::Handle::Inside)
                ClickAt(session, scope, pressAt_, false);
        } else if (dx * dx + dy * dy > io.MouseDragThreshold * io.MouseDragThreshold) {
            armed_ = {};
            open(hit);
        }
        if (!gesture_) {
            DrawGizmo(dl);
            ImGui::SetMouseCursor(uv_gizmo::CursorOf(hit));
            return true;
        }
    }
    if (!gesture_) {
        DrawGizmo(dl);
        if (gizmoHot_.handle == uv_gizmo::Handle::None)
            return false;
        ImGui::SetMouseCursor(uv_gizmo::CursorOf(gizmoHot_));
        // A double-click is a pick, never a move.
        if (!hovered_ || !ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
            ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            return false;
        pressAt_ = io.MousePos;
        armed_ = gizmoHot_;
        return true;
    }

    // In a drag: the handle's transform, every frame, journalled once on
    // release; Escape puts it all back.
    if (hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        EndDrag(session, false);
        return true;
    }
    const Vector2f now = ToUv(io.MousePos);
    Vector2f delta{0, 0};
    f32 radians = 0.0f;
    Vector2f scale{1, 1};
    switch (uv_gizmo::ModeOf(dragHit_.handle)) {
    case uv_gizmo::Mode::Move:
        // Shift holds a free move to its main axis.
        delta = uv_gizmo::MoveDelta(dragHit_.handle, pressUv_, now, io.KeyShift);
        // Snap to texels, which Ctrl inverts (§7.1).
        if (session.UvView().snap != io.KeyCtrl && textureSize_ > 0) {
            const f32 texel = 1.0f / static_cast<f32>(textureSize_);
            delta = Vector2f{std::round(delta.x / texel) * texel, std::round(delta.y / texel) * texel};
        }
        break;
    case uv_gizmo::Mode::Rotate:
        // Ctrl snaps to 15 degrees (W3).
        turn_ = uv_gizmo::Turn(turn_, gesture_->pivot, lastUv_, now);
        radians = uv_gizmo::SnapTurn(turn_, io.KeyCtrl ? 15.0f * kPi / 180.0f : 0.0f);
        break;
    case uv_gizmo::Mode::Scale:
        // Shift frees a corner's two axes; Ctrl snaps to tenths (W3).
        scale = uv_gizmo::ScaleFactors(dragHit_, gesture_->pivot, pressUv_, now, io.KeyShift,
                                       io.KeyCtrl ? 0.1f : 0.0f);
        break;
    }
    lastUv_ = now;
    dragDelta_ = delta;
    dragTurn_ = radians;
    dragScale_ = scale;
    edit::TrackTransform(scope, *gesture_, delta, radians, scale);
    edit::MoveUvTargets(scope, gesture_->meshes, gesture_->corners);
    // On screen as it happens (§11.2); the release rebuilds.
    overlay_.LiveWrite(session, *gesture_);
    gizmoLayout_ = DragLayout();
    gizmoHot_ = dragHit_;
    DrawGizmo(dl);
    ImGui::SetMouseCursor(uv_gizmo::CursorOf(dragHit_));
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        EndDrag(session, true);
    return true;
}

} // namespace whiteout::flakes

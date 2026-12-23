// The Fracture tool's blast in the view: its centre, reach and arrows, and the
// height plane with its handle.

#include "ui/workspaces/workshop/fracture/fracture_overlay.h"

#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/fracture_draft.h"
#include "edit/physics_forces.h"
#include "imgui_gizmo.h"
#include "imgui_theme.h"
#include "renderer/core/mesh_overlay.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;

} // namespace

bool FractureOverlay::BuildBlast(const edit::EditSession& session, const Matrix44f& toRender, bool blocked) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    const bool moving = drag_ == Drag::Centre || drag_ == Drag::Radius;
    // The centre is drawn while the start is shown and something reads it.
    if (!f.blastShown || !f.settings.UsesCentre()) {
        if (moving)
            EndDrag();
        return false;
    }
    Vector3f centre{0, 0, 0};
    f32 radius = 0.0f;
    if (!edit::BlastOf(session.Document(), session.ModelIndex(), f.settings, f.draft.get(), centre, radius))
        return false;
    if (moving) {
        centre = liveCentre_;
        radius = liveRadius_;
    }
    const Matrix44f fromRender = Matrix44f::inverse(toRender);
    renderer::SceneOverlay& overlay = app.Service().Scene().Overlay();
    // The sphere: three rings, faint where the model hides them.
    const Vector4f ring{1.0f, 0.5f, 0.15f, 0.95f};
    const Vector4f hidden{1.0f, 0.5f, 0.15f, 0.3f};
    constexpr u32 kSteps = 64;
    for (u32 axis = 0; axis < 3; ++axis) {
        Vector3f last{0, 0, 0};
        for (u32 k = 0; k <= kSteps; ++k) {
            const f32 a = 6.2831853f * static_cast<f32>(k) / static_cast<f32>(kSteps);
            const f32 u = std::cos(a) * radius;
            const f32 v = std::sin(a) * radius;
            const Vector3f q = transform_point(
                centre + (axis == 0 ? Vector3f{0, u, v} : axis == 1 ? Vector3f{u, 0, v} : Vector3f{u, v, 0}), toRender);
            if (k > 0) {
                overlay.AddLine(last, q, ring);
                overlay.AddLine(last, q, hidden, renderer::OverlayDepth::Behind);
            }
            last = q;
        }
    }
    // The push at rest: not over a recording that has moved the pieces.
    if (f.posed.empty() && f.settings.push != edit::FracturePush::None)
        DrawArrows(*f.draft, centre, radius, f.settings.strength * edit::OneG(session.Document()), f.settings.length,
                   f.exploded, f.settings.push == edit::FracturePush::Implode, toRender);

    // W's gizmo on the centre; its delta runs from the press.
    tools::GizmoFrame frame;
    frame.origin = drag_ == Drag::Centre ? dragFrom_ : transform_point(centre, toRender);
    tools::GizmoOptions options;
    options.owner = tools::GizmoOwner::Workshop;
    options.mode = tools::GizmoMode::Move;
    options.pixelRadius = ui::kGizmoRadius;
    options.dpiScale = ImGuiDpiScale();
    options.inputEnabled = (!blocked && drag_ == Drag::None) || drag_ == Drag::Centre;
    const tools::GizmoResult result = tools::DrawGizmo(ImGui::GetBackgroundDrawList(), camera_, frame, options);
    if (result.began && drag_ == Drag::None) {
        drag_ = Drag::Centre;
        dragFrom_ = frame.origin;
        liveRadius_ = radius;
    }
    if (drag_ == Drag::Centre) {
        liveCentre_ = transform_point(dragFrom_ + result.translation, fromRender);
        if (result.ended || (!result.dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left))) {
            drag_ = Drag::None;
            app.Edit().SetFractureBlast(liveCentre_, liveRadius_);
        }
        return true;
    }

    // The radius: a handle on the rim left of the centre as the eye sees it,
    // away from the panels on the right.
    const Vector3f c = transform_point(centre, toRender);
    const f32 reachRender = (transform_point(centre + Vector3f{radius, 0, 0}, toRender) - c).length();
    ImVec2 handle;
    if (!tools::WorldToScreen(camera_, c - camera_.right * reachRender, &handle))
        return result.hovered || drag_ == Drag::Radius;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const f32 reach = 9.0f * ImGuiDpiScale();
    const f32 dx = mouse.x - handle.x;
    const f32 dy = mouse.y - handle.y;
    const bool over = !blocked && drag_ == Drag::None && !result.hovered && dx * dx + dy * dy <= reach * reach;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImU32 ink = over || drag_ == Drag::Radius ? IM_COL32(255, 190, 110, 255) : IM_COL32(255, 128, 38, 240);
    dl->AddCircleFilled(handle, 5.5f * ImGuiDpiScale(), ink);
    dl->AddCircle(handle, 5.5f * ImGuiDpiScale(), IM_COL32(20, 20, 24, 220), 0, 1.2f);
    if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        drag_ = Drag::Radius;
        liveCentre_ = centre;
        liveRadius_ = radius;
    }
    if (drag_ == Drag::Radius) {
        // The radius the pointer's ray passes the centre at.
        Vector3f origin, direction;
        tools::ScreenToRay(camera_, mouse, &origin, &direction);
        const f32 t = (c - origin).dot(direction) / std::max(direction.dot(direction), 1e-12f);
        const Vector3f q = transform_point(origin + direction * t, fromRender);
        liveRadius_ = std::max((q - centre).length(), 1e-3f);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            drag_ = Drag::None;
            app.Edit().SetFractureBlast(liveCentre_, liveRadius_);
        }
        return true;
    }
    return over || result.hovered;
}

void FractureOverlay::DrawArrows(const edit::FractureDraft& draft, const Vector3f& centre, f32 radius, f32 accel,
                                 f32 seconds, f32 exploded, bool inward, const Matrix44f& toRender) {
    // The push the pulse gives each dynamic piece at rest (§8.3), by the
    // field's law: away from the centre, or toward it, fading to nothing at
    // the radius. Drawn as far as that speed carries it in a quarter second.
    const f32 fastest = accel * seconds;
    if (!(fastest > 0.0f) || !(radius > 0.0f))
        return;
    renderer::SceneOverlay& overlay = ctx_.app.Service().Scene().Overlay();
    const Vector3f middle = (draft.low + draft.high) * 0.5f;
    for (u32 p = 0; p < draft.result.pieces.size(); ++p) {
        if (p < draft.statics.size() && draft.statics[p] != 0)
            continue;
        const Vector3f at = draft.result.pieces[p].centroid;
        const Vector3f d = at - centre;
        const f32 distance = d.length();
        if (!(distance > 0.0f) || distance > radius)
            continue;
        const f32 speed = fastest * (1.0f - distance / radius);
        const Vector3f from = at + (at - middle) * exploded;
        const Vector3f a = transform_point(from, toRender);
        const Vector3f b = transform_point(from + d * ((inward ? -1.0f : 1.0f) * speed * 0.25f / distance), toRender);
        // Yellow to red as it is faster; strokes, so they read apart from the
        // sphere's lines.
        const f32 k = speed / fastest;
        const Vector4f colour{1.0f, 0.85f - 0.65f * k, 0.2f - 0.1f * k, 1.0f};
        const f32 half = tools::WorldSizeForPixels(camera_, a, 1.0f);
        const Vector3f toEye = camera_.eye - a;
        overlay.AddStroke(a, b, half, toEye, colour, renderer::OverlayDepth::Always);
        const Vector3f along = b - a;
        const f32 length = along.length();
        Vector3f side = cross(along, camera_.forward);
        if (length < 1e-6f || side.length() < 1e-9f)
            continue;
        side = side.normalized() * (length * 0.12f);
        const Vector3f back = b - along * 0.25f;
        overlay.AddStroke(b, back + side, half, toEye, colour, renderer::OverlayDepth::Always);
        overlay.AddStroke(b, back - side, half, toEye, colour, renderer::OverlayDepth::Always);
    }
}

bool FractureOverlay::BuildHeight(const Matrix44f& toRender, bool blocked) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    if (!f.heightArmed) {
        if (drag_ == Drag::Height)
            drag_ = Drag::None;
        return false;
    }
    const edit::FractureDraft& draft = *f.draft;
    const f32 height = drag_ == Drag::Height ? liveHeight_ : f.height;
    const Vector3f pad = (draft.high - draft.low) * 0.1f;
    const f32 x0 = draft.low.x - pad.x;
    const f32 x1 = draft.high.x + pad.x;
    const f32 y0 = draft.low.y - pad.y;
    const f32 y1 = draft.high.y + pad.y;
    const auto at = [&](f32 x, f32 y) { return transform_point(Vector3f{x, y, height}, toRender); };
    // The rim, and a grid across it, seen through the model.
    renderer::SceneOverlay& overlay = app.Service().Scene().Overlay();
    const Vector4f rim{0.95f, 0.75f, 0.2f, 0.95f};
    const Vector4f grid{0.95f, 0.75f, 0.2f, 0.35f};
    for (u32 k = 0; k <= 4; ++k) {
        const f32 u = static_cast<f32>(k) / 4.0f;
        const Vector4f& colour = k == 0 || k == 4 ? rim : grid;
        overlay.AddLine(at(x0 + (x1 - x0) * u, y0), at(x0 + (x1 - x0) * u, y1), colour, renderer::OverlayDepth::Always);
        overlay.AddLine(at(x0, y0 + (y1 - y0) * u), at(x1, y0 + (y1 - y0) * u), colour, renderer::OverlayDepth::Always);
    }
    // The handle: the plane's middle, which moves only up and down.
    const Vector3f middle = at((x0 + x1) * 0.5f, (y0 + y1) * 0.5f);
    ImVec2 screen;
    if (!tools::WorldToScreen(camera_, middle, &screen))
        return drag_ == Drag::Height;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const f32 dpi = ImGuiDpiScale();
    const f32 reach = 9.0f * dpi;
    const f32 dx = mouse.x - screen.x;
    const f32 dy = mouse.y - screen.y;
    const bool over = !blocked && drag_ == Drag::None && dx * dx + dy * dy <= reach * reach;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImU32 ink = over || drag_ == Drag::Height ? IM_COL32(255, 225, 110, 255) : IM_COL32(242, 191, 51, 235);
    const f32 s = 6.0f * dpi;
    dl->AddQuadFilled(ImVec2(screen.x, screen.y - s), ImVec2(screen.x + s, screen.y), ImVec2(screen.x, screen.y + s),
                      ImVec2(screen.x - s, screen.y), ink);
    dl->AddTriangleFilled(ImVec2(screen.x - s * 0.7f, screen.y - s * 1.4f), ImVec2(screen.x + s * 0.7f, screen.y - s * 1.4f),
                          ImVec2(screen.x, screen.y - s * 2.2f), ink);
    dl->AddTriangleFilled(ImVec2(screen.x - s * 0.7f, screen.y + s * 1.4f), ImVec2(screen.x, screen.y + s * 2.2f),
                          ImVec2(screen.x + s * 0.7f, screen.y + s * 1.4f), ink);
    if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        drag_ = Drag::Height;
        liveHeight_ = f.height;
    }
    if (drag_ != Drag::Height)
        return over;
    // Up and down, on the plane through the handle that faces the eye.
    Vector3f origin, direction;
    tools::ScreenToRay(camera_, mouse, &origin, &direction);
    const Vector3f up = (transform_point(Vector3f{0, 0, 1}, toRender) - transform_point(Vector3f{0, 0, 0}, toRender))
                            .normalized();
    Vector3f facing = camera_.forward - up * camera_.forward.dot(up);
    if (facing.length() < 1e-4f)
        facing = camera_.up - up * camera_.up.dot(up);
    Vector3f hit;
    if (facing.length() > 1e-6f && tools::RayPlane(origin, direction, middle, facing.normalized(), &hit))
        liveHeight_ = transform_point(hit, Matrix44f::inverse(toRender)).z;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        drag_ = Drag::None;
        app.Edit().SetFractureHeight(liveHeight_);
    }
    return true;
}

void FractureOverlay::FrameBlast(ViewerApp& app) {
    const edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    if (!session || !actor)
        return;
    const WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    Vector3f centre{0, 0, 0};
    f32 radius = 0.0f;
    if (!edit::BlastOf(session->Document(), session->ModelIndex(), f.settings, f.draft.get(), centre, radius))
        return;
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    Vector3f lo{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    Vector3f hi = lo * -1.0f;
    for (u32 k = 0; k < 8; ++k) {
        const Vector3f corner = centre + Vector3f{k & 1 ? radius : -radius, k & 2 ? radius : -radius,
                                                  k & 4 ? radius : -radius};
        const Vector3f q = transform_point(corner, toRender);
        lo = Vector3f{std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)};
        hi = Vector3f{std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
    }
    ui::FrameWorldBounds(app, lo, hi);
}

} // namespace whiteout::flakes

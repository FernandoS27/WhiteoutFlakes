#include "ui/hotkeys.h"
#include "ui/workspaces/uv/uv_projector_tool.h"

#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "edit/edit_space.h"
#include "imgui_theme.h"
#include "localization.h"
#include "number_fields.h"
#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes {

namespace {

namespace uv = ::whiteout::models::wem::geom::uv;

using form_kit::T;

constexpr f32 kPi = 3.14159265358979f;
/// The shape's lines: the cage's blue, the edge that maps to the image's top
/// and a round projection's wrap heavier (§4.1).
constexpr ImU32 kShape = IM_COL32(150, 200, 255, 210);
constexpr ImU32 kShapeFaint = IM_COL32(150, 200, 255, 90);
constexpr ImU32 kShapeFill = IM_COL32(150, 200, 255, 36);
constexpr ImU32 kTop = IM_COL32(255, 210, 90, 235);

} // namespace

UvProjectorTool::UvProjectorTool(UiContext& ctx, ScopeOf scope, LiveWrite live, FaceAt faceAt)
    : ctx_(ctx), scope_(std::move(scope)), live_(std::move(live)), faceAt_(std::move(faceAt)) {}

edit::UvRefusal UvProjectorTool::Open(edit::EditSession& session, uv::ProjectShape shape, edit::UvProjectAxis axis,
                                      const edit::UvProjectView& view) {
    auto state = std::make_shared<edit::UvProjector>();
    const edit::UvRefusal refused = edit::OpenProjector(scope_(session), shape, axis, view, *state);
    if (refused.Refused())
        return refused;
    // The session holds it: Settle applies it, Undo cancels it, and the tool
    // only looks, so a document closed under it takes it along.
    edit::EditSession::HostGesture gesture;
    gesture.apply = [state](edit::EditSession& s) { edit::ApplyProjector(s, *state); };
    gesture.cancel = [state](edit::EditSession& s) { edit::CancelProjector(s, *state); };
    gesture.token = state.get();
    session.BeginHostGesture(std::move(gesture));
    state_ = state;
    placeCaddy_ = true;
    pickingFace_ = false;
    dragging_ = false;
    live_(session, state->edit.changes);
    return {};
}

bool UvProjectorTool::IsOpen(const edit::EditSession& session) const {
    const std::shared_ptr<edit::UvProjector> state = state_.lock();
    return state && state->open && session.HostToken() == state.get();
}

void UvProjectorTool::Apply(edit::EditSession& session) {
    const std::shared_ptr<edit::UvProjector> state = state_.lock();
    if (!state || !IsOpen(session))
        return;
    session.EndHostGesture(state.get());
    edit::ApplyProjector(session, *state);
    state_.reset();
}

void UvProjectorTool::Cancel(edit::EditSession& session) {
    const std::shared_ptr<edit::UvProjector> state = state_.lock();
    if (!state || !IsOpen(session))
        return;
    session.EndHostGesture(state.get());
    edit::CancelProjector(session, *state);
    state_.reset();
}

void UvProjectorTool::StandDown(edit::EditSession* session) {
    if (dragging_) {
        tools::ResetGizmo(tools::GizmoOwner::Uv);
        dragging_ = false;
    }
    pickingFace_ = false;
    if (session && IsOpen(*session))
        Apply(*session);
}

void UvProjectorTool::Changed(edit::EditSession& session, edit::UvProjector& projector) {
    edit::TrackProjector(scope_(session), projector);
    live_(session, projector.edit.changes);
}

void UvProjectorTool::Reprojected(edit::EditSession& session, edit::UvProjector& projector) {
    Changed(session, projector);
    session.RequestRebuild();
}

std::pair<f32, f32> UvWindowFrame::FreeBottom(ImVec2 viewMin, ImVec2 viewMax, f32 height) const {
    const bool over = id != 0 && max.y > viewMax.y - height && min.y < viewMax.y && max.x > viewMin.x &&
                      min.x < viewMax.x;
    if (!over)
        return {viewMin.x, viewMax.x};
    if (min.x - viewMin.x >= viewMax.x - max.x)
        return {viewMin.x, std::max(viewMin.x, min.x)};
    return {std::min(viewMax.x, max.x), viewMax.x};
}

void UvWindowFrame::DrawUnderCurrent() const {
    ImGuiWindow* self = ImGui::GetCurrentWindow();
    ImGuiWindow* window = id != 0 ? ImGui::FindWindowByID(id) : nullptr;
    if (self && window && ImGui::FindWindowDisplayIndex(window) > ImGui::FindWindowDisplayIndex(self))
        ImGui::BringWindowToDisplayBehind(window, self);
}

bool UvProjectorTool::Build(edit::EditSession& session, const edit::UvProjectView& view, bool blocked,
                            const UvWindowFrame& window) {
    const std::shared_ptr<edit::UvProjector> state = state_.lock();
    if (!state || !IsOpen(session)) {
        if (dragging_)
            tools::ResetGizmo(tools::GizmoOwner::Uv);
        dragging_ = false;
        pickingFace_ = false;
        state_.reset();
        return false;
    }
    edit::UvProjector& projector = *state;
    ViewerApp& app = ctx_.app;
    const renderer::model::Actor* actor = app.Playback().FocusActor();
    if (!actor)
        return false;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection camera =
        tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    DrawShape(dl, camera, toRender, projector);
    bool took = BuildCaddy(session, projector, view, window);
    if (!IsOpen(session))
        return true;

    // The gizmo, on the frame: a move places the projector, a turn about N
    // places a round one's seam, a scale sets the map's aspect.
    const ImGuiIO& io = ImGui::GetIO();
    tools::GizmoFrame g;
    g.origin = transform_point(projector.frame.origin, toRender);
    const Vector3f axes[3] = {projector.frame.axisU, projector.frame.axisV, projector.frame.axisN};
    for (u32 a = 0; a < 3; ++a) {
        const Vector3f axis = transform_normal(axes[a], toRender);
        g.axis[a] = axis.length() > 1e-12f ? axis.normalized() : g.axis[a];
    }
    tools::GizmoOptions options;
    options.owner = tools::GizmoOwner::Uv;
    options.mode = mode_;
    options.pixelRadius = ui::kGizmoRadius;
    options.dpiScale = ImGuiDpiScale();
    // Ctrl snaps a turn to 15 degrees and a scale to tenths (W3).
    if (io.KeyCtrl) {
        options.rotateSnapRad = 15.0f * kPi / 180.0f;
        options.scaleSnap = 0.1f;
    }
    options.inputEnabled = (!blocked && !took) || dragging_;
    const tools::GizmoResult result = tools::DrawGizmo(dl, camera, g, options);
    if (result.began) {
        dragging_ = true;
        dragFrame_ = projector.frame;
        dragScale_ = projector.scale;
    }
    if (dragging_ && (result.changed || result.began)) {
        const Matrix44f delta = toRender * result.delta * Matrix44f::inverse(toRender);
        if (mode_ == tools::GizmoMode::Scale) {
            projector.scale = Vector3f{dragScale_.x * result.scale.x, dragScale_.y * result.scale.y,
                                       dragScale_.z * result.scale.z};
        } else {
            projector.frame.origin = transform_point(dragFrame_.origin, delta);
            // Kept a right-handed unit frame whatever the float error.
            const Vector3f u = transform_normal(dragFrame_.axisU, delta).normalized();
            const Vector3f v = transform_normal(dragFrame_.axisV, delta);
            const Vector3f n = cross(u, v).normalized();
            projector.frame.axisU = u;
            projector.frame.axisN = n;
            projector.frame.axisV = cross(n, u);
        }
        Changed(session, projector);
    }
    // Released, or dropped by the widget itself (its origin went behind the eye).
    if (result.ended || (dragging_ && !result.dragging)) {
        dragging_ = false;
        // The drawn vertices split where the projection cuts, which a live
        // write cannot do: the release rebuilds.
        session.RequestRebuild();
    }
    took = took || result.hovered || result.dragging;
    // Normal Align: the next click on the model puts the plane on that face.
    if (pickingFace_ && !took && !blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const std::pair<u32, u32> hit = faceAt_(io.MousePos);
        if (hit.first != ~0u) {
            edit::AlignProjectorToFace(scope_(session), projector, hit.first, hit.second);
            live_(session, projector.edit.changes);
            session.RequestRebuild();
        }
        pickingFace_ = false;
        took = true;
    }
    return took;
}

void UvProjectorTool::DrawShape(ImDrawList* dl, const tools::CameraProjection& camera, const Matrix44f& toRender,
                                const edit::UvProjector& projector) const {
    const uv::ProjectFrame& f = projector.frame;
    const Vector3f size{projector.half.x * projector.scale.x, projector.half.y * projector.scale.y,
                        projector.half.z * projector.scale.z};
    // A point of the shape, in its frame's units of its own half extents.
    const auto at = [&](f32 u, f32 v, f32 n) {
        const Vector3f p = f.origin + f.axisU * (u * size.x) + f.axisV * (v * size.y) + f.axisN * (n * size.z);
        ImVec2 out(-1e9f, -1e9f);
        tools::WorldToScreen(camera, transform_point(p, toRender), &out);
        return out;
    };
    const f32 dpi = ImGuiDpiScale();
    const auto line = [&](ImVec2 a, ImVec2 b, ImU32 colour, f32 width) {
        if (a.x > -1e8f && b.x > -1e8f)
            dl->AddLine(a, b, colour, width * dpi);
    };
    // A ring round the V axis at height @p v, of radius @p r in U and N.
    constexpr u32 kSides = 48;
    const auto ring = [&](f32 v, f32 ru, f32 rn, ImU32 colour, f32 width, bool fill) {
        ImVec2 points[kSides];
        for (u32 i = 0; i < kSides; ++i) {
            const f32 t = 2.0f * kPi * static_cast<f32>(i) / kSides;
            points[i] = at(std::sin(t) * ru, v, -std::cos(t) * rn);
        }
        // Filled only whole: a point behind the eye would smear it over the view.
        bool whole = true;
        for (const ImVec2& p : points)
            whole = whole && p.x > -1e8f;
        if (fill && whole)
            dl->AddConvexPolyFilled(points, kSides, kShapeFill);
        for (u32 i = 0; i < kSides; ++i)
            line(points[i], points[(i + 1) % kSides], colour, width);
    };
    switch (projector.shape) {
    case uv::ProjectShape::Planar: {
        const ImVec2 c[4] = {at(-1, -1, 0), at(1, -1, 0), at(1, 1, 0), at(-1, 1, 0)};
        if (c[0].x > -1e8f && c[1].x > -1e8f && c[2].x > -1e8f && c[3].x > -1e8f)
            dl->AddConvexPolyFilled(c, 4, kShapeFill);
        // The edge that maps to the image's top, heavier, with a tick.
        line(c[0], c[1], kTop, 2.5f);
        line(c[1], c[2], kShape, 1.5f);
        line(c[2], c[3], kShape, 1.5f);
        line(c[3], c[0], kShape, 1.5f);
        line(at(0, -1, 0), at(0, -1.2f, 0), kTop, 2.5f);
        // U and V, the image's right and down.
        line(at(0, 0, 0), at(0.6f, 0, 0), kShape, 2.0f);
        line(at(0, 0, 0), at(0, 0.6f, 0), kShapeFaint, 2.0f);
        break;
    }
    case uv::ProjectShape::Box: {
        const f32 s[2] = {-1.0f, 1.0f};
        for (const f32 a : s)
            for (const f32 b : s) {
                line(at(-1, a, b), at(1, a, b), kShape, 1.5f);
                line(at(a, -1, b), at(a, 1, b), kShape, 1.5f);
                line(at(a, b, -1), at(a, b, 1), kShape, 1.5f);
            }
        // The front's top edge: the image's top of the side it looks at.
        line(at(-1, -1, -1), at(1, -1, -1), kTop, 2.5f);
        break;
    }
    case uv::ProjectShape::Cylinder: {
        const f32 r = std::max(size.x, size.z);
        const f32 ru = r / std::max(size.x, 1e-6f);
        const f32 rn = r / std::max(size.z, 1e-6f);
        ring(-1.0f, ru, rn, kTop, 2.0f, projector.cap);
        ring(1.0f, ru, rn, kShape, 1.5f, projector.cap);
        for (u32 k = 0; k < 4; ++k) {
            const f32 t = 0.5f * kPi * static_cast<f32>(k);
            const f32 u = std::sin(t) * ru;
            const f32 n = -std::cos(t) * rn;
            // k == 2 is +N: the back, where it wraps.
            line(at(u, -1, n), at(u, 1, n), k == 2 ? kTop : kShapeFaint, k == 2 ? 3.0f : 1.5f);
        }
        break;
    }
    case uv::ProjectShape::Sphere: {
        const f32 r = std::max({size.x, size.y, size.z});
        const f32 ru = r / std::max(size.x, 1e-6f);
        const f32 rv = r / std::max(size.y, 1e-6f);
        const f32 rn = r / std::max(size.z, 1e-6f);
        ring(0.0f, ru, rn, kShape, 1.5f, false);
        // Two meridians, the one at the back heavier: the seam.
        constexpr u32 kHalf = 24;
        for (u32 i = 0; i < kHalf; ++i) {
            const f32 a = kPi * static_cast<f32>(i) / kHalf;
            const f32 b = kPi * static_cast<f32>(i + 1) / kHalf;
            line(at(std::sin(a) * ru, -std::cos(a) * rv, 0), at(std::sin(b) * ru, -std::cos(b) * rv, 0), kShapeFaint,
                 1.5f);
            line(at(-std::sin(a) * ru, -std::cos(a) * rv, 0), at(-std::sin(b) * ru, -std::cos(b) * rv, 0), kShapeFaint,
                 1.5f);
            line(at(0, -std::cos(a) * rv, -std::sin(a) * rn), at(0, -std::cos(b) * rv, -std::sin(b) * rn), kShapeFaint,
                 1.5f);
            line(at(0, -std::cos(a) * rv, std::sin(a) * rn), at(0, -std::cos(b) * rv, std::sin(b) * rn), kTop, 3.0f);
        }
        const ImVec2 pole = at(0, -rv, 0);
        if (pole.x > -1e8f)
            dl->AddCircleFilled(pole, 3.5f * dpi, kTop);
        break;
    }
    }
}

bool UvProjectorTool::BuildCaddy(edit::EditSession& session, edit::UvProjector& projector,
                                 const edit::UvProjectView& view, const UvWindowFrame& window) {
    edit::UvViewOptions& options = session.UvView();
    if (placeCaddy_) {
        // At the foot of the 3D view, in the part the UV window leaves free.
        const ui::Rect rect = ui::ViewportRectAboveTray(ctx_.app);
        const f32 foot = ImGui::GetFontSize() * 4.0f;
        const auto [from, to] = window.FreeBottom(rect.min, rect.max, foot);
        const f32 x = to - from >= ImGui::GetFontSize() * 16.0f ? (from + to) * 0.5f : (rect.min.x + rect.max.x) * 0.5f;
        ImGui::SetNextWindowPos(ImVec2(x, rect.max.y - foot), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::SetNextWindowFocus();
        placeCaddy_ = false;
    }
    static constexpr const char* kShapes[] = {"uv.panel.project.planar", "uv.panel.project.cylinder",
                                              "uv.panel.project.sphere", "uv.panel.project.box"};
    char title[160];
    std::snprintf(title, sizeof(title), "%s: %s###uvprojector", T("uv.projector.title"),
                  T(kShapes[static_cast<u32>(projector.shape)]));
    // Focused as it opens: Enter and Esc still reach Apply and Cancel (§5.2),
    // since the keys stand back only for a text field.
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoNavFocus |
                                        ImGuiWindowFlags_NoDocking;
    bool hovered = false;
    bool apply = false;
    bool cancel = false;
    if (ImGui::Begin(title, nullptr, kFlags)) {
        // Never under the window its work shows in.
        window.DrawUnderCurrent();
        hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
        // Align: the frame again from the faces, or on a face clicked.
        ImGui::TextUnformatted(T("uv.projector.align"));
        static constexpr std::pair<edit::UvProjectAxis, const char*> kAxes[] = {
            {edit::UvProjectAxis::Fit, "uv.panel.project.fit"},
            {edit::UvProjectAxis::X, "X"},
            {edit::UvProjectAxis::Y, "Y"},
            {edit::UvProjectAxis::Z, "Z"},
            {edit::UvProjectAxis::View, "uv.panel.project.view"}};
        for (const auto& [axis, key] : kAxes) {
            ImGui::SameLine();
            const bool literal = key[0] != 'u';
            char label[96];
            std::snprintf(label, sizeof(label), "%s##uvprojalign%u", literal ? key : T(key), static_cast<u32>(axis));
            if (ImGui::SmallButton(label)) {
                options.projectAxis = static_cast<u8>(axis);
                edit::AlignProjector(scope_(session), projector, axis, view);
                live_(session, projector.edit.changes);
                session.RequestRebuild();
            }
        }
        ImGui::SameLine();
        if (pickingFace_)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        const bool normal = ImGui::SmallButton(T("uv.projector.normal"));
        if (pickingFace_)
            ImGui::PopStyleColor();
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("uv.projector.normal.tip"));
        if (normal)
            pickingFace_ = !pickingFace_;
        // Turn: a quarter about the look, and the two flips.
        ImGui::TextUnformatted(T("uv.projector.turn"));
        ImGui::SameLine();
        if (ImGui::SmallButton(T("uv.projector.rotate90"))) {
            edit::TurnProjector(projector);
            Reprojected(session, projector);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(T("uv.tool.flip_u"))) {
            projector.flipU = !projector.flipU;
            Reprojected(session, projector);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(T("uv.tool.flip_v"))) {
            projector.flipV = !projector.flipV;
            Reprojected(session, projector);
        }
        // Size (Q3): the model's density, or so many units a tile.
        ImGui::TextUnformatted(T("uv.projector.size"));
        ImGui::SameLine();
        bool world = projector.size == edit::UvProjectSize::World;
        if (ImGui::RadioButton(T("uv.projector.density"), !world) && world) {
            world = false;
            projector.size = edit::UvProjectSize::ModelDensity;
            options.projectSize = 0;
            Reprojected(session, projector);
        }
        ImGui::SameLine();
        if (ImGui::RadioButton(T("uv.projector.world"), world) && !world) {
            world = true;
            projector.size = edit::UvProjectSize::World;
            options.projectSize = 1;
            Reprojected(session, projector);
        }
        if (world) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
            f32 units = projector.world;
            if (ui::DragFloat("##uvprojworld", &units, 1.0f, 1.0f, 100000.0f, "%.0f") && units > 0.0f) {
                projector.world = units;
                options.projectWorld = units;
            }
            if (ImGui::IsItemDeactivatedAfterEdit())
                Reprojected(session, projector);
            if (ImGui::IsItemHovered())
                ui::Tooltip(T("uv.projector.world.tip"));
        }
        if (projector.shape == uv::ProjectShape::Cylinder) {
            bool cap = projector.cap;
            if (ImGui::Checkbox(T("uv.projector.cap"), &cap)) {
                projector.cap = cap;
                options.projectCap = cap;
                Reprojected(session, projector);
            }
            if (ImGui::IsItemHovered())
                ui::Tooltip(T("uv.projector.cap.tip"));
        } else if (projector.shape == uv::ProjectShape::Box) {
            ImGui::TextDisabled("%s", T("uv.projector.box"));
        }
        ImGui::Separator();
        apply = ImGui::Button(T("edit.mesh.tool.apply"));
        if (ImGui::IsItemHovered())
            ui::Tooltip(hotkeys::KeysLine(hotkeys::Hotkey::Apply).c_str());
        ImGui::SameLine();
        cancel = ImGui::Button(T("edit.mesh.tool.cancel"));
        if (ImGui::IsItemHovered())
            ui::Tooltip(hotkeys::KeysLine(hotkeys::Hotkey::Cancel).c_str());
    }
    ImGui::End();
    if (apply)
        applyAsked_ = true;
    else if (cancel)
        Cancel(session);
    return hovered || apply || cancel;
}

} // namespace whiteout::flakes

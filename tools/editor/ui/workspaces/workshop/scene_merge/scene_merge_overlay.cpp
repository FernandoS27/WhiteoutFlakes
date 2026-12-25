#include "ui/workspaces/workshop/scene_merge/scene_merge_overlay.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/mesh_pick.h"
#include "edit/transform_options.h"
#include "imgui_gizmo.h"
#include "imgui_theme.h"
#include "renderer/core/mesh_overlay.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

constexpr u32 kNone = ~0u;
constexpr f32 kPi = 3.14159265f;

bool InMerger(const DocumentState& state) {
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Workshop &&
           state.workshop->tool == WorkshopState::Tool::SceneMerge;
}

/// The drag in render space, scale made one factor for all three axes — the
/// one the drag moved furthest — since a pivot rig places a group exactly only
/// under a uniform scale.
Matrix44f WorldDelta(const tools::GizmoResult& result, const tools::GizmoFrame& frame, edit::TransformTool tool) {
    if (tool != edit::TransformTool::Scale)
        return result.delta;
    f32 k = 1.0f;
    for (const f32 s : {result.scale.x, result.scale.y, result.scale.z})
        if (std::abs(s - 1.0f) > std::abs(k - 1.0f))
            k = s;
    wem::Transform to;
    to.translation = frame.origin * -1.0f;
    wem::Transform scale;
    scale.scale = {k, k, k};
    wem::Transform back;
    back.translation = frame.origin;
    return wem::ToMatrix(to) * wem::ToMatrix(scale) * wem::ToMatrix(back);
}

wem::Placement PlacementOf(const Matrix44f& delta) {
    const wem::Transform t = wem::FromMatrix(delta);
    wem::Placement placement;
    placement.rotation = t.rotation.normalized();
    placement.scale = (t.scale.x + t.scale.y + t.scale.z) / 3.0f;
    placement.translation = t.translation;
    return placement;
}

} // namespace

SceneMergeOverlay::SceneMergeOverlay(UiContext& ctx) : ctx_(ctx) {}

void SceneMergeOverlay::Build() {
    ViewerApp& app = ctx_.app;
    DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    model::Actor* actor = app.Playback().FocusActor();
    const bool shown = InMerger(state) && session && actor;
    if (!shown) {
        hovered_ = kNone;
        pressing_ = false;
        wantsMouse_ = false;
        Publish(false);
        return;
    }
    WorkshopState& ws = *state.workshop;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const std::vector<edit::SceneGroup>& groups =
        groups_.Of(model, session->Serial(), session->Generation(), ws.groups);
    std::vector<u8> pickable(model.meshes.size(), 0);
    u32 selected = kNone;
    for (u32 g = 0; g < groups.size(); ++g) {
        if (groups[g].root == wem::kInvalidNode)
            continue;
        for (const u32 m : groups[g].meshes)
            if (m < pickable.size())
                pickable[m] = 1;
        if (ws.groups[g] == ws.group)
            selected = g;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    camera_ = tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    ImGuiIO& io = ImGui::GetIO();
    // Alt+left falls through to the camera, which pans with it.
    const bool blocked = io.WantCaptureMouse || io.KeyAlt;

    // The gizmo first: a press on a handle is the drag's, never a pick.
    bool onGizmo = false;
    if (selected != kNone && (ws.mergeDragging || edit::GroupPlacesAnything(model, groups[selected]))) {
        const edit::SceneGroup& group = groups[selected];
        const edit::TransformOptions& opts = session->Gizmo();
        tools::GizmoFrame frame;
        frame.origin = transform_point(edit::GroupOrigin(model.nodes, group.root), toRender);
        const bool invert = io.KeyCtrl;
        tools::GizmoOptions options;
        options.owner = tools::GizmoOwner::Workshop;
        options.mode = ws.mergeTool == edit::TransformTool::Rotate  ? tools::GizmoMode::Rotate
                       : ws.mergeTool == edit::TransformTool::Scale ? tools::GizmoMode::Scale
                                                                     : tools::GizmoMode::Move;
        options.pixelRadius = ui::kGizmoRadius;
        options.dpiScale = ImGuiDpiScale();
        if (opts.snapTranslate != invert)
            options.translateSnap = std::max(opts.translateStep, 0.001f);
        if (opts.snapRotate != invert)
            options.rotateSnapRad = std::max(opts.rotateStepDeg, 0.1f) * kPi / 180.0f;
        if (opts.snapScale != invert)
            options.scaleSnap = std::max(opts.scaleStepPct, 0.1f) / 100.0f;
        options.inputEnabled = !blocked || ws.mergeDragging;
        const tools::GizmoResult result =
            tools::DrawGizmo(ImGui::GetBackgroundDrawList(), camera_, frame, options);
        onGizmo = result.hovered || result.dragging;
        if (result.began || (ws.mergeDragging && (result.changed || result.ended))) {
            ws.mergeDragging = true;
            ws.mergeDrag = toRender * WorldDelta(result, frame, ws.mergeTool) * Matrix44f::inverse(toRender);
        }
        if (result.ended && ws.mergeDragging) {
            ws.mergeDragging = false;
            const wem::Placement placement = PlacementOf(*ws.mergeDrag);
            // Held until the rebuild lands; nothing to hold when nothing moved.
            if (!app.Edit().PlaceSceneGroup(placement))
                ws.mergeDrag.reset();
        }
    } else if (ws.mergeDragging) {
        tools::ResetGizmo(tools::GizmoOwner::Workshop);
        ws.mergeDragging = false;
        ws.mergeDrag.reset();
    }

    // The group under the pointer, cast against the rest positions.
    hovered_ = kNone;
    if (!blocked && !onGizmo && !ws.mergeDragging && ImGui::IsMousePosValid()) {
        Vector3f origin, direction;
        tools::ScreenToRay(camera_, io.MousePos, &origin, &direction);
        const edit::MeshHit hit = edit::PickMesh(*session, toRender, origin, direction, pickable);
        if (hit.Hit())
            for (u32 g = 0; g < groups.size() && hovered_ == kNone; ++g)
                if (std::binary_search(groups[g].meshes.begin(), groups[g].meshes.end(), hit.mesh))
                    hovered_ = g;
    }
    wantsMouse_ = !blocked || ws.mergeDragging || pressing_;

    // A click picks the group, or none on empty ground; a drag picks nothing.
    if (!pressing_ && !blocked && !onGizmo && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        pressing_ = true;
        pressAt_ = io.MousePos;
    }
    if (pressing_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        pressing_ = false;
        const f32 dx = io.MousePos.x - pressAt_.x;
        const f32 dy = io.MousePos.y - pressAt_.y;
        if (std::sqrt(dx * dx + dy * dy) <= ui::kMarqueeThreshold) {
            ws.group = hovered_ != kNone ? ws.groups[hovered_] : std::string();
        }
    }
    Publish(true);
}

void SceneMergeOverlay::Publish(bool shown) {
    ViewerApp& app = ctx_.app;
    renderer::RenderService& service = app.Service();
    model::Actor* actor = app.Playback().FocusActor();
    const u32 handle = actor ? actor->handle : 0;
    if (markedActor_ != 0 && (markedActor_ != handle || !shown)) {
        service.SetGeosetMarks(markedActor_, {});
        markedActor_ = 0;
    }
    if (!shown || !actor)
        return;
    const DocumentState& state = app.Documents().ActiveState();
    const WorkshopState& ws = *state.workshop;
    const edit::EditSession* session = app.Edit().Session();
    const std::vector<edit::SceneGroup>& groups =
        groups_.Of(session->Document().models[session->ModelIndex()], session->Serial(), session->Generation(),
                   ws.groups);
    std::vector<renderer::core::GeosetMark> marks;
    const auto mark = [&](const edit::SceneGroup& group, u8 flags) {
        for (const u32 m : group.meshes) {
            if (m >= state.drawn->Parts().size())
                continue;
            for (const u32 g : state.drawn->Parts()[m])
                marks.push_back({static_cast<i32>(g), flags});
        }
    };
    for (u32 g = 0; g < groups.size(); ++g) {
        if (groups[g].root == wem::kInvalidNode)
            continue;
        if (ws.groups[g] == ws.group)
            mark(groups[g], renderer::core::kMeshElementSelected);
        if (g == hovered_)
            mark(groups[g], renderer::core::kMeshElementHovered);
    }
    service.SetGeosetMarks(handle, marks);
    markedActor_ = handle;
}

void SceneMergeOverlay::FrameGroup(ViewerApp& app) {
    const DocumentState& state = app.Documents().ActiveState();
    const edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    if (!session || !actor)
        return;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const edit::SceneGroup group = edit::FindGroup(model, state.workshop->group);
    if (group.root == wem::kInvalidNode)
        return;
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    Vector3f lo{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    Vector3f hi = lo * -1.0f;
    const auto grow = [&](const Vector3f& p) {
        const Vector3f q = transform_point(p, toRender);
        lo = Vector3f{std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)};
        hi = Vector3f{std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
    };
    for (const u32 m : group.meshes) {
        const wem::Extent box = edit::MeshRestBox(model, m);
        if (!(box.minimum.x <= box.maximum.x))
            continue;
        grow(box.minimum);
        grow(box.maximum);
    }
    // A group of nodes alone frames where they stand.
    if (!(lo.x <= hi.x))
        for (const u32 n : group.nodes)
            grow(edit::GroupOrigin(model.nodes, n));
    if (lo.x <= hi.x)
        ui::FrameWorldBounds(app, lo, hi);
}

} // namespace whiteout::flakes

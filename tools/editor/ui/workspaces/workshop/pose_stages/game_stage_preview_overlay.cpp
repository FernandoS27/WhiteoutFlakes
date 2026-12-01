#include "ui/workspaces/workshop/pose_stages/game_stage_preview_overlay.h"

#include "app/viewer_app.h"
#include "camera_project.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/game_stage_preview.h"
#include "imgui_theme.h"
#include "renderer/core/mesh_overlay.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

// The ground in an earth tone and the aim point in the turret's warning
// orange: lines in the scene, which stays dark under either interface.
const Vector4f kGround{0.55f, 0.47f, 0.32f, 1.0f};
const Vector4f kGroundBehind{0.22f, 0.19f, 0.13f, 1.0f};
const Vector4f kAim{1.0f, 0.55f, 0.1f, 1.0f};
const Vector4f kAimHovered{1.0f, 0.8f, 0.4f, 1.0f};
constexpr f32 kGrabPixels = 12.0f;

} // namespace

StagePreviewOverlay::StagePreviewOverlay(UiContext& ctx) : ctx_(ctx) {}

void StagePreviewOverlay::Build() {
    wantsMouse_ = false;
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    if (state.mode != ViewerMode::Edit || !session || !actor || !wem::IsStarCraft(session->DrawnProfile()) ||
        !actor->bounds.valid) {
        dragging_ = false;
        return;
    }
    edit::StagePreview& preview = session->State<edit::StagePreview>();
    // Dragged only while the tool is up: in a workspace of its own, another
    // overlay owns the press.
    const bool tool = preview.toolShown;
    preview.toolShown = false;
    if (!preview.ground && !preview.aim) {
        dragging_ = false;
        return;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection camera =
        tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    const Matrix44f& toRender = actor->ScaledWorldTransform();
    renderer::SceneOverlay& overlay = app.Service().Scene().Overlay();
    const Vector3f low = actor->bounds.min;
    const Vector3f high = actor->bounds.max;
    const Vector3f centre = (low + high) * 0.5f;
    const f32 reach = std::max({high.x - low.x, high.y - low.y, 1e-3f});

    // The ground: a grid twice the model's footprint, lines in front and dim
    // where the model hides them.
    if (preview.ground) {
        constexpr i32 kLines = 9;
        const f32 half = reach;
        for (i32 i = 0; i < kLines; ++i) {
            const f32 t = -half + 2.0f * half * static_cast<f32>(i) / static_cast<f32>(kLines - 1);
            const auto at = [&](f32 x, f32 y) {
                return transform_point(Vector3f{x, y, edit::PreviewGroundZ(preview, x, y)}, toRender);
            };
            const Vector3f a = at(centre.x + t, centre.y - half), b = at(centre.x + t, centre.y + half);
            const Vector3f c = at(centre.x - half, centre.y + t), d = at(centre.x + half, centre.y + t);
            for (const auto& [from, to] : {std::pair{a, b}, std::pair{c, d}}) {
                overlay.AddLine(from, to, kGround);
                overlay.AddLine(from, to, kGroundBehind, renderer::OverlayDepth::Behind);
            }
        }
    }

    if (!preview.aim)
        return;
    // In front of the model, at its middle's height, the first time it shows:
    // StarCraft II faces -Y.
    if (!preview.aimPlaced) {
        preview.aimPoint = Vector3f{centre.x, low.y - reach * 0.75f, centre.z};
        preview.aimPlaced = true;
    }
    const Vector3f marker = transform_point(preview.aimPoint, toRender);
    const f32 arm = tools::WorldSizeForPixels(camera, marker, kGrabPixels * ImGuiDpiScale());
    ImVec2 onScreen;
    const bool visible = tools::WorldToScreen(camera, marker, &onScreen);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool hovered = visible && std::hypot(mouse.x - onScreen.x, mouse.y - onScreen.y) <= kGrabPixels * ImGuiDpiScale();

    if (tool && !dragging_ && hovered && !ImGui::GetIO().WantCaptureMouse &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        dragging_ = true;
        grabbed_ = marker;
    }
    if (dragging_) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            dragging_ = false;
        } else {
            // Along the view's plane through where it was grabbed.
            Vector3f origin, direction;
            tools::ScreenToRay(camera, mouse, &origin, &direction);
            if (tools::RayPlane(origin, direction, grabbed_, camera.forward, &grabbed_))
                preview.aimPoint = transform_point(grabbed_, Matrix44f::inverse(toRender));
        }
        wantsMouse_ = true;
    } else if (tool && hovered) {
        wantsMouse_ = true;
    }
    const Vector4f ink = dragging_ || hovered ? kAimHovered : kAim;
    for (const Vector3f& axis : {Vector3f{1, 0, 0}, Vector3f{0, 1, 0}, Vector3f{0, 0, 1}}) {
        overlay.AddLine(marker - axis * arm, marker + axis * arm, ink);
        overlay.AddLine(marker - axis * arm, marker + axis * arm, Vector4f{ink.x * 0.4f, ink.y * 0.4f, ink.z * 0.4f, 1.0f},
                        renderer::OverlayDepth::Behind);
    }
}

} // namespace whiteout::flakes

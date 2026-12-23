// A `CORN` emitter in the view: what the Effects overlay draws of a PopcornFX one.

#include "ui/workspaces/effects/effect_overlay.h"

#include "app/viewer_app.h"
#include "camera_project.h"
#include "edit/anim_sample.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_mesh_source.h"
#include "edit/physics_wire.h"
#include "edit/sc2_effect_fields.h"
#include "imgui_gizmo.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"
#include "ui/workspaces/effects/effect_stage.h"

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;

} // namespace

void EffectOverlay::BuildCorn(edit::EditSession& session, u32 node, const edit::Basis& b, renderer::model::Actor& actor,
                              bool offered) {
    renderer::RenderService& service = ctx_.app.Service();
    const renderer::SceneId scene = stage_.ViewScene();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection projection =
        tools::MakeCameraProjection(service.SceneAt(scene).Camera(), vp->Pos, vp->Size);
    // The effect's measured radius, smoothed over the last second.
    if (cornEffect_ != node) {
        cornRadii_.clear();
        cornEffect_ = node;
    }
    const f64 now = ImGui::GetTime();
    renderer::EffectInspect inspect;
    const i32 id = stage_.RuntimeId(node);
    if (id >= 0 && service.InspectEmitter(scene, actor.handle, renderer::EffectKind::Corn, id, Matrix44f::identity(),
                                          renderer::kInspectBounds, inspect) &&
        inspect.hasBounds)
        cornRadii_.emplace_back(now, 0.5f * (inspect.boundsMax - inspect.boundsMin).length());
    while (!cornRadii_.empty() && cornRadii_.front().first < now - 1.0)
        cornRadii_.pop_front();
    f32 radius = 0.0f;
    for (const auto& [at, r] : cornRadii_)
        radius += r;
    radius = cornRadii_.empty() ? 0.0f : radius / static_cast<f32>(cornRadii_.size());
    if (radius <= 1e-3f && !cornCapture_)
        return;

    tools::HandleOptions h;
    h.owner = tools::GizmoOwner::Effects;
    h.shape = tools::HandleShape::Ring;
    h.origin = b.origin;
    // Facing the eye, as Weld's threshold: a size has no plane of its own.
    h.direction = projection.forward;
    h.radius = 0.0f;
    h.value = cornCapture_ ? cornValue_ : radius;
    h.low = 1e-3f;
    h.high = std::max(radius, cornGrab_) * 20.0f;
    h.dpiScale = ImGui::GetIO().FontGlobalScale > 0.0f ? ImGui::GetIO().FontGlobalScale : 1.0f;
    h.inputEnabled = offered && !dragging_ && !ImGui::GetIO().WantCaptureMouse;
    char readout[64];
    std::snprintf(readout, sizeof(readout), T("effects.corn.scale"),
                  static_cast<double>(cornCapture_ && cornGrab_ > 0.0f ? cornValue_ / cornGrab_ : 1.0f));
    h.readout = readout;
    const tools::HandleResult r = tools::DrawHandle(ImGui::GetBackgroundDrawList(), projection, h);
    wem::Document& document = session.Document();
    if (r.began) {
        cornCapture_ = edit::BeginPlacementCapture(document, session.ModelIndex(), {node});
        captureSession_ = &session;
        cornGrab_ = radius;
        cornValue_ = radius;
    }
    if (r.changed && cornCapture_ && cornGrab_ > 0.0f) {
        // A factor on the node's scale, from the capture: the ring's radius
        // over the radius measured at the grab.
        cornValue_ = r.value;
        edit::PlaceEffectFrom(document, *cornCapture_, node, Quaternion{0, 0, 0, 1}, r.value / cornGrab_);
        session.MarkWritten();
    }
    if (r.ended && cornCapture_) {
        edit::EndPlacementCapture(*cornCapture_, document);
        session.Commit(std::move(*cornCapture_));
        cornCapture_.reset();
    }
    if (r.hovered || r.dragging)
        wantsMouse_ = true;
}

} // namespace whiteout::flakes

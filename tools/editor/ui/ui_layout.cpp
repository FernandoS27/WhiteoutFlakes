#include "ui/ui_layout.h"

#include "app/orbit_camera_input.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/physics_edits.h"
#include "edit/soft_edits.h"
#include "edit/timeline_state.h"
#include "features/game_features.h"
#include "features/sc2_animation_files.h"
#include "imgui_ribbon.h"
#include "imgui_window_chrome.h"
#include "renderer/camera.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/animations/tvanim_window.h"
#include "ui/workspaces/preview/body_panel.h"
#include "ui/workspaces/preview/wardrobe_kit.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace whiteout::flakes::ui {

f32 ChromeTop(const ViewerApp& app) {
    const f32 tabStripH = ImGui::GetFrameHeight() + kStripPadding;
    return RibbonMetrics().topH + (app.Documents().Count() > 0 ? tabStripH : 0.0f);
}

f32 InspectorWidth(const ViewerApp& app) {
    const DocumentState& state = app.Documents().ActiveState();
    // Every editing workspace has a panel, as wide as the user left it.
    if (state.mode == ViewerMode::Edit && state.workspace != Workspace::Preview)
        return DockedPanelWidth(state.workspace);
    // Preview's is the wardrobe, while it is open.
    return WardrobeUp(app) ? DockedPanelWidth(Workspace::Preview) : 0.0f;
}

f32 LeftPanelWidth(const ViewerApp& app) {
    // Up when the UV workspace's overlay is (UvOverlay::Active).
    const DocumentState& state = app.Documents().ActiveState();
    const bool up = state.mode == ViewerMode::Edit && state.workspace == Workspace::Uv && app.Edit().Session() &&
                    app.Playback().FocusActor();
    if (up)
        return DockedLeftPanelWidth(app);
    if (BodyPanelUp(app))
        return DockedLeftPanelWidth(app, LeftPanel::Body);
    // Or the Animations workspace's TVAnim Editor, while it is open.
    return TvAnimWindowUp(app) ? DockedLeftPanelWidth(app, LeftPanel::TvAnim) : 0.0f;
}

TimelineRows TimelineRowHeights() {
    const f32 frame = ImGui::GetFrameHeight();
    TimelineRows rows;
    rows.slider = std::floor(frame * kTimelineSliderRows);
    rows.ruler = std::floor(frame * kTimelineRulerRows);
    rows.keys = std::floor(frame * kTimelineKeysRows);
    rows.controls = std::floor(frame * kTimelineControlsRows);
    return rows;
}

DopeStripRows DopeStripHeights(const ViewerApp& app) {
    DopeStripRows dope;
    dope.row = std::floor(ImGui::GetFrameHeight() * kDopeRowRows);
    const edit::EditSession* session = app.Edit().Session();
    if (!session || session->Timeline().rows == 0)
        return dope;
    const TimelineRows rows = TimelineRowHeights();
    const f32 room = ImGui::GetMainViewport()->WorkSize.y / 3.0f - rows.slider - rows.ruler - rows.controls;
    const u32 fit = static_cast<u32>(std::max(room / std::max(dope.row, 1.0f), 2.0f));
    dope.rows = std::clamp(session->Timeline().rows, 2u, fit);
    return dope;
}

f32 TimelineStripHeight(const ViewerApp& app) {
    const TimelineRows rows = TimelineRowHeights();
    const DopeStripRows dope = DopeStripHeights(app);
    return dope.rows == 0 ? rows.total() : rows.total() - rows.keys + dope.row * static_cast<f32>(dope.rows);
}

LayerStripRows LayerStripHeights(const ViewerApp& app) {
    const f32 frame = ImGui::GetFrameHeight();
    LayerStripRows rows;
    rows.controls = std::floor(frame * kTimelineControlsRows);
    rows.ruler = std::floor(frame * kTimelineRulerRows);
    rows.row = std::floor(frame * kLayerStripRowRows);
    const u32 wanted = 2 + static_cast<u32>(app.Documents().ActiveState().workshop->layering.layers.size());
    const f32 room = ImGui::GetMainViewport()->WorkSize.y / 3.0f - rows.controls - rows.ruler;
    const u32 fit = static_cast<u32>(std::max(room / std::max(rows.row, 1.0f), 3.0f));
    rows.rows = std::clamp(wanted, 3u, fit);
    return rows;
}

bool SoftStripUp(const ViewerApp& app) {
    const DocumentState& state = app.Documents().ActiveState();
    const edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Workshop ||
        state.workshop->tool != WorkshopState::Tool::SoftBody || session == nullptr ||
        state.workshop->soft.body == 0 || session->ModelIndex() >= session->Document().models.size())
        return false;
    return session->Document().models[session->ModelIndex()].physics.softBody(state.workshop->soft.body) != nullptr;
}

SoftStripRows SoftStripHeights(const ViewerApp& app) {
    const f32 frame = ImGui::GetFrameHeight();
    SoftStripRows rows;
    rows.controls = std::floor(frame * kTimelineControlsRows);
    rows.ruler = std::floor(frame * kTimelineRulerRows);
    rows.row = std::floor(frame * kLayerStripRowRows);
    u32 wanted = 2;
    if (SoftStripUp(app)) {
        const edit::EditSession& session = *app.Edit().Session();
        const wem::SoftBody& body = *session.Document()
                                         .models[session.ModelIndex()]
                                         .physics.softBody(app.Documents().ActiveState().workshop->soft.body);
        // A row an effect, and one a kick of its Jiggle.
        wanted = static_cast<u32>(body.effects.size() + edit::SoftKicksOf(body).size());
    }
    const f32 room = ImGui::GetMainViewport()->WorkSize.y / 3.0f - rows.controls - rows.ruler;
    const u32 fit = static_cast<u32>(std::max(room / std::max(rows.row, 1.0f), 2.0f));
    rows.rows = std::clamp(wanted, 2u, fit);
    return rows;
}

bool TrackStripOffered(const ViewerApp& app) {
    const Sc2AnimationFiles* sc2 = app.Features().Sc2();
    if (!sc2 || !sc2->CanAttach())
        return false;
    const DocumentState& state = app.Documents().ActiveState();
    if (state.mode != ViewerMode::Edit)
        return true;
    switch (state.workspace) {
    case Workspace::Preview:
    case Workspace::Materials:
    case Workspace::Profiles:
        return true;
    case Workspace::Workshop:
        return state.workshop->tool != WorkshopState::Tool::AnimLayers && !SoftStripUp(app);
    default:
        return false;
    }
}

bool TrackStripUp(const ViewerApp& app) {
    return app.Playback().Advanced().on && TrackStripOffered(app);
}

LayerStripRows TrackStripHeights(const ViewerApp& app) {
    const f32 frame = ImGui::GetFrameHeight();
    LayerStripRows rows;
    rows.controls = std::floor(frame * kTimelineControlsRows);
    rows.ruler = std::floor(frame * kTimelineRulerRows);
    rows.row = std::floor(frame * kLayerStripRowRows);
    const u32 wanted = app.Playback().Advanced().rows;
    const f32 room = ImGui::GetMainViewport()->WorkSize.y / 3.0f - rows.controls - rows.ruler;
    const u32 fit = static_cast<u32>(std::max(room / std::max(rows.row, 1.0f), 2.0f));
    rows.rows = std::clamp(wanted != 0 ? wanted : kTrackStripRows, 2u, fit);
    return rows;
}

PhysicsStripRows PhysicsStripHeights(const ViewerApp& app) {
    const f32 frame = ImGui::GetFrameHeight();
    PhysicsStripRows rows;
    rows.controls = std::floor(frame * kTimelineControlsRows);
    rows.ruler = std::floor(frame * kTimelineRulerRows);
    rows.row = std::floor(frame * kPhysicsStripRowRows);
    u32 wanted = 3;
    if (const edit::EditSession* session = app.Edit().Session()) {
        const edit::PhysicsViewOptions& view = session->PhysicsView();
        wanted = view.sim.rows != 0 ? view.sim.rows
                                    : static_cast<u32>(edit::SimulateRows(session->Document(), session->ModelIndex(),
                                                                          session->Timeline().clip, view)
                                                           .size());
    }
    const f32 room = ImGui::GetMainViewport()->WorkSize.y / 3.0f - rows.controls - rows.ruler;
    const u32 fit = static_cast<u32>(std::max(room / std::max(rows.row, 1.0f), 3.0f));
    rows.rows = std::clamp(wanted, 3u, fit);
    return rows;
}

f32 ChromeBottom(const ViewerApp& app) {
    const DocumentState& state = app.Documents().ActiveState();
    // The Animations timeline, or the Skin workspace's pose strip in its slot
    // (EDIT_MODE_SKIN_DESIGN.md §11.1).
    const DocumentState& s = state;
    if (TrackStripUp(app))
        return TrackStripHeights(app).total();
    if (s.mode != ViewerMode::Edit)
        return 0.0f;
    if (s.workspace == Workspace::Animations)
        return TimelineStripHeight(app);
    if (s.workspace == Workspace::Skin)
        return TimelineRowHeights().controls;
    // The transform bar's one row.
    if (s.workspace == Workspace::Nodes || s.workspace == Workspace::Mesh)
        return TimelineRowHeights().controls;
    if (s.workspace == Workspace::Workshop && s.workshop->tool == WorkshopState::Tool::AnimLayers)
        return LayerStripHeights(app).total();
    if (SoftStripUp(app))
        return SoftStripHeights(app).total();
    if (s.workspace == Workspace::Physics && app.Edit().PhysicsSimulating())
        return PhysicsStripHeights(app).total();
    // The Test row, in Rig, Cloth and Test (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
    // §7.1).
    if (s.workspace == Workspace::Physics && app.Edit().Session() != nullptr)
        return TimelineRowHeights().controls;
    // The stage's playback strip.
    if (s.workspace == Workspace::Effects)
        return TimelineRowHeights().controls;
    return 0.0f;
}

Rect ViewportRect(const ViewerApp& app) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 top = ChromeTop(app);
    Rect rect;
    rect.min = ImVec2(vp->WorkPos.x + RibbonMetrics().railW + LeftPanelWidth(app), vp->WorkPos.y + top);
    rect.max = ImVec2(vp->WorkPos.x + vp->WorkSize.x - InspectorWidth(app),
                      vp->WorkPos.y + vp->WorkSize.y - ChromeBottom(app));
    // A window narrow enough that the chrome meets itself still has to hand back
    // a rectangle the corner arithmetic can use.
    rect.max.x = std::max(rect.max.x, rect.min.x);
    rect.max.y = std::max(rect.max.y, rect.min.y);
    return rect;
}

Rect ViewportRectAboveTray(const ViewerApp& app) {
    Rect rect = ViewportRect(app);
    rect.max.y = std::max(rect.min.y, rect.max.y - WindowTrayHeight());
    return rect;
}

namespace {
FrameMeasure* measuring = nullptr;
} // namespace

FrameMeasure::FrameMeasure() : outer_(measuring) {
    measuring = this;
}

FrameMeasure::~FrameMeasure() {
    measuring = outer_;
}

void FrameWorldBounds(ViewerApp& app, const Vector3f& lo, const Vector3f& hi) {
    FrameWorldBounds(app, app.Service().Scene().Camera(), lo, hi, /*clearPreset=*/true);
}

void FrameWorldBounds(ViewerApp& app, renderer::Camera& camera, const Vector3f& lo, const Vector3f& hi,
                      bool clearPreset) {
    if (!(lo.x <= hi.x && lo.y <= hi.y && lo.z <= hi.z))
        return;
    if (measuring) {
        measuring->box_ = WorldBox{lo, hi};
        return;
    }
    // The free camera is what moves: a model camera preset puts it in direct
    // mode, where a target does nothing (C31).
    if (clearPreset)
        app.Playback().ActivateCameraPreset(std::nullopt);
    const renderer::Camera before = camera;
    const Vector3f centre{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    const f32 radius = std::max(0.5f * (hi - lo).length(), 1.0f);
    // The camera keeps a diagonal field of view: the narrower of the view's
    // two, taken from it and the aspect, is what the sphere must fit.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 aspect = vp->Size.y > 1.0f ? vp->Size.x / vp->Size.y : 1.0f;
    const f32 halfDiagonal = std::tan(camera.GetFovDiagonal() * 0.5f);
    const f32 halfVertical = halfDiagonal / std::sqrt(1.0f + aspect * aspect);
    const f32 halfNarrow = std::min(halfVertical, halfVertical * aspect);
    const f32 sinHalf = halfNarrow / std::sqrt(1.0f + halfNarrow * halfNarrow);
    camera.SetTarget(centre);
    camera.SetDistance(radius / std::max(sinHalf, 0.05f));
    app.CameraInput().GlideFrom(camera, before);
}

} // namespace whiteout::flakes::ui

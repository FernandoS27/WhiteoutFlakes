#include "ui/view_navigation.h"

#include "app/viewer_app.h"
#include "camera_project.h"
#include "edit/viewport_profile.h"
#include "documents/document.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "icon.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "thumbnail_framing.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspaces/effects/effect_stage.h"
#include "ui/workspaces/workspace_ui.h"

#include <imgui.h>

#include <cmath>
#include <string>

namespace whiteout::flakes {

namespace {

/// The view cube's box (imgui_viewcube.h): the strip hangs under it.
constexpr ui::Dp kCubeBoxW{106.0f};
constexpr ui::Dp kCubeBoxH{128.0f};
constexpr ui::Dp kCubeInset{8.0f};

f32 SquareSize() {
    return std::round(ImGui::GetFrameHeight() * 1.15f);
}

ImU32 PlateColor() {
    const ui::Rgba& c = ui::kViewportLabelPlate;
    return ImGui::GetColorU32(ImVec4(c.r, c.g, c.b, c.a));
}

bool EditWorkspace(const DocumentState& state) {
    return state.mode == ViewerMode::Edit && state.workspace != Workspace::Preview;
}

} // namespace

ViewNavigation::ViewNavigation(UiContext& ctx) : ctx_(ctx) {}

ViewNavigation::~ViewNavigation() {
    ctx_.app.CameraInput().SetPivotSource({});
}

void ViewNavigation::FrameAll(EffectStage& stage) {
    // The stage frames its effect, and glides there itself.
    if (stage.ViewCamera()) {
        stage.Frame();
        return;
    }
    renderer::Camera& camera = ctx_.app.Service().Scene().Camera();
    const renderer::Camera before = camera;
    ctx_.app.Playback().FrameFocusActor();
    ctx_.app.CameraInput().GlideFrom(camera, before);
}

void ViewNavigation::ResetView(EffectStage& stage) {
    OrbitCameraInput& input = ctx_.app.CameraInput();
    if (renderer::Camera* camera = stage.ViewCamera()) {
        // The angle a stage opens at, and its frame, eased as one move.
        const renderer::Camera before = *camera;
        camera->SetYaw(renderer::Camera::kDefaultYaw);
        camera->SetPitch(renderer::Camera::kDefaultPitch);
        stage.Frame();
        input.SettleGlide();
        input.GlideFrom(*camera, before);
        return;
    }
    renderer::Camera& camera = ctx_.app.Service().Scene().Camera();
    const renderer::Camera before = camera;
    ctx_.app.Playback().FrameFocusActor(/*keepView=*/false);
    input.GlideFrom(camera, before);
}

std::optional<OrbitPivot> ViewNavigation::Pivot(WorkspaceUi& shown) {
    ViewerApp& app = ctx_.app;
    if (!app.Documents().Active())
        return std::nullopt;
    if (EditWorkspace(app.Documents().ActiveState()) && app.CameraInput().OrbitSelection()) {
        ui::WorldBox box;
        if (shown.SelectionBounds(box))
            return OrbitPivot{box.Centre(), true};
    }
    renderer::model::Actor* hero = app.Playback().FocusActor();
    if (!hero)
        return std::nullopt;
    const renderer::model::ModelBounds bounds = tools::WorldFramingBox(hero, hero->animation.ActiveSequenceIndex());
    if (!bounds.valid)
        return std::nullopt;
    return OrbitPivot{(bounds.min + bounds.max) * 0.5f, false};
}

bool ViewNavigation::TakeFrameRequest() {
    const bool requested = frameRequested_;
    frameRequested_ = false;
    return requested;
}

bool ViewNavigation::Square(const char* id, i32 icon, bool on, bool enabled) {
    const f32 s = SquareSize();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(s, s));
    ImGui::EndDisabled();
    const bool held = ImGui::IsItemActive();
    const bool lit = enabled && ImGui::IsItemHovered();
    // The plate is dark under either interface; lit or on, it is the
    // interface's own, as a ribbon button is.
    const ImU32 ground = on || held ? ImGui::GetColorU32(ImGuiCol_ButtonActive)
                         : lit      ? ImGui::GetColorU32(ImGuiCol_ButtonHovered)
                                    : PlateColor();
    const ImU32 ink = !enabled      ? ui::WellInkQuiet()
                      : on || held || lit ? ImGui::GetColorU32(ImGuiCol_Text)
                                          : ui::WellInk();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, ImVec2(at.x + s, at.y + s), ground, ImGui::GetStyle().FrameRounding);
    // No mark: every one of these is about the view, and none about the model.
    ui::DrawIcon(dl, static_cast<ui::Icon>(icon), ImVec2(at.x + s * 0.5f, at.y + s * 0.5f), ui::IconSmall(),
                 ui::IconPaint::InkOn(ground, ink));
    return clicked && enabled;
}

void ViewNavigation::DragSquare(const char* id, i32 icon, OrbitCameraInput::Handle handle, const char* tip) {
    Square(id, icon, false, true);
    OrbitCameraInput& input = ctx_.app.CameraInput();
    // Held, it drives the view by the pointer's pixels, as the mouse's own
    // drag does; the pointer may leave the square meanwhile.
    if (ImGui::IsItemActive()) {
        const ImVec2 delta = ImGui::GetIO().MouseDelta;
        if (ImGui::IsItemActivated() || delta.x != 0.0f || delta.y != 0.0f)
            input.DragHandle(handle, delta.x, delta.y, ImGui::IsItemActivated());
    }
    if (ImGui::IsItemDeactivated())
        input.ReleaseHandle();
    if (ImGui::IsItemHovered() && !ImGui::IsItemActive())
        ui::Tooltip(i18n::tr(tip));
}

void ViewNavigation::Build(bool underCube, EffectStage& stage, const renderer::Camera& viewed) {
    DrawPivot(viewed);
    ViewerApp& app = ctx_.app;
    if (!app.Documents().Active() || !EditWorkspace(app.Documents().ActiveState()))
        return;
    const ui::Rect view = ui::ViewportRect(app);
    const f32 s = SquareSize();
    const f32 top = view.min.y + kCubeInset + (underCube ? kCubeBoxH + 4.0f : 0.0f);
    ImGui::SetNextWindowPos(ImVec2(std::round(view.max.x - kCubeInset - kCubeBoxW * 0.5f - s * 0.5f), top));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavInputs;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 2.0f));
    const bool visible = ImGui::Begin("##viewnav", nullptr, kFlags);
    ImGui::PopStyleVar(2);
    if (visible) {
        using hotkeys::Hotkey;
        const auto tip = [](const char* key, std::optional<Hotkey> hotkey = std::nullopt) {
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(hotkey ? hotkeys::WithKeys(i18n::tr(key), *hotkey).c_str() : i18n::tr(key));
        };
        const auto gap = [] { ImGui::Dummy(ImVec2(0.0f, 4.0f)); };

        // Where the view looks.
        if (Square("##frame", static_cast<i32>(ui::Icon::FrameSelected), false, true))
            frameRequested_ = true;
        tip("viewport.nav.frame", Hotkey::Frame);
        if (Square("##frame_all", static_cast<i32>(ui::Icon::Extents), false, true))
            FrameAll(stage);
        tip("viewport.nav.frame_all", Hotkey::FrameAll);
        if (Square("##reset", static_cast<i32>(ui::Icon::Home), false, true))
            ResetView(stage);
        tip("viewport.nav.reset");
        gap();

        // The mouse's three moves, from a drag on a square.
        using H = OrbitCameraInput::Handle;
        DragSquare("##orbit", static_cast<i32>(ui::Icon::Orbit), H::Orbit, "viewport.nav.orbit");
        DragSquare("##pan", static_cast<i32>(ui::Icon::Pan), H::Pan, "viewport.nav.pan");
        DragSquare("##zoom", static_cast<i32>(ui::Icon::Zoom), H::Zoom, "viewport.nav.zoom");
        gap();

        // How the view moves and sees.
        OrbitCameraInput& input = app.CameraInput();
        const bool aroundSelection = input.OrbitSelection();
        if (Square("##orbit_selection", static_cast<i32>(ui::Icon::OrbitSelected), aroundSelection, true)) {
            input.SetOrbitSelection(!aroundSelection);
            SaveOrbitSelection(!aroundSelection);
        }
        tip("viewport.nav.orbit_selection");
        // The free camera's lens, as the bar's View menu sets it; a model whose
        // renderer cannot draw orthographic keeps perspective.
        const char* blocked = app.OrthographicBlocked();
        const bool orthographic = app.Views().orthographic && !blocked;
        if (Square("##projection", static_cast<i32>(orthographic ? ui::Icon::Orthographic : ui::Icon::Perspective),
                   false, blocked == nullptr)) {
            app.Views().orthographic = !orthographic;
            ctx_.MarkSettingsDirty();
        }
        tip(blocked ? blocked : orthographic ? "viewport.nav.orthographic" : "viewport.nav.perspective");
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void ViewNavigation::DrawPivot(const renderer::Camera& viewed) {
    const std::optional<Vector3f> pivot = ctx_.app.CameraInput().ActivePivot();
    if (!pivot)
        return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection projection = tools::MakeCameraProjection(viewed, vp->Pos, vp->Size);
    ImVec2 at;
    if (!tools::WorldToScreen(projection, *pivot, &at))
        return;
    // Steady, and small: it says where the turn is about, and nothing more.
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const f32 r = std::round(ImGui::GetFontSize() * 0.22f);
    dl->AddCircleFilled(at, r + 1.5f, IM_COL32(18, 22, 28, 220));
    dl->AddCircleFilled(at, r, ui::WellInk());
}

} // namespace whiteout::flakes

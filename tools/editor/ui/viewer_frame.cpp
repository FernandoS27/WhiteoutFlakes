// ViewerUI::BuildFrame and its phases.

#include "ui/viewer_ui.h"
#include "edit/anim_channels.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#if WDX_HAVE_MCP
#include "ui/mcp_approval.h"
#include "ui/mcp_log_window.h"
#endif
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/viewport_profile.h"
#include "imgui_window_chrome.h"
#include "io/wc3/replaceable_resolver.h"
#include "localization.h"
#include "log_console.h"
#include "progress_dialog.h"
#include "renderer/render_service.h"
#include "ini_file.h"
#include "settings_ini.h"
#include "ui/hotkeys.h"
#include "ui/tab_bar.h"
#include "ui/texture_view.h"
#include "ui/ui_layout.h"
#include "ui/workspaces/effects/effects_workspace.h"
#include "ui/workspaces/workshop/portrait/portrait_overlay.h"
#include "ui/workspaces/workshop/workshop_workspace.h"

#include <imgui.h>

#include <algorithm>
#include <optional>
#include <span>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

/// A module's panels, while its workspace is the one shown. Asked where its
/// panels were built, so a panel before it that switched the workspace counts.
void PanelsOf(Workspace workspace, UiFrame& frame) {
    frame.Resolve();
    if (frame.doc.shown == workspace)
        frame.Module(workspace).Panels(frame);
}

/// A module's view while its workspace is the one shown, and its stand-down
/// every other frame.
void ViewOf(Workspace workspace, ViewFrame& view) {
    view.ui.Resolve();
    WorkspaceUi& module = view.ui.Module(workspace);
    if (view.ui.doc.shown == workspace)
        module.View(view);
    else
        module.StandDown(view.ui);
}

/// The Portrait Maker, which the view cube and the settings file read, asked of
/// the Workshop's module by its type until W2e.
const PortraitOverlay& PortraitOf(UiFrame& frame) {
    return static_cast<const WorkshopWorkspace&>(frame.Module(Workspace::Workshop)).Portrait();
}

} // namespace

void UiFrame::Resolve() {
    Document* active = app.Documents().Active();
    doc.state = active ? &active->state : nullptr;
    doc.session = app.Edit().Session();
    doc.actor = app.Playback().FocusActor();
    doc.shown = app.Edit().ActiveWorkspace();
}

// The frame, a phase at a time and in this order (MAINTAINABILITY_REDESIGN.md
// §4.3): the chrome, last frame's go-to and the switch bar; the keys; the ribbon
// and the tabs; the panels, strips and timelines; the view's bar and what steers
// the camera; the windows, the tray last; the view frame, once the camera has
// stopped moving; the views, each overlay before its wheel; the modals; and what
// is kept and saved once the frame has done its work.
// What holds the order between them: the switch bar before the keys that run its
// square; the keys before the ribbon; every panel's claim on the mouse before a
// view hit-tests; everything that moves the camera before anything projects; the
// modal that may close the editor before the edit state is kept.
void ViewerUI::BuildFrame() {
    UiFrame frame{ctx_.app, workspaces_};
    BuildChrome(frame);
    // Before the ribbon, so a key and the button beside it cannot disagree
    // about the journal within one frame.
    HandleShortcuts();
    BuildRibbonAndTabs(frame);
    BuildPanels(frame);
    BuildViewBar(frame);
    BuildWindows(frame);
    ViewFrame viewFrame = BuildViewFrame(frame);
    BuildViews(viewFrame);
    BuildModals(frame);
    FinishFrame(frame);
}

void ViewerUI::BuildChrome(UiFrame& frame) {
    frame.Resolve();
    ViewerApp& app = frame.app;
    // Before any window: the words on the windows' title-bar buttons, and the
    // view a maximized one fills.
    ui::WindowChromeText chrome;
    chrome.minimize = i18n::tr("window.minimize");
    chrome.maximize = i18n::tr("window.maximize");
    chrome.restore = i18n::tr("window.restore");
    chrome.close = i18n::tr("app.close");
    chrome.trayRestore = i18n::tr("window.tray.restore");
    chrome.trayClose = i18n::tr("app.close");
    FollowGoTo();
    // Before a panel asks for a texture's picture.
    if (frame.doc.state && ShownAsWc3(*frame.doc.state)) {
        const io::ReplaceableScene shown = ReplaceablesShown(app.Service(), *frame.doc.state);
        ui::ShowReplaceables(&shown, app.Service().Scene().ActiveContentProvider());
    } else {
        ui::ShowReplaceables(nullptr, nullptr);
    }
    const ui::Rect view = ui::ViewportRect(app);
    ui::SetWindowChrome(chrome, view.min, view.max);
    // A model's `Evt_Fade` (last tick's), over the view as the game lays it
    // over the game and under its interface: first in the background list, so
    // under every overlay. The colour is the model's, not the interface's.
    if (const Vector4f fade = app.Service().Scene().ScreenFade(); fade.w > 0.0f)
        ImGui::GetBackgroundDrawList()->AddRectFilled(
            view.min, view.max, ImGui::ColorConvertFloat4ToU32(ImVec4(fade.x, fade.y, fade.z, std::min(fade.w, 1.0f))));
    // One a frame, and none under a question: a `.wem` asks which profile it
    // opens as, and the next file waits for the answer.
    if (!openQueue_.empty() && !openDialog_.Reading() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        openDialog_.Open(openQueue_.front());
        openQueue_.erase(openQueue_.begin());
    }
    // Before the shortcuts, which run the square a side button's bar takes
    // this frame (ui/switch_bar.h).
    switchBar_.Build(frame);
}

void ViewerUI::BuildRibbonAndTabs(UiFrame& frame) {
    frame.Resolve();
    ViewerApp& app = frame.app;
    ribbon_.Build(frame);
    for (const i32 tab : BuildTabBar(app, tabMenuShot_).close)
        QueueTabClose(tab);
}

void ViewerUI::BuildPanels(UiFrame& frame) {
    frame.Resolve();
    // Right after the ribbon, per §11: the inspector's claim on the mouse has to
    // be established before the node overlay hit-tests.
    nodeInspector_.Build();
    // Asked whether or not Materials is up: on leaving it, its panel puts down
    // a rename, a pick and its hover where it is built.
    frame.Module(Workspace::Materials).Panels(frame);
    // Asked whether or not Mesh is up: on leaving it, its panel ends a gesture
    // and drops what it was asked where it is built.
    frame.Module(Workspace::Mesh).Panels(frame);
    PanelsOf(Workspace::Skin, frame);
    PanelsOf(Workspace::Uv, frame);
    PanelsOf(Workspace::Normals, frame);
    transformBar_.Build();
    PanelsOf(Workspace::Profiles, frame);
    // Asked whether or not Physics is up, as UV's window is: Simulate's strip
    // puts back a drag left in flight where it is built.
    frame.Module(Workspace::Physics).Panels(frame);
    // Asked whether or not the Workshop is up: Anim Layers' and Soft Body's
    // strips put down a drag left in flight where they are built.
    frame.Module(Workspace::Workshop).Panels(frame);
    PanelsOf(Workspace::Effects, frame);
    PanelsOf(Workspace::Preview, frame);
    // Asked whether or not Animations is up: its panel drops a gesture and its
    // timeline puts back a key move left in flight where they are built.
    frame.Module(Workspace::Animations).Panels(frame);
}

void ViewerUI::BuildViewBar(UiFrame& frame) {
    frame.Resolve();
    ViewerApp& app = frame.app;
    viewportMenu_.Build(frame);
    // The cube turns the free camera, so it goes while the view is a model
    // camera's: a click would move a view nobody is looking through. So does
    // the strip under it.
    const bool freeCamera = !app.Playback().ActiveCameraPreset() && !PortraitOf(frame).Driving();
    const bool cube = freeCamera && viewportMenu_.ShowViewCube();
    if (cube)
        BuildViewCube();
    if (freeCamera) {
        const renderer::Camera* steered = SteeredCamera();
        navigation_.Build(cube, Effects(), steered ? *steered : app.Service().Scene().Camera());
    }
    // After the timeline and the bar, which move the playhead and pick the
    // camera, and before every overlay that reads the view it poses.
    // Asked whether or not Animations is up: Auto Camera settles a move and
    // lets the model camera go where it is built.
    frame.Module(Workspace::Animations).SteerCamera(frame);
}

void ViewerUI::BuildWindows(UiFrame& frame) {
    frame.Resolve();
    ViewerApp& app = frame.app;
    settings_.Build();
    hotkeys_.Build();
    mouseWindow_.Build();
    referencePlanes_.Build();
    interfaceWindow_.Build();
    themesWindow_.Build();
    aboutWindow_.Build();
    backendNotice_.Build();
    updateWindow_.Build();
    animationWindow_.Build();
    faceLinesWindow_.Build();
    animationManager_.Build();
    // Asked whether or not the Workshop is up: the Scene Merger's options
    // stay open while their plan is.
    frame.Module(Workspace::Workshop).Windows(frame);
    // The curve windows float over the view as Key Properties does, which a
    // double-click in them opens (§3.3, §11.3).
    curveEditor_.Build();
    keyProperties_.Build();
    // Asked whether or not UV is up: its window ends a drag left in flight
    // where it is built.
    frame.Module(Workspace::Uv).Windows(frame);
    // The TVAnim Editor takes its place in the Animations workspace. Asked
    // whether or not Animations is up: it takes the requests raised for it
    // elsewhere and puts back a drag where it is built.
    frame.Module(Workspace::Animations).Windows(frame);
    nodeList_.Build();
    // Asked whether or not Physics is up: its list closes itself where it is built.
    frame.Module(Workspace::Physics).Windows(frame);
    exportDialogs_.Build();
    openDialog_.Build();
    // Raised by File ▸ New, by the ribbon and by Ctrl+N, consumed here: the
    // prompt makes a TAB, which neither a menu nor a ribbon group can do from
    // inside its own popup.
    if (ctx_.newModelRequested) {
        ctx_.newModelRequested = false;
        newModelDialog_.Open();
    }
    newModelDialog_.Build();
    if (ctx_.saveRequested) {
        ctx_.saveRequested = false;
        exportDialogs_.Save();
    }
    exportWindow_.Build();
    app.Explorer().BuildWindow();
    tools::LogConsole::Instance().DrawUi(&menuBar_.ShowLogConsole());
#if WDX_HAVE_MCP
    // A new HTTP client's first call waits on this (MCP_SERVER_PLAN.md M0.7).
    ui::DrawMcpApproval(app);
    if (ctx_.mcpLogRequested) {
        ctx_.mcpLogRequested = false;
        menuBar_.ShowMcpLog() = true;
    }
    ui::DrawMcpLog(app, &menuBar_.ShowMcpLog());
#endif
    // After every window that can be minimized into it.
    {
        const ui::Rect tray = ui::ViewportRect(app);
        ui::DrawWindowTray(tray.min, tray.max);
    }
}

ViewFrame ViewerUI::BuildViewFrame(UiFrame& frame) {
    frame.Resolve();
    ViewFrame view{frame, frame.app.ViewScene()};
    // The lines the views draw with, cleared before the first of them. The
    // document scene's whatever happens: the scene holds what the host last put
    // in it, so a workspace left behind would leave its rig standing in the
    // viewport. And the stage's while it is what the view shows.
    renderer::RenderService& service = frame.app.Service();
    service.Scene().Overlay().Clear();
    if (view.scene && frame.doc.session)
        service.SceneAt(view.scene).Overlay().Clear();
    return view;
}

void ViewerUI::BuildViews(ViewFrame& viewFrame) {
    UiFrame& uiFrame = viewFrame.ui;
    uiFrame.Resolve();
    ViewerApp& app = uiFrame.app;
    // The viewport overlay comes after every panel: it draws into the background
    // draw list (under all of them) and hit-tests against what they claimed.
    // The wheel is built after the overlay but claims the mouse ahead of it:
    // the click that dismisses an open ring must not also pick the marker it
    // landed on (EDIT_MODE_WHEEL_PLAN.md §1).
    // A StarCraft II system's Shape handle held or under the pointer in Nodes
    // last frame stands the node overlay down too (D§16.2). The handles are
    // Effects' overlay's, asked of its module by name until W2e.
    EffectsWorkspace& effects = static_cast<EffectsWorkspace&>(uiFrame.Module(Workspace::Effects));
    // And so does what a Workshop tool draws over its rig: Pose Stages' aim point.
    if (nodeWheel_.IsOpen() || effects.ClaimsNodes() || uiFrame.Module(Workspace::Workshop).WantsMouse())
        nodeOverlay_.BlockForFrame();
    nodeOverlay_.Build();
    ViewOf(Workspace::Effects, viewFrame);
    // Nodes' Shape handles, on the frame and beside the gizmo the overlay drew.
    {
        EffectOverlay::NodesView view;
        const EffectOverlay::NodesView* given = nullptr;
        if (const edit::EditSession* session = app.Edit().Session(); session && session->Selection().Count() == 1)
            if (const std::optional<Matrix44f> frame = nodeOverlay_.FrameOf(session->Selection().Primary())) {
                view.frame = *frame;
                view.projection = &nodeOverlay_.Projection();
                if (const std::optional<NodeOverlay::GizmoPrint>& gizmo = nodeOverlay_.Gizmo()) {
                    view.gizmo = true;
                    view.gizmoCentre = gizmo->centre;
                    for (int a = 0; a < 3; ++a)
                        view.gizmoTips[a] = gizmo->tips[a];
                    view.gizmoRings = gizmo->rings;
                    view.gizmoRadius = gizmo->radius;
                }
                given = &view;
            }
        effects.BuildNodes(given);
    }
    // And after it: the wheel is LAST in the right button's queue, so it reads
    // the overlay's own claim on it (Create armed, Link picking) this frame
    // rather than a frame late (EDIT_MODE_WHEEL_PLAN.md §1).
    nodeWheel_.Build();
    // Copy Key, asked for by the timeline, its menu or the wheel's Pose this
    // frame; its source ghost is drawn by the overlay the frame after.
    if (ctx_.createKeyRequested || ctx_.multicopyKeysRequested) {
        createKey_.Open(ctx_.multicopyKeysRequested);
        ctx_.createKeyRequested = false;
        ctx_.multicopyKeysRequested = false;
    }
    createKey_.Build();
    // A dope sheet row's Open in Curve Editor (EDIT_MODE_ANIMATION_NEXT_PLAN.md T3).
    if (ctx_.curveChannelRequested != ~0u) {
        if (const edit::EditSession* session = ctx_.app.Edit().Session()) {
            const wem::Model& model = session->Document().models[session->ModelIndex()];
            if (const wem::AnimChannel* channel = model.animChannels.find(ctx_.curveChannelRequested)) {
                const edit::TrackRow row = edit::RowOfChannel(session->Document(), session->ModelIndex(), *channel);
                curveEditor_.OpenTool(std::span<const edit::TrackRow>(&row, 1));
            }
        }
        ctx_.curveChannelRequested = ~0u;
    }
    // Copy and Paste in Nodes and Mesh, asked for by their keys or the wheel
    // this frame.
    if (ctx_.clipCopyRequested) {
        ctx_.clipCopyRequested = false;
        nodePaste_.Copy();
    }
    if (ctx_.clipPasteRequested) {
        ctx_.clipPasteRequested = false;
        nodePaste_.Request();
    }
    nodePaste_.Build();
    // The mesh overlay writes renderer marks, not scene lines.
    // Its one argument is what the element overlay was holding when this frame
    // began: a shape mid-placement or a gizmo handle takes the button, wherever
    // the level is.
    meshOverlay_.Build(elementOverlay_.Grabbed());
    // And after it: at an element level the mesh overlay stands down and this
    // one takes the view, writing element states and the cage. At the Mesh
    // level this one runs Create, which is placed by hand up there too, and the
    // transform gizmo, which moves whole meshes.
    elementOverlay_.Build();
    // The UV workspace's view, on the element levels' views, after them, and
    // the Normals workspace's the same way, each with its wheel: the wheels
    // stand down outside their own workspaces.
    ViewOf(Workspace::Uv, viewFrame);
    ViewOf(Workspace::Normals, viewFrame);
    // The Mesh workspace's wheel, after the element views' claims on the
    // button; then the Skin workspace's view, which writes element states and
    // the weight view, and its wheel. Skin's is asked whether or not it is up:
    // its overlay ends a gesture, asks its question and stands down where it
    // is built.
    ViewOf(Workspace::Mesh, viewFrame);
    uiFrame.Module(Workspace::Skin).View(viewFrame);
    // The Physics workspace's view, its wheel and its status line.
    ViewOf(Workspace::Physics, viewFrame);
    // The Workshop's tools' overlays, last. Asked whether or not it is up:
    // each puts down what it held where it is built, and Pose Stages' test
    // ground is drawn in every workspace while it is on.
    uiFrame.Module(Workspace::Workshop).View(viewFrame);
}

void ViewerUI::BuildModals(UiFrame& frame) {
    frame.Resolve();
    ViewerApp& app = frame.app;
    BuildUnsavedModal();
    languagePacks_.Build();
    // After the unsaved prompt, which it gives way to until answered.
    welcomeWindow_.Build();
    whatsNewWindow_.Build();
    if (iconSheet_)
        BuildIconSheet();
    // Last, so it lands over everything else — the point of a modal for work the
    // rest of the UI cannot usefully be clicked during.
    tools::DrawProgressModal(app.Tasks());
}

void ViewerUI::FinishFrame(UiFrame& frame) {
    frame.Resolve();
    ViewerApp& app = frame.app;
    KeepEditState();
    if (ctx_.settingsDirty) {
        SaveSettingsIni(app.Service(), app.Playback().LoopNonLooping(), app.Loader().ForceHd(),
                        i18n::Localizer::instance().current(), PortraitOf(frame).Held(),
                        ViewKeys::Callers);
        // What each workspace's view shows: the states, never what the
        // renderer was last told, which is one workspace's and what it holds.
        ini::IniMap file;
        file.Load(SettingsIniPath());
        edit::SaveViewport(file, app.Views());
        file.Save(SettingsIniPath());
        ctx_.settingsDirty = false;
    }
    hotkeys::EndFrame();
}

} // namespace whiteout::flakes

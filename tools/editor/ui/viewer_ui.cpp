#include "ui/viewer_ui.h"
#include "edit/anim_channels.h"
#include "edit/effect_edits.h"

#include "app/platform_window.h"
#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "edit/material_preview.h"
#include "edit/timeline_state.h"
#include "export/model_export_service.h"
#if WDX_HAVE_MCP
#include "ui/mcp_approval.h"
#include "ui/mcp_log_window.h"
#endif
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "edit/viewport_profile.h"
#include "imgui_ribbon.h"
#include "imgui_viewcube.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "log_console.h"
#include "progress_dialog.h"
#include "renderer/camera.h"
#include "renderer/render_service.h"
#include "ini_file.h"
#include "settings_ini.h"
#include "ui/curve_window.h"
#include "ui/help_guide.h"
#include "ui/hotkeys.h"
#include "ui/shortcut_frame.h"
#include "ui/tab_bar.h"
#include "ui/theme_ink.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"

#include <imgui.h>
#include <nfd.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
using hotkeys::Hotkey;
using hotkeys::Pressed;

ViewerUI::ViewerUI(ViewerApp& app)
    : ctx_{app},
      exportWindow_(app),
      openDialog_(ctx_),
      newModelDialog_(ctx_),
      exportDialogs_(ctx_),
      settings_(ctx_),
      animationWindow_(ctx_),
      animationManager_(ctx_),
      keyProperties_(ctx_),
      curveEditor_(ctx_, keyProperties_),
      menuBar_(ctx_, openDialog_, exportDialogs_, exportWindow_, settings_, animationManager_, curveEditor_,
               hotkeys_, mouseWindow_, interfaceWindow_, themesWindow_, aboutWindow_),
      meshOverlay_(ctx_),
      elementOverlay_(ctx_),
      uvOverlay_(ctx_, elementOverlay_, meshOverlay_), uvWindow_(ctx_, uvOverlay_),
      tvAnimWindow_(ctx_, curveEditor_, animationManager_), uvPanel_(ctx_, uvOverlay_, materialPanel_),
      uvWheel_(ctx_, uvOverlay_, uvWindow_, uvPanel_), uvRibbon_(ctx_, uvOverlay_, uvPanel_, uvWindow_),
      normalsOverlay_(ctx_, elementOverlay_, meshOverlay_), normalsPanel_(ctx_, normalsOverlay_),
      normalsRibbon_(ctx_, normalsOverlay_), normalsWheel_(ctx_, normalsOverlay_, meshOverlay_),
      physicsOverlay_(ctx_, elementOverlay_), physicsList_(ctx_, physicsOverlay_), physicsRibbon_(ctx_, physicsOverlay_, physicsList_),
      physicsPanel_(ctx_, physicsList_, physicsOverlay_, physicsRibbon_),
      physicsWheel_(ctx_, physicsOverlay_, physicsList_, physicsPanel_, physicsRibbon_),
      skinOverlay_(ctx_, nodeOverlay_),
      sceneMergeOverlay_(ctx_),
      sceneMergeWindow_(ctx_),
      portraitOverlay_(ctx_),
      fractureOverlay_(ctx_),
      extentsOverlay_(ctx_),
      stagePreviewOverlay_(ctx_),
      softOverlay_(ctx_, elementOverlay_),
      viewportMenu_(ctx_, meshOverlay_, skinOverlay_),
      autoCamera_(ctx_, exportWindow_),
      nodeOverlay_(ctx_),
      nodeInspector_(ctx_, nodeOverlay_, curveEditor_),
      nodeList_(ctx_, nodeOverlay_),
      nodeWheel_(ctx_, nodeOverlay_, nodeList_, animationTimeline_),
      skinWheel_(ctx_, skinOverlay_),
      meshWheel_(ctx_, elementOverlay_, meshOverlay_, meshPanel_),
      switchBar_(ctx_, normalsOverlay_),
      createKey_(ctx_, nodeOverlay_),
      nodePaste_(ctx_, elementOverlay_),
      materialPanel_(ctx_, curveEditor_, elementOverlay_),
      animationPanel_(ctx_, keyProperties_, curveEditor_),
      animationTimeline_(ctx_, animationManager_, keyProperties_), layerStrip_(ctx_), softStrip_(ctx_), physicsTimeline_(ctx_),
      physicsTestRow_(ctx_, physicsRibbon_),
      meshPanel_(ctx_, meshOverlay_, elementOverlay_, curveEditor_), skinPanel_(ctx_, skinOverlay_),
      poseStrip_(ctx_, skinOverlay_), transformBar_(ctx_, elementOverlay_), profilePanel_(ctx_), workshopPanel_(ctx_, softOverlay_),
      effectStage_(app), effectOverlay_(ctx_, effectStage_), effectPanel_(ctx_, effectStage_, nodeInspector_, effectOverlay_.Report()), effectRibbon_(ctx_, effectStage_, effectPanel_),
      effectStrip_(ctx_, effectStage_),
      ribbon_(ctx_, menuBar_, animationWindow_, openDialog_, exportDialogs_, exportWindow_, settings_,
              nodeOverlay_, nodeList_, materialPanel_, animationManager_, curveEditor_, meshPanel_,
              meshOverlay_, elementOverlay_, skinOverlay_, profilePanel_, uvRibbon_, physicsRibbon_, effectRibbon_,
              normalsRibbon_) {
    // NFD's init / quit can be reference-counted; once, at first UI
    // construction, matches its single-process expectations.
    NFD::Init();
    // The physics ribbon's ▾ menus are the wheel's rings, which exists after it.
    physicsRibbon_.SetMenus(physicsWheel_);
    physicsRibbon_.SetRig(physicsPanel_.Rig());
    physicsRibbon_.SetCloth(physicsPanel_.Cloth());
}

void ViewerUI::BuildFrame() {
    ViewerApp& app = ctx_.app;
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
    if (!openQueue_.empty() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        openDialog_.Open(openQueue_.front());
        openQueue_.erase(openQueue_.begin());
    }
    // Before the shortcuts, which run the square a side button's bar takes
    // this frame (ui/switch_bar.h).
    switchBar_.Build();
    // Before the ribbon, so a key and the button beside it cannot disagree
    // about the journal within one frame.
    HandleShortcuts();
    ribbon_.Build();
    for (const i32 tab : BuildTabBar(app, tabMenuShot_).close)
        QueueTabClose(tab);
    // Right after the ribbon, per §11: the inspector's claim on the mouse has to
    // be established before the node overlay hit-tests.
    nodeInspector_.Build();
    materialPanel_.Build();
    meshPanel_.Build();
    skinPanel_.Build();
    uvPanel_.Build();
    normalsPanel_.Build();
    poseStrip_.Build();
    transformBar_.Build();
    profilePanel_.Build();
    physicsPanel_.Build();
    workshopPanel_.Build();
    effectPanel_.Build();
    effectStrip_.Build();
    animationPanel_.Build();
    animationTimeline_.Build();
    layerStrip_.Build();
    softStrip_.Build();
    physicsTimeline_.Build();
    physicsTestRow_.Build();
    viewportMenu_.Build();
    // The cube turns the free camera, so it goes while the view is a model
    // camera's: a click would move a view nobody is looking through.
    if (viewportMenu_.ShowViewCube() && !app.Playback().ActiveCameraPreset() && !portraitOverlay_.Driving())
        BuildViewCube();
    // After the timeline and the bar, which move the playhead and pick the
    // camera, and before every overlay that reads the view it poses.
    autoCamera_.Build();
    settings_.Build();
    hotkeys_.Build();
    mouseWindow_.Build();
    interfaceWindow_.Build();
    themesWindow_.Build();
    aboutWindow_.Build();
    animationWindow_.Build();
    animationManager_.Build();
    // The Scene Merger's options float over the view, which stays usable.
    sceneMergeWindow_.Build();
    // The curve windows float over the view as Key Properties does, which a
    // double-click in them opens (§3.3, §11.3).
    curveEditor_.Build();
    keyProperties_.Build();
    // The UV window floats over the view as the curve windows do (§10.1).
    uvWindow_.Build();
    // The TVAnim Editor takes its place in the Animations workspace.
    tvAnimWindow_.Build();
    nodeList_.Build();
    physicsList_.Build();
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
    // The viewport overlay comes after every panel: it draws into the background
    // draw list (under all of them) and hit-tests against what they claimed.
    // The wheel is built after the overlay but claims the mouse ahead of it:
    // the click that dismisses an open ring must not also pick the marker it
    // landed on (EDIT_MODE_WHEEL_PLAN.md §1).
    // A StarCraft II system's Shape handle held or under the pointer in Nodes
    // last frame stands the node overlay down too (D§16.2).
    if (nodeWheel_.IsOpen() || effectOverlay_.ClaimsNodes())
        nodeOverlay_.BlockForFrame();
    nodeOverlay_.Build();
    effectOverlay_.Build();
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
        effectOverlay_.BuildNodes(given);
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
    // After the node overlay, which clears the scene overlay whatever the
    // workspace: the mesh overlay writes renderer marks, not scene lines.
    // Its one argument is what the element overlay was holding when this frame
    // began: a shape mid-placement or a gizmo handle takes the button, wherever
    // the level is.
    meshOverlay_.Build(elementOverlay_.Grabbed());
    // And after it: at an element level the mesh overlay stands down and this
    // one takes the view, writing element states and the cage. At the Mesh
    // level this one runs Create, which is placed by hand up there too, and the
    // transform gizmo, which moves whole meshes.
    elementOverlay_.Build();
    // The UV workspace's view, on the element levels' views, after them.
    uvOverlay_.Build();
    // And the Normals workspace's, the same way.
    normalsOverlay_.Build();
    // Last in the Mesh workspace's right-button queue, for the node wheel's
    // reason: it reads the element overlay's own claims on the button -- an open
    // preview, an armed click mode -- this frame rather than a frame late.
    meshWheel_.Build();
    // And the UV wheel, after its overlay, for the same reason.
    uvWheel_.Build();
    normalsWheel_.Build();
    // And after it, for the same reason: the skin overlay writes element states
    // and the weight view (EDIT_MODE_SKIN_DESIGN.md §2.6).
    skinOverlay_.Build();
    // After the node overlay, which clears the scene lines it draws with. Its
    // wheel claims the mouse ahead of it and is built after it, for the node
    // wheel's reason.
    if (physicsWheel_.IsOpen())
        physicsOverlay_.BlockForFrame();
    physicsOverlay_.Build();
    physicsWheel_.Build();
    physicsOverlay_.BuildStatus();
    // The Workshop's Scene Merger, alone in its workspace.
    sceneMergeOverlay_.Build();
    // And its Portrait Maker, which takes the camera the frame renders with.
    portraitOverlay_.Build();
    fractureOverlay_.Build();
    // The Extents tool's boxes: scene lines, so after the node overlay too.
    extentsOverlay_.Build();
    // The Pose Stages tool's test ground and aim point.
    stagePreviewOverlay_.Build();
    softOverlay_.Build();
    // Last in the Skin workspace's right-button queue, as the node wheel is in
    // Nodes: it reads the overlay's stroke, radial and New Part this frame.
    skinWheel_.Build();
    BuildUnsavedModal();
    if (iconSheet_)
        BuildIconSheet();
    // Last, so it lands over everything else — the point of a modal for work the
    // rest of the UI cannot usefully be clicked during.
    tools::DrawProgressModal(app.Tasks());

    KeepEditState();
    if (ctx_.settingsDirty) {
        SaveSettingsIni(app.Service(), app.Playback().LoopNonLooping(), app.Loader().ForceHd(),
                        i18n::languageCode(i18n::Localizer::instance().current()), portraitOverlay_.Held(),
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

void ViewerUI::FollowGoTo() {
    using Kind = UiContext::GoToRequest::Kind;
    const UiContext::GoToRequest go = std::exchange(ctx_.goTo, UiContext::GoToRequest{});
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    if (go.kind == Kind::None || !session || !session->Nodes())
        return;
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    Workspace to = Workspace::Nodes;
    switch (go.kind) {
    case Kind::Node: {
        if (go.index >= session->Nodes()->size())
            return;
        session->Selection().Set(go.index);
        // An emitter's own workspace is Effects, where the profile has one.
        const wem::ProfileId profile = session->DrawnProfile();
        const bool effect = edit::ResolveEffect(document, model, profile, go.index) == go.index &&
                            edit::CreatableNodeKind(profile, session->Nodes()->nodes[go.index].kind);
        to = effect ? Workspace::Effects : Workspace::Nodes;
        if (to == Workspace::Nodes)
            nodeInspector_.ShowEditTab();
        break;
    }
    case Kind::Mesh:
        if (go.index >= document.models[model].meshes.size())
            return;
        session->SetLevel(edit::MeshLevel::Mesh);
        session->MeshPicks().Set(go.index);
        to = Workspace::Mesh;
        break;
    case Kind::Material:
        if (go.index >= document.models[model].materialSlots.size())
            return;
        session->MaterialPicks().slot = go.index;
        materialPanel_.ShowTab(MaterialPanel::Tab::Materials);
        to = Workspace::Materials;
        break;
    case Kind::Texture:
        if (go.index >= document.textures.size())
            return;
        session->MaterialPicks().texture = go.index;
        materialPanel_.ShowTab(MaterialPanel::Tab::Textures);
        to = Workspace::Materials;
        break;
    case Kind::None:
        return;
    }
    app.Edit().SetWorkspace(to);
    // A panel the user minimized comes back to show what it was sent to.
    ui::RevealSidePanel(to);
}

void ViewerUI::KeepEditState() {
    ViewerApp& app = ctx_.app;
    const ImGuiIO& io = ImGui::GetIO();
    const bool held = ImGui::IsAnyMouseDown() || ImGui::IsAnyItemActive();
    app.Edit().KeepDefaults(!held);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return;
    bool acted = false;
    for (i32 b = 0; b < ImGuiMouseButton_COUNT; ++b)
        acted |= io.MouseReleased[b];
    for (i32 key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END && !acted; ++key)
        acted = ImGui::IsKeyPressed(static_cast<ImGuiKey>(key));
    const Workspace workspace = app.Edit().ActiveWorkspace();
    if (workspace != keptWorkspace_ || session->Serial() != keptSession_)
        acted = false;
    keptWorkspace_ = workspace;
    keptSession_ = session->Serial();
    DocumentState& state = app.Documents().ActiveState();
    session->KeepGeosetView(state.hiddenGeosets, state.frozenGeosets, state.seeThroughGeosets);
    session->RecordSelection(acted, held);
}

// The keyboard half of the commands that have a button: undo and redo, the two
// nobody looks for in a ribbon, and Delete, the one every editor has on a key.
// The order of the calls is what the keys do: a section that answers true took
// the frame's keys, and one that answers nothing lets those after it run too.
void ViewerUI::HandleShortcuts() {
    const ImGuiIO& io = ImGui::GetIO();
    const bool asking = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    // New, Open and Save As, before the guard below: they need no edit
    // session, and a viewer with nothing open is exactly where the first two
    // are reached for. Never while a modal is asking something, as Save is not.
    if (ShellFileKeys(io, asking))
        return;
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    // Held, not pressed, and before every guard below: a text field taking the
    // keyboard or a drag starting mid-hold would swallow the RELEASE, and a
    // held mode that misses its release is a mode stuck on with nothing
    // holding it (§6).
    HoldIsolateFocus(*session, state, io);
    // Held shows the rest beside the pose it is being corrected into
    // (R§4.1's hold-to-compare): held, not toggled, for the reason above. Never
    // mid-gesture: the drag would stall with its button down and land wherever
    // the pointer was when the key came up.
    HoldReposeCompare(state, io);
    // Cancel is the one key a Mesh drag in flight answers: it puts the drag
    // back, the button still down (XFM-2).
    if (MeshDragCancelKey(state, io))
        return;
    // A text field owns every key while it has focus, and a drag in flight is
    // writing the very tree an undo would rewrite under it. Alt is the orbit
    // camera's.
    if (io.WantTextInput || ImGui::IsMouseDown(ImGuiMouseButton_Left) || io.KeyAlt)
        return;
    const bool editing = state.mode == ViewerMode::Edit;
    // A curve window that had the keyboard takes Delete, Select All, Frame and
    // Cancel, and the timeline's Delete is not also run
    // (EDIT_MODE_CURVE_EDITOR_DESIGN.md §10).
    CurveWindow* curves =
        editing && (state.workspace == Workspace::Animations || state.workspace == Workspace::Effects)
            ? curveEditor_.KeyFocus()
            : nullptr;
    const ShortcutFrame keys{session, state, io, asking, editing};
    if (DeleteKey(keys, curves))
        return;
    if (CurveKeys(keys, curves))
        return;
    if (AnimationManagerKeys(keys))
        return;
    if (MaterialKeys(keys))
        return;
    if (EffectKeys(keys))
        return;
    if (NodeToolKeys(keys))
        return;
    if (PhysicsKeys(keys))
        return;
    TimelineKeys(keys);
    SceneMergeToolKeys(keys);
    PortraitToolKeys(keys);
    SoftBodyToolKeys(keys);
    FractureToolKeys(keys);
    AnimLayersToolKeys(keys);
    if (NodeViewKeys(keys))
        return;
    if (MeshKeys(keys))
        return;
    if (UvKeys(keys))
        return;
    if (NormalsKeys(keys))
        return;
    if (SkinKeys(keys))
        return;
    SaveUndoKeys(keys);
}

// The file and view keys, which need no edit session.
bool ViewerUI::ShellFileKeys(const ImGuiIO& io, bool asking) {
    if (!io.WantTextInput && !asking) {
        if (Pressed(Hotkey::New)) {
            ctx_.newModelRequested = true;
            return true;
        }
        if (Pressed(Hotkey::Open)) {
            openDialog_.PickAndOpen();
            return true;
        }
        if (Pressed(Hotkey::SaveAs)) {
            if (ctx_.app.Exports().Capabilities().saveAs())
                exportDialogs_.SaveAs();
            return true;
        }
        if (Pressed(Hotkey::Settings)) {
            settings_.Open();
            return true;
        }
        // Not from the hidden window of a scripted run (ViewerApp::Open).
        if (Pressed(Hotkey::Guide)) {
            OpenGuide(ctx_.app.Documents().ActiveState(), ctx_.app.Window().Visible());
            return true;
        }
        // Through the prompt the tab's own close button raises.
        if (Pressed(Hotkey::CloseTab)) {
            ctx_.closeTabRequested = ctx_.app.Documents().ActiveIndex();
            return true;
        }
        // The viewport bar's: each does nothing where the workspace's Shading
        // has no such row, which the bar itself decides.
        if (Pressed(Hotkey::ViewEdges)) {
            viewportMenu_.ToggleEdges();
            return true;
        }
        if (Pressed(Hotkey::ViewWireframe)) {
            viewportMenu_.ToggleWireframe();
            return true;
        }
        if (Pressed(Hotkey::ViewOverlays)) {
            viewportMenu_.ToggleOverlays();
            return true;
        }
        // Preview has no selection: Frame takes in the whole model. Not under
        // a held button or Alt, which are the camera's.
        const DocumentState& viewed = ctx_.app.Documents().ActiveState();
        const bool preview = viewed.mode != ViewerMode::Edit || viewed.workspace == Workspace::Preview;
        if (preview && !io.KeyAlt && !ImGui::IsAnyMouseDown() && Pressed(Hotkey::Frame)) {
            ctx_.app.Playback().FrameFocusActor();
            return true;
        }
    }
    return false;
}

// Delete, and only where the selection it deletes is on screen: the nodes
// in Nodes, the row of the list that is up in Materials — which asks first
// when something uses it, as the button does — the selected keys in
// Animations, and Anim Layers' selected weight keys in the Workshop.
bool ViewerUI::DeleteKey(const ShortcutFrame& keys, CurveWindow* curves) {
    edit::EditSession* session = keys.session;
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && Pressed(Hotkey::Delete)) {
        bool ran = true;
        if (state.workspace == Workspace::Nodes)
            session->RemoveSelected();
        else if (state.workspace == Workspace::Materials)
            materialPanel_.RequestDelete();
        else if (curves)
            curves->EraseSelected(*session);
        else if (state.workspace == Workspace::Animations && animationManager_.HadFocus())
            animationManager_.RequestDelete(); // the picked sequences, asked first when they hold keys
        else if (state.workspace == Workspace::Animations)
            animationTimeline_.EraseSelectedKeys();
        else if (state.workspace == Workspace::Profiles)
            ctx_.app.Edit().RemoveProfile(profilePanel_.Selected(*session));
        else if (state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::Fracture)
            ran = FractureOverlay::DeletePlane(ctx_.app); // the picked plane
        else if (state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::SoftBody)
            ran = softOverlay_.DeleteSite(); // the picked site of a Drip
        else if (state.workspace == Workspace::Workshop)
            ran = workshopPanel_.EraseSelected();
        // At an element level Del is a tool key (`MeshToolKeys`): the polygons
        // the selection is in, leaving a hole (§3.7).
        else if (state.workspace == Workspace::Mesh && session->Level() == edit::MeshLevel::Mesh)
            meshPanel_.RequestDelete(); // the selected MESHES, after the question (§7.5)
        // In Simulate, Delete takes spans, never a record (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §5.3).
        else if (state.workspace == Workspace::Physics &&
                 session->PhysicsView().mode == edit::PhysicsMode::Simulate)
            physicsTimeline_.DeleteSelected();
        // The Test edits nothing by gesture (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4).
        else if (state.workspace == Workspace::Physics && session->PhysicsView().mode == edit::PhysicsMode::Test)
            ran = false;
        else if (state.workspace == Workspace::Physics)
            physicsRibbon_.Delete();
        else if (state.workspace == Workspace::Effects && effectStage_.Effect() < session->Nodes()->size()) {
            session->Selection().Set(effectStage_.Effect());
            session->RemoveSelected();
        } else
            ran = false;
        if (ran)
            return true;
    }
    return false;
}

// The focused curve window's own.
bool ViewerUI::CurveKeys(const ShortcutFrame& keys, CurveWindow* curves) {
    edit::EditSession* session = keys.session;
    if (curves) {
        if (Pressed(Hotkey::SelectAll)) {
            curves->SelectAll(*session);
            return true;
        }
        if (Pressed(Hotkey::FrameWindow)) {
            curves->Frame(*session);
            return true;
        }
        if (Pressed(Hotkey::Cancel)) {
            curves->ClearSelection();
            return true;
        }
        // Its tools, the tangent commands and Normalize, a key each.
        if (curves->TakeKeys(*session))
            return true;
    }
    return false;
}

// The shell again, after every workspace.
void ViewerUI::SaveUndoKeys(const ShortcutFrame& keys) {
    edit::EditSession* session = keys.session;
    const DocumentState& state = keys.state;
    const bool asking = keys.asking;
    // Save, in every workspace; never while a modal is asking something.
    if (!asking && Pressed(Hotkey::Save)) {
        exportDialogs_.Save();
        return;
    }
    // Nothing live may be under a step: an envelope preview cancelled after an
    // undo would restore over what the undo put back.
    if (Pressed(Hotkey::Undo)) {
        skinOverlay_.SettleLive();
        // The Fracture's draft steps back through its own history first (§7.2).
        const bool fracture =
            state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::Fracture;
        if (!fracture || !ctx_.app.Edit().UndoFractureSettings())
            session->Undo();
    } else if (Pressed(Hotkey::Redo)) {
        skinOverlay_.SettleLive();
        session->Redo();
    }
}

// Every glyph at the size a glyph-only ribbon button draws it, on that button's
// ground, and at twice that, with its enumerator under it: the whole set as one
// picture, so a glyph that reads as another is caught before it is wired. On
// the foreground list, over every window, since it is the only thing the shot
// is of.
void ViewerUI::BuildIconSheet() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y),
                      ImGui::GetColorU32(ImGuiCol_WindowBg));
    const f32 fh = ImGui::GetFrameHeight();
    const f32 cellW = std::floor(fh * 5.5f);
    const f32 cellH = std::floor(fh * 2.0f + ImGui::GetTextLineHeight() + 3.0f);
    const i32 columns = std::max(1, static_cast<i32>((vp->Size.x - 16.0f) / cellW));
    const i32 rows = std::max(1, static_cast<i32>((vp->Size.y - 16.0f) / cellH));
    // `icons-2` starts where the first page ran out of rows.
    const i32 first = iconSheetPage_ * rows * columns;
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    for (i32 i = first; i < ui::IconCount() && i < first + rows * columns; ++i) {
        const ui::Icon icon = static_cast<ui::Icon>(i);
        const i32 cell = i - first;
        const ImVec2 at(vp->Pos.x + 8.0f + static_cast<f32>(cell % columns) * cellW,
                        vp->Pos.y + 8.0f + static_cast<f32>(cell / columns) * cellH);
        dl->AddRectFilled(at, ImVec2(at.x + fh, at.y + fh), ImGui::GetColorU32(ImGuiCol_MenuBarBg));
        ui::DrawIcon(dl, icon, ImVec2(std::floor(at.x + fh * 0.5f), std::floor(at.y + fh * 0.5f)),
                     std::floor(fh * 0.95f), ink);
        ui::DrawIcon(dl, icon, ImVec2(at.x + fh * 2.2f, at.y + fh), std::floor(fh * 1.9f), ink);
        dl->AddText(ImVec2(at.x, at.y + fh * 1.95f), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                    ui::IconDebugName(icon));
    }
}

void ViewerUI::BuildViewCube() {
    // Against the 3D view, not the window: in the Nodes workspace the inspector
    // owns the right edge, and a cube anchored there would be drawn over it.
    const ui::Rect view = ui::ViewportRect(ctx_.app);
    renderer::Camera* stage = effectStage_.ViewCamera();
    // Each face in the colour of the axis it looks along, the positive side
    // the lighter and both held dark enough for the word on them. Traditional
    // keeps the cube's own six.
    ImU32 faces[6];
    const bool own = ui::ActiveColorTheme() == ui::ColorTheme::Traditional;
    if (!own) {
        const ui::ThemeColors& colors = ui::Colors();
        const auto face = [](const ui::Rgba& c, f32 keep) {
            return ui::Ink({c.r * keep, c.g * keep, c.b * keep, 1.0f}, 240);
        };
        // Front and back look along Y, left and right along X.
        const i32 axisOf[6] = {1, 1, 0, 0, 2, 2};
        const bool positive[6] = {true, false, false, true, true, false};
        for (i32 f = 0; f < 6; ++f)
            faces[f] = face(colors.axis[axisOf[f]], positive[f] ? 0.62f : 0.42f);
    }
    tools::DrawViewCube(stage ? *stage : ctx_.app.Service().Scene().Camera(), view.min, view.max,
                        own ? nullptr : faces);
}

bool ViewerUI::RequestQuit() {
    if (!ctx_.app.Edit().AnyUnsaved())
        return true;
    ctx_.quitRequested = true;
    return false;
}

void ViewerUI::AskUnsaved(Closing kind, i32 tab) {
    closing_ = kind;
    closingTab_ = tab;
    // Save writes the ACTIVE document, and the user should see which one the
    // question is about.
    ctx_.app.ActivateDocument(tab);
    ImGui::OpenPopup("##unsaved");
}

void ViewerUI::QueueTabClose(i32 tab) {
    const Document* document = ctx_.app.Documents().At(tab);
    if (document && std::find(closeQueue_.begin(), closeQueue_.end(), document->scene) == closeQueue_.end())
        closeQueue_.push_back(document->scene);
}

void ViewerUI::BuildUnsavedModal() {
    ViewerApp& app = ctx_.app;
    if (ctx_.closeTabRequested >= 0)
        QueueTabClose(ctx_.closeTabRequested);
    // A mode that silently throws away edits is a bug report; one that asks
    // about a buffer that matches its file is noise. A request raised while
    // the prompt is up is dropped, a tab's close waits: the modal is answered
    // first.
    if (closing_ == Closing::None) {
        if (ctx_.closeEditorRequested) {
            if (app.Edit().Unsaved(app.Documents().ActiveIndex()))
                AskUnsaved(Closing::Editor, app.Documents().ActiveIndex());
            else
                app.Edit().CloseEditor();
        } else if (!closeQueue_.empty()) {
            // The tabs without edits go at once; the first with edits asks,
            // and the rest wait for its answer.
            bool closed = false;
            while (!closeQueue_.empty()) {
                const renderer::SceneId scene = closeQueue_.front();
                i32 tab = -1;
                for (i32 i = 0; i < app.Documents().Count() && tab < 0; ++i)
                    if (app.Documents().At(i)->scene == scene)
                        tab = i;
                if (tab >= 0 && app.Edit().Unsaved(tab)) {
                    // Asked next frame once the closes above have landed
                    // (ViewerApp applies them between frames), so the index
                    // the prompt keeps still names this tab.
                    if (!closed) {
                        closeQueue_.erase(closeQueue_.begin());
                        AskUnsaved(Closing::Tab, tab);
                    }
                    break;
                }
                closeQueue_.erase(closeQueue_.begin());
                if (tab >= 0) {
                    app.CloseDocument(tab);
                    closed = true;
                }
            }
        } else if (ctx_.quitRequested) {
            closing_ = Closing::Viewer;
            declined_.clear();
            quitNext_ = true;
        }
    }
    ctx_.closeEditorRequested = false;
    ctx_.closeTabRequested = -1;
    ctx_.quitRequested = false;

    // Quitting asks about each unsaved tab in turn, one per frame, and closes
    // the window once none is left that the user has not answered for.
    if (closing_ == Closing::Viewer && quitNext_) {
        quitNext_ = false;
        i32 next = -1;
        for (i32 i = 0; i < app.Documents().Count() && next < 0; ++i)
            if (app.Edit().Unsaved(i) && std::find(declined_.begin(), declined_.end(), i) == declined_.end())
                next = i;
        if (next < 0) {
            closing_ = Closing::None;
            app.Window().RequestClose();
            return;
        }
        AskUnsaved(Closing::Viewer, next);
    }
    // Nothing but an answer closes the prompt; if something else ever does,
    // the question is forgotten rather than every later close request with it.
    if (closing_ != Closing::None && !quitNext_ && !ImGui::IsPopupOpen("##unsaved"))
        closing_ = Closing::None;

    if (!ImGui::BeginPopupModal("##unsaved", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    char line[512];
    std::snprintf(line, sizeof(line), i18n::tr("edit.unsaved.prompt"),
                  app.Documents().Title(closingTab_).c_str());
    ImGui::TextUnformatted(line);
    ImGui::Separator();
    enum class Answer : u8 { None, Save, Discard, Cancel };
    Answer answer = Answer::None;
    // "Ne pas enregistrer" is wider than the dialogs' usual button.
    const char* save = i18n::tr("app.save");
    const char* discard = i18n::tr("edit.unsaved.dont_save");
    const f32 pad = ImGui::GetStyle().FramePadding.x * 2.0f;
    const f32 w = std::max({ui::kDialogButtonWidth, ImGui::CalcTextSize(save).x + pad,
                            ImGui::CalcTextSize(discard).x + pad});
    if (ImGui::Button(save, ImVec2(w, 0.0f)))
        answer = Answer::Save;
    ImGui::SameLine();
    if (ImGui::Button(discard, ImVec2(w, 0.0f)))
        answer = Answer::Discard;
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)) ||
        hotkeys::Pressed(hotkeys::Hotkey::Cancel))
        answer = Answer::Cancel;
    if (answer != Answer::None)
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();

    // Outside the popup: closing the editor reloads the document, and closing
    // a tab destroys its scene.
    if (answer == Answer::None)
        return;
    const Closing kind = closing_;
    closing_ = Closing::None;
    // A cancelled picker or a failed write closes nothing: the edits are still
    // only in the buffer, and the tabs queued after it stay too.
    if (answer == Answer::Cancel || (answer == Answer::Save && !exportDialogs_.Save())) {
        closeQueue_.clear();
        return;
    }
    switch (kind) {
    case Closing::Editor:
        app.Edit().CloseEditor();
        break;
    case Closing::Tab:
        app.CloseDocument(closingTab_);
        break;
    case Closing::Viewer:
        if (answer == Answer::Discard)
            declined_.push_back(closingTab_);
        closing_ = Closing::Viewer;
        quitNext_ = true;
        break;
    case Closing::None:
        break;
    }
}

} // namespace whiteout::flakes

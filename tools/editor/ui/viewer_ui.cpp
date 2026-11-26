#include "ui/viewer_ui.h"
#include "edit/anim_channels.h"
#include "edit/drawn_file.h"
#include "edit/edit_units.h"
#include "edit/effect_edits.h"
#include "edit/effect_mesh_source.h"
#include "edit/effect_gizmo_math.h"
#include "edit/effect_life.h"
#include "edit/effect_stage_doc.h"
#include "edit/uv_edits.h"

#include "app/platform_window.h"
#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/repose_state.h"
#include "edit/effect_view.h"
#include "edit/extent_edits.h"
#include "edit/material_preview.h"
#include "edit/mesh_view.h"
#include "edit/skin_pose.h"
#include "edit/timeline_state.h"
#include "edit/tvanim_state.h"
#include "export/model_export_service.h"
#include "features/game_features.h"
#include "features/sc2_animation_files.h"
#include "features/wow_appearance.h"
#if WDX_HAVE_MCP
#include "ui/mcp_approval.h"
#include "ui/mcp_log_window.h"
#endif
#include "edit/anim_edits.h"
#include "edit/commands/command_registry.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/fracture_draft.h"
#include "edit/material_edits.h"
#include "edit/mesh_edits.h"
#include "edit/mesh_pick.h"
#include "edit/mesh_pose.h"
#include "edit/mesh_stats.h"
#include "edit/auto_ik.h"
#include "edit/repose_ik.h"
#include "edit/node_commands.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"
#include "edit/node_filter.h"
#include "edit/physics_click.h"
#include "edit/physics_modes.h"
#include "edit/physics_tune.h"
#include "edit/pose_stage_edits.h"
#include "edit/profile_edits.h"
#include "edit/skin_bone_tree.h"
#include "edit/soft_edits.h"
#include "edit/soft_state.h"
#include "edit/tpose_edits.h"
#include "edit/viewport_profile.h"
#include "edit/track_set_edits.h"
#include "imgui_ribbon.h"
#include "imgui_viewcube.h"
#include "imgui_window_chrome.h"
#include "io/file_content_provider.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "log_console.h"
#include "progress_dialog.h"
#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/core/weight_slots.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ini_file.h"
#include "settings_ini.h"
#include "ui/curve_tree.h"
#include "ui/curve_window.h"
#include "ui/help_guide.h"
#include "ui/hotkeys.h"
#include "ui/mouse_setup.h"
#include "ui/tab_bar.h"
#include "ui/theme_ink.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>
#include <imgui_internal.h> // SetKeyOwner: the arrows are ImGui's nav keys
#include <nfd.hpp>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/physics/bake.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <algorithm>
#include <limits>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <cstring>
#include <optional>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
using hotkeys::Hotkey;
using hotkeys::Pressed;

namespace {

/// The profile-mask shots' second profile: the other Warcraft III one, derived
/// from the edited one, so a mask has two profiles to say yes or no to.
bool AddSiblingProfileForShot(edit::EditSession& session) {
    const wem::ProfileId active = session.Profile();
    if (active == wem::ProfileId::Generic)
        return true;
    const wem::ProfileId other =
        active == wem::ProfileId::Wc3Classic ? wem::ProfileId::Wc3Reforged : wem::ProfileId::Wc3Classic;
    if (session.Document().carries(other))
        return true;
    return session.Commit(edit::AddProfile(session.Document(), other, active, active));
}

/// The constraint shots' constraint: a Position on the weapon's node, or the
/// first bone with a child, pulling it onto the node farthest from it, so the
/// mesh it carries has to go with it. The node is selected.
bool ConstrainForShot(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::NodeTree* nodes = session.Nodes();
    if (!nodes)
        return false;
    const wem::NodeTree& tree = *nodes;
    u32 driven = wem::kInvalidNode;
    for (u32 i = 0; i < tree.size() && driven == wem::kInvalidNode; ++i)
        if (tree.nodes[i].name.find("weapon") != std::string::npos)
            driven = i;
    for (u32 i = 0; i < tree.size() && driven == wem::kInvalidNode; ++i)
        if (tree.nodes[i].kind == wem::NodeKind::Bone && !tree.children(i).empty())
            driven = i;
    if (driven == wem::kInvalidNode)
        return false;
    const Vector3f at = tree.worldBind(driven).translation;
    u32 source = wem::kInvalidNode;
    f32 farthest = 0.0f;
    for (u32 i = 0; i < tree.size(); ++i) {
        bool under = false;
        for (u32 up = i; up < tree.size() && !under; up = tree.nodes[up].parent)
            under = up == driven;
        const f32 d = (tree.worldBind(i).translation - at).length();
        if (!under && d > farthest) {
            farthest = d;
            source = i;
        }
    }
    if (source == wem::kInvalidNode)
        return false;
    session.Commit(edit::AddStage(document, model, wem::StageKind::Position, {driven}, {source}, "Position"));
    session.Selection().Set(driven);
    return true;
}

} // namespace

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

// The workspace layout (ui/workspace_layout.h, imgui_window_chrome.h), in
// Nodes: `-wide` its panel dragged to 520 pixels, `-floating` torn off,
// `-minimized` it and Select from List waiting in the tray, `-maximized` Select
// from List filling the view, `-rail` the rail's tabs dragged into another
// order (Workshop first, Mesh last).
bool ViewerUI::OpenLayoutForShot(std::string_view panel) {
    ViewerApp& app = ctx_.app;
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Nodes);
    if (panel == "edit-layout-wide") {
        ui::ArrangePanelForShot(Workspace::Nodes, 520.0f, false, false);
    } else if (panel == "edit-layout-floating") {
        ui::ArrangePanelForShot(Workspace::Nodes, 0.0f, true, false, ImVec2(520.0f, 210.0f), ImVec2(330.0f, 470.0f));
    } else if (panel == "edit-layout-minimized") {
        nodeList_.Open();
        ui::ArrangePanelForShot(Workspace::Nodes, 0.0f, false, true);
        ui::SetWindowMinimized(ImHashStr("###nodelist"), true);
    } else if (panel == "edit-layout-maximized") {
        nodeList_.Open();
        ui::SetWindowMaximized(ImHashStr("###nodelist"), true);
    } else if (panel == "edit-layout-rail") {
        ui::SetRailOrder({Workspace::Workshop, Workspace::Nodes, Workspace::Uv, Workspace::Normals, Workspace::Skin,
                          Workspace::Physics, Workspace::Materials, Workspace::Effects, Workspace::Animations,
                          Workspace::Profiles, Workspace::Mesh});
    } else {
        return false;
    }
    return true;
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
void ViewerUI::HoldIsolateFocus(edit::EditSession& session, const DocumentState& state,
                                const ImGuiIO& io) {
    const bool here = state.mode == ViewerMode::Edit &&
                      (state.workspace == Workspace::Nodes ||
                       state.workspace == Workspace::Animations);
    const bool down = here && !io.WantTextInput && hotkeys::Down(Hotkey::IsolateHold);
    if (down && !isolateByKey_ && !session.View().isolateFocus) {
        isolateByKey_ = true;
        edit::SetIsolateFocus(session.View(), true);
    } else if (!down && isolateByKey_) {
        isolateByKey_ = false;
        edit::SetIsolateFocus(session.View(), false);
    }
}

// The modelling tools' keys (EDIT_MODE_MODELLING_DESIGN.md §5.2), whose
// defaults are Blender's letters except where this viewer has already spent
// the letter and except Alt, which belongs to the orbit camera (hotkeys.cpp).
//
// The table is MeshToolKeys (element_overlay.h), which the tooltips read too.
bool ViewerUI::HandleMeshToolKeys(edit::EditSession& session) {
    // Preview level draws meshes that are not the document's (§8.3), as the
    // level keys are also guarded.
    if (ctx_.app.Edit().LodPreviewing())
        return false;
    const u32 level = 1u << static_cast<u8>(session.Level());
    for (const MeshToolKey& k : MeshToolKeys()) {
        if ((k.levels & level) != 0 && Pressed(k.hotkey)) {
            elementOverlay_.StartToolById(k.tool);
            return true;
        }
    }
    // Retopologize is a run, not a tool: where the Topology presses are.
    const bool topology = session.Level() == edit::MeshLevel::Mesh || session.Level() == edit::MeshLevel::Polygon;
    if (topology && Pressed(hotkeys::Hotkey::Retopologize)) {
        elementOverlay_.Retopologize();
        return true;
    }
    return false;
}

// The Physics workspace's selection keys (EDIT_MODE_PHYSICS_REDESIGN.md §5.4,
// §12.6): the pick filter on 1-4, All, None and Invert among what it lets
// through, the arrows along the joints or the bones, and Hide, Isolate, Show
// All and Frame over the records' drawing.
bool ViewerUI::HandlePhysicsSelectKeys(edit::EditSession& session, bool asking) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    edit::PhysicsViewOptions& view = session.PhysicsView();
    edit::PhysicsSelection& picks = session.PhysicsPicks();
    constexpr std::pair<Hotkey, u8> kFilters[] = {
        {Hotkey::Level1, edit::kPickBones},
        {Hotkey::Level2, edit::kPickBodies},
        {Hotkey::Level3, edit::kPickJoints},
        {Hotkey::Level4, edit::kPickEverything},
    };
    for (const auto& [hotkey, filter] : kFilters)
        if (Pressed(hotkey)) {
            view.filter = filter;
            return true;
        }
    // The wheel's Select and View verbs, one of each.
    constexpr std::pair<Hotkey, edit::PhysicsSelectVerb> kSelects[] = {
        {Hotkey::SelectAll, edit::PhysicsSelectVerb::All},
        {Hotkey::SelectInvert, edit::PhysicsSelectVerb::Invert},
        {Hotkey::SelectNone, edit::PhysicsSelectVerb::None},
    };
    for (const auto& [hotkey, verb] : kSelects)
        if (Pressed(hotkey)) {
            // Invert of everything, or of nothing the filter lets through,
            // leaves nothing picked.
            picks.SetAll(edit::SelectedBy(model, picks, view.filter, verb).value_or(std::vector<edit::PhysicsPick>{}));
            return true;
        }
    constexpr std::pair<Hotkey, edit::PhysicsViewVerb> kViews[] = {
        {Hotkey::Hide, edit::PhysicsViewVerb::Hide},
        {Hotkey::Isolate, edit::PhysicsViewVerb::Isolate},
        {Hotkey::ShowAll, edit::PhysicsViewVerb::ShowAll},
    };
    for (const auto& [hotkey, verb] : kViews)
        if (Pressed(hotkey)) {
            edit::ApplyView(model, picks, verb, view);
            return true;
        }
    if (Pressed(Hotkey::Frame)) {
        physicsOverlay_.FrameSelection();
        return true;
    }
    if (Pressed(Hotkey::SelectList)) {
        if (physicsList_.IsOpen())
            physicsList_.Close();
        else
            physicsList_.Open();
        return true;
    }
    // Up and down along the joints, or the bones from a bone; Ctrl adds the hop.
    if (asking)
        return false;
    static const ImGuiID kWalkOwner = ImHashStr("##physicsPickWalk");
    constexpr std::pair<Hotkey, edit::PhysicsWalk> kWalks[] = {
        {Hotkey::WalkParent, edit::PhysicsWalk::Parent},
        {Hotkey::WalkChild, edit::PhysicsWalk::Child},
        {Hotkey::WalkPrevious, edit::PhysicsWalk::Previous},
        {Hotkey::WalkNext, edit::PhysicsWalk::Next},
    };
    for (const auto& [hotkey, walk] : kWalks)
        hotkeys::ClaimKeys(hotkey, kWalkOwner);
    for (const auto& [hotkey, walk] : kWalks) {
        if (!Pressed(hotkey, true))
            continue;
        if (const std::optional<edit::PhysicsPick> to = edit::WalkOf(model, picks, walk)) {
            if (ImGui::GetIO().KeyCtrl)
                picks.Add(*to);
            else
                picks.Set(*to);
        }
        return true;
    }
    return false;
}

void ViewerUI::HandleShortcuts() {
    const ImGuiIO& io = ImGui::GetIO();
    const bool asking = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    // New, Open and Save As, before the guard below: they need no edit
    // session, and a viewer with nothing open is exactly where the first two
    // are reached for. Never while a modal is asking something, as Save is not.
    if (!io.WantTextInput && !asking) {
        if (Pressed(Hotkey::New)) {
            ctx_.newModelRequested = true;
            return;
        }
        if (Pressed(Hotkey::Open)) {
            openDialog_.PickAndOpen();
            return;
        }
        if (Pressed(Hotkey::SaveAs)) {
            if (ctx_.app.Exports().Capabilities().saveAs())
                exportDialogs_.SaveAs();
            return;
        }
        if (Pressed(Hotkey::Settings)) {
            settings_.Open();
            return;
        }
        // Not from the hidden window of a scripted run (ViewerApp::Open).
        if (Pressed(Hotkey::Guide)) {
            OpenGuide(ctx_.app.Documents().ActiveState(), ctx_.app.Window().Visible());
            return;
        }
        // Through the prompt the tab's own close button raises.
        if (Pressed(Hotkey::CloseTab)) {
            ctx_.closeTabRequested = ctx_.app.Documents().ActiveIndex();
            return;
        }
        // The viewport bar's: each does nothing where the workspace's Shading
        // has no such row, which the bar itself decides.
        if (Pressed(Hotkey::ViewEdges)) {
            viewportMenu_.ToggleEdges();
            return;
        }
        if (Pressed(Hotkey::ViewWireframe)) {
            viewportMenu_.ToggleWireframe();
            return;
        }
        if (Pressed(Hotkey::ViewOverlays)) {
            viewportMenu_.ToggleOverlays();
            return;
        }
        // Preview has no selection: Frame takes in the whole model. Not under
        // a held button or Alt, which are the camera's.
        const DocumentState& viewed = ctx_.app.Documents().ActiveState();
        const bool preview = viewed.mode != ViewerMode::Edit || viewed.workspace == Workspace::Preview;
        if (preview && !io.KeyAlt && !ImGui::IsAnyMouseDown() && Pressed(Hotkey::Frame)) {
            ctx_.app.Playback().FrameFocusActor();
            return;
        }
    }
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
    {
        ReposeState& repose = ctx_.app.Edit().Repose();
        repose.comparing = repose.open && state.mode == ViewerMode::Edit &&
                          state.workspace == Workspace::Nodes && !io.WantTextInput && !repose.gesturing &&
                          hotkeys::Down(Hotkey::ReposeCompare);
    }
    // Cancel is the one key a Mesh drag in flight answers: it puts the drag
    // back, the button still down (XFM-2).
    if (!io.WantTextInput && ImGui::IsMouseDown(ImGuiMouseButton_Left) && state.mode == ViewerMode::Edit &&
        state.workspace == Workspace::Mesh && elementOverlay_.Moving() && Pressed(Hotkey::Cancel)) {
        elementOverlay_.Escape();
        return;
    }
    // A text field owns every key while it has focus, and a drag in flight is
    // writing the very tree an undo would rewrite under it. Alt is the orbit
    // camera's.
    if (io.WantTextInput || ImGui::IsMouseDown(ImGuiMouseButton_Left) || io.KeyAlt)
        return;
    // Delete, and only where the selection it deletes is on screen: the nodes
    // in Nodes, the row of the list that is up in Materials — which asks first
    // when something uses it, as the button does — the selected keys in
    // Animations, and Anim Layers' selected weight keys in the Workshop.
    const bool editing = state.mode == ViewerMode::Edit;
    // A curve window that had the keyboard takes Delete, Select All, Frame and
    // Cancel, and the timeline's Delete is not also run
    // (EDIT_MODE_CURVE_EDITOR_DESIGN.md §10).
    CurveWindow* curves =
        editing && (state.workspace == Workspace::Animations || state.workspace == Workspace::Effects)
            ? curveEditor_.KeyFocus()
            : nullptr;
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
            return;
    }
    if (curves) {
        if (Pressed(Hotkey::SelectAll)) {
            curves->SelectAll(*session);
            return;
        }
        if (Pressed(Hotkey::FrameWindow)) {
            curves->Frame(*session);
            return;
        }
        if (Pressed(Hotkey::Cancel)) {
            curves->ClearSelection();
            return;
        }
        // Its tools, the tangent commands and Normalize, a key each.
        if (curves->TakeKeys(*session))
            return;
    }
    if (editing && state.workspace == Workspace::Animations && animationManager_.HadFocus() &&
        Pressed(Hotkey::SelectAll)) {
        animationManager_.PickAll();
        return;
    }
    if (editing && state.workspace == Workspace::Materials && Pressed(Hotkey::Rename)) {
        materialPanel_.BeginRename();
        return;
    }
    // The Effects workspace (EDIT_MODE_EFFECTS_DESIGN.md §2.6): the stage's
    // transport, the list's walk and the stage's speed.
    if (editing && state.workspace == Workspace::Effects) {
        edit::EffectViewOptions& view = session->EffectView();
        bool ran = true;
        if (Pressed(Hotkey::Rename))
            effectPanel_.BeginRename();
        else if (Pressed(Hotkey::PlayPause))
            effectStage_.PlayPause();
        else if (Pressed(Hotkey::GoToStart))
            effectStage_.Restart();
        else if (Pressed(Hotkey::StepBack, true))
            effectStage_.StepBack();
        else if (Pressed(Hotkey::StepForward, true))
            effectStage_.Step();
        else if (Pressed(Hotkey::Frame))
            effectStage_.Frame();
        else if (Pressed(Hotkey::EffectsPrevious, true))
            effectPanel_.SelectAdjacent(-1);
        else if (Pressed(Hotkey::EffectsNext, true))
            effectPanel_.SelectAdjacent(1);
        else if (Pressed(Hotkey::EffectsSlower))
            view.speed = view.speed > 0 ? view.speed - 1 : 0;
        else if (Pressed(Hotkey::EffectsFaster))
            view.speed = std::min(view.speed + 1, 3u);
        else if (Pressed(Hotkey::EffectsTool1))
            view.tool = 0;
        else if (Pressed(Hotkey::EffectsTool2))
            view.tool = 1;
        else if (Pressed(Hotkey::EffectsTool3))
            view.tool = 2;
        else if (Pressed(Hotkey::EffectsTool4))
            view.tool = 3;
        else if (Pressed(Hotkey::EffectsTool5))
            view.tool = 4;
        else if (Pressed(Hotkey::EffectsTool6))
            view.tool = 5;
        else
            ran = false;
        if (ran)
            return;
    }
    // Move, Rotate and Scale, 3ds Max's W, E and R. Nodes takes the first two
    // for its own tools, and has no Scale (EDIT_MODE_ANIMATIONS_DESIGN.md §2.4).
    const bool nodes = editing && state.workspace == Workspace::Nodes;
    const bool animations = editing && state.workspace == Workspace::Animations;
    // The TVAnim Editor's strip, the window's own while the pointer is over
    // its canvas (EDIT_MODE_TVANIM_DESIGN.md §2.2), as the UV window's is.
    if (animations && tvAnimWindow_.Hovered() && tvAnimWindow_.HandleKeys())
        return;
    if (animations && Pressed(Hotkey::TvAnimOpen))
        ctx_.ToggleTvAnim();
    if (nodes || animations) {
        edit::TransformOptions& tools = session->Gizmo();
        // Auto IK, a switch on Move and Rotate (EDIT_MODE_AUTO_IK_DESIGN.md §4):
        // Animations', and Reposing's own while it is armed in Nodes.
        const bool reposing = nodes && ctx_.app.Edit().ReposeOpen();
        bool& autoIk = reposing ? tools.reposeAutoIk : tools.autoIk;
        if (Pressed(Hotkey::Move))
            tools.tool = edit::TransformTool::Move;
        else if (Pressed(Hotkey::Rotate))
            tools.tool = edit::TransformTool::Rotate;
        else if ((animations || (nodes && !reposing && session->Nodes() &&
                                 edit::ScalesRests(session->Profile(), *session->Nodes()))) &&
                 Pressed(Hotkey::Scale))
            tools.tool = edit::TransformTool::Scale;
        else if ((animations || reposing) && Pressed(Hotkey::AutoIk))
            autoIk = !autoIk;
        else if (nodes && Pressed(Hotkey::Rigging))
            tools.rigging = !tools.rigging;
        // The chain a node that is not a limb reaches with, during a drag or
        // between, wherever Auto IK is. The mouse wheel is the camera's zoom
        // and stays so.
        if ((animations || reposing) && autoIk) {
            if (Pressed(Hotkey::ChainLonger, true))
                tools.chainLength = std::min(tools.chainLength + 1, edit::kChainLengthMax);
            else if (Pressed(Hotkey::ChainShorter, true))
                tools.chainLength = std::max(tools.chainLength, edit::kChainLengthMin + 1) - 1;
        }
    }
    // The Physics workspace's (WEM_PHYSICS_DESIGN.md §9): the mode, the gizmo's
    // three, the preview's transport, and each mode's own verbs
    // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §9).
    if (editing && state.workspace == Workspace::Physics) {
        edit::TransformOptions& tools = session->Gizmo();
        edit::PhysicsViewOptions& view = session->PhysicsView();
        using Mode = edit::PhysicsMode;
        constexpr std::pair<Hotkey, Mode> kModes[] = {
            {Hotkey::PhysicsModeRig, Mode::Rig},
            {Hotkey::PhysicsModeCloth, Mode::Cloth},
            {Hotkey::PhysicsModeTest, Mode::Test},
            {Hotkey::PhysicsModeSimulate, Mode::Simulate},
        };
        for (const auto& [hotkey, mode] : kModes)
            if (Pressed(hotkey)) {
                ctx_.app.Edit().SetPhysicsMode(mode);
                return;
            }
        const bool rig = view.mode == Mode::Rig;
        const bool cloth = view.mode == Mode::Cloth;
        bool ran = true;
        // In Cloth 1-4 open its steps (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
        // §6.3); elsewhere they are the pick filter's.
        const auto stepKey = [&]() -> std::optional<edit::ClothStep> {
            constexpr std::pair<Hotkey, edit::ClothStep> kSteps[] = {
                {Hotkey::Level1, edit::ClothStep::Faces},
                {Hotkey::Level2, edit::ClothStep::Hang},
                {Hotkey::Level3, edit::ClothStep::Collide},
                {Hotkey::Level4, edit::ClothStep::Feel},
            };
            for (const auto& [hotkey, step] : kSteps)
                if (Pressed(hotkey))
                    return step;
            return std::nullopt;
        };
        // P and Shift+P turn a brush on without changing the step; from Faces,
        // whose own brush chooses faces, they open Hang (§6.4).
        const auto brush = [&](bool pin) {
            if (view.clothStep == edit::ClothStep::Faces)
                physicsPanel_.Cloth().OpenStep(*session, edit::ClothStep::Hang);
            physicsRibbon_.ToggleBrush(pin);
        };
        // Simulate: the strip's transport; the other modes' verbs are inactive
        // (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §3.1, §5.5).
        if (view.mode == Mode::Simulate) {
            if (Pressed(Hotkey::PlayPause))
                physicsTimeline_.TogglePlay();
            else if (Pressed(Hotkey::GoToStart))
                physicsTimeline_.GoToStart();
            else if (Pressed(Hotkey::GoToEnd))
                physicsTimeline_.GoToEnd();
            else if (Pressed(Hotkey::StepBack, true))
                physicsTimeline_.Step(-1);
            else if (Pressed(Hotkey::StepForward, true))
                physicsTimeline_.Step(1);
            else if (Pressed(Hotkey::PreviousKey, true))
                physicsTimeline_.SeekAdjacentSwitch(-1);
            else if (Pressed(Hotkey::NextKey, true))
                physicsTimeline_.SeekAdjacentSwitch(1);
            else if (Pressed(Hotkey::PhysicsSwitch))
                physicsTimeline_.SwitchSelection();
            else if (Pressed(Hotkey::Cancel) && !session->PhysicsPicks().Empty())
                session->PhysicsPicks().Clear();
            else
                ran = HandlePhysicsSelectKeys(*session, asking);
        } else if ((rig || cloth) && Pressed(Hotkey::Move))
            tools.tool = edit::TransformTool::Move;
        else if ((rig || cloth) && Pressed(Hotkey::Rotate))
            tools.tool = edit::TransformTool::Rotate;
        else if ((rig || cloth) && Pressed(Hotkey::Scale))
            tools.tool = edit::TransformTool::Scale;
        // The Test plays in Rig, Cloth and Test alike (§7.3).
        else if (Pressed(Hotkey::PlayPause))
            physicsRibbon_.TogglePreview();
        else if (Pressed(Hotkey::GoToStart))
            physicsRibbon_.ResetPreview();
        else if (rig && Pressed(Hotkey::PhysicsAddBody))
            physicsRibbon_.AddBodies();
        else if (rig && Pressed(Hotkey::PhysicsRagdoll))
            physicsRibbon_.Ragdoll();
        else if (const std::optional<edit::ClothStep> step = cloth ? stepKey() : std::nullopt; step)
            physicsPanel_.Cloth().OpenStep(*session, *step);
        // `C` opens Collide with *Fit on click* armed: Cloth has no bone to
        // pick first (§6.4).
        else if (cloth && Pressed(Hotkey::PhysicsAddCollider)) {
            physicsPanel_.Cloth().OpenStep(*session, edit::ClothStep::Collide);
            physicsOverlay_.Create().Disarm();
            edit::ArmClothClick(view, edit::ClothClick::FitOnClick);
        }
        else if (rig && Pressed(Hotkey::PhysicsFit))
            physicsRibbon_.Fit();
        else if (rig && Pressed(Hotkey::PhysicsMirror))
            physicsRibbon_.Mirror();
        else if (cloth && Pressed(Hotkey::PhysicsPinBrush))
            brush(true);
        else if (cloth && Pressed(Hotkey::PhysicsFreeBrush))
            brush(false);
        else if (rig && Pressed(Hotkey::PhysicsConnect))
            physicsRibbon_.Connect();
        else if (rig && Pressed(Hotkey::PhysicsGrow))
            physicsRibbon_.Scale(true);
        else if (rig && Pressed(Hotkey::PhysicsShrink))
            physicsRibbon_.Scale(false);
        else if (rig && Pressed(Hotkey::PhysicsSymmetric))
            view.symmetric = !view.symmetric;
        else if (rig && Pressed(Hotkey::PhysicsAnchor))
            physicsPanel_.AnchorPicked(*session);
        // Ctrl+L locks what is picked, or unlocks it when all of it is (R§8.7).
        else if (rig && Pressed(Hotkey::PhysicsLock)) {
            const wem::Model& model = session->Document().models[session->ModelIndex()];
            const std::vector<u32> records =
                edit::Resolve(model, session->PhysicsPicks(), edit::PhysicsNeed::Records).ids;
            session->Commit(edit::SetLocked(session->Document(), session->ModelIndex(), records,
                                            !edit::AllLocked(model.physics, records)));
        }
        // Enter makes the chosen faces a cloth in Cloth; in Rig it finishes
        // the Create tool's step in hand, else applies the Ragdoll tab (R§8.1).
        else if (cloth && Pressed(Hotkey::Apply) && view.chooseFaces)
            physicsRibbon_.MakeCloth();
        else if (rig && Pressed(Hotkey::Apply) && physicsOverlay_.Create().Pending())
            physicsOverlay_.Create().Finish();
        else if (rig && Pressed(Hotkey::Apply) && physicsPanel_.RagdollShowing())
            physicsPanel_.ApplyRagdoll();
        // Escape puts the tool in hand down first, then the brush, then the
        // picks; in Cloth *By bone*, *Fit on click*, *From bodies* and *Draw*
        // before *Choose faces*.
        else if (cloth && Pressed(Hotkey::Cancel) &&
                 (view.byBone || view.fitOnClick || view.fromBodies || physicsOverlay_.Create().Armed())) {
            view.byBone = view.fitOnClick = view.fromBodies = false;
            physicsOverlay_.Create().Disarm();
        } else if (cloth && Pressed(Hotkey::Cancel) && view.chooseFaces) {
            view.chooseFaces = false;
            physicsOverlay_.Faces().Cancel();
        } else if (rig && Pressed(Hotkey::Cancel) && physicsOverlay_.Create().Armed())
            physicsOverlay_.Create().Disarm();
        else if (rig && Pressed(Hotkey::Cancel) && physicsPanel_.Rig().Lit() == edit::PhysicsTool::Auto)
            physicsPanel_.Rig().LightAuto(false);
        else if (Pressed(Hotkey::Cancel) && view.brush != edit::PhysicsViewOptions::Brush::None)
            view.brush = edit::PhysicsViewOptions::Brush::None;
        else if (Pressed(Hotkey::Cancel) && !session->PhysicsPicks().Empty())
            session->PhysicsPicks().Clear();
        else
            ran = HandlePhysicsSelectKeys(*session, asking);
        if (ran)
            return;
    }
    // The timeline's keys (EDIT_MODE_ANIMATIONS_DESIGN.md §2.4), in Animations
    // only. The transport's defaults are characters, so each works wherever
    // the layout puts it, and the OS repeats a held one.
    if (animations) {
        if (Pressed(Hotkey::SetKey))
            animationTimeline_.SetKey();
        // Where the timeline's button is lit: with nodes selected.
        if (Pressed(Hotkey::CopyKey) && !session->Selection().Empty())
            ctx_.createKeyRequested = true;
        if (Pressed(Hotkey::MulticopyKeys) && !session->Selection().Empty())
            ctx_.multicopyKeysRequested = true;
        if (Pressed(Hotkey::Tween) && !session->Selection().Empty())
            ctx_.tweenRequested = true;
        if (Pressed(Hotkey::MirrorDrag))
            session->Gizmo().mirrorDrag = !session->Gizmo().mirrorDrag;
        if (Pressed(Hotkey::SteppedPreview))
            session->Timeline().stepped = !session->Timeline().stepped;
        if (Pressed(Hotkey::GoToStart))
            animationTimeline_.GoToStart();
        else if (Pressed(Hotkey::GoToEnd))
            animationTimeline_.GoToEnd();
        if (Pressed(Hotkey::PlayPause))
            animationTimeline_.TogglePlay();
        if (Pressed(Hotkey::StepBack, true))
            animationTimeline_.Step(-1);
        if (Pressed(Hotkey::StepForward, true))
            animationTimeline_.Step(1);
        if (Pressed(Hotkey::PreviousKey, true))
            animationTimeline_.SeekAdjacentKey(-1);
        if (Pressed(Hotkey::NextKey, true))
            animationTimeline_.SeekAdjacentKey(1);
    }
    // The Scene Merger's gizmo, its group's framing, and letting the group go.
    if (editing && state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::SceneMerge) {
        WorkshopState& ws = ctx_.app.Edit().Workshop();
        if (Pressed(Hotkey::Move))
            ws.mergeTool = edit::TransformTool::Move;
        else if (Pressed(Hotkey::Rotate))
            ws.mergeTool = edit::TransformTool::Rotate;
        else if (Pressed(Hotkey::Scale))
            ws.mergeTool = edit::TransformTool::Scale;
        else if (Pressed(Hotkey::Frame))
            SceneMergeOverlay::FrameGroup(ctx_.app);
        else if (Pressed(Hotkey::Cancel) && !ws.mergeDragging)
            ws.group.clear();
    }
    // The Portrait Maker's camera, aimed at the subject again.
    if (editing && state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::Portrait &&
        Pressed(Hotkey::Frame))
        PortraitOverlay::FrameSubject(ctx_.app);
    // Soft Body: its region framed, its tools taken up and put down.
    if (editing && state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::SoftBody) {
        WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
        if (Pressed(Hotkey::Frame))
            softOverlay_.FrameRegion();
        else if (Pressed(Hotkey::Cancel))
            softOverlay_.StepBack();
        else if (Pressed(Hotkey::SoftChoose) && soft.body == 0)
            soft.choosing = !soft.choosing;
        else if (Pressed(Hotkey::SoftPaint) && soft.body != 0)
            soft.TogglePaint();
        // Its strip's transport, on the timeline's own keys.
        if (ui::SoftStripUp(ctx_.app)) {
            if (Pressed(Hotkey::GoToStart))
                softStrip_.GoToStart();
            else if (Pressed(Hotkey::GoToEnd))
                softStrip_.GoToEnd();
            if (Pressed(Hotkey::PlayPause))
                softStrip_.TogglePlay();
            if (Pressed(Hotkey::StepBack, true))
                softStrip_.Step(-1);
            if (Pressed(Hotkey::StepForward, true))
                softStrip_.Step(1);
        }
    }
    // The Fracture's targets framed, and its picked pieces let go.
    if (editing && state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::Fracture) {
        if (Pressed(Hotkey::Frame))
            FractureOverlay::FrameTargets(ctx_.app);
        else if (Pressed(Hotkey::Cancel))
            FractureOverlay::StepBack(ctx_.app);
        else if (const bool move = Pressed(Hotkey::Move), turn = Pressed(Hotkey::Rotate);
                 move || turn || Pressed(Hotkey::Scale)) {
            // In Slices, with the start closed, the gizmo is the picked
            // plane's: W moves it, E turns it and R sizes it. Else W shows
            // the start.
            WorkshopState::Fracture& fracture = ctx_.app.Edit().Workshop().fracture;
            if (fracture.settings.method != 0 && !fracture.blastShown)
                fracture.planeTool = move ? 0 : turn ? 1 : 2;
            else if (move)
                fracture.blastShown = true;
        } else if (Pressed(Hotkey::FractureStatic))
            ctx_.app.Edit().SetFracturePicksStatic(true);
        else if (Pressed(Hotkey::FractureDynamic))
            ctx_.app.Edit().SetFracturePicksStatic(false);
        else if (Pressed(Hotkey::FracturePickMeshes))
            ctx_.app.Edit().Workshop().fracture.picking = true;
        else if (Pressed(Hotkey::FracturePickPieces))
            ctx_.app.Edit().Workshop().fracture.picking = false;
        // Simulate's transport, while it is open.
        WorkshopState::Fracture& f = ctx_.app.Edit().Workshop().fracture;
        if (f.simulate && f.draft && f.draft->made.clip < f.draft->document.clips.size()) {
            const f32 end = f.draft->document.clips[f.draft->made.clip].duration;
            const f32 step = f.recording ? f.recording->dt : 1.0f / 60.0f;
            if (Pressed(Hotkey::PlayPause))
                f.playing = !f.playing;
            else if (Pressed(Hotkey::GoToStart))
                f.playhead = 0.0f;
            else if (Pressed(Hotkey::GoToEnd))
                f.playhead = end;
            else if (Pressed(Hotkey::StepBack, true) || Pressed(Hotkey::StepForward, true)) {
                f.playing = false;
                f.playhead = std::clamp(f.playhead + (Pressed(Hotkey::StepBack, true) ? -step : step), 0.0f, end);
            }
        }
    }
    // The same transport keys drive Anim Layers' strip, while it is up.
    if (editing && state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::AnimLayers) {
        if (Pressed(Hotkey::GoToStart))
            layerStrip_.GoToStart();
        else if (Pressed(Hotkey::GoToEnd))
            layerStrip_.GoToEnd();
        if (Pressed(Hotkey::PlayPause))
            layerStrip_.TogglePlay();
        if (Pressed(Hotkey::StepBack, true))
            layerStrip_.Step(-1);
        if (Pressed(Hotkey::StepForward, true))
            layerStrip_.Step(1);
    }
    // The view keys in Nodes and Animations, over the node selection and the
    // view's own hidden set (EDIT_MODE_WHEEL_PLAN.md §7). Freeze gets none: a
    // wheel sector is the thing it is for.
    wem::NodeTree* nodeTree = (nodes || animations) ? session->Nodes() : nullptr;
    if (nodeTree) {
        // Copy and Paste, into this model or another (edit/node_clipboard.h).
        if (nodes && !asking && Pressed(Hotkey::CopyNodes)) {
            ctx_.clipCopyRequested = true;
            return;
        }
        if (nodes && !asking && Pressed(Hotkey::PasteNodes)) {
            ctx_.clipPasteRequested = true;
            return;
        }
        if (Pressed(Hotkey::Hide)) {
            edit::HideSelected(session->View(), session->Selection());
            return;
        }
        if (Pressed(Hotkey::Isolate)) {
            edit::IsolateSelected(*nodeTree, session->View(), session->Selection());
            return;
        }
        if (Pressed(Hotkey::ShowAll)) {
            edit::UnhideAll(session->View());
            return;
        }
        if (Pressed(Hotkey::Frame)) {
            nodeOverlay_.FrameSelection();
            return;
        }
        if (Pressed(Hotkey::SelectList)) {
            if (nodeList_.IsOpen())
                nodeList_.Close();
            else
                nodeList_.Open();
            return;
        }
        // All, None and Invert, the keys every workspace's selection has, over
        // the set the Selection group's glyphs take.
        if (Pressed(Hotkey::SelectAll)) {
            edit::SelectAll(*nodeTree, session->View(), session->Selection());
            return;
        }
        if (Pressed(Hotkey::SelectNone)) {
            edit::SelectNone(session->Selection());
            return;
        }
        if (Pressed(Hotkey::SelectInvert)) {
            edit::SelectInverse(*nodeTree, session->View(), session->Selection());
            return;
        }
        // Occlude, Ghost, X-Ray, round again — in the order of how much rig is
        // on screen, so the key reads as a dial and not a shuffle (§6). Isolate
        // Hold, the other half of this pair, is held and is handled above.
        if (Pressed(Hotkey::CycleDepth)) {
            edit::CycleDepth(session->View());
            return;
        }
    }
    // Pick-walk (§10.1): up the parent, down the first child, left and right the
    // siblings, and Ctrl adds the hop instead of replacing. REPEATING, unlike
    // most keys here — a held arrow runs down a limb, which is what the
    // binding is for, and the alternative is orbiting until the next marker is
    // clear of the mesh.
    //
    // The keys are CLAIMED every frame rather than only when one is pressed:
    // ImGui's keyboard nav reads the arrows with `ImGuiKeyOwner_NoOwner`, and
    // an owner set during a frame is not seen until the next one, so claiming
    // them lazily would let the first press also move the focus rectangle. A
    // popup keeps them — arrows walk a menu, and the menu is what is on top.
    if (nodeTree && !asking) {
        static const ImGuiID kWalkOwner = ImHashStr("##nodePickWalk");
        constexpr std::pair<Hotkey, edit::WalkDirection> kWalks[] = {
            {Hotkey::WalkParent, edit::WalkDirection::Parent},
            {Hotkey::WalkChild, edit::WalkDirection::Child},
            {Hotkey::WalkPrevious, edit::WalkDirection::PreviousSibling},
            {Hotkey::WalkNext, edit::WalkDirection::NextSibling},
        };
        for (const auto& [hotkey, direction] : kWalks)
            hotkeys::ClaimKeys(hotkey, kWalkOwner);
        for (const auto& [hotkey, direction] : kWalks)
            if (Pressed(hotkey, true)) {
                edit::PickWalk(*nodeTree, session->View(), direction, io.KeyCtrl,
                               session->Selection());
                return;
            }
    }
    // The Mesh workspace (EDIT_MODE_MESH_DESIGN.md §2.4,
    // EDIT_MODE_MODELLING_DESIGN.md §5.2): the gizmo, a tool's preview and
    // click modes, the tools' own keys, then the view and the levels.
    const bool meshes = editing && state.workspace == Workspace::Mesh;
    const bool atLevel = meshes && session->Level() != edit::MeshLevel::Mesh;
    // Copy and Paste, into this model or another (edit/node_clipboard.h):
    // meshes at the Mesh level, polygons at the Polygon level.
    if (meshes && !asking && Pressed(Hotkey::CopyMeshes)) {
        ctx_.clipCopyRequested = true;
        return;
    }
    if (meshes && !asking && Pressed(Hotkey::PasteMeshes)) {
        ctx_.clipPasteRequested = true;
        return;
    }
    // Move, Rotate and Scale pick the gizmo, which moves whole meshes at the
    // Mesh level (UX §7.5).
    if (meshes) {
        edit::TransformOptions& gizmo = session->Gizmo();
        if (Pressed(Hotkey::Move)) {
            gizmo.tool = edit::TransformTool::Move;
            return;
        }
        if (Pressed(Hotkey::Rotate)) {
            gizmo.tool = edit::TransformTool::Rotate;
            return;
        }
        if (Pressed(Hotkey::Scale)) {
            gizmo.tool = edit::TransformTool::Scale;
            return;
        }
    }
    // At a level, Apply takes a tool's preview and Cancel ends a click mode or
    // cancels a drag or a preview.
    if (atLevel) {
        if (Pressed(Hotkey::Apply)) {
            // A preview, else an armed tool: Slice's plane, placed by the gizmo.
            if (session->HasLive()) {
                elementOverlay_.ApplyGesture();
                return;
            }
            if (elementOverlay_.ToolArmed()) {
                elementOverlay_.ApplyArmedTool();
                return;
            }
        }
        if (Pressed(Hotkey::Cancel) && elementOverlay_.Escape())
            return;
    }
    // The tools' own keys, at every level including Mesh (To Quads there).
    // After the gizmo and the preview keys above, which are the ones a hand
    // reaches for mid-tool.
    if (meshes && HandleMeshToolKeys(*session))
        return;
    // Apply and Repeat takes a preview and starts the same tool again on its
    // output: 3ds Max's caddy "+" (§5.2).
    if (meshes && session->HasLive() && Pressed(Hotkey::ApplyRepeat)) {
        elementOverlay_.ApplyAndRepeat();
        return;
    }
    if (meshes && !atLevel) {
        // Boolean's Apply and Cancel, as its caddy's (EDIT_MODE_BOOLEAN_DESIGN.md §5.2).
        if (elementOverlay_.BooleanOpen()) {
            if (Pressed(Hotkey::Apply)) {
                elementOverlay_.ApplyBoolean();
                return;
            }
            if (Pressed(Hotkey::Cancel)) {
                elementOverlay_.CancelBoolean();
                return;
            }
        }
        // Cancel puts down a shape being stepped out or cancels a move (UX
        // §7.6), because what is in the hand is what the key is nearest to.
        if (elementOverlay_.Grabbed() && Pressed(Hotkey::Cancel) && elementOverlay_.Escape())
            return;
        // Mirror waits armed up here with its plane, as a plane tool waits at
        // a level: Apply mirrors, Cancel puts it down.
        if (elementOverlay_.ToolArmed() && !session->HasLive()) {
            if (Pressed(Hotkey::Apply)) {
                elementOverlay_.ApplyArmedTool();
                return;
            }
            if (Pressed(Hotkey::Cancel) && elementOverlay_.Escape())
                return;
        }
        // An open lattice's points take All, None and Invert, as its points
        // are what a click picks up here while it is open.
        constexpr std::pair<Hotkey, edit::ElementCommand> kLatticeKeys[] = {
            {Hotkey::SelectAll, edit::ElementCommand::All},
            {Hotkey::SelectNone, edit::ElementCommand::None},
            {Hotkey::SelectInvert, edit::ElementCommand::Invert},
        };
        for (const auto& [hotkey, command] : kLatticeKeys)
            if (Pressed(hotkey) && elementOverlay_.LatticeSelect(command))
                return;
        // The Topology section opens a preview too (§5.5): Apply and Cancel
        // are its buttons there as well.
        if (session->HasLive()) {
            if (Pressed(Hotkey::Apply)) {
                elementOverlay_.ApplyGesture();
                return;
            }
            if (Pressed(Hotkey::Cancel)) {
                elementOverlay_.CancelGesture();
                return;
            }
        }
    }
    // The view keys edit the view's hidden set and the camera, not the model.
    if (meshes) {
        if (Pressed(Hotkey::Hide)) {
            meshOverlay_.HideSelected();
            return;
        }
        if (Pressed(Hotkey::Isolate)) {
            meshOverlay_.IsolateSelected();
            return;
        }
        if (Pressed(Hotkey::ShowAll)) {
            meshOverlay_.ShowAll();
            return;
        }
        if (Pressed(Hotkey::Frame)) {
            // At a level, the selected elements; else, or with none, the meshes
            // (EDIT_MODE_MODELLING_DESIGN.md §5.2).
            if (!elementOverlay_.FrameSelection())
                meshOverlay_.FrameSelection();
            return;
        }
    }
    // At an element level: All, None, Invert, Grow and Shrink, the keys Skin's
    // selection has (EDIT_MODE_MODELLING_DESIGN.md §5.2).
    if (atLevel) {
        constexpr std::pair<Hotkey, edit::ElementCommand> kSelectKeys[] = {
            {Hotkey::SelectAll, edit::ElementCommand::All},       {Hotkey::SelectNone, edit::ElementCommand::None},
            {Hotkey::SelectInvert, edit::ElementCommand::Invert}, {Hotkey::SelectGrow, edit::ElementCommand::Grow},
            {Hotkey::SelectShrink, edit::ElementCommand::Shrink}, {Hotkey::SelectLinked, edit::ElementCommand::Linked},
            {Hotkey::SelectLoop, edit::ElementCommand::Loop},     {Hotkey::SelectRing, edit::ElementCommand::Ring},
        };
        for (const auto& [hotkey, command] : kSelectKeys) {
            if (Pressed(hotkey)) {
                elementOverlay_.Run(command);
                return;
            }
        }
    }
    // At the Mesh level the same three keys take whole meshes.
    if (meshes && !atLevel) {
        if (Pressed(Hotkey::SelectAll)) {
            meshOverlay_.SelectAll();
            return;
        }
        if (Pressed(Hotkey::SelectNone)) {
            meshOverlay_.SelectNone();
            return;
        }
        if (Pressed(Hotkey::SelectInvert)) {
            meshOverlay_.SelectInvert();
            return;
        }
    }
    // The levels (EDIT_MODE_MODELLING_DESIGN.md §4.1): 1-4 are Vertex, Edge,
    // Border and Polygon, 3ds Max's sub-object keys, and the active level's
    // key again, or 5, goes back to Mesh. Skin's are its pick modes; each
    // workspace's tooltips say which.
    // Not while Preview level draws meshes that are not the document's (§8.3).
    if (meshes && !ctx_.app.Edit().LodPreviewing()) {
        constexpr std::pair<Hotkey, edit::MeshLevel> kLevelKeys[] = {
            {Hotkey::Level1, edit::MeshLevel::Vertex},
            {Hotkey::Level2, edit::MeshLevel::Edge},
            {Hotkey::Level3, edit::MeshLevel::Border},
            {Hotkey::Level4, edit::MeshLevel::Polygon},
        };
        for (const auto& [hotkey, level] : kLevelKeys) {
            if (Pressed(hotkey)) {
                session->SetLevel(session->Level() == level ? edit::MeshLevel::Mesh : level);
                return;
            }
        }
        if (Pressed(Hotkey::LevelNone)) {
            session->SetLevel(edit::MeshLevel::Mesh);
            return;
        }
    }
    // The UV workspace's keys (EDIT_MODE_UV_REDESIGN.md §14.7), each named in
    // its button's tooltip: the levels, where the active one's key again, or
    // Level None, is Auto (the Mesh levels' rule), and the Mesh level's key
    // again goes back to the UVs; the two tools; the window's gizmo; then the
    // commands. The path key is the overlay's, held.
    if (editing && state.workspace == Workspace::Uv && uvOverlay_.Active()) {
        edit::UvViewOptions& uvView = session->UvView();
        const auto run = [this](auto command) { uvOverlay_.Run(command); };
        // The projector's own (EDIT_MODE_UV_AUDIT.md §4.1): Enter applies, Esc
        // cancels, and W, E, R pick its gizmo over the 3D view.
        if (uvOverlay_.ProjectorOpen()) {
            if (Pressed(Hotkey::Apply)) {
                uvOverlay_.ApplyProjector();
                return;
            }
            if (Pressed(Hotkey::Cancel)) {
                uvOverlay_.CancelProjector();
                return;
            }
            if (!uvWindow_.Hovered()) {
                static constexpr std::pair<Hotkey, tools::GizmoMode> kModes[] = {
                    {Hotkey::Move, tools::GizmoMode::Move},
                    {Hotkey::Rotate, tools::GizmoMode::Rotate},
                    {Hotkey::Scale, tools::GizmoMode::Scale},
                };
                for (const auto& [hotkey, mode] : kModes)
                    if (Pressed(hotkey)) {
                        uvOverlay_.SetProjectorMode(mode);
                        return;
                    }
            }
        }
        constexpr std::pair<Hotkey, edit::UvLevel> kLevels[] = {
            {Hotkey::Level1, edit::UvLevel::Vertex},
            {Hotkey::Level2, edit::UvLevel::Edge},
            {Hotkey::Level3, edit::UvLevel::Face},
            {Hotkey::Level4, edit::UvLevel::Island},
        };
        for (const auto& [hotkey, level] : kLevels) {
            if (Pressed(hotkey)) {
                const bool again = !uvView.meshLevel && !uvView.autoLevel && uvView.level == level;
                uvView.autoLevel = again;
                if (!again)
                    edit::SetUvLevel(uvOverlay_.Scope(*session), level);
                uvOverlay_.SetMeshLevel(false);
                return;
            }
        }
        if (Pressed(Hotkey::LevelNone)) {
            uvView.autoLevel = true;
            uvOverlay_.SetMeshLevel(false);
            return;
        }
        if (Pressed(Hotkey::LevelMesh)) {
            uvOverlay_.SetMeshLevel(!uvView.meshLevel);
            return;
        }
        if (Pressed(Hotkey::UvSelectTool)) {
            uvView.tool = edit::UvTool::Select;
            if (uvWindow_.Hovered())
                uvWindow_.SetGizmo(UvWindow::Gizmo::None);
            return;
        }
        // `K` again, or Cancel, puts the brush down (a stroke in progress holds
        // the button, which keeps every key here away).
        if (Pressed(Hotkey::UvCutTool) || (uvView.tool == edit::UvTool::CutBrush && Pressed(Hotkey::Cancel))) {
            edit::ToggleCutBrush(uvView);
            return;
        }
        if (uvWindow_.Hovered()) {
            // The strip's handles, which are the Select tool's: one of the
            // three alone, or with its key again all of them on the box.
            static constexpr std::pair<Hotkey, UvWindow::Gizmo> kGizmos[] = {
                {Hotkey::Move, UvWindow::Gizmo::Move},
                {Hotkey::Rotate, UvWindow::Gizmo::Rotate},
                {Hotkey::Scale, UvWindow::Gizmo::Scale},
            };
            for (const auto& [hotkey, gizmo] : kGizmos)
                if (Pressed(hotkey)) {
                    const bool again = uvView.tool == edit::UvTool::Select && uvWindow_.ActiveGizmo() == gizmo;
                    uvView.tool = edit::UvTool::Select;
                    uvWindow_.SetGizmo(again ? UvWindow::Gizmo::All : gizmo);
                }
            if (Pressed(Hotkey::FrameWindow))
                uvWindow_.Frame();
        }
        if (Pressed(Hotkey::UvMarkSeam)) {
            run([](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
            return;
        }
        if (Pressed(Hotkey::UvClearSeam)) {
            run([](const edit::ElementScope& s) { return edit::MarkSelection(s, false); });
            return;
        }
        if (Pressed(Hotkey::UvUnwrap)) {
            uvOverlay_.RunAdjustable(UvOverlay::Adjust::Unwrap);
            return;
        }
        if (Pressed(Hotkey::UvResolve)) {
            uvOverlay_.RunAdjustable(UvOverlay::Adjust::ReSolve);
            return;
        }
        if (Pressed(Hotkey::UvRelax)) {
            const u32 passes = uvView.relaxPasses;
            run([passes](const edit::ElementScope& s) { return edit::RelaxCmd(s, passes); });
            return;
        }
        if (Pressed(Hotkey::UvPin)) {
            run([](const edit::ElementScope& s) { return edit::Pin(s); });
            return;
        }
        if (Pressed(Hotkey::UvPack)) {
            uvOverlay_.RunAdjustable(UvOverlay::Adjust::Pack);
            return;
        }
        if (Pressed(Hotkey::UvStackMirrored)) {
            run([](const edit::ElementScope& s) { return edit::StackMirroredCmd(s); });
            return;
        }
        if (Pressed(Hotkey::UvLock)) {
            run([](const edit::ElementScope& s) { return edit::LockCmd(s); });
            return;
        }
        if (Pressed(Hotkey::UvMarkAround)) {
            run([](const edit::ElementScope& s) { return edit::MarkAroundCmd(s); });
            return;
        }
        if (Pressed(Hotkey::UvStraighten)) {
            run([](const edit::ElementScope& s) { return edit::StraightenCmd(s); });
            return;
        }
        if (Pressed(Hotkey::UvRectangle)) {
            run([](const edit::ElementScope& s) { return edit::RectangleCmd(s); });
            return;
        }
        if (Pressed(Hotkey::UvOrient)) {
            run([](const edit::ElementScope& s) { return edit::OrientCmd(s); });
            return;
        }
        if (Pressed(Hotkey::UvMatchDensity)) {
            const u32 r = uvView.packResolution;
            run([r](const edit::ElementScope& s) { return edit::MatchDensityCmd(s, r); });
            return;
        }
        if (Pressed(Hotkey::UvSetDensity)) {
            // The selection's own density, as the ribbon's button takes it.
            const u32 r = uvView.packResolution;
            uvOverlay_.RunSetDensity(edit::SelectionDensity(uvOverlay_.Scope(*session), r), r);
            return;
        }
        if (Pressed(Hotkey::Frame)) {
            // Over the window, the window's own framing, and the 3D camera
            // stays; else the UV selection, or with none the meshes (S1).
            if (uvWindow_.Hovered())
                uvWindow_.Frame();
            else if (uvView.meshLevel || !uvOverlay_.FrameSelection())
                meshOverlay_.FrameSelection();
            return;
        }
        constexpr std::pair<Hotkey, edit::ElementCommand> kSelect[] = {
            {Hotkey::SelectLinked, edit::ElementCommand::Linked},
            {Hotkey::SelectLoop, edit::ElementCommand::Loop},
            {Hotkey::SelectRing, edit::ElementCommand::Ring},
            {Hotkey::SelectAll, edit::ElementCommand::All},
            {Hotkey::SelectNone, edit::ElementCommand::None},
            {Hotkey::SelectInvert, edit::ElementCommand::Invert},
            {Hotkey::SelectGrow, edit::ElementCommand::Grow},
            {Hotkey::SelectShrink, edit::ElementCommand::Shrink},
        };
        for (const auto& [hotkey, command] : kSelect) {
            if (Pressed(hotkey)) {
                uvOverlay_.Select(command);
                return;
            }
        }
    }
    // The Normals workspace's keys (EDIT_MODE_NORMALS_DESIGN.md §12): the
    // levels and Auto, the three tools, then the verbs, each through the
    // overlay so what it says is the notice.
    if (editing && state.workspace == Workspace::Normals && normalsOverlay_.Active()) {
        constexpr std::pair<Hotkey, edit::MeshLevel> kLevels[] = {
            {Hotkey::Level1, edit::MeshLevel::Vertex},
            {Hotkey::Level2, edit::MeshLevel::Edge},
            // Both the UV hand's key for faces and the Mesh hand's.
            {Hotkey::Level3, edit::MeshLevel::Polygon},
            {Hotkey::Level4, edit::MeshLevel::Polygon},
            {Hotkey::LevelMesh, edit::MeshLevel::Mesh},
        };
        for (const auto& [hotkey, level] : kLevels) {
            if (Pressed(hotkey)) {
                normalsOverlay_.SetLevel(level);
                return;
            }
        }
        if (Pressed(Hotkey::NormalsLevelAuto)) {
            normalsOverlay_.SetAuto();
            return;
        }
        constexpr std::pair<Hotkey, edit::NormalsTool> kTools[] = {
            {Hotkey::NormalsSelectTool, edit::NormalsTool::Select},
            {Hotkey::NormalsAim, edit::NormalsTool::Aim},
            {Hotkey::NormalsRotate, edit::NormalsTool::Rotate},
        };
        for (const auto& [hotkey, tool] : kTools) {
            if (Pressed(hotkey)) {
                normalsOverlay_.SetTool(tool);
                return;
            }
        }
        if (Pressed(Hotkey::Hard)) {
            normalsOverlay_.Hard(true);
            return;
        }
        if (Pressed(Hotkey::Soft)) {
            normalsOverlay_.Hard(false);
            return;
        }
        if (Pressed(Hotkey::NormalsAutoSmooth)) {
            normalsOverlay_.AutoSmooth();
            return;
        }
        if (Pressed(Hotkey::NormalsGroup)) {
            normalsOverlay_.Group();
            return;
        }
        if (Pressed(Hotkey::NormalsFavor)) {
            normalsOverlay_.Favor();
            return;
        }
        if (Pressed(Hotkey::NormalsReset)) {
            normalsOverlay_.Reset();
            return;
        }
        if (Pressed(Hotkey::Flip)) {
            normalsOverlay_.Flip();
            return;
        }
        if (Pressed(Hotkey::Frame)) {
            if (!normalsOverlay_.FrameSelection())
                meshOverlay_.FrameSelection();
            return;
        }
        constexpr std::pair<Hotkey, edit::ElementCommand> kSelect[] = {
            {Hotkey::SelectLinked, edit::ElementCommand::Linked}, {Hotkey::SelectLoop, edit::ElementCommand::Loop},
            {Hotkey::SelectAll, edit::ElementCommand::All},       {Hotkey::SelectNone, edit::ElementCommand::None},
            {Hotkey::SelectInvert, edit::ElementCommand::Invert}, {Hotkey::SelectGrow, edit::ElementCommand::Grow},
            {Hotkey::SelectShrink, edit::ElementCommand::Shrink},
        };
        for (const auto& [hotkey, command] : kSelect) {
            if (Pressed(hotkey)) {
                normalsOverlay_.Select(command);
                return;
            }
        }
    }
    // The Skin workspace's share of the same keys, over its own selection
    // and the same hidden set (EDIT_MODE_SKIN_DESIGN.md §2.4), plus the
    // eyedropper, the brush and the tools.
    const bool skinning = editing && state.workspace == Workspace::Skin;
    if (skinning) {
        edit::SkinToolState& tools = session->SkinTools();
        edit::BrushState& brush = tools.brush;
        // Drag the brush's radius or strength, Blender's radial control (UX §10).
        if (!skinOverlay_.RadialActive()) {
            if (Pressed(Hotkey::SkinStrength)) {
                skinOverlay_.BeginRadial(/*strength=*/true);
                return;
            }
            if (Pressed(Hotkey::SkinRadius)) {
                skinOverlay_.BeginRadial(/*strength=*/false);
                return;
            }
        }
        // The brush's radius by 15 % and strength by 0.05 (§2.4), in the
        // panel's own ranges.
        if (Pressed(Hotkey::SkinRadiusDown, true)) {
            brush.radiusPixels = std::clamp(brush.radiusPixels / 1.15f, 2.0f, 400.0f);
            return;
        }
        if (Pressed(Hotkey::SkinRadiusUp, true)) {
            brush.radiusPixels = std::clamp(brush.radiusPixels * 1.15f, 2.0f, 400.0f);
            return;
        }
        if (Pressed(Hotkey::SkinStrengthDown, true)) {
            brush.strength = std::clamp(brush.strength - 0.05f, 0.0f, 1.0f);
            return;
        }
        if (Pressed(Hotkey::SkinStrengthUp, true)) {
            brush.strength = std::clamp(brush.strength + 0.05f, 0.0f, 1.0f);
            return;
        }
        if (Pressed(Hotkey::Hide)) {
            skinOverlay_.HideSelected();
            return;
        }
        if (Pressed(Hotkey::Isolate)) {
            skinOverlay_.IsolateSelected();
            return;
        }
        if (Pressed(Hotkey::ShowAll)) {
            skinOverlay_.ShowAll();
            return;
        }
    }
    // The walk keys move the primary bone through the Bones — up the parent,
    // down the first child, across the siblings — so a chain is worked joint
    // by joint with two keys a joint (EDIT_MODE_SKIN_UX_DESIGN.md §6.2).
    // Claimed every frame, as Nodes' pick-walk claims them, so ImGui's
    // navigation does not move first; a popup keeps them. Ctrl adds nothing
    // here, so it walks nothing either.
    if (skinning && !asking) {
        static const ImGuiID kBoneWalkOwner = ImHashStr("##skinBoneWalk");
        constexpr std::pair<Hotkey, edit::BoneStep> kSteps[] = {
            {Hotkey::WalkParent, edit::BoneStep::Parent},
            {Hotkey::WalkChild, edit::BoneStep::Child},
            {Hotkey::WalkPrevious, edit::BoneStep::Previous},
            {Hotkey::WalkNext, edit::BoneStep::Next},
        };
        for (const auto& [hotkey, step] : kSteps)
            hotkeys::ClaimKeys(hotkey, kBoneWalkOwner);
        for (const auto& [hotkey, step] : kSteps) {
            if (!io.KeyCtrl && Pressed(hotkey, true)) {
                const wem::NodeTree& tree = session->Document().models[session->ModelIndex()].nodes;
                session->SetPrimaryBone(edit::WalkBone(tree, session->PrimaryBone(), step));
                return;
            }
        }
        // Back to the bone before this one — the joint painter's key.
        if (Pressed(Hotkey::SkinPreviousBone)) {
            if (!session->RecentBones().empty())
                session->SetPrimaryBone(session->RecentBones().front());
            return;
        }
    }
    if (skinning) {
        // Cancel drops whatever is in flight: here, the click New Part is
        // waiting for (§2.4, §9.2).
        if (skinOverlay_.NewPartArmed() && Pressed(Hotkey::Cancel)) {
            skinOverlay_.CancelNewPart();
            return;
        }
        if (Pressed(Hotkey::Frame)) {
            skinOverlay_.FrameSelection();
            return;
        }
        if (Pressed(Hotkey::SkinEyedropper)) {
            skinOverlay_.Eyedropper();
            return;
        }
        // The tools (§2.4): select, brush, envelopes, pose.
        edit::SkinToolState& tools = session->SkinTools();
        constexpr std::pair<Hotkey, edit::SkinTool> kTools[] = {
            {Hotkey::SkinSelectTool, edit::SkinTool::Select},
            {Hotkey::SkinPaintTool, edit::SkinTool::Paint},
            {Hotkey::SkinEnvelopesTool, edit::SkinTool::Envelopes},
            {Hotkey::SkinPoseTool, edit::SkinTool::Pose},
        };
        for (const auto& [hotkey, tool] : kTools) {
            if (Pressed(hotkey)) {
                // Pose's key is Test Pose's: in with it, and pressed again, out.
                if (tool == edit::SkinTool::Pose && tools.tool == tool)
                    skinOverlay_.SetTestPose(false);
                else
                    tools.tool = tool;
                return;
            }
        }
        // What a click picks, 3ds Max's sub-object keys (UX §5.3).
        constexpr Hotkey kPickKeys[4] = {Hotkey::Level1, Hotkey::Level2, Hotkey::Level3, Hotkey::Level4};
        for (u8 mode = 0; mode < 4; ++mode) {
            if (Pressed(kPickKeys[mode])) {
                session->SkinView().mode = mode;
                return;
            }
        }
        // Apply takes the envelope preview (§8.2), where Cancel drops it --
        // and only with no widget holding the key (C26).
        if (tools.tool == edit::SkinTool::Envelopes && skinOverlay_.EnvelopePreviewing() &&
            !ImGui::IsAnyItemActive() && !io.WantCaptureMouse && Pressed(Hotkey::Apply)) {
            skinOverlay_.ApplyEnvelopeWeights();
            return;
        }
        // Move and Rotate are the Pose gizmo's, as in Nodes, and only while it
        // is up: everywhere else in this workspace they are free (§2.4).
        if (tools.tool == edit::SkinTool::Pose) {
            if (Pressed(Hotkey::Move)) {
                tools.move = true;
                return;
            }
            if (Pressed(Hotkey::Rotate)) {
                tools.move = false;
                return;
            }
        }
        // All, None, Invert: 3ds Max's keys (UX §5.3); Grow and Shrink, one
        // ring of the welded adjacency each (§3.3); and the primary point's
        // weights copied, then pasted onto the selection (§7.4).
        const std::pair<Hotkey, void (SkinOverlay::*)()> kSelect[] = {
            {Hotkey::SelectAll, &SkinOverlay::SelectAll},       {Hotkey::SelectNone, &SkinOverlay::SelectNone},
            {Hotkey::SelectInvert, &SkinOverlay::SelectInvert}, {Hotkey::SelectGrow, &SkinOverlay::Grow},
            {Hotkey::SelectShrink, &SkinOverlay::Shrink},       {Hotkey::SkinCopy, &SkinOverlay::CopyWeights},
            {Hotkey::SkinPaste, &SkinOverlay::PasteWeights},   {Hotkey::SkinSoften, &SkinOverlay::SoftenJoint},
            {Hotkey::SkinMirror, &SkinOverlay::MirrorWeights}, {Hotkey::SkinSelectMirror, &SkinOverlay::SelectMirror},
        };
        for (const auto& [hotkey, run] : kSelect) {
            if (Pressed(hotkey)) {
                (skinOverlay_.*run)();
                return;
            }
        }
        // The weight commands with the ribbon's values: Smooth's half pass,
        // Prune's 0.01.
        struct WeightKey {
            Hotkey hotkey;
            edit::SkinOp op;
            f32 value;
        };
        constexpr WeightKey kWeights[] = {
            {Hotkey::SkinRigid, edit::SkinOp::Rigid, 0.0f},
            {Hotkey::SkinSmooth, edit::SkinOp::Smooth, 0.5f},
            {Hotkey::SkinNormalize, edit::SkinOp::Normalize, 0.0f},
            {Hotkey::SkinPrune, edit::SkinOp::Prune, 0.01f},
        };
        for (const WeightKey& k : kWeights) {
            if (Pressed(k.hotkey)) {
                edit::SkinOpRequest request;
                request.op = k.op;
                request.bone = session->PrimaryBone();
                request.value = k.value;
                request.width = wem::skinning::kToolInfluenceLimit;
                skinOverlay_.RunCommand(request);
                return;
            }
        }
    }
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

namespace {

/// The viewport bar's plate a shot's name ends in, or none.
ViewportMenu::Plate ShotPlate(std::string_view panel) {
    const auto ends = [&](std::string_view suffix) {
        return panel.size() > suffix.size() && panel.substr(panel.size() - suffix.size()) == suffix;
    };
    if (ends("-view"))
        return ViewportMenu::Plate::View;
    if (ends("-shading"))
        return ViewportMenu::Plate::Shading;
    if (ends("-show"))
        return ViewportMenu::Plate::Show;
    return ViewportMenu::Plate::None;
}

/// -shape-<kind>[-shell] (EDIT_MODE_SC2_EFFECTS_PLAN.md X2's shots): @p node
/// drawn as that shape, its shell on, @p k record units to a step of its size,
/// whatever the file holds.
void ShotShape(edit::EditSession& session, u32 node, std::string_view rest, f32 k) {
    auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&session.Nodes()->nodes[node].payload);
    if (!par)
        return;
    static constexpr std::pair<std::string_view, wem::Sc2EmitterShape> kShapes[] = {
        {"point", wem::Sc2EmitterShape::Point},       {"plane", wem::Sc2EmitterShape::Plane},
        {"sphere", wem::Sc2EmitterShape::Sphere},     {"box", wem::Sc2EmitterShape::Box},
        {"cylinder", wem::Sc2EmitterShape::Cylinder}, {"disc", wem::Sc2EmitterShape::Disc},
        {"spline", wem::Sc2EmitterShape::Spline}};
    for (const auto& [name, shape] : kShapes)
        if (rest.rfind(name, 0) == 0)
            par->emitterShape = shape;
    par->shapeOuter.initValue = Vector3f{1.2f, 0.8f, 0.6f} * k;
    par->shapeInner.initValue = par->shapeOuter.initValue * 0.5f;
    par->outerRadius.initValue = 0.6f * k;
    par->innerRadius.initValue = 0.3f * k;
    if (par->emitterShape == wem::Sc2EmitterShape::Spline) {
        par->splinePoints.clear();
        edit::AddSplineSegment(*par);
        edit::AddSplineSegment(*par);
        for (wem::Sc2Property<Vector3f>& point : par->splinePoints)
            point.initValue = (point.initValue - Vector3f{1.5f, 0.0f, 0.0f}) * (0.6f * k);
        par->splinePoints[1].initValue.z += 0.4f * k;
        par->splinePoints[2].initValue.z += 0.4f * k;
        par->splinePoints[6].initValue.y += 0.4f * k;
        par->outerRadius.initValue = 0.12f * k;
        par->innerRadius.initValue = 0.06f * k;
        par->lowerBound.initValue = 0.1f;
        par->upperBound.initValue = 0.9f;
    }
    if (rest.find("-shell") != std::string_view::npos)
        par->flags |= edit::kSc2ShapeCutout;
    else
        par->flags &= ~edit::kSc2ShapeCutout;
    session.MarkWritten();
}

/// X4's shots (EDIT_MODE_SC2_EFFECTS_PLAN.md X4): @p node set up so the tool
/// has what it draws. -direction-<rule> launches by that rule from a shape that
/// shows it; -flight-band draws every range, drag included; -kill, -noise and
/// -bounce give Field its sphere, its tube and a fall to the grid. @p reach is
/// the system's in the record's units.
void ShotFlight(edit::EditSession& session, u32 node, std::string_view panel, f32 reach) {
    auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&session.Nodes()->nodes[node].payload);
    if (!par)
        return;
    using V = wem::Sc2VelocityType;
    static constexpr std::pair<std::string_view, V> kRules[] = {
        {"-direction-cone", V::Cone},     {"-direction-flat", V::Cone},       {"-direction-radial", V::Radial},
        {"-direction-axis", V::Axis},     {"-direction-random", V::Random},   {"-direction-normal", V::MeshNormal}};
    for (const auto& [name, rule] : kRules)
        if (panel.find(name) != std::string_view::npos) {
            par->velocityType = rule;
            // Born across a shape, so where each is born shows in its launch.
            if (rule == V::Radial || rule == V::Random)
                ShotShape(session, node, "sphere", std::max(reach / 4.5f, 0.2f));
            if (rule == V::Axis)
                ShotShape(session, node, "box", std::max(reach / 4.5f, 0.2f));
            if (name == "-direction-flat") {
                par->rotationFlags |= edit::kSc2FlattenXY;
                par->initialPitch.initValue = 35.0f;
                par->initialVertical.initValue = 0.5f;
                par->initialHorizontal.initValue = 0.6f;
            }
        }
    const f32 life = std::max(par->lifetime.initValue, 0.1f);
    const f32 longest = (par->additionalFlags & edit::kSc2LifespanRandomize)
                            ? std::max(life, par->lifetimeRandom.initValue)
                            : life;
    if (panel.find("-flight-band") != std::string_view::npos) {
        par->additionalFlags |= edit::kSc2SpeedRandomize | edit::kSc2LifespanRandomize | edit::kSc2MassRandomize;
        par->initialSpeedRandom.initValue = par->initialSpeed.initValue * 1.5f;
        par->lifetimeRandom.initValue = life * 1.5f;
        par->massRandom = par->mass * 2.0f;
        // A drag whose bar stands inside the view: x = v·m ÷ drag at 0.7 of the life's reach.
        if (par->drag <= 0.0f)
            par->drag = par->mass / (0.7f * life);
    }
    if (panel.find("-kill") != std::string_view::npos) {
        // A box past the sphere's reach, so its corners show red.
        ShotShape(session, node, "box", std::max(reach / 2.5f, 0.2f));
        par->killRadius = (0.25f * reach) * (0.25f * reach);
    }
    if (panel.find("-noise") != std::string_view::npos && par->noiseAmplitude <= 0.0f) {
        par->noiseAmplitude = 0.08f * reach;
        par->noiseFrequency = 4.0f;
        par->noiseCoherence = 1.0f;
        par->noiseEdge = 0.3f;
    }
    // -look-<type> (X5): Look on the system drawn as that instance type.
    if (const usize at = panel.find("-look-"); at != std::string_view::npos) {
        static constexpr std::pair<std::string_view, wem::Sc2ParticleInstance> kTypes[] = {
            {"billboard", wem::Sc2ParticleInstance::Billboard},
            {"tail", wem::Sc2ParticleInstance::Tail},
            {"travel", wem::Sc2ParticleInstance::FaceTravelDir},
            {"world", wem::Sc2ParticleInstance::FaceWorldDir},
            {"axis", wem::Sc2ParticleInstance::SingleAxis},
            {"terraindir", wem::Sc2ParticleInstance::TerrainDirOriented},
            {"terrain", wem::Sc2ParticleInstance::TerrainOriented},
            {"emitter", wem::Sc2ParticleInstance::EmitterOriented},
            {"physics", wem::Sc2ParticleInstance::PhysicsOriented},
            {"pinned", wem::Sc2ParticleInstance::Pinned},
            {"trail", wem::Sc2ParticleInstance::Trail}};
        const std::string_view type = panel.substr(at + 6);
        for (const auto& [name, kind] : kTypes)
            if (type.rfind(name, 0) == 0) {
                par->instanceType = kind;
                break;
            }
        // Sizes and turns that read at each moment, and a facing to point.
        par->sizeAnimation.initValue = Vector3f{0.08f, 0.16f, 0.05f} * reach;
        par->rotationAnimation.initValue = {0.0f, 0.6f, 1.2f};
        par->instanceAngle = {0.3f, -0.4f, 0.85f};
        par->tailLength = 1.5f;
        par->instanceDistance = 0.5f;
        par->flags &= ~edit::kSc2ModelParticles;
    }
    if (panel.find("-bounce") != std::string_view::npos) {
        // A throw at 45° that lands mid-life: gravity pulls toward −Z when negative.
        par->velocityType = wem::Sc2VelocityType::Cone;
        par->initialYaw.initValue = 0.0f;
        par->initialPitch.initValue = 45.0f;
        par->initialSpeed.initValue = 1.5f * reach / longest;
        par->gravity = -4.0f * reach / (longest * longest);
        par->flags |= edit::kSc2CollideTerrain;
        par->bounce = 0.6f;
        par->friction = 0.8f;
        par->collisionDieBounce = 0;
    }
    session.MarkWritten();
}

} // namespace

bool ViewerUI::OpenPanelForShot(std::string_view panel) {
    // Whatever the user arranged, a shot is of the default layout.
    ui::UseDefaultLayoutForShot();
    elementOverlay_.CountOnTheFrameForShot();
    struct MenuShot {
        std::string_view name;
        const char* key;
    };
    constexpr MenuShot kMenus[] = {{"menu-tools", "menu.tools"},
                                   {"menu-preferences", "menu.preferences"},
                                   {"menu-language", "menu.language"},
                                   {"menu-help", "menu.help"}};
    struct SettingsShot {
        std::string_view name;
        ProductId game;
        bool io;
    };
    constexpr SettingsShot kSettings[] = {
        {"settings-wc3", ProductId::Wc3, false}, {"settings-wc3-io", ProductId::Wc3, true},
        {"settings-sc2", ProductId::Sc2, false}, {"settings-sc2-io", ProductId::Sc2, true},
        {"settings-wow", ProductId::Wow, false}, {"settings-wow-io", ProductId::Wow, true},
        {"settings-d3", ProductId::D3, false},   {"settings-d3-io", ProductId::D3, true},
    };

    ViewerApp& app = ctx_.app;
    // The Storage Explorer where the settings left it, over whatever is open.
    if (panel == "storage-explorer") {
        app.Explorer().SetOpen(true);
        return true;
    }
    // The Effects workspace (EDIT_MODE_EFFECTS_PLAN.md P1 step 19): on the
    // effect WDX_EFFECT_NAME names, else the first; -empty wants a model with none.
    if (panel.rfind("edit-effects", 0) == 0) {
        if (!app.Edit().Enter())
            return false;
        app.Edit().SetWorkspace(Workspace::Effects);
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        const std::vector<u32> effects =
            edit::EffectNodes(session->Document(), session->ModelIndex(), session->DrawnProfile());
        if (panel == "edit-effects-empty")
            return effects.empty();
        if (effects.empty())
            return false;
        // StarCraft II's (EDIT_MODE_SC2_EFFECTS_PLAN.md §1.1 item 18): the name
        // picks the kind -- -ribbon- a trail, -spline- a spline ribbon, -field- a
        // force field, -copy- a PARC, else a particle system -- and the tool,
        // from one table.
        if (panel.rfind("edit-effects-sc2", 0) == 0) {
            // A trailing @rollout opens that rollout of the form alone.
            if (const usize at = panel.find('@'); at != std::string_view::npos) {
                nodeInspector_.OpenRolloutForShot(std::string(panel.substr(at + 1)));
                panel = panel.substr(0, at);
            }
            const wem::NodeTree& tree = session->Document().models[session->ModelIndex()].nodes;
            const bool spline =
                panel.find("-spline") != std::string::npos && panel.find("-shape-spline") == std::string::npos;
            const bool trail = !spline && panel.find("-ribbon") != std::string::npos;
            const bool field = panel.find("-field") != std::string::npos;
            const bool copy = panel.find("-copy") != std::string::npos;
            // A ribbon that shows what the shot is of (X8b, X8c): a yaw or
            // pitch wave, noise, a wave under four segments a cycle.
            const auto shows = [&](const wem::Sc2RibbonEmitterPayload& r) {
                const bool lengthEnded = r.cullMethod == wem::Sc2RibbonCull::Length;
                const f32 p = lengthEnded ? r.maxLength.initValue : r.lifetime.initValue;
                const auto coarse = [&](const wem::Sc2Variation& w) {
                    const f32 period = edit::Sc2WavePeriod(w.type, w.frequency.initValue);
                    return edit::Sc2WavePeriodic(w.type) && period > 0.0f && p > 0.0f && r.divisions / p * period < 4.0f;
                };
                if (panel.find("-ribbon-waves") != std::string_view::npos)
                    return r.yaw.type != wem::Sc2WaveCurve::None || r.pitch.type != wem::Sc2WaveCurve::None;
                if (panel.find("-spline-cones") != std::string_view::npos) {
                    const wem::Sc2RibbonSplinePoint& sp = r.splinePoints.front();
                    return r.yaw.type != wem::Sc2WaveCurve::None || r.pitch.type != wem::Sc2WaveCurve::None ||
                           sp.yawVariation.type != wem::Sc2WaveCurve::None ||
                           sp.pitchVariation.type != wem::Sc2WaveCurve::None;
                }
                if (panel.find("-ribbon-noise") != std::string_view::npos ||
                    panel.find("-spline-noise") != std::string_view::npos)
                    return r.noiseAmplitude > 0.0f;
                if (panel.find("-ribbon-coarse") != std::string_view::npos)
                    return coarse(r.yaw) || coarse(r.pitch);
                return true;
            };
            // A -shape- shot draws the radius that plays: one no track holds.
            const auto radiusKeyed = [&](u32 n) {
                return panel.find("-shape-") != std::string_view::npos &&
                       edit::PropertyKeyed(session->Document(), session->ModelIndex(), n,
                                           static_cast<u32>(wem::Sc2ParticleProperty::OuterRadius));
            };
            const auto flipbookShows = [&](const wem::Sc2ParticleEmitterPayload& p) {
                const edit::Sc2FlipbookStatus status =
                    edit::Sc2FlipbookOf(session->Document(), session->ModelIndex(), session->Profile(), p);
                return panel.find("-flipbook-unmapped") != std::string_view::npos
                           ? status.grid && !status.mapped && status.layer >= 0
                           : status.Plays();
            };
            u32 pick = wem::kInvalidNode;
            for (const u32 n : effects) {
                const wem::Node& node = tree.nodes[n];
                const auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&node.payload);
                const auto* particle = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload);
                const bool fits = trail    ? ribbon && ribbon->splinePoints.empty() && shows(*ribbon)
                                  : spline ? ribbon && !ribbon->splinePoints.empty() && shows(*ribbon)
                                  : field  ? node.kind == wem::NodeKind::ForceField
                                           : particle && particle->isCopy() == copy && !radiusKeyed(n) &&
                                                 ((panel.find("-mesh") == std::string_view::npos &&
                                                   panel.find("-direction-normal") == std::string_view::npos) ||
                                                  particle->emitterShape == wem::Sc2EmitterShape::Mesh) &&
                                                 // X4's: one that launches, a noisy one, one that
                                                 // hits the ground.
                                                 ((panel.find("-direction-") == std::string_view::npos &&
                                                   panel.find("-flight-band") == std::string_view::npos &&
                                                   panel.find("-kill") == std::string_view::npos &&
                                                   panel.find("-look-") == std::string_view::npos) ||
                                                  particle->initialSpeed.initValue != 0.0f) &&
                                                 // X5's: a system that draws models.
                                                 (panel.find("-models") == std::string_view::npos ||
                                                  !particle->models.empty()) &&
                                                 (panel.find("-noise") == std::string_view::npos ||
                                                  particle->noiseAmplitude > 0.0f) &&
                                                 (panel.find("-bounce") == std::string_view::npos ||
                                                  (particle->flags & edit::kSc2CollideTerrain) != 0) &&
                                                 // X6's: a flipbook that plays, or a grid the
                                                 // material leaves unmapped.
                                                 (panel.find("-flipbook") == std::string_view::npos ||
                                                  flipbookShows(*particle)) &&
                                                 // X7's: a system with a family.
                                                 ((panel.find("-family") == std::string_view::npos &&
                                                   panel.find("-lens-children") == std::string_view::npos &&
                                                   panel.find("-lens-collisions") == std::string_view::npos) ||
                                                  particle->collisionSpawn < tree.size() ||
                                                  particle->trailLink < tree.size()) &&
                                                 // X9's: a system that takes a field's channel.
                                                 ((panel.find("-world") == std::string_view::npos &&
                                                   panel.find("-pushed-by") == std::string_view::npos &&
                                                   panel.find("-lens-forces") == std::string_view::npos) ||
                                                  (particle->localForces | particle->worldForces) != 0);
                if (fits && pick == wem::kInvalidNode)
                    pick = n;
            }
            if (const char* name = std::getenv("WDX_EFFECT_NAME"))
                for (const u32 n : effects)
                    if (tree.nodes[n].name == name)
                        pick = n;
            if (pick == wem::kInvalidNode)
                return false;
            session->Selection().Set(pick);
            // -shape-<kind>[-shell] (X2): the system drawn as that shape.
            if (const usize at = panel.find("-shape-"); at != std::string_view::npos && !trail && !spline && !field)
                ShotShape(*session, pick, panel.substr(at + 7),
                          std::max(edit::EffectReach(session->Nodes()->nodes[pick]) / 4.5f, 0.2f));
            // X4's: Direction's rules, Flight's band, Field's three.
            if (!trail && !spline && !field)
                ShotFlight(*session, pick, panel, edit::EffectReach(session->Nodes()->nodes[pick]));
            // -mesh-density, -mesh-pick, -mesh-paint (X3): the sources' view, and
            // Paint with a patch of black painted round the first source corner.
            if (panel.find("-mesh") != std::string_view::npos) {
                edit::EffectViewOptions& view = session->EffectView();
                view.meshView = panel.find("-mesh-density") != std::string_view::npos ? 1 : 0;
                view.meshPick = panel.find("-mesh-pick") != std::string_view::npos;
                view.meshPaint = panel.find("-mesh-paint") != std::string_view::npos;
                const auto& par = std::get<wem::Sc2ParticleEmitterPayload>(session->Nodes()->nodes[pick].payload);
                const wem::Model& model = session->Document().models[session->ModelIndex()];
                const std::vector<edit::SourceFace> faces = edit::SourceFaces(model, par.shapeSections);
                if (view.meshPaint && !faces.empty()) {
                    const wem::Mesh& mesh = model.meshes[faces.front().mesh];
                    const std::span<const Vector3f> rest =
                        mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
                    const Vector3f centre = rest[faces.front().vertex[0]];
                    f32 size = 0.0f;
                    for (const edit::SourceFace& f : faces)
                        if (f.mesh == faces.front().mesh)
                            size = std::max(size, (rest[f.vertex[0]] - centre).length());
                    edit::WeightStroke stroke(*session, pick);
                    std::vector<u32> vertices;
                    std::vector<f32> strength;
                    for (u32 v = 0; v < rest.size(); ++v)
                        if (const f32 d = (rest[v] - centre).length(); d < 0.4f * size) {
                            vertices.push_back(v);
                            strength.push_back(1.0f - d / (0.4f * size));
                        }
                    stroke.Dab(faces.front().mesh, vertices, strength, edit::WeightPaint::Set, 0.0f);
                    stroke.Commit();
                }
            }
            struct ShotTool {
                const char* suffix;
                u32 tool;
            };
            static constexpr ShotTool kTools[] = {
                {"-shape", 0}, {"-spread", 1}, {"-flight", 2}, {"-aim", 3}, {"-ribbon-span", 0}, {"-spline-ribbon", 0},
                // A trail's (X8), after the particle's Flight they end like.
                {"-ribbon-forecast", 0}, {"-ribbon-flight", 1}, {"-ribbon-look", 4},
                // X8b's: Waves and Field; the findings show in every tool.
                {"-ribbon-waves", 2}, {"-ribbon-noise", 5}, {"-ribbon-coarse", 0}, {"-ribbon-edge-on", 0},
                {"-ribbon-sweep", 0}, {"-ribbon-flight-lines", 1},
                // X8c's: a spline's Waves, Look and Field.
                {"-spline-cones", 2}, {"-spline-look", 4}, {"-spline-noise", 5},
                // X4's: a system's Direction, Flight and Field.
                {"-direction-cone", 1}, {"-direction-flat", 1}, {"-direction-radial", 1}, {"-direction-axis", 1},
                {"-direction-random", 1}, {"-direction-normal", 1}, {"-flight-band", 2}, {"-kill", 5},
                {"-noise", 5}, {"-bounce", 5}, {"-models", 4},
            };
            session->EffectView().tool = 0;
            for (const ShotTool& t : kTools)
                if (panel.size() >= std::strlen(t.suffix) &&
                    panel.compare(panel.size() - std::strlen(t.suffix), std::string::npos, t.suffix) == 0)
                    session->EffectView().tool = t.tool;
            // X5's -look-<type>: Look.
            if (panel.find("-look-") != std::string_view::npos)
                session->EffectView().tool = 4;
            // X9's -world: the stage's wind and blast on; -pushed-by: the
            // form's Forcefield rollout, which lists what pushes the system.
            if (panel.find("-world") != std::string_view::npos) {
                session->EffectView().wind = true;
                session->EffectView().blast = true;
            }
            if (panel.find("-pushed-by") != std::string_view::npos)
                nodeInspector_.OpenRolloutForShot("forcefield");
            // X6's -life, -flipbook[-unmapped]: the panel at that pane.
            if (panel.find("-flipbook") != std::string_view::npos)
                effectPanel_.ScrollToSc2PaneForShot(1);
            else if (panel.size() >= 5 && panel.compare(panel.size() - 5, 5, "-life") == 0)
                effectPanel_.ScrollToSc2PaneForShot(2);
            // -lens-*: that lens on, with what reads beside it.
            struct ShotLens {
                const char* name;
                u32 lenses;
            };
            static constexpr ShotLens kLenses[] = {
                {"-lens-paths", edit::kLensPaths},
                {"-lens-age", edit::kLensAge},
                {"-lens-quads", edit::kLensQuads | edit::kLensBounds},
                {"-lens-cells", edit::kLensCells | edit::kLensAge},
                {"-lens-edges", edit::kLensEdges | edit::kLensAge},
                // X7's, a StarCraft II system's.
                {"-lens-births", edit::kLensBirths},
                {"-lens-velocity", edit::kLensVelocity},
                {"-lens-collisions", edit::kLensCollisions},
                {"-lens-draw-order", edit::kLensDrawOrder | edit::kLensQuads},
                {"-lens-children", edit::kLensChildren},
                {"-lens-forces", edit::kLensForces},
            };
            for (const ShotLens& lens : kLenses)
                if (panel.find(lens.name) != std::string_view::npos) {
                    session->EffectView().lenses = lens.lenses;
                    // Particles to read, whatever the clip does at the second shot.
                    session->EffectView().emit = edit::EffectEmit::Always;
                }
            // A trail to read, whatever its Active does at the shot's moment.
            if (trail)
                session->EffectView().emit = edit::EffectEmit::Always;
            session->EffectView().sweep = panel.find("-ribbon-sweep") != std::string_view::npos;
            session->EffectView().flightLines = panel.find("-ribbon-flight-lines") != std::string_view::npos;
            if (const ViewportMenu::Plate plate = ShotPlate(panel); plate != ViewportMenu::Plate::None)
                viewportMenu_.HoldOpenForShot(plate);
            return true;
        }
        u32 pick = effects.front();
        // -ribbon-*, -lens-edges: the model's first ribbon; -corn: its first
        // PopcornFX effect; -prem*: its first PREM.
        const bool corn = panel == "edit-effects-corn";
        const bool prem = panel.rfind("edit-effects-prem", 0) == 0;
        if (panel.find("ribbon") != std::string::npos || panel == "edit-effects-lens-edges" || corn || prem)
            for (auto it = effects.rbegin(); it != effects.rend(); ++it)
                if (session->Document().models[session->ModelIndex()].nodes.nodes[*it].kind ==
                    (corn   ? wem::NodeKind::Wc3CornEmitter
                     : prem ? wem::NodeKind::Wc3ParticleEmitter1
                            : wem::NodeKind::Wc3RibbonEmitter))
                    pick = *it;
        if (corn)
            session->EffectView().lenses = edit::kLensPoints | edit::kLensBounds;
        if (const char* name = std::getenv("WDX_EFFECT_NAME"))
            for (const u32 n : effects)
                if (session->Document().models[session->ModelIndex()].nodes.nodes[n].name == name)
                    pick = n;
        session->Selection().Set(pick);
        // -area, -spread, -flight: that tool up (§5.3); a ribbon's -length;
        // -prem is a PREM's Spread, -prem-flight its Flight; -aim, Aim.
        if (panel == "edit-effects-spread" || panel == "edit-effects-ribbon-length" || panel == "edit-effects-prem")
            session->EffectView().tool = 1;
        else if (panel == "edit-effects-flight" || panel == "edit-effects-keyed" ||
                 panel == "edit-effects-ribbon-fall" || panel == "edit-effects-prem-flight")
            session->EffectView().tool = 2;
        else if (panel == "edit-effects-aim")
            session->EffectView().tool = 3;
        else
            session->EffectView().tool = 0;
        // -siblings, -all: Show ▾ (§3.6).
        if (panel == "edit-effects-siblings")
            session->EffectView().show = edit::EffectShow::Siblings;
        else if (panel == "edit-effects-all")
            session->EffectView().show = edit::EffectShow::All;
        // -ribbon-orbit, -ribbon-hand: that motion (§3.4).
        if (panel == "edit-effects-ribbon-orbit") {
            session->EffectView().motion = edit::EffectMotion::Orbit;
            session->EffectView().motionSet = true;
        } else if (panel == "edit-effects-ribbon-hand") {
            session->EffectView().motion = edit::EffectMotion::Hand;
            session->EffectView().motionSet = true;
        }
        if (panel == "edit-effects-numbers")
            effectPanel_.ScrollToNumbersForShot();
        if (const ViewportMenu::Plate plate = ShotPlate(panel); plate != ViewportMenu::Plate::None)
            viewportMenu_.HoldOpenForShot(plate);
        if (panel == "edit-effects-lens-paths")
            session->EffectView().lenses = edit::kLensPaths | edit::kLensAge;
        else if (panel == "edit-effects-lens-quads")
            session->EffectView().lenses = edit::kLensQuads | edit::kLensCells | edit::kLensBounds;
        else if (panel == "edit-effects-lens-edges")
            session->EffectView().lenses = edit::kLensEdges | edit::kLensAge | edit::kLensRoute;
        // Backdrop ▾ by its index (Auto, Dark, Grey, Checker, Scene).
        if (const char* backdrop = std::getenv("WDX_EFFECT_BACKDROP"))
            session->EffectView().backdrop = static_cast<edit::EffectBackdrop>(
                std::clamp(std::atoi(backdrop), 0, static_cast<int>(edit::EffectBackdrop::Count) - 1));
        return true;
    }
    if (panel == "icons" || panel == "icons-2") {
        iconSheet_ = true;
        iconSheetPage_ = panel == "icons" ? 0 : 1;
        return true;
    }
    if (panel == "main")
        return true;
    // File is the rail's tile rather than a menu on the strip, so it is a popup
    // to hold open, not a menu.
    if (panel == "menu-file") {
        ribbon_.HoldPopupOpen("##file");
        return true;
    }
    // New on a StarCraft model's Materials: the menu of the Art Tools' kinds.
    if (panel == "edit-materials-new") {
        if (!app.Edit().Enter())
            return false;
        app.Edit().SetWorkspace(Workspace::Materials);
        materialPanel_.SelectTabForShot(0);
        ribbon_.HoldPopupOpen("##materialnew");
        return true;
    }
    // Edit Model's question: how the conversion optimizes, asked as it runs.
    if (panel == "edit-entry") {
        ribbon_.HoldPopupOpen("##editmodel");
        return true;
    }
    // File ▸ New: the prompt, and what answering it leaves — a model that came
    // from nothing, already in Edit Mode, on its own tab (§1.3). The second one
    // is the whole claim: no file was opened and the editor is up.
    if (panel == "new-model") {
        newModelDialog_.Open();
        return true;
    }
    if (panel == "edit-new" || panel == "edit-new-generic" || panel == "edit-new-sc2" || panel == "edit-new-mesh" ||
        panel == "edit-new-sc2-mesh") {
        // Generic is the answer with a step the other two do not have: no
        // converter serves it, so the tab is SPAWNED through a derive into
        // Reforged (`StageWemDocument`) as well as drawn through one. StarCraft
        // II is the one drawn through the M3 arm, on an explicit-bind rig.
        const bool starcraft = panel == "edit-new-sc2" || panel == "edit-new-sc2-mesh";
        if (!newModelDialog_.CreateForShot(panel == "edit-new-generic" ? wem::ProfileId::Generic
                                           : starcraft                 ? wem::ProfileId::Sc2
                                                                       : wem::ProfileId::Wc3Classic))
            return false;
        if (panel != "edit-new-mesh" && panel != "edit-new-sc2-mesh")
            return true;
        // And the first thing anyone does with one: make geometry in it. The
        // mesh binds to the root bone New put there, and wears no material —
        // which is why an empty model needs a bone and needs no slot (§1.3);
        // each game's converter draws it with a blank of its own.
        app.Edit().SetWorkspace(Workspace::Mesh);
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        session->SetLevel(edit::MeshLevel::Mesh);
        elementOverlay_.CreateNowForShot(edit::PrimitiveKind::Box);
        return true;
    }
    // The same popup over an editor session, which is where the file commands
    // differ: Save appears, Save As writes the buffer as `.wem`, and Export ▸
    // MDX asks which generation.
    if (panel == "edit-menu-file") {
        if (!app.Edit().Enter())
            return false;
        ribbon_.HoldPopupOpen("##file");
        return true;
    }
    // The prompt a tab's close button raises over unsaved edits: one node
    // moved, then the close.
    if (panel == "edit-unsaved") {
        if (!app.Edit().Enter())
            return false;
        edit::EditSession* session = app.Edit().Session();
        wem::NodeTree* tree = session ? session->Nodes() : nullptr;
        if (!tree || tree->nodes.empty())
            return false;
        wem::Transform moved = tree->nodes[0].local;
        moved.translation.z += 10.0f;
        if (!session->Commit(edit::SetNodeLocal(*tree, 0, moved)))
            return false;
        ctx_.closeTabRequested = app.Documents().ActiveIndex();
        return true;
    }
    for (const MenuShot& m : kMenus) {
        if (panel == m.name) {
            menuBar_.HoldMenuOpen(m.key);
            return true;
        }
    }
    // Preferences > Interface, `-reset` with its question up; Help > About;
    // the active tab's menu.
    if (panel == "interface") {
        interfaceWindow_.Open();
        return true;
    }
    if (panel == "interface-reset") {
        interfaceWindow_.AskResetForShot();
        return true;
    }
    // Preferences > Mouse, and `-custom` on a setup of the user's own: the
    // panels as a right hand has them, the viewport's select and orbit traded
    // and its zoom reversed, and the side buttons on Undo and Redo.
    if (panel == "mouse" || panel == "mouse-custom") {
        if (panel == "mouse-custom") {
            mouse::Map custom = mouse::Preset(mouse::Hand::Right);
            mouse::Assign(custom, mouse::Area::View, mouse::Part::Click, mouse::Button::Right);
            custom.areas[static_cast<usize>(mouse::Area::View)].reverseZoom = true;
            custom.side = {hotkeys::Hotkey::Undo, hotkeys::Hotkey::Redo};
            mouse::SetCustom(custom);
            mouse::SetHand(mouse::Hand::Custom);
        }
        mouseWindow_.Open();
        return true;
    }
    // Preferences > Themes, in whichever `--ui-shot-theme` names.
    if (panel == "themes") {
        themesWindow_.Open();
        return true;
    }
    if (panel == "about") {
        aboutWindow_.Open();
        return true;
    }
    if (panel == "tab-menu") {
        tabMenuShot_ = true;
        return true;
    }
    // The viewport bar over Preview (VIEWPORT_MENU_REDESIGN.md §4): each of
    // its three plates' menus, and the two submenus.
    {
        using Plate = ViewportMenu::Plate;
        using Submenu = ViewportMenu::ShotSubmenu;
        if (panel == "viewport-view" || panel == "viewport-shading" || panel == "viewport-show") {
            viewportMenu_.HoldOpenForShot(ShotPlate(panel));
            return true;
        }
        if (panel == "viewport-debug") {
            viewportMenu_.HoldOpenForShot(Plate::Shading, Submenu::DebugViews);
            return true;
        }
        if (panel == "viewport-geosets") {
            // Geoset 0 hidden, which the model behind the list must show and
            // the chip beside the plates must count. By id, and before the
            // geosets have uploaded, which the set is built to outlast.
            app.Documents().ActiveState().hiddenGeosets = {0};
            viewportMenu_.HoldOpenForShot(Plate::Show, Submenu::Geosets);
            return true;
        }
    }
    // Create Camera From View, whose picture outside the panel must be the one
    // before it: the view then looks through the camera it made.
    if (panel == "edit-view-camera") {
        if (!app.Edit().Enter())
            return false;
        nodeOverlay_.CreateCameraFromView();
        return true;
    }
    // edit-<workspace>-view, -shading and -show: the same three plates in an
    // edit workspace, by its settings name (`WorkspaceKey`). Effects takes its
    // own way in above, with an effect on the stage. And -eye: the workspace
    // with the bar's eye off, its Show menu open on the rows that greys.
    const bool eye = panel.size() > 4 && panel.substr(panel.size() - 4) == "-eye";
    if (const ViewportMenu::Plate plate = eye ? ViewportMenu::Plate::Show : ShotPlate(panel);
        plate != ViewportMenu::Plate::None && panel.rfind("edit-", 0) == 0) {
        const std::string_view key = panel.substr(5, panel.rfind('-') - 5);
        if (const std::optional<Workspace> workspace = WorkspaceFromKey(key)) {
            if (!app.Edit().Enter())
                return false;
            app.Edit().SetWorkspace(*workspace);
            app.Views().overlaysOff = eye;
            viewportMenu_.HoldOpenForShot(plate);
            return true;
        }
    }
    if (panel == "settings-general") {
        settings_.ShowGeneralForShot();
        return true;
    }
    if (panel == "hotkeys" || panel == "hotkeys-conflict") {
        if (panel == "hotkeys-conflict")
            hotkeys::SetBindings(Hotkey::Hide, {*hotkeys::Parse("X")});
        hotkeys_.Open(panel == "hotkeys-conflict" ? "X" : "");
        return true;
    }
    for (const SettingsShot& s : kSettings) {
        if (panel == s.name) {
            settings_.ShowProfileForShot(s.game, s.io);
            return true;
        }
    }
    if (panel == "animation") {
        animationWindow_.SetOpen(true);
        const Sc2AnimationFiles* sc2 = app.Features().Sc2();
        return sc2 && sc2->CanAttach();
    }
    if (panel == "export") {
        exportWindow_.Open(app.Playback().ActiveSequence());
        return true;
    }
    // The Look group's Warcraft III rows, which the viewport menu held before
    // (VIEWPORT_MENU_REDESIGN.md §9.1).
    if (panel == "wc3-look") {
        ribbon_.HoldPopupOpen("##wc3look");
        return true;
    }
    if (panel == "d3-equip") {
        ribbon_.HoldPopupOpen("##d3equip");
        const D3Wardrobe* d3 = app.Features().D3();
        return d3 && !d3->CharacterSlots().empty();
    }
    if (panel == "wow-customize") {
        ribbon_.HoldPopupOpen("##customize");
        const WowAppearance* wow = app.Features().Wow();
        return wow && !wow->CharacterOptions().empty();
    }
    if (panel == "wmo-doodads") {
        ribbon_.HoldPopupOpen("##doodads");
        const WowAppearance* wow = app.Features().Wow();
        return wow && !wow->DoodadSets().empty();
    }
    // Edit Mode: enter it, then put the workspace in the state the shot wants.
    // Refused for a model §1.1 does not allow, which is what makes the harness
    // see the gate rather than only the chrome.
    if (panel == "edit-nodes" || panel == "edit-nodes-selected" || panel == "edit-nodes-xray" ||
        panel == "edit-nodes-inspect" || panel == "edit-nodes-emitter" ||
        panel.rfind("edit-nodes-shape", 0) == 0 ||
        panel == "edit-nodes-collision" || panel == "edit-nodes-list" ||
        panel == "edit-nodes-create" || panel == "edit-nodes-camera" ||
        panel == "edit-nodes-wheel" || panel == "edit-nodes-wheel-empty" || panel == "edit-nodes-switch-space" ||
        panel == "edit-nodes-wheel-copy" || panel == "edit-nodes-wheel-show" ||
        panel == "edit-nodes-wheel-show-selected" ||
        panel == "edit-nodes-wheel-onnode" || panel == "edit-nodes-frozen" ||
        panel == "edit-nodes-gizmo-drag" || panel == "edit-nodes-repose" ||
        panel == "edit-nodes-repose-solved" || panel == "edit-nodes-repose-report" ||
        panel == "edit-nodes-repose-fit" || panel == "edit-nodes-repose-free-move" ||
        panel == "edit-nodes-repose-apply" || panel == "edit-nodes-repose-clip" ||
        panel == "edit-nodes-constraint" || panel == "edit-nodes-gizmos" || panel == "edit-nodes-kinds" ||
        panel == "edit-nodes-facefx" || panel == "edit-nodes-facefx-pick" ||
        panel == "edit-nodes-event" || panel == "edit-nodes-event-pick" ||
        panel == "edit-nodes-list-filter" || panel == "edit-nodes-mask" || panel == "edit-nodes-mask-list" ||
        panel == "edit-nodes-display" || panel == "edit-nodes-helpers" || panel == "edit-nodes-orient" ||
        panel == "edit-nodes-lookat" || panel == "edit-nodes-facefx-align" || panel == "edit-nodes-bind") {
        if (!app.Edit().Enter())
            return false;
        app.Edit().SetWorkspace(Workspace::Nodes);
        edit::EditSession* session = app.Edit().Session();
        if (!session || !session->Nodes())
            return false;
        // The depth-tested shot shows the half of the rig that is outside the
        // mesh; this one shows the rig. Both are worth a baseline, because
        // "nothing is drawn" and "it is all behind the model" look the same in
        // the first one (§5.2).
        // The frozen shot is in x-ray for the same reason `edit-nodes-xray` is:
        // a footman's rig is inside the mesh it drives, and "drawn grey" and
        // "behind the model" look the same through the depth buffer.
        // The two that want the rig through the mesh ask for it outright; the
        // rest take the default ghost, which is what a user actually sees.
        session->View().depth = (panel == "edit-nodes-xray" || panel == "edit-nodes-frozen")
                                    ? edit::SkeletonDepth::Always
                                    : edit::SkeletonDepth::Ghost;
        // An explicit rig's shipped bind beside its rest, through the mesh.
        session->View().showBind = panel == "edit-nodes-bind";
        if (panel == "edit-nodes-bind")
            session->View().depth = edit::SkeletonDepth::Always;
        const bool editTab = panel == "edit-nodes-inspect" || panel == "edit-nodes-emitter" ||
                             panel.rfind("edit-nodes-shape", 0) == 0 ||
                             panel == "edit-nodes-collision" || panel == "edit-nodes-constraint" ||
                             panel == "edit-nodes-mask" || panel == "edit-nodes-display" ||
                             panel == "edit-nodes-helpers" || panel == "edit-nodes-orient" ||
                             panel == "edit-nodes-lookat" ||
                             panel.rfind("edit-nodes-facefx", 0) == 0 ||
                             panel.rfind("edit-nodes-event", 0) == 0;
        const bool posing = panel.rfind("edit-nodes-repose", 0) == 0;
        nodeInspector_.SelectTabForShot(posing ? 2 : editTab ? 1 : 0);
        if (posing) {
            // Armed as the button arms it. The bare shot is the mode with no
            // pose yet; the rest solve first, so the rows have something to
            // say, handed a twin as the picker would (a model on disk has none
            // by key). The free move and the press come after the settle.
            app.Edit().SetReposeOpen(true);
            if (panel == "edit-nodes-repose")
                return true;
            if (const char* twin = std::getenv("WDX_TPOSE_TWIN"); twin && *twin)
                if (!app.Edit().PickTPoseTwin(FsPathFromUtf8(twin)))
                    std::fprintf(stderr, "[uishot] WDX_TPOSE_TWIN=%s holds no rig: the shot has no twin\n", twin);
            if (panel == "edit-nodes-repose-solved")
                nodeInspector_.OpenReposeTPoseForShot();
            // The fit shot is the report shot with D5.5's option on, so the
            // drift row that only it can produce has a baseline of its own.
            app.Edit().Repose().favourAnimations = panel == "edit-nodes-repose-fit";
            if (panel == "edit-nodes-repose-clip")
                nodeInspector_.OpenReposeClipForShot();
            if (panel == "edit-nodes-repose-free-move" || panel == "edit-nodes-repose-clip")
                return true;
            // The report is the dry run's, which the armed mode keeps.
            return app.Edit().SolveTPose();
        }
        if (panel == "edit-nodes-constraint")
            return ConstrainForShot(*session);
        // EDIT_MODE_RIGGING_DESIGN.md: Rigging on and a bone selected, its
        // Bone display section up: the bone named by WDX_NODE, else the first
        // that stands on its own (§3), else the first bone.
        if (panel == "edit-nodes-display") {
            session->Gizmo().rigging = true;
            const wem::NodeTree& tree = *session->Nodes();
            const char* named = std::getenv("WDX_NODE");
            u32 pick = wem::kInvalidNode;
            for (u32 i = 0; i < tree.size() && pick == wem::kInvalidNode; ++i)
                if (named && *named && tree.nodes[i].name == named)
                    pick = i;
            for (u32 i = 0; i < tree.size() && pick == wem::kInvalidNode; ++i)
                if (tree.nodes[i].kind == wem::NodeKind::Bone && !tree.nodes[i].display.linked &&
                    tree.nodes[i].display.tip.length_squared() > 0.0f)
                    pick = i;
            for (u32 i = 0; i < tree.size() && pick == wem::kInvalidNode; ++i)
                if (tree.nodes[i].kind == wem::NodeKind::Bone)
                    pick = i;
            if (pick == wem::kInvalidNode)
                return false;
            session->Selection().Set(pick);
            std::fprintf(stderr, "[uishot] edit-nodes-display: %s\n", tree.nodes[pick].name.c_str());
            return true;
        }
        // EDIT_MODE_BIND_ORIENTATION_PLAN.md BO5/BO6: Rigging on and Rotate, so
        // the gizmo is Orient's, in Local space so its rings are the frame's,
        // the hand around it framed. `-orient` a finger bone (WDX_NODE, else
        // the first leaf bone named for a finger, else the first leaf bone)
        // turned 35 degrees about its own X first; `-lookat` the first bone
        // the game aims, its arrow and its note up.
        if (panel == "edit-nodes-orient" || panel == "edit-nodes-lookat") {
            wem::NodeTree& tree = *session->Nodes();
            const bool aim = panel == "edit-nodes-lookat";
            session->Gizmo().rigging = true;
            session->Gizmo().tool = edit::TransformTool::Rotate;
            session->Gizmo().space = edit::TransformSpace::Local;
            const char* named = std::getenv("WDX_NODE");
            const auto lower = [](std::string text) {
                for (char& c : text)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                return text;
            };
            u32 pick = wem::kInvalidNode;
            for (u32 i = 0; i < tree.size() && pick == wem::kInvalidNode; ++i)
                if (named && *named && tree.nodes[i].name == named)
                    pick = i;
            for (u32 i = 0; i < tree.size() && pick == wem::kInvalidNode; ++i) {
                const wem::Node& node = tree.nodes[i];
                if (aim ? edit::AimsAlongX(node)
                        : node.kind == wem::NodeKind::Bone && tree.children(i).empty() &&
                              lower(node.name).find("finger") != std::string::npos)
                    pick = i;
            }
            for (u32 i = 0; i < tree.size() && pick == wem::kInvalidNode && !aim; ++i)
                if (tree.nodes[i].kind == wem::NodeKind::Bone && tree.children(i).empty())
                    pick = i;
            if (pick == wem::kInvalidNode)
                return false;
            // Two joints up, so the hand is in the picture and not one knuckle.
            u32 frame = pick;
            for (int up = 0; up < 2 && tree.nodes[frame].parent < tree.size(); ++up)
                frame = tree.nodes[frame].parent;
            session->Selection().Set(frame);
            for (const u32 n : tree.subtree(frame))
                session->Selection().Add(n);
            nodeOverlay_.FrameSelection();
            session->Selection().Set(pick);
            if (!aim) {
                const Matrix44f bind = tree.bindFrame(pick);
                const Vector3f x = Vector3f{bind.data[0][0], bind.data[0][1], bind.data[0][2]}.normalized();
                wem::Transform turn;
                turn.rotation = Quaternion::from_axis_angle(x, 35.0f * 3.14159265f / 180.0f);
                const Vector3f at = tree.nodes[pick].pivot;
                session->Commit(edit::TurnRests(tree, {pick},
                                                Matrix44f::translation(at * -1.0f) * wem::ToMatrix(turn) *
                                                    Matrix44f::translation(at),
                                                edit::TurnMode::Orient));
            }
            std::fprintf(stderr, "[uishot] %.*s: %s\n", static_cast<int>(panel.size()), panel.data(),
                         tree.nodes[pick].name.c_str());
            return true;
        }
        // RIGGING §8: every helper in a gizmo of its own, in turn through the
        // shapes from WDX_HELPER_SHAPE's (0 Box to 6 Diamond), every other one
        // in an own colour and each WDX_HELPER_WIDTH model units wide when
        // given; the one WDX_NODE names, else the first, selected with its
        // Helper display section up.
        if (panel == "edit-nodes-helpers") {
            wem::NodeTree& tree = *session->Nodes();
            const char* named = std::getenv("WDX_NODE");
            const char* first = std::getenv("WDX_HELPER_SHAPE");
            const char* width = std::getenv("WDX_HELPER_WIDTH");
            u32 pick = wem::kInvalidNode;
            u32 helpers = first && *first ? static_cast<u32>(std::atoi(first)) : 0u;
            for (u32 i = 0; i < tree.size(); ++i) {
                if (tree.nodes[i].kind != wem::NodeKind::Helper)
                    continue;
                wem::NodeDisplay& display = tree.nodes[i].display;
                display.helper.shape = static_cast<wem::HelperShape>(helpers % 7);
                if (width && *width)
                    display.helper.width = static_cast<f32>(std::atof(width));
                if (helpers % 2 == 1)
                    display.color = 0xFF40B4FFu;
                ++helpers;
                if (pick == wem::kInvalidNode || (named && *named && tree.nodes[i].name == named))
                    pick = i;
            }
            if (pick == wem::kInvalidNode)
                return false;
            session->Selection().Set(pick);
            std::fprintf(stderr, "[uishot] edit-nodes-helpers: %s\n", tree.nodes[pick].name.c_str());
            return true;
        }
        // -shape[-<kind>[-shell]] (X2, D§16.1-§16.2): the first StarCraft II
        // system with an unkeyed radius, its body and its Shape handles.
        if (panel.rfind("edit-nodes-shape", 0) == 0) {
            const wem::NodeTree& tree = *session->Nodes();
            for (u32 i = 0; i < tree.size(); ++i) {
                const auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[i].payload);
                if (!par || par->isCopy() ||
                    edit::PropertyKeyed(session->Document(), session->ModelIndex(), i,
                                        static_cast<u32>(wem::Sc2ParticleProperty::OuterRadius)))
                    continue;
                session->Selection().Set(i);
                if (panel.size() > 17)
                    ShotShape(*session, i, panel.substr(17), 1.0f);
                return true;
            }
            return false;
        }
        if (panel == "edit-nodes-emitter" || panel == "edit-nodes-collision") {
            // The first Warcraft III emitter system — its form is the longest in
            // the panel, and its body is the one shape a bone never draws — or
            // the first collider, whose shape has to land where the renderer's
            // Collision Markers (`--show-collisions`) draw it.
            const bool collider = panel == "edit-nodes-collision";
            const wem::NodeTree& tree = *session->Nodes();
            for (u32 i = 0; i < tree.size(); ++i) {
                const wem::NodeKind kind = tree.nodes[i].kind;
                const bool wanted = collider ? kind == wem::NodeKind::CollisionShape
                                             : kind == wem::NodeKind::Wc3ParticleEmitter2 ||
                                                   kind == wem::NodeKind::Wc3ParticleEmitter1 ||
                                                   kind == wem::NodeKind::Wc3RibbonEmitter;
                if (wanted) {
                    session->Selection().Set(i);
                    return true;
                }
            }
            return false;
        }
        // The model's first event object in the Edit tab: what it plays, off
        // the game's tables. Refused for a model with none. `-pick` is its
        // Which list open, WDX_EVENT_SEARCH typed into it.
        if (panel.rfind("edit-nodes-event", 0) == 0) {
            const wem::NodeTree& tree = *session->Nodes();
            for (u32 i = 0; i < tree.size(); ++i) {
                if (tree.nodes[i].kind != wem::NodeKind::Event)
                    continue;
                session->Selection().Set(i);
                if (panel == "edit-nodes-event-pick") {
                    const char* search = std::getenv("WDX_EVENT_SEARCH");
                    nodeInspector_.OpenEventPickForShot(search ? search : "");
                }
                return true;
            }
            return false;
        }
        // The model's FaceFX actor in the Edit tab: its file, and what the
        // game will do with it. Refused for a model that names none. `-pick`
        // is its Browse storage button pressed, WDX_PICK_FILTER in the box.
        if (panel.rfind("edit-nodes-facefx", 0) == 0) {
            const wem::NodeTree& tree = *session->Nodes();
            for (u32 i = 0; i < tree.size(); ++i) {
                if (tree.nodes[i].kind != wem::NodeKind::Wc3FaceFx)
                    continue;
                session->Selection().Set(i);
                if (panel == "edit-nodes-facefx-pick") {
                    nodeInspector_.BrowseActorForShot(i);
                    if (const char* filter = std::getenv("WDX_PICK_FILTER"))
                        app.Explorer().FilterPickerForShot(filter);
                }
                return true;
            }
            return false;
        }
        if (panel == "edit-nodes-camera") {
            // The first camera, seen from its side so its body, its frustum and
            // the target it frames are all in the picture: a camera stands well
            // outside the model the view is fitted to. Not selected, so it wears
            // its own colour and no gizmo sits on its lens.
            const wem::NodeTree& tree = *session->Nodes();
            const renderer::model::Actor* actor = app.Playback().FocusActor();
            for (u32 i = 0; actor && i < tree.size(); ++i) {
                const auto* camera = std::get_if<wem::CameraPayload>(&tree.nodes[i].payload);
                if (!camera)
                    continue;
                const Matrix44f toRender = edit::DocumentToRender(
                    actor->worldTransform, actor->worldScale, session->Document().space);
                const Vector3f eye = whiteout::transform_point(
                    Vector3f{0, 0, 0}, wem::ToMatrix(tree.worldBind(i)) * toRender);
                const Vector3f target = whiteout::transform_point(camera->target, toRender);
                const Vector3f side = ::whiteout::cross(target - eye, Vector3f{0, 0, 1});
                renderer::Camera& view = app.Service().Scene().Camera();
                view.SetTarget(eye + (target - eye) * 0.6f);
                view.SetYaw(std::atan2(side.y, side.x));
                view.SetPitch(0.3f);
                view.SetDistance(std::max((target - eye).length() * 3.0f, 50.0f));
                return true;
            }
            return false;
        }
        // Back's bar where there are no levels: the gizmo's spaces, over a
        // selected node.
        if (panel == "edit-nodes-switch-space") {
            if (session->Nodes()->empty())
                return false;
            session->Selection().Set(0);
            switchBar_.HoldOpenForShot(true);
            return true;
        }
        // The node wheel (EDIT_MODE_WHEEL_PLAN.md §2): both rings, and the Copy
        // and Show submenus over their dimmed parent. The harness has no
        // pointer, so nothing is hovered and nothing can fire — which is what
        // the baseline wants: the sectors as they are laid out, not one lit.
        if (panel.rfind("edit-nodes-wheel", 0) == 0) {
            // Show ▸ hangs off both rings: `-show` takes the empty one, and
            // `-show-selected` the selection's, where it is a list row.
            const bool show = panel == "edit-nodes-wheel-show" || panel == "edit-nodes-wheel-show-selected";
            const bool empty = panel == "edit-nodes-wheel-show" || panel == "edit-nodes-wheel-empty";
            // §11.5's own shot: nothing selected, and `--ui-shot-pointer` over
            // a node. The wheel must reach Ring A off the HOVER alone, so this
            // one arranges no selection at all.
            const bool onNode = panel == "edit-nodes-wheel-onnode";
            if (empty || onNode) {
                session->Selection().Clear();
            } else {
                const wem::NodeTree& tree = *session->Nodes();
                if (tree.empty())
                    return false;
                session->Selection().Set(0);
            }
            if (show) {
                // Three families off, so the pips have something to say: a ring
                // of eight identical marks would not show that the two states
                // read differently.
                edit::SetGroupShown(session->View(), edit::NodeKindGroup::Lights, false);
                edit::SetGroupShown(session->View(), edit::NodeKindGroup::Cameras, false);
                edit::SetGroupShown(session->View(), edit::NodeKindGroup::Collision, false);
            }
            NodeWheel::ShotSubmenu submenu = NodeWheel::ShotSubmenu::None;
            if (panel == "edit-nodes-wheel-copy")
                submenu = NodeWheel::ShotSubmenu::Copy;
            else if (show)
                submenu = NodeWheel::ShotSubmenu::Show;
            nodeWheel_.HoldOpenForShot(submenu);
            return true;
        }
        // A rig with some of it hidden and some of it frozen (§3.1, §3.2): the
        // hidden nodes gone from the view, the frozen ones drawn grey, and one
        // of each carrying its mark in the list.
        if (panel == "edit-nodes-frozen") {
            const wem::NodeTree& tree = *session->Nodes();
            if (tree.size() < 3)
                return false;
            edit::NodeViewOptions& view = session->View();
            // Every other node from the second on, split between the two sets,
            // so both marks are in the list and neither takes the whole rig.
            for (u32 i = 1; i < tree.size(); i += 2) {
                if (i % 4 == 1)
                    view.hidden.Add(i);
                else
                    view.frozen.Add(i);
            }
            nodeList_.Open();
            return true;
        }
        // The two emitter gizmos: a PopcornFX emitter's burst and a particle
        // emitter 1's spray, made as Create makes them, either side of the
        // model at chest height. The spray fills its cone, so its rim is a
        // ring rather than Create's flat fan.
        if (panel == "edit-nodes-gizmos") {
            wem::NodeTree& tree = *session->Nodes();
            f32 height = 0.0f;
            for (u32 i = 0; i < tree.size(); ++i)
                height = std::max(height, tree.worldBind(i).translation.z);
            height = std::max(height, 40.0f);
            const auto place = [&](edit::CreateTool tool, f32 side) {
                edit::NodeDraft draft = edit::BeginDraft(tool, tree, wem::kInvalidNode, {});
                draft.node.local.translation = Vector3f{0.0f, side * height * 0.45f, height * 0.6f};
                if (auto* pe1 = std::get_if<wem::Wc3ParticleEmitter1Payload>(&draft.node.payload)) {
                    pe1->latitude = 0.35f;
                    pe1->longitude = 3.14159265f;
                }
                return session->Commit(edit::AddNode(tree, std::move(draft.node)));
            };
            session->View().detail = edit::NodeDetail::All;
            return place(edit::CreateTool::Corn, 1.0f) && place(edit::CreateTool::Particle, -1.0f) &&
                   app.Edit().Apply();
        }
        // Every body and symbol side by side: two rows of nodes over the
        // model, made as Create makes them. Below, an event for each thing one
        // plays and the three lights; above, the attach point, the four
        // emitters and a FaceFX actor. And a camera in front of it all, picked
        // by its target, so the gizmo stands on the point it looks at.
        if (panel == "edit-nodes-kinds") {
            wem::NodeTree& tree = *session->Nodes();
            const renderer::model::Actor* actor = app.Playback().FocusActor();
            if (!actor)
                return false;
            f32 height = 0.0f;
            for (u32 i = 0; i < tree.size(); ++i)
                height = std::max(height, tree.worldBind(i).translation.z);
            height = std::max(height, 40.0f);
            const f32 step = height * 0.42f;
            bool made = true;
            const auto place = [&](edit::CreateTool tool, f32 column, f32 row, const char* name = "") {
                edit::NodeDraft draft = edit::BeginDraft(tool, tree, wem::kInvalidNode, name);
                draft.node.local.translation = Vector3f{0.0f, column * step, height * (1.2f + 0.45f * row)};
                if (auto* pe2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&draft.node.payload)) {
                    pe2->length = step * 0.45f;
                    pe2->width = step * 0.3f;
                    pe2->latitude = 25.0f;
                } else if (auto* pe1 = std::get_if<wem::Wc3ParticleEmitter1Payload>(&draft.node.payload)) {
                    pe1->latitude = 0.35f;
                    pe1->longitude = 3.14159265f;
                } else if (auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&draft.node.payload)) {
                    ribbon->heightAbove = step * 0.22f;
                    ribbon->heightBelow = step * 0.22f;
                } else if (auto* event = std::get_if<wem::EventPayload>(&draft.node.payload)) {
                    // What the name spells, as an imported one's payload says it.
                    const wem::EventName spelled = wem::ParseEventObjectName(name);
                    event->category = spelled.category;
                    event->code = spelled.code;
                }
                made = made && session->Commit(edit::AddNode(tree, std::move(draft.node)));
                return tree.size() - 1;
            };
            place(edit::CreateTool::Event, -3.0f, 0.0f, "SNDxDEMO");
            place(edit::CreateTool::Event, -2.0f, 0.0f, "SPLxDEMO");
            place(edit::CreateTool::Event, -1.0f, 0.0f, "FPTxDEMO");
            place(edit::CreateTool::Event, 0.0f, 0.0f, "SPNxDEMO");
            place(edit::CreateTool::OmniLight, 1.0f, 0.0f);
            for (const auto& [column, kind] : {std::pair{2.0f, wem::LightKind::Directional},
                                               std::pair{3.0f, wem::LightKind::Ambient}}) {
                const u32 light = place(edit::CreateTool::OmniLight, column, 0.0f);
                if (auto* payload = std::get_if<wem::LightPayload>(&tree.nodes[light].payload)) {
                    payload->kind = kind;
                    payload->attenuationEnd = 0.0f; // no ring across the row
                }
            }
            place(edit::CreateTool::Attachment, -2.5f, 1.0f);
            place(edit::CreateTool::Particle2, -1.5f, 1.0f);
            place(edit::CreateTool::Particle, -0.5f, 1.0f);
            place(edit::CreateTool::Ribbon, 0.5f, 1.0f);
            place(edit::CreateTool::Corn, 1.5f, 1.0f);
            const u32 face = place(edit::CreateTool::FaceFx, 2.5f, 1.0f);
            if (auto* payload = std::get_if<wem::Wc3FaceFxPayload>(&tree.nodes[face].payload))
                payload->actor.path = "Units/Human/Arthas/Arthas.facefx";

            edit::NodeDraft shot = edit::BeginDraft(edit::CreateTool::Camera, tree, wem::kInvalidNode, {});
            shot.node.local.translation = Vector3f{height * 1.6f, -height * 1.1f, height * 0.9f};
            std::get<wem::CameraPayload>(shot.node.payload).target = Vector3f{0.0f, -step, height * 0.8f};
            made = made && session->Commit(edit::AddNode(tree, std::move(shot.node)));
            session->Selection().Set(tree.size() - 1);
            nodeOverlay_.PickCameraPart(*session, edit::CameraPart::Target);
            session->View().detail = edit::NodeDetail::All;
            session->Gizmo().tool = edit::TransformTool::Move;

            const Matrix44f toRender =
                edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
            const Vector3f centre = whiteout::transform_point(Vector3f{0.0f, 0.0f, height * 1.05f}, toRender);
            const Vector3f top = whiteout::transform_point(Vector3f{0.0f, 0.0f, height * 2.05f}, toRender);
            renderer::Camera& view = app.Service().Scene().Camera();
            view.SetTarget(centre);
            view.SetDistance((top - centre).length() * 4.4f);
            view.SetPitch(0.12f);
            return made && app.Edit().Apply();
        }
        // Profile masks (edit/profile_mask.h): the other Warcraft III profile
        // added beside the drawn one, so the boxes have two to show, then a
        // node with children left out of the drawn profile -- the helper it
        // stands in as, in its Edit tab -- and, for the list, a leaf left out
        // too, listed greyed with the nodes outside.
        if (panel == "edit-nodes-mask" || panel == "edit-nodes-mask-list") {
            if (!AddSiblingProfileForShot(*session))
                return false;
            const wem::NodeTree& tree = *session->Nodes();
            u32 parent = wem::kInvalidNode;
            for (u32 i = 0; i < tree.size() && parent == wem::kInvalidNode; ++i)
                if (tree.nodes[i].parent < tree.size() && !tree.children(i).empty())
                    parent = i;
            u32 leaf = wem::kInvalidNode;
            for (u32 i = tree.size(); i-- > 0 && leaf == wem::kInvalidNode;)
                if (tree.children(i).empty() && tree.nodes[i].kind != wem::NodeKind::Camera && i != parent)
                    leaf = i;
            if (parent == wem::kInvalidNode || leaf == wem::kInvalidNode)
                return false;
            const wem::ProfileMask bits = edit::ProfileMaskBits(session->Document(), session->Profile()) |
                                          wem::ProfileBit(session->DrawnProfile());
            std::vector<u32> out = {parent};
            if (panel == "edit-nodes-mask-list")
                out.push_back(leaf);
            if (!session->Commit(edit::SetNodeProfiles(session->Document(), session->ModelIndex(), out, bits, false)))
                return false;
            if (panel == "edit-nodes-mask") {
                session->Selection().Set(parent);
                return app.Edit().Apply();
            }
            nodeList_.ShowOutsideForShot();
            nodeList_.Open();
            return app.Edit().Apply();
        }
        if (panel == "edit-nodes-list-filter") {
            edit::NodeFilter filter;
            filter.text = "ref";
            nodeList_.FilterForShot(std::move(filter));
            nodeList_.Open();
            return true;
        }
        if (panel == "edit-nodes-selected" || panel == "edit-nodes-inspect" ||
            panel == "edit-nodes-list" || panel == "edit-nodes-gizmo-drag") {
            const wem::NodeTree& tree = *session->Nodes();
            if (tree.empty())
                return false;
            // A node with children, so the gizmo is up in either tool on any
            // profile (a Classic leaf's turn is refused, the user's Q4) — and,
            // in the list, a picked row with rows under it.
            u32 pick = 0;
            for (u32 i = 0; i < tree.size(); ++i) {
                if (!tree.children(i).empty()) {
                    pick = i;
                    break;
                }
            }
            // The inspector on the node WDX_NODE names, for a form of its own,
            // or the gizmo on it.
            if (const char* named = std::getenv("WDX_NODE");
                named && (panel == "edit-nodes-inspect" || panel == "edit-nodes-gizmo-drag"))
                for (u32 i = 0; i < tree.size(); ++i)
                    if (tree.nodes[i].name.c_str() == std::string_view(named))
                        pick = i;
            session->Selection().Set(pick);
        }
        if (panel == "edit-nodes-list")
            nodeList_.Open();
        // The gizmo mid-drag (EDIT_MODE_READABILITY_DESIGN.md §9), taken with
        // `--ui-shot-drag` on one of its handles. Snap on at a step a footman
        // spreads over several pixels, so the ticks along the axis are in the
        // picture as well as the guide and the readout.
        if (panel == "edit-nodes-gizmo-drag") {
            edit::TransformOptions& tools = session->Gizmo();
            tools.tool = edit::TransformTool::Move;
            tools.snapTranslate = true;
            tools.translateStep = 5.0f;
            // WDX_GIZMO_TOOL=scale drags a StarCraft rest's Scale instead.
            if (const char* tool = std::getenv("WDX_GIZMO_TOOL"); tool && std::string_view(tool) == "scale")
                tools.tool = edit::TransformTool::Scale;
        }
        // A type picked, so the tab shows its category, the lit button and
        // what the view is waiting for. The harness has no pointer, so the
        // node in hand is not drawn.
        if (panel == "edit-nodes-create") {
            // WDX_CREATE_TOOL arms another type, by its name key's last part
            // (`sc2_particle`); a Box otherwise.
            edit::CreateTool tool = edit::CreateTool::Box;
            if (const char* named = std::getenv("WDX_CREATE_TOOL"))
                for (u32 t = 0; t < static_cast<u32>(edit::CreateTool::Count); ++t) {
                    const std::string key = edit::CreateToolNameKey(static_cast<edit::CreateTool>(t));
                    if (key == std::string("edit.create.tool.") + named)
                        tool = static_cast<edit::CreateTool>(t);
                }
            nodeOverlay_.BeginCreate(tool);
        }
        return true;
    }
    // The Materials workspace: the model keeps playing (§2.2), so the harness's
    // own pause is all that holds the frame still.
    if (panel == "edit-materials-library") {
        // The Library through the session, then Apply: a new material on the
        // first geoset, a copy of it, and the model rebuilt from the buffer —
        // what the by-hand check does, where the harness can see it.
        if (!app.Edit().Enter())
            return false;
        app.Edit().SetWorkspace(Workspace::Materials);
        materialPanel_.SelectTabForShot(0);
        edit::EditSession* session = app.Edit().Session();
        if (!session || session->Document().textures.empty())
            return false;
        wem::Document& document = session->Document();
        const u32 model = session->ModelIndex();
        if (!session->Commit(edit::AddMaterial(document, model, 0)))
            return false;
        const u32 fresh = session->MaterialPicks().slot;
        session->Commit(edit::CopyMaterial(document, model, fresh));
        session->Commit(edit::SetSectionMaterials(document, model, {{0, 0}}, fresh));
        session->MaterialPicks().slot = fresh;
        return app.Edit().Apply();
    }
    // `-hd` is the same panel, named for the HD model its baseline is taken on:
    // the six-slot Reforged form (§7.4). `-options` sets the Preview group away
    // from every default, so the shot shows each option reaching the sample.
    // `-layer` scrolls to the layer form, and `-layer-crystal` and
    // `-layer-sd-on-hd` first set its shader, so each shader's fields show.
    const bool layerShot = panel == "edit-materials-layer" ||
                           panel == "edit-materials-layer-crystal" ||
                           panel == "edit-materials-layer-sd-on-hd";
    // `-texset-loop` and `-texset-keyed` open the layer form on a texture set
    // of that kind (§7.6): the first layer the model ships one on, else one made
    // on the first geoset's material over the document's first textures.
    // `-texset-slot` is the set of an HD layer's slot past its colour map: the
    // first the model ships, else a loop made on the first HD layer's normal.
    const bool slotShot = panel == "edit-materials-texset-slot";
    const bool setShot =
        panel == "edit-materials-texset-loop" || panel == "edit-materials-texset-keyed" || slotShot;
    // `-textures-many` is New over a run of files picked at once (§5.1): three
    // new ones out of order and one the model already has.
    const bool manyShot = panel == "edit-materials-textures-many";
    if (panel == "edit-materials" || panel == "edit-materials-hd" ||
        panel == "edit-materials-delete" || panel == "edit-materials-textures" || manyShot ||
        panel == "edit-materials-options" || panel == "edit-materials-storage-pick" || layerShot || setShot) {
        if (!app.Edit().Enter())
            return false;
        app.Edit().SetWorkspace(Workspace::Materials);
        const bool textures =
            panel == "edit-materials-textures" || panel == "edit-materials-storage-pick" || manyShot;
        materialPanel_.SelectTabForShot(textures ? 1 : 0);
        if (textures) {
            edit::EditSession* session = app.Edit().Session();
            if (!session || session->Document().textures.empty())
                return false;
            session->MaterialPicks().texture = 0;
            if (panel == "edit-materials-storage-pick") {
                materialPanel_.NewTextureFromStorage();
                // WDX_PICK_FILTER narrows the picker to the files a shot selects among.
                if (const char* filter = std::getenv("WDX_PICK_FILTER"))
                    app.Explorer().FilterPickerForShot(filter);
            }
            if (manyShot)
                materialPanel_.AddTexturesForShot({"Textures\\Run10.blp", "Textures\\Run2.blp", "Textures\\Run1.blp",
                                                   session->Document().textures[0].path});
            return true;
        }
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        // The first material a geoset wears: the Delete popup then names its
        // users and asks for the replacement it requires (§4.4).
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        if (model.meshes.empty() || model.meshes[0].sections.empty())
            return panel == "edit-materials";
        session->MaterialPicks().slot = model.meshes[0].sections[0].materialSlot;
        // An `.m3` layer shot: WDX_MAT_SLOT names the material slot, and
        // WDX_M3_SLOT the `MAT_` layer slot (0-17) its form opens on. The
        // plain panel reads them too, for a form shown from its top.
        if ((layerShot || panel == "edit-materials") && wem::IsStarCraft(session->Profile())) {
            if (const char* at = std::getenv("WDX_MAT_SLOT"))
                session->MaterialPicks().slot = static_cast<u32>(std::atoi(at));
            if (const char* at = std::getenv("WDX_M3_SLOT"))
                materialPanel_.SelectLayerForShot(static_cast<u32>(std::clamp(std::atoi(at), 0, 17)));
            // WDX_M3_NEW: a material of that kind (displacement, composite,
            // volume_noise, ...) made through New first, over texture 0 and,
            // for a composite, drawing the WDX_MAT_SLOT material; its form is
            // the one shown.
            if (const char* made = std::getenv("WDX_M3_NEW")) {
                session->MaterialPicks().texture = session->Document().textures.empty() ? wem::kInvalidIndex : 0u;
                const auto& kinds = edit::M3NewKinds();
                const auto kind = std::find_if(kinds.begin(), kinds.end(), [&](const edit::M3NewKind& k) {
                    return std::string_view(k.key).substr(std::string_view("mat.m3.kind.").size()) == made;
                });
                if (kind == kinds.end())
                    return false;
                const u32 before = static_cast<u32>(model.materialSlots.size());
                materialPanel_.NewM3Material(kind->kind);
                if (session->Document().models[session->ModelIndex()].materialSlots.size() == before)
                    return false;
            }
            // WDX_M3_FRESNEL: that layer given a clamped, masked fresnel
            // first, through the form's own write.
            if (std::getenv("WDX_M3_FRESNEL") != nullptr) {
                const u32 slot = session->MaterialPicks().slot;
                const wem::ProfileMaterialSet* set = model.setFor(session->Profile());
                if (!set || slot >= set->slotBindings.size() || set->slotBindings[slot].byLook.empty())
                    return false;
                const u32 material = set->slotBindings[slot].byLook[0];
                const auto* found = std::get_if<wem::native::M3Material>(&set->materials[material].Native());
                if (!found || !std::holds_alternative<wem::native::M3Standard>(found->body))
                    return false;
                wem::native::M3Material block = *found;
                const char* at = std::getenv("WDX_M3_SLOT");
                const u32 layerSlot = at ? static_cast<u32>(std::clamp(std::atoi(at), 0, 17)) : 0u;
                auto& layer = std::get<wem::native::M3Standard>(block.body).*edit::M3LayerSlots()[layerSlot].layer;
                if (!layer)
                    return false;
                edit::M3Fresnel fresnel;
                fresnel.mode = edit::M3Fresnel::Mode::Standard;
                fresnel.exponent = 2.0f;
                fresnel.min = 0.2f;
                fresnel.max = 0.8f;
                fresnel.clampPosition = true;
                fresnel.noMirror = true;
                fresnel.mask = Vector3f(0.0f, 0.0f, 0.5f);
                edit::WriteM3Fresnel(fresnel, *layer);
                if (!session->Commit(edit::SetM3MaterialBlock(session->Document(), session->ModelIndex(),
                                                              session->Profile(), material, block)))
                    return false;
            }
        }
        if (panel == "edit-materials-delete")
            materialPanel_.RequestDelete();
        if (panel == "edit-materials-options") {
            edit::MaterialPreviewOptions& options = session->PreviewOptions();
            options.shape = edit::PreviewShape::Cylinder;
            options.tiling = 2;
            options.view = DebugView::Normal;
        }
        if (setShot) {
            materialPanel_.ScrollToLayerFormForShot();
            wem::Document& document = session->Document();
            const u32 index = session->ModelIndex();
            const wem::ProfileId profile = session->Profile();
            const bool loop = panel == "edit-materials-texset-loop";
            const edit::TextureSetKind wanted = loop ? edit::TextureSetKind::Loop : edit::TextureSetKind::Keyed;
            // The first HD layer met, for a slot's set made here.
            u32 hdSlot = wem::kInvalidIndex;
            u32 hdLayer = 0;
            for (u32 slot = 0; slot < model.materialSlots.size(); ++slot) {
                for (u32 layer = 0;; ++layer) {
                    if (!edit::TextureSetOf(document, index, profile, slot, layer, 0).valid)
                        break;
                    for (u32 map = slotShot ? 1 : 0; map < wem::kLayerTextureSlots; ++map) {
                        const edit::TextureSetView view =
                            edit::TextureSetOf(document, index, profile, slot, layer, map);
                        if (!view.valid)
                            break;
                        if (slotShot && hdSlot == wem::kInvalidIndex) {
                            hdSlot = slot;
                            hdLayer = layer;
                        }
                        if (slotShot ? view.kind == edit::TextureSetKind::Single : view.kind != wanted)
                            continue;
                        session->MaterialPicks().slot = slot;
                        materialPanel_.SelectLayerForShot(layer);
                        materialPanel_.SelectMapForShot(map);
                        return true;
                    }
                }
            }
            if (slotShot) {
                if (hdSlot == wem::kInvalidIndex)
                    return false;
                session->MaterialPicks().slot = hdSlot;
                materialPanel_.SelectLayerForShot(hdLayer);
                materialPanel_.SelectMapForShot(1);
                std::vector<edit::LoopFrame> frames;
                for (u32 t = 0; t < document.textures.size() && t < 3; ++t)
                    frames.push_back({t, 120});
                return edit::CommitTextureSet(
                    *session, edit::SetTextureLoop(document, index, profile, hdSlot, hdLayer, 1, frames), "shot");
            }
            const u32 slot = session->MaterialPicks().slot;
            if (loop) {
                std::vector<edit::LoopFrame> frames;
                for (u32 t = 0; t < document.textures.size() && t < 4; ++t)
                    frames.push_back({t, 100});
                return edit::CommitTextureSet(
                    *session, edit::SetTextureLoop(document, index, profile, slot, 0, 0, frames), "shot");
            }
            // Offered two textures, and the second keyed halfway through the
            // first animation: one keyed row, one waiting.
            for (u32 t = 0; t < document.textures.size() && t < 3; ++t)
                session->TextureSets().Offer(document, index, profile, slot, 0, 0, t);
            const edit::TimelineClips clips = edit::ListTimelineClips(document, index);
            if (clips.animations.empty() || document.textures.size() < 2)
                return true;
            const u32 clip = clips.animations.front();
            const wem::TrackTarget target = edit::TextureTrack(profile, slot, 0, 0);
            session->Commit(edit::AnimateTrack(document, index, clip, target, wem::geom::AttrType::U32,
                                               edit::Controller::Step));
            const edit::TextureSetView view = edit::TextureSetOf(document, index, profile, slot, 0, 0);
            const u32 other = view.texture == 0 ? 1u : 0u;
            const edit::AnimCapture capture = edit::CaptureClips(
                document, index, edit::ClipsForTrack(document, index, clip, target, wem::geom::AttrType::U32));
            const std::span<const u8> value(reinterpret_cast<const u8*>(&other), sizeof(other));
            const std::span<const u8> before(reinterpret_cast<const u8*>(&view.texture), sizeof(view.texture));
            edit::WriteTrackKey(document, index, clip, target, wem::geom::AttrType::U32,
                                edit::ClipMs(document.clips[clip]) / 2, value, before);
            session->Commit(edit::DiffClips(document, index, capture));
            return true;
        }
        if (layerShot) {
            materialPanel_.ScrollToLayerFormForShot();
            const bool crystal = panel == "edit-materials-layer-crystal";
            if (crystal || panel == "edit-materials-layer-sd-on-hd") {
                const u32 slot = session->MaterialPicks().slot;
                const wem::ProfileMaterialSet* set = model.setFor(session->Profile());
                if (!set || slot >= set->slotBindings.size() || set->slotBindings[slot].byLook.empty())
                    return false;
                const auto shader = crystal ? wem::native::MdxShaderType::Crystal
                                            : wem::native::MdxShaderType::SDOnHD;
                return session->Commit(edit::SetLayerShader(session->Document(), session->ModelIndex(),
                                                            session->Profile(),
                                                            set->slotBindings[slot].byLook[0], 0, shader));
            }
        }
        return true;
    }
    if (panel == "edit-mesh" || panel == "edit-mesh-hd" || panel == "edit-mesh-wire" ||
        panel == "edit-mesh-multi" || panel == "edit-mesh-hidden" || panel == "edit-mesh-merge" ||
        panel == "edit-mesh-mask" || panel == "edit-mesh-mask-off" || panel == "edit-mesh-material-profile" ||
        panel == "edit-mesh-lods" || panel == "edit-mesh-vertex" || panel == "edit-mesh-edge" ||
        panel == "edit-mesh-border" || panel == "edit-mesh-polygon" || panel == "edit-mesh-move" ||
        panel == "edit-mesh-moved" || panel == "edit-mesh-weld" || panel == "edit-mesh-toquads" ||
        panel == "edit-mesh-moved-twice" || panel == "edit-mesh-moved-twice-rebuilt" ||
        panel == "edit-mesh-quads" || panel == "edit-mesh-retopo" || panel == "edit-mesh-lods-preview" ||
        panel == "edit-mesh-lod-bar" ||
        panel == "edit-mesh-extrude" || panel == "edit-mesh-extrude-edge" ||
        panel == "edit-mesh-extruded" || panel == "edit-mesh-extruded-rebuilt" ||
        panel == "edit-mesh-edge-border" ||
        panel == "edit-mesh-extrude-fast" || panel == "edit-mesh-extrude-fast-drop" ||
        panel == "edit-mesh-hinge" ||
        panel == "edit-mesh-hinge-fast" || panel == "edit-mesh-hinge-fast-drop" ||
        panel == "edit-mesh-inset-fast" || panel == "edit-mesh-inset-fast-drop" ||
        panel == "edit-mesh-chamfer" || panel == "edit-mesh-chamfer-vertex" ||
        panel == "edit-mesh-connect" || panel == "edit-mesh-slice" ||
        panel == "edit-mesh-weld-ring" || panel == "edit-mesh-divide" ||
        panel == "edit-mesh-primitive" || panel == "edit-mesh-mirror" ||
        panel == "edit-mesh-planar" || panel == "edit-mesh-dissolve" ||
        panel == "edit-mesh-bridge" || panel == "edit-mesh-shell" ||
        panel == "edit-mesh-create-place" || panel == "edit-mesh-create-base" ||
        panel == "edit-mesh-create-mesh" || panel == "edit-mesh-created" ||
        panel == "edit-mesh-gizmo" || panel == "edit-mesh-delete" ||
        panel == "edit-mesh-lattice" || panel == "edit-mesh-lattice-mesh" ||
        panel == "edit-mesh-mirror-tool" || panel == "edit-mesh-mirrored" ||
        panel == "edit-mesh-space" ||
        panel == "edit-mesh-step-pick" ||
        panel == "edit-mesh-hold" ||
        panel == "edit-mesh-step-aim" ||
        panel == "edit-mesh-switch-tools" || panel == "edit-mesh-switch-levels" ||
        panel == "edit-mesh-wheel" || panel == "edit-mesh-wheel-edge" ||
        panel == "edit-mesh-wheel-level" ||
        panel == "edit-mesh-wheel-select" || panel == "edit-mesh-wheel-planar" || panel == "edit-mesh-wheel-view" ||
        panel == "edit-mesh-create" || panel == "edit-mesh-posed" || panel == "edit-mesh-see-through")
        return OpenMeshForShot(panel);
    // The Skin workspace (EDIT_MODE_SKIN_DESIGN.md §17, S8).
    if (panel.rfind("edit-skin", 0) == 0)
        return OpenSkinForShot(panel);
    if (panel.rfind("edit-profiles", 0) == 0)
        return OpenProfilesForShot(panel);
    // The Physics workspace (WEM_PHYSICS_DESIGN.md §9, G-E). *In the game* comes
    // from a worker: a shot waits for it, so its panel never depends on timing.
    if (panel.rfind("edit-physics", 0) == 0) {
        const bool opened = OpenPhysicsForShot(panel);
        while (opened && ctx_.app.Edit().Session() != nullptr && !ctx_.app.Edit().PhysicsGameLine().current)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return opened;
    }
    if (panel.rfind("edit-uv", 0) == 0)
        return OpenUvForShot(panel);
    if (panel.rfind("edit-tvanim", 0) == 0)
        return OpenTvAnimForShot(panel);
    if (panel.rfind("edit-normals", 0) == 0)
        return OpenNormalsForShot(panel);
    if (panel.rfind("edit-workshop", 0) == 0)
        return OpenWorkshopForShot(panel);
    if (panel.rfind("edit-layout", 0) == 0)
        return OpenLayoutForShot(panel);
    // The Animations workspace (EDIT_MODE_ANIMATIONS_DESIGN.md §14, A7): the
    // model in its Stand at 40 % and at 0 — two POSES, not two labels, because a
    // correct picture of a frozen model passes every other check — Manage
    // Animations with Stand's row selected, and a model with no animations.
    // `edit-anim` holds the Rotate gizmo, which must sit on the POSED node.
    // `-keys` selects the first half's columns and holds the context menu open
    // on them; `-keyprops` makes the node's busiest channel TCB and opens Key
    // Properties on its second key.
    // `edit-anim-panel` is the right panel (EDIT_MODE_CURVE_EDITOR_DESIGN.md
    // §16, C8) at 40 % of Stand, on the model's first light — a Reforged
    // building's keyed one — or, on a model with none, on the busiest bone,
    // where the panel says a bone has no visibility.
    // The Curve Editor's, all at 40 % of Stand: `edit-curves-track` is a track
    // window on the busiest bone's rotation, its second key selected and open
    // in Key Properties, so the two can be compared; `edit-curves-rest` a
    // track Stand does not key (its rest line) and, where the model has one,
    // a track keyed in a global loop (its note); `edit-curves` the tool window
    // following the busiest bone, the tree searched for its name, and its
    // translation's first three keys selected with their handles (made Hermite
    // when they are not); `edit-curves-normalized` the first light's intensity
    // and colour together, normalized.
    const bool curves = panel == "edit-curves-track" || panel == "edit-curves-rest" || panel == "edit-curves" ||
                        panel == "edit-curves-normalized" || panel == "edit-curves-filters" ||
                        panel == "edit-curves-visibility" || panel == "edit-curves-visibility-multi" ||
                        panel == "edit-curves-default" || panel == "edit-curves-clear" ||
                        panel == "edit-curves-texture";
    if (panel == "edit-anim" || panel == "edit-anim-move" || panel == "edit-anim-start" || panel == "edit-anim-dialog" ||
        panel == "edit-anim-dialog-multi" ||
        panel == "edit-anim-empty" || panel == "edit-anim-keys" || panel == "edit-anim-keyprops" ||
        panel == "edit-anim-panel" || panel == "edit-anim-trail" || panel == "edit-anim-frames" ||
        panel == "edit-anim-fold" ||
        panel == "edit-anim-wheel-pose" || panel.rfind("edit-anim-auto-ik", 0) == 0 ||
        panel == "edit-anim-createkey" || panel == "edit-anim-multicopy" || panel == "edit-anim-new" ||
        panel == "edit-anim-constraint" || panel == "edit-anim-event" || panel == "edit-curves-event" ||
        panel == "edit-preview-constraint" || curves) {
        if (!app.Edit().Enter())
            return false;
        app.Edit().SetWorkspace(Workspace::Animations);
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        const u32 model = session->ModelIndex();
        if (panel == "edit-anim-empty") {
            // No shipped model with a mesh lacks animations, so the buffer is
            // emptied of its clips, each one Delete, and the actor rebuilt.
            for (u32 c = static_cast<u32>(session->Document().clips.size()); c-- > 0;)
                if (session->Document().clips[c].model == model)
                    session->Commit(edit::RemoveClip(session->Document(), model, c));
            return app.Edit().Apply();
        }
        const wem::Document& document = session->Document();
        const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
        if (clips.animations.empty())
            return false;
        u32 stand = clips.animations.front();
        for (const u32 c : clips.animations) {
            if (document.clips[c].name.rfind("Stand", 0) == 0) {
                stand = c;
                break;
            }
        }
        // The trail wants a clip that GOES somewhere: an idle's path is a dot.
        const bool trail = panel == "edit-anim-trail";
        if (trail) {
            for (const char* moving : {"Attack", "Walk"}) {
                const auto found = std::find_if(clips.animations.begin(), clips.animations.end(),
                                                [&](u32 c) {
                                                    return document.clips[c].name.rfind(moving, 0) == 0;
                                                });
                if (found != clips.animations.end()) {
                    stand = *found;
                    break;
                }
            }
        }
        // WDX_ANIM_CLIP names the animation instead, by how its name starts:
        // one an effect emits in, for the timeline's replay of it.
        if (const char* named = std::getenv("WDX_ANIM_CLIP"); named && *named) {
            for (const u32 c : clips.animations) {
                if (document.clips[c].name.rfind(named, 0) == 0) {
                    stand = c;
                    break;
                }
            }
        }
        app.Edit().SetTimelineClip(stand);
        if (panel == "edit-anim-constraint") {
            // The same constraint as in Nodes, played: Stand, part way in.
            app.Edit().SeekTimeline(edit::ClipMs(document.clips[stand]) * 2 / 5);
            return ConstrainForShot(*session);
        }
        if (panel == "edit-preview-constraint") {
            // Played by the actor alone, the stages baked into its tracks.
            if (!ConstrainForShot(*session))
                return false;
            app.Edit().SetWorkspace(Workspace::Preview);
            return true;
        }
        if (panel == "edit-anim-dialog") {
            animationManager_.OpenForShot(stand);
            return true;
        }
        if (panel == "edit-anim-dialog-multi") {
            // Three rows picked, Stand's fields showing, on Repeat.
            std::vector<u32> picks;
            for (const u32 c : clips.animations)
                if (c != stand && picks.size() < 2)
                    picks.push_back(c);
            picks.push_back(stand);
            animationManager_.PickForShot(std::move(picks), edit::DurationMode::Repeat);
            return true;
        }
        if (panel == "edit-anim-new") {
            animationManager_.OpenNewForShot();
            return true;
        }
        if (panel == "edit-anim" || panel == "edit-anim-move" || trail) {
            // 40 % in, or at WDX_ANIM_MS.
            const char* at = std::getenv("WDX_ANIM_MS");
            app.Edit().SeekTimeline(at && *at ? static_cast<u32>(std::max(std::atoi(at), 0))
                                              : edit::ClipMs(document.clips[stand]) * 2 / 5);
            session->Gizmo().tool =
                panel == "edit-anim-move" ? edit::TransformTool::Move : edit::TransformTool::Rotate;
        }
        if (panel == "edit-anim-panel") {
            app.Edit().SeekTimeline(edit::ClipMs(document.clips[stand]) * 2 / 5);
            if (const wem::NodeTree* nodes = session->Nodes()) {
                for (u32 n = 0; n < nodes->size(); ++n) {
                    if (nodes->nodes[n].kind == wem::NodeKind::Light) {
                        session->Selection().Set(n);
                        return true;
                    }
                }
            }
        }
        // `edit-anim-event`: the right panel on the first event object no
        // animation fires, else on the first there is; `edit-curves-event` its
        // Events track in a track window, the Add tool armed.
        if (panel == "edit-anim-event" || panel == "edit-curves-event") {
            app.Edit().SeekTimeline(edit::ClipMs(document.clips[stand]) * 2 / 5);
            const wem::NodeTree* nodes = session->Nodes();
            u32 event = wem::kInvalidNode;
            for (u32 n = 0; nodes && n < nodes->size(); ++n) {
                if (nodes->nodes[n].kind != wem::NodeKind::Event)
                    continue;
                bool fires = false;
                for (u32 c = 0; c < document.clips.size() && !fires; ++c)
                    fires = document.clips[c].model == model && !edit::EventTimes(document, c, n).empty();
                if (event == wem::kInvalidNode || !fires)
                    event = n;
                if (!fires)
                    break;
            }
            if (event == wem::kInvalidNode)
                return false;
            session->Selection().Set(event);
            if (panel == "edit-curves-event") {
                const std::optional<edit::TrackRow> row = edit::EventTrack(document, model, event);
                if (!row)
                    return false;
                curveEditor_.OpenTrack(*row);
                if (CurveWindow* window = curveEditor_.TrackWindow(row->target))
                    window->AddForShot();
            }
            return true;
        }
        // The node with the most transform keys in Stand, so the track bar has
        // columns to show.
        const wem::NodeTree* tree = session->Nodes();
        u32 best = wem::kInvalidNode;
        usize most = 0;
        for (u32 n = 0; tree && n < tree->size(); ++n) {
            // The trail's two want a joint above them; a root has none.
            if (trail && tree->nodes[n].parent >= tree->size())
                continue;
            const u32 one[] = {n};
            const usize keys = edit::BuildTrackColumns(document, model, stand, one, edit::kTrsAll).size();
            if (keys > most) {
                most = keys;
                best = n;
            }
        }
        // WDX_ANIM_NODE names the node instead, by how its name starts.
        if (const char* named = std::getenv("WDX_ANIM_NODE"); named && *named)
            for (u32 n = 0; tree && n < tree->size(); ++n)
                if (tree->nodes[n].name.rfind(named, 0) == 0) {
                    best = n;
                    break;
                }
        if (best != wem::kInvalidNode)
            session->Selection().Set(best);
        // And the node it hangs off, so two trails are in the picture: the
        // limb and the joint that swings it (EDIT_MODE_READABILITY_DESIGN.md
        // §10.2). Added under the primary, which stays where the gizmo is.
        if (trail && best != wem::kInvalidNode && tree->nodes[best].parent < tree->size()) {
            session->Selection().Set(tree->nodes[best].parent);
            session->Selection().Add(best);
            // And a ghost of the keys either side (§10.4), so one picture holds
            // every posing aid there is.
            edit::SetGhostPoses(session->View(), 1);
        }
        if (curves)
            return OpenCurvesForShot(panel, stand, best);
        // Auto IK live under Move (EDIT_MODE_AUTO_IK_DESIGN.md §4), on the
        // first leg's End (`-reach`), its knee (`-swivel`) or the Body
        // (`-body`), for `--ui-shot-drag` from that node's marker and
        // `--ui-shot-pointer` over it for the hover plate.
        if (panel.rfind("edit-anim-auto-ik", 0) == 0) {
            const std::string which(panel.substr(std::string_view("edit-anim-auto-ik").size()));
            for (u32 n = 0; tree && n < tree->size(); ++n) {
                const wem::NodeRig& rig = tree->nodes[n].rig;
                const bool leg = rig.limb == wem::RigLimb::Leg && edit::LimbOf(*tree, n).has_value();
                const bool fits = which == "-reach"    ? leg && rig.role == wem::RigRole::End
                                  : which == "-swivel" ? leg && rig.role == wem::RigRole::Lower
                                                       : rig.role == wem::RigRole::Body &&
                                                             tree->nodes[n].parent >= tree->size();
                if (fits) {
                    session->Selection().Set(n);
                    session->Gizmo().tool = edit::TransformTool::Move;
                    session->Gizmo().autoIk = true;
                    return true;
                }
            }
            return false;
        }
        // §10.7: Copy Key over the busiest node, Mirror on, its source ghost
        // standing beside the pose there now.
        if (panel == "edit-anim-createkey") {
            if (best == wem::kInvalidNode)
                return false;
            createKey_.OpenForShot();
            return true;
        }
        // And Multicopy Keys, its list ticked.
        if (panel == "edit-anim-multicopy") {
            if (best == wem::kInvalidNode)
                return false;
            createKey_.OpenManyForShot();
            return true;
        }
        // §11.2: Ring A in this workspace, with the slot Copy holds in Nodes
        // opened on Pose.
        if (panel == "edit-anim-wheel-pose") {
            if (best == wem::kInvalidNode)
                return false;
            nodeWheel_.HoldOpenForShot(NodeWheel::ShotSubmenu::Pose);
            return true;
        }
        if (panel == "edit-anim-frames") {
            // Every node: the densest track bar the model has, ruled in frames.
            for (u32 n = 0; tree && n < tree->size(); ++n)
                session->Selection().Add(n);
            session->Timeline().scale = edit::TimeScale::Fps30;
            return best != wem::kInvalidNode;
        }
        if (panel == "edit-anim-keys") {
            animationTimeline_.OpenKeysForShot();
            return best != wem::kInvalidNode;
        }
        if (panel == "edit-anim-fold") {
            // Wants `--ui-shot-width` narrow enough that the row has folded.
            animationTimeline_.HoldMoreForShot();
            return best != wem::kInvalidNode;
        }
        if (panel == "edit-anim-keyprops") {
            if (best == wem::kInvalidNode)
                return false;
            // The channel of that node with the most keys in Stand.
            const wem::AnimChannel* busiest = nullptr;
            usize most = 0;
            for (const u8 kind : {edit::kTrsTranslation, edit::kTrsRotation, edit::kTrsScale}) {
                const wem::AnimChannel* channel = edit::TrsChannel(document.models[model], best, kind);
                const usize keys = channel ? edit::KeyTimes(document, stand, channel->id).size() : 0;
                if (keys > most) {
                    most = keys;
                    busiest = channel;
                }
            }
            if (!busiest || most < 2)
                return false;
            const u32 channel = busiest->id;
            if (!session->Commit(edit::SetController(session->Document(), model, channel, edit::Controller::Tcb)))
                return false;
            const std::vector<u32> times = edit::KeyTimes(session->Document(), stand, channel);
            if (times.size() < 2)
                return false;
            keyProperties_.Open({channel, times[1]});
            return true;
        }
        return true;
    }
    if (panel == "dialog-wem")
        return openDialog_.OpenForShot();
    return exportDialogs_.OpenForShot(panel);
}

// The Profiles workspace. `edit-profiles` is the workspace as it opens and
// `-add` holds the Add menu open. `-generic` adds Generic, derived from the
// active profile, and selects it. `-generic-only` then makes it active and
// deletes both Warcraft III sets, so the actor is Generic's own Reforged
// derive. `-switch` makes the other Warcraft III profile the active one,
// deriving it first on a model without it, so the actor behind the panel is the
// other file in the other render mode. `-deleted` deletes the Warcraft III
// profile that is not active, on a model carrying both.
// The UV workspace (EDIT_MODE_UV_PLAN.md U10). `edit-uv` is the window and
// the panel as the workspace opens; `-window` selects the biggest island,
// which the window frames on; `-layout` is that with the panel scrolled to
// every card unfolded; `-seams` holds the Cut brush, its hover wherever `--ui-shot-pointer`
// puts the pointer. `-pack`, `-occlusion` and `-redo` edit once the model is
// on the GPU (EditUvAfterSettleForShot). `-backdrop` lays the texture after
// the material's under the layout, its list of images open.
// The Normals workspace's shots (EDIT_MODE_NORMALS_PLAN.md N3 step 12):
// `edit-normals` the workspace as it opens, in Clay with hard edges bold;
// `-groups` the smooth groups tinted; `-lines` a line a fan; `-check` the
// panel's Check card open; `-aim` the Aim handle out over everything selected;
// `-wheel` the ring held open, and `-wheel-level`, `-wheel-select` and
// `-wheel-view` each second ring over it.
// The TVAnim Editor (EDIT_MODE_TVANIM_PLAN.md TV2), at 40 % of Stand on the
// first textured layer some mesh wears. `edit-tvanim` has the texture
// animation added, all of the gizmo on its box, for a --ui-shot-drag from a
// handle; `-turned` the same under Rotate's ring; `-empty` the layer as it
// came, with the notice that offers Add; `-ribbon` that with the Animation
// group's drop-down held open, which at 1280 is the one it shares with Tools.
// `-loop` is the first layer whose texture animation runs on a global loop, on
// that loop's own timeline at its last frame, or at WDX_ANIM_MS.
bool ViewerUI::OpenTvAnimForShot(std::string_view panel) {
    ViewerApp& app = ctx_.app;
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Animations);
    edit::EditSession* session = app.Edit().Session();
    const edit::TvGame* game = session ? edit::TvGameOf(session->Profile()) : nullptr;
    if (!game)
        return false;
    wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    if (panel == "edit-tvanim-loop") {
        for (u32 s = 0; s < document.models[model].materialSlots.size(); ++s)
            for (const edit::TvLayer& layer : game->layers(document, model, session->Profile(), s)) {
                const edit::TvSubject subject =
                    edit::ResolveTvSubject(document, model, *game, session->Profile(), s, layer.ordinal);
                if (!subject.HasFeature())
                    continue;
                for (const edit::TrackRow& row : subject.rows) {
                    const wem::Clip* owner =
                        row.channel != edit::kNoChannel ? wem::ClockOwner(document, model, row.channel) : nullptr;
                    if (!owner || !edit::IsGlobalLoop(*owner))
                        continue;
                    const char* at = std::getenv("WDX_ANIM_MS");
                    app.Edit().SetTimelineClip(static_cast<u32>(owner - document.clips.data()));
                    app.Edit().SeekTimeline(at && *at ? static_cast<u32>(std::max(std::atoi(at), 0))
                                                      : edit::ClipMs(*owner));
                    ctx_.OpenTvAnim(s, layer.ordinal);
                    session->State<edit::TvAnimState>().gizmo = edit::TvGizmoMode::All;
                    tvAnimWindow_.Frame();
                    return true;
                }
            }
        return false;
    }
    // A drawn layer with no texture animation yet, else (a StarCraft II import,
    // whose every layer has one) the first drawn layer.
    u32 slot = wem::kInvalidIndex;
    u32 ordinal = wem::kInvalidIndex;
    bool has = false;
    for (u32 s = 0; s < document.models[model].materialSlots.size() && (slot == wem::kInvalidIndex || has); ++s)
        for (const edit::TvLayer& layer : game->layers(document, model, session->Profile(), s)) {
            const edit::TvSubject subject =
                edit::ResolveTvSubject(document, model, *game, session->Profile(), s, layer.ordinal);
            if (subject.refusal != edit::TvRefusal::None || subject.meshes.empty() ||
                (subject.HasFeature() && slot != wem::kInvalidIndex))
                continue;
            slot = s;
            ordinal = layer.ordinal;
            has = subject.HasFeature();
            if (!has)
                break;
        }
    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
    if (slot == wem::kInvalidIndex || clips.animations.empty())
        return false;
    u32 stand = clips.animations.front();
    for (const u32 c : clips.animations)
        if (document.clips[c].name.rfind("Stand", 0) == 0) {
            stand = c;
            break;
        }
    app.Edit().SetTimelineClip(stand);
    app.Edit().SeekTimeline(edit::ClipMs(document.clips[stand]) * 2 / 5);
    const bool ribbon = panel == "edit-tvanim-ribbon";
    if (panel != "edit-tvanim-empty" && !ribbon && !has)
        session->Commit(edit::AddTextureAnimation(document, model, session->Profile(), slot, ordinal));
    ctx_.OpenTvAnim(slot, ordinal);
    session->State<edit::TvAnimState>().gizmo =
        panel == "edit-tvanim-turned" ? edit::TvGizmoMode::Rotate : edit::TvGizmoMode::All;
    tvAnimWindow_.Frame();
    if (ribbon)
        ui::HoldGroupOpen(i18n::tr("ribbon.group.animation"));
    return panel == "edit-tvanim" || panel == "edit-tvanim-turned" || panel == "edit-tvanim-empty" || ribbon;
}

bool ViewerUI::OpenNormalsForShot(std::string_view panel) {
    ViewerApp& app = ctx_.app;
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Normals);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    // A saved setting, as the skin shots say.
    app.Views().Of(Workspace::Normals) = {};
    edit::NormalsViewOptions& options = normalsOverlay_.Options(*session);
    options = edit::NormalsViewOptions{};
    if (panel == "edit-normals-groups")
        options.groups = true;
    else if (panel == "edit-normals-lines")
        options.lines = true;
    else if (panel == "edit-normals-check")
        normalsPanel_.OpenCheckForShot();
    else if (panel == "edit-normals-aim") {
        options.autoLevel = false;
        session->SetLevel(edit::MeshLevel::Mesh);
        options.tool = edit::NormalsTool::Aim;
    }
    constexpr std::pair<std::string_view, edit::NormalsSubmenu> kWheelShots[] = {
        {"edit-normals-wheel", edit::NormalsSubmenu::None},
        {"edit-normals-wheel-level", edit::NormalsSubmenu::Level},
        {"edit-normals-wheel-select", edit::NormalsSubmenu::Select},
        {"edit-normals-wheel-view", edit::NormalsSubmenu::View},
    };
    // Away from the middle, as the Mesh wheel's shots stand.
    for (const auto& [name, submenu] : kWheelShots)
        if (panel == name)
            normalsWheel_.HoldOpenForShot(submenu, ImVec2(420.0f, 330.0f));
    return true;
}

bool ViewerUI::OpenUvForShot(std::string_view panel) {
    ViewerApp& app = ctx_.app;
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Uv);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    // A saved setting, as the skin shots say.
    app.Views().Of(Workspace::Uv) = {};
    edit::UvViewOptions& options = session->UvView();
    if (panel == "edit-uv-seams") {
        options.tool = edit::UvTool::CutBrush;
        return true;
    }
    if (panel == "edit-uv-hover") {
        uvWindow_.Frame();
        return true;
    }
    // The window in the tray, and the status line clear above it.
    if (panel == "edit-uv-window-minimized") {
        ui::ArrangeLeftPanelForShot(0.0f, false, true);
        return true;
    }
    if (panel == "edit-uv-mesh-pick") {
        // Every mesh in the window, at the Mesh level with nothing held open:
        // an open drop-down would take the click `--ui-shot-drag` with
        // `--ui-shot-drop` makes, and the list then names the mesh it hit.
        uvOverlay_.SetMeshLevel(true);
        session->MeshPicks().Clear();
        return true;
    }
    if (panel == "edit-uv-mesh" || panel == "edit-uv-mesh-level") {
        // The mesh with the most faces picked alone in the window's list; for
        // `-level`, at the Mesh level with its row, which 1280 pixels fold into
        // the drop-down, held open.
        if (panel == "edit-uv-mesh-level") {
            uvOverlay_.SetMeshLevel(true);
            ui::HoldGroupOpen(i18n::tr("ribbon.group.selection"));
        }
        const edit::ElementScope scope = uvOverlay_.Scope(*session);
        u32 best = ~0u;
        usize most = 0;
        for (const u32 m : edit::UvMeshes(scope))
            if (const edit::UvPickTarget* target = edit::CachedUvTarget(scope, m);
                target && target->islands.islandOfFace.size() > most) {
                most = target->islands.islandOfFace.size();
                best = m;
            }
        if (best == ~0u)
            return false;
        session->MeshPicks().Set(best);
        std::fprintf(stderr, "[uishot] edit-uv-mesh: mesh %u alone, %zu faces\n", best, most);
        uvWindow_.Frame();
        return true;
    }
    if (panel == "edit-uv-backdrop") {
        const wem::Document& document = session->Document();
        const std::vector<u32> meshes = edit::UvMeshes(uvOverlay_.Scope(*session));
        const u32 own = meshes.empty() ? ~0u
                                       : edit::UvImageOf(document, session->ModelIndex(), session->Profile(),
                                                         meshes.front(), options.set);
        const u32 count = static_cast<u32>(document.textures.size());
        for (u32 i = 1; i < count; ++i)
            if (const u32 t = (own + i) % count;
                !document.textures[t].path.empty() && document.textures[t].replaceableId == 0) {
                options.backdropImage = document.textures[t].path;
                break;
            }
        std::fprintf(stderr, "[uishot] edit-uv-backdrop: material's %u, shown %s\n", own,
                     options.backdropImage.c_str());
        uvWindow_.OpenBackdropPickerForShot();
        uvWindow_.Frame();
        return true;
    }
    options.level = edit::UvLevel::Island;
    options.autoLevel = false;
    if (panel == "edit-uv" || panel == "edit-uv-redo")
        return true;
    const edit::ElementScope scope = uvOverlay_.Scope(*session);
    u32 bestMesh = ~0u;
    u32 bestIsland = ~0u;
    usize most = 0;
    for (const u32 m : edit::UvMeshes(scope)) {
        const edit::UvPickTarget* target = edit::CachedUvTarget(scope, m);
        if (!target)
            continue;
        std::vector<usize> faces(target->islands.islandOfFace.size() + 1, 0);
        for (const u32 island : target->islands.islandOfFace)
            if (island < faces.size() && ++faces[island] > most) {
                most = faces[island];
                bestMesh = m;
                bestIsland = island;
            }
    }
    if (bestMesh == ~0u)
        return false;
    const edit::UvPickTarget* target = edit::CachedUvTarget(scope, bestMesh);
    std::vector<u32> island;
    for (u32 f = 0; f < target->islands.islandOfFace.size(); ++f)
        if (target->islands.islandOf(f) == bestIsland)
            island.push_back(f);
    session->UvPicksToChange().Of(bestMesh).faces.AddAll(island);
    const bool cursor = panel == "edit-uv-gizmo-cursor";
    const bool gizmo = panel == "edit-uv-gizmo-all" || panel == "edit-uv-gizmo-move" ||
                       panel == "edit-uv-gizmo-rotate" || panel == "edit-uv-gizmo-scale" || cursor;
    const bool adjust = panel == "edit-uv-adjust-project" || panel == "edit-uv-adjust-density";
    // `-left`: the window dragged over the view's left, a strip of the view
    // showing past it, where the 3D view's status line once wrapped a letter a
    // line; the projector's caddy has to stay clear of it and over it.
    const bool left = panel == "edit-uv-window-left" || panel == "edit-uv-projector-left";
    if (left)
        uvWindow_.PlaceForShot(48.0f, 0.42f);
    if (panel == "edit-uv-window" || panel == "edit-uv-layout" || panel == "edit-uv-window-tools" || gizmo || adjust ||
        left)
        uvWindow_.Frame();
    if (panel == "edit-uv-layout")
        uvPanel_.ScrollToEndForShot();
    if (panel == "edit-uv-window-tools" || panel == "edit-uv-window-left")
        options.tool = edit::UvTool::CutBrush;
    if (cursor) {
        // The 2D cursor as the pivot, at the island's lower left, off its box.
        Vector2f low{1e30f, 1e30f};
        for (const u32 f : island)
            if (f + 1 < target->faceOffsets.size())
                for (u32 i = target->faceOffsets[f]; i < target->faceOffsets[f + 1]; ++i)
                    low = {std::min(low.x, target->wedgeUv[target->faceWedges[i]].x),
                           std::min(low.y, target->wedgeUv[target->faceWedges[i]].y)};
        options.pivot = edit::UvPivot::Cursor;
        options.cursor = low;
    }
    if (gizmo)
        uvWindow_.SetGizmo(panel == "edit-uv-gizmo-rotate" || cursor ? UvWindow::Gizmo::Rotate
                           : panel == "edit-uv-gizmo-scale"          ? UvWindow::Gizmo::Scale
                           : panel == "edit-uv-gizmo-move"           ? UvWindow::Gizmo::Move
                                                                     : UvWindow::Gizmo::All);
    return panel == "edit-uv" || panel == "edit-uv-window" || panel == "edit-uv-layout" || panel == "edit-uv-pack" ||
           panel == "edit-uv-occlusion" || panel == "edit-uv-window-tools" || panel == "edit-uv-overlaps" ||
           panel == "edit-uv-projector" || panel == "edit-uv-projector-cylinder" || gizmo || adjust || left;
}

// `-redo` is set 0 made again from nothing, as an artist would: Clear set,
// Seams from shape, Unwrap over them, Pack, the checker behind it; the log
// line counts its islands, the faces turned over and any left off the tile.
// `-pack` packs every island, so the strip under the tile is empty; `-occlusion`
// is set 1 after the Occlusion button, with the checker on.
bool ViewerUI::EditUvAfterSettleForShot(std::string_view panel) {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    app.Service().SetActiveScene(app.Documents().ActiveScene());
    edit::UvViewOptions& options = session->UvView();
    // A refusal is said, or the shot is a picture of the model unedited.
    const auto refused = [&] {
        std::fprintf(stderr, "[uishot] %.*s: the edit was refused: %s\n", static_cast<int>(panel.size()),
                     panel.data(), uvOverlay_.Notice().c_str());
        return false;
    };
    if (panel == "edit-uv-pack") {
        if (!uvOverlay_.Run([](const edit::ElementScope& s) { return edit::UvSelect(s, edit::ElementCommand::All); }))
            return refused();
        wem::geom::uv::PackOptions pack = edit::PackOptionsOf(options);
        pack.resolution = 1024;
        if (!uvOverlay_.Run(
                [pack](const edit::ElementScope& s) { return edit::PackCmd(s, pack, edit::UvPackScope::Everything); }))
            return refused();
        return app.Edit().Apply();
    }
    if (panel == "edit-uv-redo") {
        const f32 detail = options.detail;
        if (!uvOverlay_.Run([](const edit::ElementScope& s) { return edit::ClearSetCmd(s); }) ||
            !uvOverlay_.Run([detail](const edit::ElementScope& s) { return edit::SeamsFromShapeCmd(s, detail); }))
            return refused();
        // Unwrap says how many islands a mark left closed, and still did the rest.
        uvOverlay_.Run([](const edit::ElementScope& s) { return edit::Unwrap(s); });
        const std::string unwrapNotice = uvOverlay_.Notice();
        wem::geom::uv::PackOptions pack = edit::PackOptionsOf(options);
        pack.resolution = 1024;
        if (!uvOverlay_.Run([pack](const edit::ElementScope& s) { return edit::PackCmd(s, pack); }))
            return refused();
        const edit::ElementScope scope = uvOverlay_.Scope(*session);
        u32 islands = 0;
        u32 flipped = 0;
        u32 outside = 0;
        const u32 set = options.set;
        for (const u32 m : edit::UvMeshes(scope)) {
            const wem::Mesh& mesh = session->Document().models[session->ModelIndex()].meshes[m];
            if (!mesh.hasConnectivity())
                continue;
            const wem::geom::uv::UvIslands found = wem::geom::uv::BuildUvIslands(mesh, set);
            const std::span<const Vector2f> uvs =
                mesh.attributes.get<const Vector2f>(wem::geom::names::uv(set), wem::geom::Domain::Halfedge);
            islands += found.count;
            for (u32 island = 0; island < found.count; ++island) {
                u32 positive = 0;
                u32 negative = 0;
                for (const u32 f : found.facesOf(island)) {
                    f32 area = 0.0f;
                    std::vector<Vector2f> ring;
                    for (const wem::geom::HalfedgeId h : mesh.topology().fh(wem::geom::FaceId(f))) {
                        const Vector2f p = h.index() < uvs.size() ? uvs[h.index()] : Vector2f{0, 0};
                        outside += (p.x < -1e-3f || p.y < -1e-3f || p.x > 1.001f || p.y > 1.001f) ? 1 : 0;
                        ring.push_back(p);
                    }
                    for (usize i = 0; i < ring.size(); ++i)
                        area += ring[i].x * ring[(i + 1) % ring.size()].y - ring[(i + 1) % ring.size()].x * ring[i].y;
                    (area >= 0.0f ? positive : negative) += 1;
                }
                flipped += std::min(positive, negative);
            }
        }
        std::fprintf(stderr, "[uishot] edit-uv-redo: %u islands, %u faces turned over, %u corners off the tile%s%s\n",
                     islands, flipped, outside, unwrapNotice.empty() ? "" : "; unwrap: ", unwrapNotice.c_str());
        uvOverlay_.Run([](const edit::ElementScope& s) { return edit::UvSelect(s, edit::ElementCommand::None); });
        options.backdrop = edit::UvBackdrop::Checker;
        uvWindow_.Frame();
        return app.Edit().Apply();
    }
    if (panel == "edit-uv-hover") {
        // What the window repaints: nothing here is the pointer off the model.
        const UvOverlay::SharedHover hover = uvOverlay_.ViewHover(*session);
        std::fprintf(stderr, "[uishot] edit-uv-hover: mesh %u face %u under the pointer\n", hover.mesh, hover.face);
        return false;
    }
    if (panel == "edit-uv-overlaps") {
        // The biggest island slid a quarter of the tile, over its neighbours.
        const edit::ElementScope scope = uvOverlay_.Scope(*session);
        edit::UvTransformGesture gesture;
        if (edit::BeginTransform(scope, gesture).Refused())
            return refused();
        edit::TrackTransform(scope, gesture, Vector2f{0.25f, 0.25f}, 0.0f, Vector2f{1.0f, 1.0f});
        edit::EndTransform(scope, gesture);
        options.overlaps = true;
        options.level = edit::UvLevel::Face;
        session->UvPicksToChange().ClearAt(edit::UvLevel::Face);
        uvWindow_.Frame();
        usize texels = 0;
        for (const edit::UvProblems::OverlapMap& map : edit::CachedProblems(uvOverlay_.Scope(*session)).overlapMaps)
            texels += map.texels.size();
        std::fprintf(stderr, "[uishot] edit-uv-overlaps: %zu texels covered twice\n", texels);
        return app.Edit().Apply();
    }
    if (panel == "edit-uv-projector" || panel == "edit-uv-projector-cylinder" || panel == "edit-uv-projector-left") {
        // The biggest island under the projector (EDIT_MODE_UV_AUDIT.md §4.1),
        // left open with its shape, gizmo and caddy up: a plane fitted to it,
        // or a cylinder round it.
        options.projectAxis = 0;
        const bool round = panel == "edit-uv-projector-cylinder";
        uvOverlay_.OpenProjector(round ? 1u : 0u);
        if (!uvOverlay_.ProjectorOpen())
            return refused();
        uvWindow_.Frame();
        // Where it landed: the selection's UV bounds, a degenerate map's tell.
        Vector2f low{1e30f, 1e30f};
        Vector2f high{-1e30f, -1e30f};
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        for (u32 m = 0; m < session->UvPicks().meshes.size() && m < model.meshes.size(); ++m) {
            const wem::Mesh& mesh = model.meshes[m];
            const std::span<const Vector2f> uvs =
                mesh.attributes.get<const Vector2f>(wem::geom::names::uv(options.set), wem::geom::Domain::Halfedge);
            if (!mesh.hasConnectivity())
                continue;
            for (const u32 f : session->UvPicks().meshes[m].faces.Items())
                for (const wem::geom::HalfedgeId h : mesh.topology().fh(wem::geom::FaceId(f)))
                    if (h.index() < uvs.size()) {
                        low = {std::min(low.x, uvs[h.index()].x), std::min(low.y, uvs[h.index()].y)};
                        high = {std::max(high.x, uvs[h.index()].x), std::max(high.y, uvs[h.index()].y)};
                    }
        }
        std::fprintf(stderr, "[uishot] %.*s: the projector is open, the faces over [%.4f, %.4f] - [%.4f, %.4f]\n",
                     static_cast<int>(panel.size()), panel.data(), low.x, low.y, high.x, high.y);
        return true;
    }
    if (panel == "edit-uv-occlusion") {
        uvPanel_.Occlusion();
        if (options.set != 1)
            return refused();
        options.backdrop = edit::UvBackdrop::Checker;
        return app.Edit().Apply();
    }
    if (panel == "edit-uv-adjust-project") {
        // A plane over the biggest island, applied: Adjust last's landing row.
        options.projectAxis = 0;
        uvOverlay_.OpenProjector(0u);
        if (!uvOverlay_.ProjectorOpen())
            return refused();
        uvOverlay_.ApplyProjector();
        return true;
    }
    if (panel == "edit-uv-adjust-density") {
        // The biggest island at twice its density: Adjust last's texels field.
        const u32 r = options.packResolution;
        uvOverlay_.RunSetDensity(2.0f * edit::SelectionDensity(uvOverlay_.Scope(*session), r), r);
        return true;
    }
    return false;
}

// The Workshop workspace. `edit-workshop` is the workspace as it opens, with no
// donor; `-self` takes the open model's own file as the donor, so every node
// matches by name and the preview is its own Stand; `-donor` takes the file
// `WDX_WORKSHOP_DONOR` names, as the picker would; `-transfer` is that with
// every animation brought over. `-storage-pick` arms the Storage Explorer's
// model pick; `-storage` reads the archive path `WDX_WORKSHOP_STORAGE_DONOR`
// names out of the scene's storage, as a double-click there would, and
// `-storage-transfer` brings every animation of it over.
// `-tracksets` is the Track Sets tool with a LowerBody set made of the legs,
// played by Walk (or the first animation) one above its default.
// `-stages` is Pose Stages with the rig's limb IK stages added, and `-reduce`
// Reduce Keys with its first reduction done.
// `-layers` is Anim Layers with Stand (or the first animation) as the main,
// Attack (or another) laid over it from a fifth of the way in and blended in
// and out, and a third animation mirrored, reversed, at double speed and
// played twice, paused at 40 %; `-layers-menu` holds that third bar's menu
// open, and `-layers-baked` bakes it all.
// `-rescale` is the Scene Rescaler at twice the size with its preview up, and
// `-rescaled` that applied. `-merge` is the Scene Merger with the model's own
// file (or `WDX_WORKSHOP_DONOR`'s) merged in and selected; `-merge-placed`
// stands that group beside the model, turned to face it, at half size.
// `-portrait` is the Portrait Maker as it opens, `-portrait-new` a new
// portrait camera on the subject, looked through, and `-portrait-unlit` that
// in the scene's own lighting. `-fracture` is the Fracture's draft of the
// model's largest breakable mesh at 16 pieces, `-fracture-exploded` that
// pulled half apart, `-fracture-static` with *Below a height…* armed and
// applied, `-fracture-blast` with the blast shown, `-fracture-simulate` the
// recording paused at 0.6 s, and `-fracture-made` that created and baked, seen
// in the Physics workspace. `-fracture-slices` is that mesh cut into bricks by
// five planes and pulled a little apart, `-fracture-slice-limb` one plane of
// a size of its own, picked, `-fracture-slice-skeleton` one across everything
// with the skeleton cut, `-fracture-collapse` the
// Collapse quick start with the start shown, the pieces shaded by their release,
// `-fracture-collapsed` that simulated and paused at 1.6 s,
// and `-fracture-filling` the filling in a new material laid out in one square.
// `-fracture-filling-cycle` creates that, opens it and removes it: no shot
// unless the material came with the fracture and went with it.
// `-soft-choose` is Soft Body with *Choose points* armed and a region chosen:
// the one `WDX_SOFT_REGION` names as the census's list writes it (`mesh:0,3`,
// `material:skin,shell` or `model`), else the mesh of the most triangles.
// `-soft` is that made a soft body, `-soft-lanes` its points by the bones they
// ride, `-soft-inside` the parts it keeps clear of. `-soft-rest` is the body
// with nothing shown and `-soft-none` the same view with no body made: the two
// are the same picture while the lumps are at rest. `-soft-fx` is the body with
// the commands `WDX_SOFT_RUN` lists run on it (`name {json}`, `;;` apart), its
// first effect picked, shown in the animation `WDX_SOFT_CLIP` names at
// `WDX_SOFT_MS`, with `WDX_SOFT_SHOW`'s bits of *Show*. `WDX_SOFT_PLACE`, an
// `x,y,z`, puts that effect's place on the body's face farthest that way.
// `WDX_SOFT_KICK` picks the body's first kick, so the panel shows it.
// `WDX_SOFT_ADD` opens the panel's *Add effect* menu, as the ribbon's button does.
// `WDX_SOFT_BAKE` bakes that animation first, and `WDX_SOFT_ANIMATIONS` then
// shows it in the Animations workspace, where a baked clip draws through its
// lumps' tracks: the same frame as the tool's own. `WDX_SOFT_PREVIEW` shows
// it in Preview, where the model plays by itself. `WDX_SOFT_SIMULATE` shows
// it in Physics ▸ Simulate, whose strip has the *Soft bodies* rows.
// `WDX_SOFT_BONES` confirms *Make the lumps real bones* last. `-soft-open` is
// the tool on the document as its file came, no body made here: it takes
// `WDX_SOFT_CLIP`, `WDX_SOFT_MS` and `WDX_SOFT_KICK` alone.
bool ViewerUI::OpenWorkshopForShot(std::string_view panel) {
    ViewerApp& app = ctx_.app;
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Workshop);
    if (panel == "edit-workshop")
        return true;
    if (panel == "edit-workshop-rescale" || panel == "edit-workshop-rescaled") {
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::SceneRescale;
        ws.rescaleFactor = 2.0f;
        ws.rescalePreview = panel == "edit-workshop-rescale";
        app.Edit().TouchWorkshop();
        return panel != "edit-workshop-rescaled" || app.Edit().RescaleScene(2.0f);
    }
    // The Extents tool on the model's second animation, its geosets' boxes
    // shown too; `-recomputed` after Recompute, when Undo lights if it
    // changed something; `-options` measuring another way: particles and
    // ribbons counted, a tenth of padding, the first mesh ignored and the
    // first animation left out of the model's box.
    if (panel == "edit-workshop-extents" || panel == "edit-workshop-extents-recomputed" ||
        panel == "edit-workshop-extents-options") {
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::Extents;
        ws.extents.showGeosets = panel != "edit-workshop-extents-options";
        if (app.Playback().SequenceNames().size() > 1)
            app.Playback().SelectSequence(1);
        if (panel == "edit-workshop-extents-options") {
            edit::EditSession* session = app.Edit().Session();
            edit::ExtentOptions& options = edit::SessionExtentOptions(*session);
            options.particles = options.ribbons = true;
            options.padding = 10.0f;
            options.ignoredMeshes = {0};
            const std::vector<u32> clips =
                edit::ListTimelineClips(session->Document(), session->ModelIndex()).animations;
            if (!clips.empty())
                options.excludedClips = {clips.front()};
            ws.extents.openIgnored = true;
            ++ws.extents.serial;
        }
        if (panel == "edit-workshop-extents-recomputed") {
            app.Edit().RecomputeExtents();
            ws.extents.status = app.Edit().Status();
        }
        return true;
    }
    if (panel == "edit-workshop-tools") {
        app.Edit().Workshop().tool = WorkshopState::Tool::SceneRescale;
        ribbon_.HoldPopupOpen("##workshoptools");
        return true;
    }
    // Pose Stages after *Add IK from rig*, the first stage's form under the
    // list: no shot of a rig that names no arm or leg.
    if (panel == "edit-workshop-stages") {
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        app.Edit().Workshop().tool = WorkshopState::Tool::PoseStages;
        const u32 model = session->ModelIndex();
        session->Commit(edit::AddIkFromRig(session->Document(), model, i18n::tr("stages.goal")));
        return !session->Document().models[model].poseStages.empty();
    }
    // Reduce Keys as it opens: the panel starts the reduction itself, and the
    // shot's settle waits for the task.
    if (panel == "edit-workshop-reduce") {
        app.Edit().Workshop().tool = WorkshopState::Tool::ReduceKeys;
        return true;
    }
    // Reduce Bones the same way, its finding started by the panel.
    if (panel == "edit-workshop-reduce-bones") {
        app.Edit().Workshop().tool = WorkshopState::Tool::ReduceBones;
        return true;
    }
    if (panel.rfind("edit-workshop-soft", 0) == 0) {
        namespace wem = ::whiteout::models::wem;
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::SoftBody;
        edit::EditSession* session = app.Edit().Session();
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        if (panel == "edit-workshop-soft-open") {
            if (const char* clip = std::getenv("WDX_SOFT_CLIP"))
                for (const u32 c : edit::SoftClips(session->Document(), session->ModelIndex()))
                    if (session->Document().clips[c].name == clip)
                        ws.soft.clip = c;
            if (const char* ms = std::getenv("WDX_SOFT_MS"))
                ws.soft.ms = static_cast<u32>(std::strtoul(ms, nullptr, 10));
            // A kick is of a picked body: the first, as the tool opens on.
            if (std::getenv("WDX_SOFT_KICK") != nullptr && !model.physics.soft.empty()) {
                const wem::SoftBody& body = model.physics.soft.front();
                if (const std::vector<edit::SoftKick> kicks = edit::SoftKicksOf(body); !kicks.empty()) {
                    ws.soft.body = body.id;
                    ws.soft.kick = kicks.front().id;
                }
            }
            return true;
        }
        const char* named = std::getenv("WDX_SOFT_REGION");
        const std::string_view asked = named ? named : "";
        // A comma list after the colon.
        const auto listed = [&](std::string_view prefix) {
            std::vector<std::string> items;
            if (asked.rfind(prefix, 0) != 0)
                return items;
            std::string_view rest = asked.substr(prefix.size());
            while (!rest.empty()) {
                const std::size_t comma = rest.find(',');
                items.emplace_back(rest.substr(0, comma));
                rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
            }
            return items;
        };
        if (asked == "model") {
            softOverlay_.ChooseModel(*session);
        } else if (const std::vector<std::string> slots = listed("material:"); !slots.empty()) {
            std::vector<u32> picked;
            for (u32 s = 0; s < model.materialSlots.size(); ++s)
                if (std::find(slots.begin(), slots.end(), model.materialSlots[s]) != slots.end())
                    picked.push_back(s);
            softOverlay_.ChooseMaterials(*session, picked, false);
        } else {
            std::vector<u32> meshes;
            for (const std::string& item : listed("mesh:"))
                meshes.push_back(static_cast<u32>(std::strtoul(item.c_str(), nullptr, 10)));
            if (meshes.empty()) {
                u32 most = 0;
                for (u32 m = 0; m < model.meshes.size(); ++m)
                    if (const u32 triangles = edit::TriangleCount(model.meshes[m]); triangles > most) {
                        most = triangles;
                        meshes = {m};
                    }
            }
            softOverlay_.ChooseMeshes(*session, meshes, false);
        }
        const std::vector<wem::SoftMeshPoints> region = softOverlay_.Chosen(*session);
        if (region.empty())
            return false;
        softOverlay_.FrameRegion();
        if (panel == "edit-workshop-soft-choose") {
            ws.soft.choosing = true;
            return true;
        }
        if (panel == "edit-workshop-soft-none") {
            softOverlay_.Command(*session, edit::ElementCommand::None);
            return true;
        }
        if (edit::CanMakeSoft(session->Document(), session->ModelIndex(), region) != nullptr)
            return false;
        edit::SoftMakeOptions options;
        options.detail = edit::ProposedSoftDetail(
            wem::CountSoftRegion(model, region, edit::SoftTargetOf(session->Profile()).cap));
        options.insideFound = true;
        u32 made = 0;
        if (!session->Commit(edit::MakeSoft(session->Document(), session->ModelIndex(), session->Profile(), region,
                                            options, &made)))
            return false;
        softOverlay_.Command(*session, edit::ElementCommand::None);
        ws.soft.body = made;
        using Show = WorkshopState::Soft;
        ws.soft.show = panel == "edit-workshop-soft-rest"     ? 0
                       : panel == "edit-workshop-soft-lanes"  ? Show::Lumps | Show::Lanes
                       : panel == "edit-workshop-soft-inside" ? Show::Lumps | Show::Softness | Show::Inside
                                                              : Show::Lumps | Show::Softness;
        // *Paint softness* armed for a --ui-shot-drag over the body
        // (`WDX_SOFT_BRUSH`: a mode or `as-is`, then a value, a strength and
        // a radius).
        if (const char* brush = std::getenv("WDX_SOFT_BRUSH"); brush != nullptr && *brush != 0) {
            edit::SoftState& st = session->State<edit::SoftState>();
            const std::string_view said = brush;
            const std::string_view mode = said.substr(0, said.find(','));
            st.brushMode = mode == "subtract" ? edit::SoftBrushMode::Subtract
                           : mode == "set"    ? edit::SoftBrushMode::Set
                           : mode == "smooth" ? edit::SoftBrushMode::Smooth
                           : mode == "add"    ? edit::SoftBrushMode::Add
                                              : st.brushMode;
            f32* const fields[] = {&st.brushValue, &st.brushStrength, &st.brushPixels};
            const char* at = std::strchr(brush, ',');
            for (f32* field : fields) {
                if (at == nullptr)
                    break;
                char* next = nullptr;
                const f32 read = std::strtof(at + 1, &next);
                if (next != at + 1)
                    *field = read;
                at = std::strchr(at + 1, ',');
            }
            ws.soft.painting = true;
        }
        if (panel != "edit-workshop-soft-fx")
            return true;
        // The whole body in view, with room for what the effects add to it.
        softOverlay_.FrameRegion(0.15f);
        const char* run = std::getenv("WDX_SOFT_RUN");
        std::string_view rest = run ? run : "";
        while (!rest.empty()) {
            const std::size_t cut = rest.find(";;");
            const std::string_view one = rest.substr(0, cut);
            rest = cut == std::string_view::npos ? std::string_view() : rest.substr(cut + 2);
            const std::size_t space = one.find(' ');
            const std::string name(one.substr(0, space));
            const std::string args(space == std::string_view::npos ? std::string_view("{}") : one.substr(space + 1));
            const edit::commands::CommandSpec* spec = edit::commands::Registry().Get(name);
            const ::whiteout::models::gltf::json::ParseResult parsed = ::whiteout::models::gltf::json::Parse(args);
            if (spec == nullptr || !parsed.ok()) {
                std::fprintf(stderr, "[uishot] soft: no command or bad arguments: %s %s\n", name.c_str(), args.c_str());
                return false;
            }
            // One undo step a command, as the server runs one: through the
            // registry alone, which a build without the server has too.
            edit::commands::CommandContext context{*session};
            const bool writes = !spec->hints.readOnly;
            if (writes)
                session->BeginGroup("shot: " + name);
            const edit::commands::CommandResult result = spec->run(context, *parsed.value);
            if (writes && result.ok)
                session->EndGroup();
            else if (writes)
                session->AbortGroup();
            if (!result.ok) {
                std::fprintf(stderr, "[uishot] soft: %s: %s\n", name.c_str(), result.error.c_str());
                return false;
            }
        }
        const wem::Document& document = session->Document();
        if (const char* clip = std::getenv("WDX_SOFT_CLIP")) {
            for (const u32 c : edit::SoftClips(document, session->ModelIndex()))
                if (document.clips[c].name == clip)
                    ws.soft.clip = c;
            // Not one of the model's: its own are said, so the next run can name one.
            if (ws.soft.clip == ~0u)
                for (const u32 c : edit::SoftClips(document, session->ModelIndex()))
                    std::fprintf(stderr, "[uishot] soft: clip '%s' %.3f s\n", document.clips[c].name.c_str(),
                                 static_cast<double>(document.clips[c].duration));
        }
        if (const char* ms = std::getenv("WDX_SOFT_MS"))
            ws.soft.ms = static_cast<u32>(std::strtoul(ms, nullptr, 10));
        if (const char* show = std::getenv("WDX_SOFT_SHOW"))
            ws.soft.show = static_cast<u8>(std::strtoul(show, nullptr, 10));
        if (std::getenv("WDX_SOFT_ADD") != nullptr)
            ws.soft.adding = true;
        if (const char* bones = std::getenv("WDX_SOFT_BONES"); bones != nullptr && *bones != 0)
            ws.soft.toBones = true;
        const wem::SoftBody* body = document.models[session->ModelIndex()].physics.softBody(made);
        if (body == nullptr || body->effects.empty())
            return true;
        ws.soft.effect = body->effects.front().id;
        if (std::getenv("WDX_SOFT_KICK") != nullptr)
            if (const std::vector<edit::SoftKick> kicks = edit::SoftKicksOf(*body); !kicks.empty())
                ws.soft.kick = kicks.front().id;
        if (const char* toward = std::getenv("WDX_SOFT_PLACE")) {
            char* next = nullptr;
            Vector3f way{0, 0, 0};
            way.x = std::strtof(toward, &next);
            way.y = std::strtof(*next == ',' ? next + 1 : next, &next);
            way.z = std::strtof(*next == ',' ? next + 1 : next, &next);
            wem::SoftPlace place;
            f32 farthest = -std::numeric_limits<f32>::max();
            for (u32 m = 0; m < model.meshes.size(); ++m) {
                const wem::Mesh& mesh = model.meshes[m];
                const std::span<const u32> bodyOf =
                    mesh.attributes.get<u32>(wem::geom::names::kSoftBody, wem::geom::Domain::Vertex);
                const std::span<const Vector3f> at =
                    mesh.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
                const wem::geom::FaceSet& faces = mesh.faceSet();
                std::size_t corner = 0;
                for (u32 f = 0; f < faces.faceCount(); corner += faces.faceValence[f], ++f) {
                    if (faces.faceValence[f] < 3)
                        continue;
                    const u32 v[3] = {faces.cornerVertex[corner], faces.cornerVertex[corner + 1],
                                      faces.cornerVertex[corner + 2]};
                    if (v[0] >= bodyOf.size() || v[1] >= bodyOf.size() || v[2] >= bodyOf.size() ||
                        bodyOf[v[0]] != made || bodyOf[v[1]] != made || bodyOf[v[2]] != made)
                        continue;
                    const f32 along = ((at[v[0]] + at[v[1]] + at[v[2]]) * (1.0f / 3.0f)).dot(way);
                    if (along > farthest) {
                        farthest = along;
                        place.mesh = m;
                        place.face = f;
                    }
                }
            }
            if (place.mesh != wem::kInvalidIndex) {
                wem::SoftEffect value = body->effects.front();
                place.weights = Vector3f{1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f};
                place.radius = value.place.radius;
                value.place = place;
                session->Commit(edit::SetSoftEffect(session->Document(), session->ModelIndex(), made, value));
            }
        }
        if (std::getenv("WDX_SOFT_BAKE") != nullptr && ws.soft.clip != ~0u) {
            app.Edit().StartBake({ws.soft.clip});
            app.Edit().WaitBakeForShot();
            const wem::Clip& clip = session->Document().clips[ws.soft.clip];
            if (!(clip.physics && clip.physics->baked)) {
                std::fprintf(stderr, "[uishot] soft: the bake did not apply\n");
                return false;
            }
            for (std::size_t i = 0; i < clip.physics->baked->softIds.size(); ++i)
                std::fprintf(stderr, "[uishot] soft: baked body %u: %u lumps, %u keys, within %.4f, follows %.1f %%\n",
                             clip.physics->baked->softIds[i], clip.physics->baked->softLumps[i],
                             clip.physics->baked->softKeys[i], static_cast<double>(clip.physics->baked->softWithin[i]),
                             static_cast<double>(clip.physics->baked->softFollows[i] * 100.0f));
        }
        if (std::getenv("WDX_SOFT_ANIMATIONS") != nullptr && ws.soft.clip != ~0u) {
            const u32 clip = ws.soft.clip, ms = ws.soft.ms;
            app.Edit().SetWorkspace(Workspace::Animations);
            app.Edit().SetTimelineClip(clip);
            app.Edit().SeekTimeline(ms);
        }
        if (std::getenv("WDX_SOFT_PREVIEW") != nullptr && ws.soft.clip != ~0u) {
            const i32 sequence = app.Documents().ActiveState().drawn->Sequence(
                session->Document(), session->ModelIndex(), session->DrawnProfile(), ws.soft.clip);
            app.Edit().SetWorkspace(Workspace::Preview);
            if (sequence >= 0)
                app.Playback().SelectSequence(sequence);
        }
        // Physics ▸ Simulate on that animation: its strip's *Soft bodies* rows.
        if (std::getenv("WDX_SOFT_SIMULATE") != nullptr && ws.soft.clip != ~0u) {
            const u32 clip = ws.soft.clip;
            app.Edit().SetWorkspace(Workspace::Physics);
            app.Edit().SetPhysicsMode(edit::PhysicsMode::Simulate);
            app.Edit().SetSimulateClip(clip);
        }
        return true;
    }
    if (panel.rfind("edit-workshop-fracture", 0) == 0) {
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::Fracture;
        const edit::EditSession* session = app.Edit().Session();
        const ::whiteout::models::wem::Model& model = session->Document().models[session->ModelIndex()];
        u32 largest = ~0u;
        u32 most = 0;
        for (u32 m = 0; m < model.meshes.size(); ++m) {
            const u32 triangles = edit::TriangleCount(model.meshes[m]);
            if (triangles > most && ::whiteout::models::wem::geom::fracture::RefuseTarget(model, m) ==
                                        ::whiteout::models::wem::geom::fracture::Refusal::None) {
                most = triangles;
                largest = m;
            }
        }
        if (largest == ~0u)
            return false;
        // Ticked once first, so the settings are this session's.
        app.Edit().WaitFracture();
        edit::FractureSettings settings = ws.fracture.settings;
        settings.targets = {{largest, 16}};
        settings.name = model.meshes[largest].name;
        Vector3f low{0, 0, 0};
        Vector3f high{0, 0, 0};
        const bool sliced = panel.rfind("edit-workshop-fracture-slice", 0) == 0;
        if (sliced && !edit::TargetBox(session->Document(), session->ModelIndex(), settings, low, high))
            return false;
        if (panel == "edit-workshop-fracture-slices") {
            // Bricks: two planes up, two across, and one that leans.
            settings.method = 1;
            const auto add = [&](const Vector3f& normal, u32 count, f32 jitter, f32 tilt) {
                for (const edit::FracturePlane& plane :
                     edit::SpreadPlanes(low, high, normal, count, jitter, tilt, settings.seed))
                    settings.planes.push_back(plane);
            };
            add({0, 0, 1}, 2, 0.0f, 0.0f);
            add({1, 0, 0}, 2, 0.0f, 0.0f);
            add({0, 1, 0}, 1, 0.5f, 0.2f);
        }
        if (panel == "edit-workshop-fracture-slice-limb" || panel == "edit-workshop-fracture-slice-skeleton") {
            // One plane of a size of its own: two thirds of the way up, over
            // the mesh's one side and a third of its width, so it cuts what it
            // holds and no more. `-skeleton` crosses all of it, and the pieces
            // keep their skin.
            settings.method = 1;
            edit::FracturePlane plane = edit::PlaneAcross(low, high, Vector3f{0, 0, 1});
            plane.centre.z = low.z + 0.66f * (high.z - low.z);
            if (panel == "edit-workshop-fracture-slice-limb") {
                plane.along = Vector3f{0, 1, 0};
                plane.centre.y = low.y + 0.15f * (high.y - low.y);
                plane.width = 0.17f * (high.y - low.y);
                plane.height = 0.6f * (high.x - low.x);
            } else {
                settings.cutSkeleton = true;
            }
            settings.planes = {plane};
        }
        if (panel == "edit-workshop-fracture-collapse" || panel == "edit-workshop-fracture-collapsed") {
            // The Collapse quick start.
            settings.push = edit::FracturePush::None;
            settings.release = edit::FractureRelease::BottomUp;
            settings.over = 1.0f;
            settings.loosen = 0.2f;
        }
        if (panel == "edit-workshop-fracture-filling" || panel == "edit-workshop-fracture-filling-cycle") {
            settings.filling = 1;
            settings.fillingUvs = 1;
        }
        app.Edit().SetFractureSettings(settings);
        app.Edit().WaitFracture();
        if (panel == "edit-workshop-fracture-exploded")
            ws.fracture.exploded = 0.5f;
        // Pulled a little apart, so the flat cuts show.
        if (sliced)
            ws.fracture.exploded = panel == "edit-workshop-fracture-slices" ? 0.3f : 0.15f;
        // The one plane picked, with the gizmo that sizes it.
        if (panel == "edit-workshop-fracture-slice-limb") {
            ws.fracture.plane = 0;
            ws.fracture.planeTool = 2;
        }
        if (panel == "edit-workshop-fracture-static") {
            app.Edit().ApplyFractureRule(edit::StayRule::Below);
            app.Edit().WaitFracture();
        }
        ws.fracture.blastShown = panel == "edit-workshop-fracture-blast" || panel == "edit-workshop-fracture-collapse";
        if (panel == "edit-workshop-fracture-simulate" || panel == "edit-workshop-fracture-collapsed") {
            ws.fracture.simulate = true;
            app.Edit().WaitFractureRecording();
            ws.fracture.playing = false;
            ws.fracture.playhead = panel == "edit-workshop-fracture-collapsed" ? 1.6f : 0.6f;
            if (!ws.fracture.recording)
                return false;
        }
        if (panel == "edit-workshop-fracture-blast")
            FractureOverlay::FrameBlast(app);
        else
            FractureOverlay::FrameTargets(app);
        if (panel == "edit-workshop-fracture-filling-cycle") {
            // Create writes the filling's material with the fracture; opened,
            // the settings name it and the draft breaks into it again; Remove
            // takes both out.
            const auto slots = [&] { return session->Document().models[session->ModelIndex()].materialSlots.size(); };
            const std::size_t before = slots();
            ws.fracture.bake = false;
            app.Edit().CommitFracture();
            if (ws.fracture.madeRig == ~0u || slots() != before + 1 || ws.fracture.settings.filling != 0 ||
                !ws.fracture.settings.insideMade)
                return false;
            app.Edit().WaitFracture();
            if (!ws.fracture.draft || !ws.fracture.draft->result.ok() ||
                ws.fracture.draft->document.models[ws.fracture.draft->model].materialSlots.size() != before + 1)
                return false;
            app.Edit().RemoveFracture();
            if (slots() != before)
                return false;
            app.Edit().WaitFracture();
            return ws.fracture.draft && ws.fracture.draft->result.ok() && ws.fracture.settings.filling == 1;
        }
        if (panel == "edit-workshop-fracture-made") {
            app.Edit().CommitFracture();
            app.Edit().WaitFractureBake();
            if (ws.fracture.madeRig == ~0u)
                return false;
            app.Edit().SetWorkspace(Workspace::Physics);
            return true;
        }
        return ws.fracture.draft && ws.fracture.draft->result.ok();
    }
    if (panel.rfind("edit-workshop-portrait", 0) == 0) {
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::Portrait;
        ws.portraitLighting = panel != "edit-workshop-portrait-unlit";
        if (panel != "edit-workshop-portrait")
            PortraitOverlay::NewCamera(app);
        // A second New Camera goes first, as the game's camera; `-other`
        // looks back through the one it displaced.
        if (panel == "edit-workshop-portrait-second" || panel == "edit-workshop-portrait-other") {
            const std::string first = ws.portraitCameraName;
            PortraitOverlay::NewCamera(app);
            if (panel == "edit-workshop-portrait-other")
                ws.portraitCameraName = first;
        }
        return true;
    }
    // The Merge Options window on the donor, at a tab: Objects with the first
    // node picked, Animations with the first use, Visibility, Summary.
    if (panel.rfind("edit-workshop-merge-options", 0) == 0) {
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::SceneMerge;
        const char* named = std::getenv("WDX_WORKSHOP_DONOR");
        const std::filesystem::path donor =
            named && *named ? FsPathFromUtf8(named) : app.Documents().ActiveState().modelPath;
        if (!app.Edit().MergeSceneModel(donor, /*quick=*/false))
            return false;
        const std::string_view tail = panel.substr(std::string_view("edit-workshop-merge-options").size());
        // The donor's first particle system, for the emitter's solo preview.
        i32 emitter = -1;
        if (const edit::DonorModel& donor = ws.mergeOptions.donor; donor.ok()) {
            const ::whiteout::models::wem::NodeTree& tree = donor.document->models[donor.model].nodes;
            for (u32 n = 0; n < tree.size() && emitter < 0; ++n)
                if (edit::FamilyOf(tree.nodes[n].kind) == edit::NodeFamily::Particles)
                    emitter = static_cast<i32>(n);
        }
        if (tail == "-anims")
            sceneMergeWindow_.ShowForShot(SceneMergeWindow::Tab::Animations, 1);
        else if (tail == "-vis")
            sceneMergeWindow_.ShowForShot(SceneMergeWindow::Tab::Visibility, 1);
        else if (tail == "-summary")
            sceneMergeWindow_.ShowForShot(SceneMergeWindow::Tab::Summary, -1);
        else if (tail == "-mesh")
            sceneMergeWindow_.ShowForShot(SceneMergeWindow::Tab::Objects, 0, /*mesh=*/true);
        else if (tail == "-emitter" && emitter >= 0)
            sceneMergeWindow_.ShowForShot(SceneMergeWindow::Tab::Objects, emitter);
        else if (tail.empty())
            sceneMergeWindow_.ShowForShot(SceneMergeWindow::Tab::Objects, 1);
        else
            return false;
        return true;
    }
    if (panel == "edit-workshop-merge" || panel == "edit-workshop-merge-placed") {
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::SceneMerge;
        const char* named = std::getenv("WDX_WORKSHOP_DONOR");
        const std::filesystem::path donor =
            named && *named ? FsPathFromUtf8(named) : app.Documents().ActiveState().modelPath;
        // Quick: merged at once on the window's defaults.
        if (!app.Edit().MergeSceneModel(donor, /*quick=*/true))
            return false;
        if (panel == "edit-workshop-merge")
            return true;
        const edit::EditSession* session = app.Edit().Session();
        const edit::SceneGroup group = edit::FindGroup(session->Document().models[session->ModelIndex()], ws.group);
        if (group.root == ::whiteout::models::wem::kInvalidNode)
            return false;
        const Vector3f origin = edit::GroupOrigin(session->Document().models[session->ModelIndex()].nodes, group.root);
        return app.Edit().PlaceSceneGroup(edit::PlacementAbout(
            origin, Vector3f{edit::EditSize(session->Document(), 120.0f), 0, 0},
            Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 3.14159265f), 0.5f));
    }
    if (panel == "edit-workshop-tracksets") {
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        app.Edit().Workshop().tool = WorkshopState::Tool::TrackSets;
        wem::Document& document = session->Document();
        const u32 model = session->ModelIndex();
        const edit::TrackSetState before = edit::CaptureTrackSets(document, model);
        const u32 set = edit::AddTrackSet(document, model, "LowerBody");
        std::vector<wem::AnimChannel> appended;
        u32 first = wem::kInvalidNode;
        const wem::NodeTree& tree = document.models[model].nodes;
        for (u32 n = 0; n < tree.size(); ++n) {
            std::string name = tree.nodes[n].name;
            for (char& c : name)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (tree.nodes[n].removed || (name.find("leg") == std::string::npos &&
                                          name.find("foot") == std::string::npos &&
                                          name.find("thigh") == std::string::npos))
                continue;
            first = std::min(first, n);
            std::vector<edit::TrackRow> rows = edit::NodeTracks(document, model, n);
            std::erase_if(rows, [](const edit::TrackRow& row) { return row.channel == edit::kNoChannel; });
            for (wem::AnimChannel& made : edit::SetTrackSetRows(document, model, set, rows, true))
                appended.push_back(std::move(made));
        }
        u32 walk = wem::kInvalidIndex;
        for (u32 c = 0; c < document.clips.size(); ++c) {
            if (document.clips[c].model != model)
                continue;
            const bool named = document.clips[c].name.rfind("Walk", 0) == 0;
            if (walk == wem::kInvalidIndex || named)
                walk = c;
            if (named)
                break;
        }
        if (walk != wem::kInvalidIndex)
            edit::SetClipTrackSet(document, model, walk, set, true, edit::ClipDefaultPriority(document, walk) + 1);
        session->Commit(edit::FinishTrackSets(document, model, before, std::move(appended)));
        if (first != wem::kInvalidNode)
            session->Selection().Set(first);
        return true;
    }
    if (panel == "edit-workshop-layers" || panel == "edit-workshop-layers-menu" ||
        panel == "edit-workshop-layers-baked") {
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        const wem::Document& document = session->Document();
        const u32 model = session->ModelIndex();
        const std::vector<u32> clips = edit::ListTimelineClips(document, model).animations;
        if (clips.size() < 2)
            return false;
        const auto named = [&](const char* prefix, u32 other) {
            for (const u32 c : clips)
                if (c != other && document.clips[c].name.rfind(prefix, 0) == 0)
                    return c;
            return clips[0] != other ? clips[0] : clips[1];
        };
        WorkshopState& ws = app.Edit().Workshop();
        ws.tool = WorkshopState::Tool::AnimLayers;
        ws.layering = {};
        ws.layering.main = edit::NewLayer(document, named("Stand", wem::kInvalidIndex));
        const u32 length = edit::ClipMs(document.clips[ws.layering.main.clip]);
        edit::AnimLayer attack = edit::NewLayer(document, named("Attack", ws.layering.main.clip));
        attack.bar.startMs = static_cast<i32>(length / 5);
        attack.bar.repeat = false;
        attack.bar.lengthMs = length / 2;
        attack.bar.blendInMs = length / 10;
        attack.bar.blendOutMs = length / 8;
        ws.layering.layers.push_back(std::move(attack));
        u32 third = wem::kInvalidIndex;
        for (const u32 c : clips)
            if (c != ws.layering.main.clip && c != ws.layering.layers[0].clip)
                third = c;
        if (third != wem::kInvalidIndex) {
            edit::AnimLayer other = edit::NewLayer(document, third);
            other.bar.startMs = static_cast<i32>(length / 3);
            other.bar.scale = 0.5f;
            other.bar.reversed = true;
            other.bar.mirrored = true;
            other.bar.repeat = true;
            other.bar.lengthMs = edit::ClipMs(document.clips[third]);
            edit::SetWeightKeys(other.weight, {{0, 0.4f}}, edit::WeightCurve::Linear);
            ws.layering.layers.push_back(std::move(other));
        }
        ws.layersSelected = 0;
        ws.layersName = ws.layering.main.name + " " + i18n::tr("layers.suffix");
        ws.layersMs = length * 2 / 5;
        ws.layersPinnedMs = ~0u;
        app.Playback().SetPaused(true);
        if (panel == "edit-workshop-layers-menu")
            layerStrip_.OpenMenuForShot(1 + static_cast<i32>(ws.layering.layers.size()));
        return panel != "edit-workshop-layers-baked" || app.Edit().BakeWorkshopLayers();
    }
    if (panel == "edit-workshop-storage-pick") {
        WorkshopPanel::PickDonorFromStorage(app);
        return true;
    }
    if (panel == "edit-workshop-storage" || panel == "edit-workshop-storage-transfer") {
        // What a double-click in the explorer hands over, through the scene's
        // own storage: the provider is borrowed, not owned.
        const char* named = std::getenv("WDX_WORKSHOP_STORAGE_DONOR");
        io::IContentProvider* provider = app.Service().Scene().ActiveContentProvider();
        if (!named || !*named || !provider)
            return false;
        // `WDX_WORKSHOP_STORAGE_GAME` (sc2, d3): another game's storage, open
        // beside the scene's as the explorer opens it.
        const std::string game = std::getenv("WDX_WORKSHOP_STORAGE_GAME") ? std::getenv("WDX_WORKSHOP_STORAGE_GAME") : "";
        std::shared_ptr<io::IContentProvider> from(std::shared_ptr<void>{}, provider);
        if (game == "sc2" || game == "d3") {
            auto own = std::make_shared<io::FileContentProvider>();
            own->SetGame(game == "sc2" ? ProductId::Sc2 : ProductId::D3);
            from = own;
        }
        if (!app.Edit().PickWorkshopDonorFromStorage(named, from))
            return false;
        if (panel != "edit-workshop-storage-transfer")
            return true;
        // `WDX_WORKSHOP_REPLACE` / `WDX_WORKSHOP_UNION`: that mode instead of Add;
        // `WDX_WORKSHOP_TWICE`: the transfer run a second time over the first.
        if (std::getenv("WDX_WORKSHOP_REPLACE"))
            app.Edit().Workshop().options.mode = edit::TransferMode::Replace;
        else if (std::getenv("WDX_WORKSHOP_UNION"))
            app.Edit().Workshop().options.mode = edit::TransferMode::Union;
        if (std::getenv("WDX_WORKSHOP_TWICE") && !app.Edit().RunWorkshopTransfer())
            return false;
        return app.Edit().RunWorkshopTransfer();
    }
    std::filesystem::path donor;
    if (panel == "edit-workshop-self") {
        donor = app.Documents().ActiveState().modelPath;
    } else if (panel == "edit-workshop-donor" || panel == "edit-workshop-transfer") {
        const char* named = std::getenv("WDX_WORKSHOP_DONOR");
        if (!named || !*named)
            return false;
        donor = FsPathFromUtf8(named);
    } else {
        return false;
    }
    if (!app.Edit().PickWorkshopDonor(donor))
        return false;
    return panel != "edit-workshop-transfer" || app.Edit().RunWorkshopTransfer();
}

bool ViewerUI::OpenPhysicsForShot(std::string_view panel) {
    ViewerApp& app = ctx_.app;
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Physics);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    const wem::PhysicsSet& physics = session->Document().models[session->ModelIndex()].physics;
    // Each shot in the mode its controls are in (EDIT_MODE_PHYSICS_MODES_PLAN.md
    // M0); a Simulate shot enters Simulate where it is set up, below.
    const auto starts = [&](std::string_view prefix) { return panel.rfind(prefix, 0) == 0; };
    if (starts("edit-physics-cloth") || panel == "edit-physics-mode-cloth")
        app.Edit().SetPhysicsMode(edit::PhysicsMode::Cloth);
    else if ((starts("edit-physics-test-") && panel != "edit-physics-test-row") || panel == "edit-physics-preview" ||
             panel == "edit-physics-rest" || panel == "edit-physics-constraint-test" ||
             panel == "edit-physics-wheel-test" || panel == "edit-physics-mode-test")
        app.Edit().SetPhysicsMode(edit::PhysicsMode::Test);
    if (panel == "edit-physics")
        return true;
    if (panel == "edit-physics-rig-tool" || panel == "edit-physics-rig-anchor") {
        // Rig (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5): -tool, the ragdoll from
        // the rig, Body lit and a shin picked, its handles and its holder's;
        // -anchor, a thigh made alone in a new ragdoll that starts always,
        // offering its anchor.
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        const auto leg = [&](wem::RigRole role) {
            for (u32 n = 0; n < model.nodes.size(); ++n)
                if (model.nodes.nodes[n].rig.role == role && model.nodes.nodes[n].rig.limb == wem::RigLimb::Leg)
                    return n;
            return wem::kInvalidNode;
        };
        if (panel == "edit-physics-rig-tool") {
            physicsRibbon_.Ragdoll();
            const u32 shin = leg(wem::RigRole::Lower);
            const wem::PhysicsBody* body = shin < model.nodes.size() ? physics.firstBodyOn(shin) : nullptr;
            if (body == nullptr)
                return false;
            session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Body, body->id});
            physicsOverlay_.Create().ArmBody(wem::PhysicsShapeKind::Capsule, session->PhysicsView());
            return true;
        }
        const u32 thigh = leg(wem::RigRole::Upper);
        if (thigh == wem::kInvalidNode)
            return false;
        session->PhysicsView().join =
            edit::PhysicsJoinTarget{edit::PhysicsJoinTarget::Kind::NewRagdoll, 0, wem::RigStart::Always};
        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Bone, thigh});
        physicsRibbon_.AddBodies();
        return physics.firstBodyOn(thigh) != nullptr;
    }
    if (starts("edit-physics-mode-") || panel == "edit-physics-test-row") {
        // Each mode on the ragdoll made from the rig, nothing picked: its ribbon
        // groups and its panel; Test's with a Report of two seconds, waited for.
        // -test-row: Rig, the row playing the first animation as it has them.
        physicsRibbon_.Ragdoll();
        session->PhysicsPicks().Clear();
        if (panel == "edit-physics-mode-test") {
            app.Edit().MeasurePhysicsTest(2.0f);
            while (app.Edit().PhysicsTestReport().running)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (panel == "edit-physics-test-row") {
            edit::PhysicsTestOptions& test = session->PhysicsView().test;
            for (u32 c = 0; c < session->Document().clips.size() && test.start != edit::PhysicsTestOptions::Start::Clip; ++c)
                if (session->Document().clips[c].model == session->ModelIndex()) {
                    test.start = edit::PhysicsTestOptions::Start::Clip;
                    test.clip = c;
                }
            test.ragdolls = edit::PhysicsTestOptions::Ragdolls::AsAnimated;
            app.Edit().SetPhysicsPreview(true);
        }
        return !physics.rigs.empty();
    }
    // Simulate (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §3): the ragdoll, its first
    // body picked, over the first Death clip, which drops it On death; with
    // none (Kael'thas has none), over the first clip played once, the ragdoll
    // made Always so it runs there.
    if (panel.rfind("edit-physics-simulate", 0) == 0) {
        const wem::Document& document = session->Document();
        // WDX_SIM_CLIP names the animation instead, by how its name starts, on
        // the model as its file holds it: no ragdoll made, nothing picked.
        if (const char* named = std::getenv("WDX_SIM_CLIP"); named && *named) {
            for (const u32 c : edit::ListTimelineClips(document, session->ModelIndex()).animations) {
                if (document.clips[c].name.rfind(named, 0) != 0)
                    continue;
                app.Edit().SetPhysicsMode(edit::PhysicsMode::Simulate);
                app.Edit().SetSimulateClip(c);
                physicsPanel_.ShowTab(PhysicsPanel::Tab::Clip);
                return true;
            }
            return false;
        }
        physicsRibbon_.Ragdoll();
        u32 death = wem::kInvalidIndex, once = wem::kInvalidIndex;
        for (u32 c = 0; c < document.clips.size(); ++c) {
            if (document.clips[c].model != session->ModelIndex())
                continue;
            if (death == wem::kInvalidIndex && wem::BaseSequenceName(document.clips[c].name).rfind("Death", 0) == 0)
                death = c;
            if (once == wem::kInvalidIndex && !wem::BakeLoops(document.clips[c]))
                once = c;
        }
        if (physics.rigs.empty() || physics.bodies.empty() || (death == wem::kInvalidIndex && once == wem::kInvalidIndex))
            return false;
        if (death == wem::kInvalidIndex) {
            wem::PhysicsRig rig = physics.rigs.front();
            rig.start = wem::RigStart::Always;
            session->Commit(edit::SetRig(session->Document(), session->ModelIndex(), rig));
        }
        app.Edit().SetPhysicsMode(edit::PhysicsMode::Simulate);
        app.Edit().SetSimulateClip(death != wem::kInvalidIndex ? death : once);
        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Body, physics.bodies.front().id});
        physicsPanel_.ShowTab(panel == "edit-physics-simulate" || panel == "edit-physics-simulate-keyed"
                                  ? PhysicsPanel::Tab::Edit
                                  : PhysicsPanel::Tab::Clip);
        return true;
    }
    // The inspector is the Edit tab's.
    if (panel != "edit-physics-list" && panel != "edit-physics-create-armed" && panel != "edit-physics-create-drawing" &&
        panel != "edit-physics-ragdoll-planned" && panel != "edit-physics-test-drop" &&
        panel != "edit-physics-create-force" && panel != "edit-physics-test-wind" &&
        panel != "edit-physics-cloth-choose" && panel.rfind("edit-physics-wheel", 0) != 0)
        physicsPanel_.ShowTab(PhysicsPanel::Tab::Edit);
    if (panel.rfind("edit-physics-wheel", 0) == 0 && panel != "edit-physics-wheel-test" &&
        panel != "edit-physics-wheel-cloth" && panel != "edit-physics-wheel-collider") {
        // A ragdoll, and the pick each ring opens on (R§9.3).
        physicsRibbon_.Ragdoll();
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        edit::PhysicsSelection& picks = session->PhysicsPicks();
        picks.Clear();
        if (panel == "edit-physics-wheel-bone" || panel == "edit-physics-wheel-body") {
            const wem::PhysicsBody* body = model.physics.bodies.empty() ? nullptr : &model.physics.bodies.back();
            if (body == nullptr)
                return false;
            picks.Set(panel == "edit-physics-wheel-bone" ? edit::PhysicsPick{edit::PhysicsPick::Kind::Bone, body->node}
                                                         : edit::PhysicsPick{edit::PhysicsPick::Kind::Body, body->id});
        } else if (panel == "edit-physics-wheel-joint") {
            if (model.physics.joints.empty())
                return false;
            picks.Set({edit::PhysicsPick::Kind::Joint, model.physics.joints.back().id});
        } else if (panel != "edit-physics-wheel-empty") {
            return false;
        }
        physicsWheel_.HoldOpenForShot();
        return true;
    }
    if (panel == "edit-physics-test-drop" || panel == "edit-physics-wheel-test") {
        // The ragdoll dropped from 50 and tilted, playing (R§14); the wheel's
        // Test ring over it.
        physicsRibbon_.Ragdoll();
        edit::PhysicsTestOptions& test = session->PhysicsView().test;
        test.drop = 50.0f;
        test.tiltX = 30.0f;
        session->PhysicsPicks().Clear();
        app.Edit().ResetPhysicsPreview();
        app.Edit().SetPhysicsPreview(true);
        if (panel == "edit-physics-wheel-test")
            physicsWheel_.HoldOpenForShot();
        return true;
    }
    if (panel == "edit-physics-limit-readout") {
        // The ragdoll and a hinge picked: the script drags its Closes handle,
        // measured on the still, for the readout beside it (R§12.3).
        physicsRibbon_.Ragdoll();
        const wem::PhysicsSet& made = session->Document().models[session->ModelIndex()].physics;
        const auto hinge = std::find_if(made.joints.begin(), made.joints.end(), [](const wem::PhysicsJoint& j) {
            return j.kind == wem::JointKind::Revolute && j.limitEnabled;
        });
        if (hinge == made.joints.end())
            return false;
        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Joint, hinge->id});
        return true;
    }
    if (panel == "edit-physics-cloth-choose" || panel == "edit-physics-cloth-made" ||
        panel == "edit-physics-cloth-test" || panel.rfind("edit-physics-cloth-sim", 0) == 0 ||
        panel == "edit-physics-cloth-baked") {
        // The faces of the bones whose name holds WDX_CLOTH_BONE ("loin": the
        // Footman's loincloth), chosen by bone; made a cloth and picked for
        // -made (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §4.2, §6.1).
        const char* named = std::getenv("WDX_CLOTH_BONE");
        std::string part = named && *named ? named : "loin";
        for (char& c : part)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        std::vector<u32> bones;
        for (u32 n = 0; n < model.nodes.size(); ++n) {
            std::string name = model.nodes.nodes[n].name;
            for (char& c : name)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (model.nodes.nodes[n].kind == wem::NodeKind::Bone && name.find(part) != std::string::npos)
                bones.push_back(n);
        }
        if (bones.empty())
            return false;
        physicsRibbon_.ChooseFaces();
        physicsOverlay_.Faces().ByBone(*session, bones, false);
        if (panel != "edit-physics-cloth-choose") {
            physicsRibbon_.MakeCloth();
            if (physics.cloths.empty())
                return false;
        }
        // Simulate over a walk, so the cloth swings; its *Active* row picked,
        // or with -clip the Clip tab's prediction of its bake; -baked bakes it
        // in full detail.
        if (panel.rfind("edit-physics-cloth-sim", 0) == 0 || panel == "edit-physics-cloth-baked") {
            const wem::Document& document = session->Document();
            u32 walk = wem::kInvalidIndex, first = wem::kInvalidIndex;
            for (u32 c = 0; c < document.clips.size(); ++c) {
                if (document.clips[c].model != session->ModelIndex())
                    continue;
                std::string name = document.clips[c].name;
                for (char& ch : name)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (first == wem::kInvalidIndex)
                    first = c;
                if (walk == wem::kInvalidIndex && name.find("walk") != std::string::npos)
                    walk = c;
            }
            if (walk == wem::kInvalidIndex)
                walk = first;
            if (walk == wem::kInvalidIndex)
                return false;
            app.Edit().SetPhysicsMode(edit::PhysicsMode::Simulate);
            app.Edit().SetSimulateClip(walk);
            session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Cloth, physics.cloths.front().id});
            physicsPanel_.ShowTab(panel == "edit-physics-cloth-sim-clip" || panel == "edit-physics-cloth-baked"
                                      ? PhysicsPanel::Tab::Clip
                                      : PhysicsPanel::Tab::Edit);
            if (panel == "edit-physics-cloth-baked") {
                wem::Cloth full = physics.cloths.front();
                if (full.recipe)
                    full.recipe->bakeInto = wem::ClothBakeInto::FullDetail;
                session->Commit(edit::SetCloth(session->Document(), session->ModelIndex(), full));
            }
        }
        // In a steady wind, so the drape shows it moves.
        if (panel == "edit-physics-cloth-test") {
            session->PhysicsView().test.wind = true;
            session->PhysicsView().test.windStrength = 0.3f;
            app.Edit().ResetPhysicsPreview();
            app.Edit().SetPhysicsPreview(true);
        }
        return true;
    }
    if (panel == "edit-physics-cloth-menu") {
        // Cloth ▾, held open: its commands and the Targets moved into it (R§10).
        ui::HoldGroupOpen(i18n::tr("ribbon.group.physics_cloth"));
        return true;
    }
    if (panel == "edit-physics-problems") {
        // The ragdoll, a hinge of it let turn freely, nothing picked: the Edit
        // tab's Problems, and the count on the list button (R§15).
        physicsRibbon_.Ragdoll();
        const wem::PhysicsSet& made = session->Document().models[session->ModelIndex()].physics;
        const auto hinge = std::find_if(made.joints.begin(), made.joints.end(), [](const wem::PhysicsJoint& j) {
            return j.kind == wem::JointKind::Revolute;
        });
        if (hinge == made.joints.end())
            return false;
        const u32 id = hinge->id;
        session->Commit(edit::ApplyRangeTo(session->Document(), session->ModelIndex(), {&id, 1}, edit::RangePreset::Free));
        session->PhysicsPicks().Clear();
        return true;
    }
    if (panel == "edit-physics-body" || panel == "edit-physics-joint-arrows") {
        // The ragdoll, and in the Edit tab a torso body, or a cone-twist with
        // its three arrows (R§11.2, §12.2).
        physicsRibbon_.Ragdoll();
        const wem::PhysicsSet& made = session->Document().models[session->ModelIndex()].physics;
        if (panel == "edit-physics-body") {
            if (made.bodies.size() < 2)
                return false;
            session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Body, made.bodies[1].id});
            return true;
        }
        const auto cone = std::find_if(made.joints.begin(), made.joints.end(), [](const wem::PhysicsJoint& j) {
            return j.kind == wem::JointKind::ConeTwist;
        });
        if (cone == made.joints.end())
            return false;
        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Joint, cone->id});
        return true;
    }
    if (panel == "edit-physics-ragdoll-planned") {
        // A new ragdoll planned over the figure: its ghosts and its line.
        session->PhysicsView().ragdoll = 0;
        session->PhysicsPicks().SetAll(edit::PointPicks(
            edit::SelectFigure(session->Document().models[session->ModelIndex()], wem::RagdollRecipe{})));
        physicsPanel_.ShowTab(PhysicsPanel::Tab::Ragdoll);
        return true;
    }
    if (panel == "edit-physics-force-field") {
        // The ragdoll, and a radial field drawn at the first spine bone,
        // picked: its sphere and arrows, and its inspector (R§25.3).
        physicsRibbon_.Ragdoll();
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        u32 bone = wem::kInvalidNode;
        for (u32 n = 0; n < model.nodes.size() && bone == wem::kInvalidNode; ++n)
            if (model.nodes.nodes[n].rig.role == wem::RigRole::Spine)
                bone = n;
        if (bone == wem::kInvalidNode)
            return false;
        const Vector3f at = edit::fit::PivotOf(model.nodes, bone);
        edit::PhysicsSteps steps;
        steps.normal = Vector3f{1, 0, 0};
        steps.points = {at + Vector3f{30, 0, 0}, at + Vector3f{30, 0, 40}};
        const std::optional<wem::ForceFieldPayload> field = edit::ForceFromSteps(
            model.nodes, bone,
            edit::NewForceField(wem::ForceKind::Radial, wem::ForceVolume::Sphere, edit::OneG(session->Document()),
                                edit::EditSize(session->Document(), 1.0f)),
            steps);
        u32 node = wem::kInvalidNode;
        if (!field || !session->Commit(edit::AddForceField(session->Document(), session->ModelIndex(), bone, *field,
                                                           &node)))
            return false;
        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Force, node});
        return true;
    }
    if (panel == "edit-physics-create-force") {
        // A directional field armed, the Create tab at Forces: the hint
        // under the pointer (R§25.3).
        physicsOverlay_.Create().ArmForce(wem::ForceKind::Directional, wem::ForceVolume::Sphere,
                                          session->PhysicsView());
        return true;
    }
    if (panel == "edit-physics-world-menu") {
        // Test's World ▾, held open: the wind's and the blast's settings
        // (R§25.4), out of its group should that fold.
        app.Edit().SetPhysicsMode(edit::PhysicsMode::Test);
        session->PhysicsView().test.wind = true;
        ui::HoldGroupOpen(i18n::tr("physics.test.world"));
        physicsRibbon_.HoldWorldOpenForShot();
        return true;
    }
    if (panel == "edit-physics-test-wind") {
        // The ragdoll falling in a steady wind along +X, a second and a half
        // in: the wind's arrows over it, and the fall pushed along (R§25.4).
        physicsRibbon_.Ragdoll();
        edit::PhysicsTestOptions& test = session->PhysicsView().test;
        test.wind = true;
        test.windHeading = 0.0f;
        test.gusts = 0.0f;
        session->PhysicsPicks().Clear();
        app.Edit().ResetPhysicsPreview();
        app.Edit().SetPhysicsPreview(true);
        return true;
    }
    if (panel == "edit-physics-hull-handles") {
        // A hull drawn by hand on the first spine bone, picked:
        // its eight points, each a handle (R§24.2).
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        u32 bone = wem::kInvalidNode;
        for (u32 n = 0; n < model.nodes.size() && bone == wem::kInvalidNode; ++n)
            if (model.nodes.nodes[n].rig.role == wem::RigRole::Spine)
                bone = n;
        if (bone == wem::kInvalidNode)
            return false;
        const Vector3f at = edit::fit::PivotOf(model.nodes, bone);
        edit::PhysicsSteps steps;
        steps.normal = Vector3f{1, 0, 0};
        steps.points = {at + Vector3f{0, -12, -10}, at + Vector3f{0, 12, 10}, at + Vector3f{16, 12, 10}};
        std::vector<u32> made;
        if (!session->Commit(edit::BodyFromSteps(session->Document(), session->ModelIndex(), bone,
                                                 wem::PhysicsShapeKind::ConvexHull, steps, {}, true, &made)) ||
            made.empty())
            return false;
        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Body, made.front()});
        return true;
    }
    if (panel == "edit-physics-create-armed" || panel == "edit-physics-create-drawing") {
        // A capsule armed, drawn by hand: the hint under the pointer, or
        // with a drag held, its ghost from the press (R§7.3, §24.1).
        physicsOverlay_.Create().ArmBody(wem::PhysicsShapeKind::Capsule, session->PhysicsView());
        return true;
    }
    if (panel == "edit-physics-constraint" || panel == "edit-physics-constraint-test") {
        // The constraint the Animations shot plays, at rest and in the Test.
        if (!ConstrainForShot(*session))
            return false;
        if (panel == "edit-physics-constraint-test") {
            physicsRibbon_.Ragdoll();
            app.Edit().SetPhysicsPreview(true);
        }
        return true;
    }
    if (panel == "edit-physics-ragdoll" || panel == "edit-physics-preview" || panel == "edit-physics-rest") {
        physicsRibbon_.Ragdoll();
        if (panel != "edit-physics-ragdoll")
            app.Edit().SetPhysicsPreview(true);
        return !physics.rigs.empty();
    }
    if (panel == "edit-physics-list") {
        // The ragdoll in the list, nothing picked in the view, a forearm staged.
        physicsRibbon_.Ragdoll();
        session->PhysicsPicks().Clear();
        physicsList_.Open();
        return !physics.rigs.empty();
    }
    if (panel == "edit-physics-joint") {
        // A body on an arm's upper and lower bones, which Add Body joins by a
        // hinge, picked with its handles and its inspector.
        const wem::NodeTree& tree = session->Document().models[session->ModelIndex()].nodes;
        edit::PhysicsSelection& picks = session->PhysicsPicks();
        for (u32 n = 0; n < tree.size() && picks.Empty(); ++n) {
            if (tree.nodes[n].rig.role != wem::RigRole::Lower || tree.nodes[n].rig.limb != wem::RigLimb::Arm)
                continue;
            for (u32 up = tree.nodes[n].parent; up < tree.size(); up = tree.nodes[up].parent)
                if (tree.nodes[up].rig.role == wem::RigRole::Upper) {
                    picks.Set({edit::PhysicsPick::Kind::Bone, up});
                    picks.Add({edit::PhysicsPick::Kind::Bone, n});
                    break;
                }
        }
        physicsRibbon_.AddBodies();
        const auto hinge = std::find_if(physics.joints.begin(), physics.joints.end(), [](const wem::PhysicsJoint& j) {
            return j.kind == wem::JointKind::Revolute;
        });
        if (hinge == physics.joints.end())
            return false;
        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Joint, hinge->id});
        session->Gizmo().tool = edit::TransformTool::Rotate;
        return true;
    }
    if (panel == "edit-physics-cloth" || starts("edit-physics-cloth-step-") || panel == "edit-physics-cloth-file" ||
        panel == "edit-physics-wheel-cloth" || panel == "edit-physics-wheel-collider") {
        // The first section that can be cloth, made cloth and left picked; a
        // step shot opens its step (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §6.3),
        // -file takes its recipe away as a shipped cape has none, and the
        // wheel's two hold the cloth's ring, or a collider's, open.
        wem::Document& document = session->Document();
        const u32 index = session->ModelIndex();
        const wem::Model& model = document.models[index];
        for (u32 m = 0; m < model.meshes.size() && physics.cloths.empty(); ++m)
            for (u32 s = 0; s < model.meshes[m].sections.size(); ++s)
                if (edit::CanMakeCloth(document, index, m, s) == nullptr) {
                    std::vector<u32> made;
                    if (session->Commit(edit::MakeCloth(document, index, m, s, &made)) && !made.empty())
                        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Cloth, made.front()});
                    break;
                }
        if (physics.cloths.empty())
            return false;
        if (panel == "edit-physics-cloth")
            return true;
        app.Edit().SetPhysicsMode(edit::PhysicsMode::Cloth);
        // A capsule on the bone the cloth hangs from, else the first bone below
        // the root, for Collide's checklist and the collider's ring.
        if (panel == "edit-physics-cloth-step-collide" || panel == "edit-physics-wheel-collider") {
            u32 bone = edit::ClothCountsOf(model, physics.cloths.front()).hangsFrom;
            for (u32 n = 0; bone >= model.nodes.size() && n < model.nodes.size(); ++n)
                if (model.nodes.nodes[n].kind == wem::NodeKind::Bone && model.nodes.nodes[n].parent < model.nodes.size())
                    bone = n;
            std::vector<u32> made;
            const u32 nodes[1] = {bone};
            if (!session->Commit(edit::AddColliders(document, index, nodes, &made)) || made.empty())
                return false;
            if (panel == "edit-physics-wheel-collider")
                session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Collider, made.front()});
        }
        if (panel == "edit-physics-cloth-file") {
            wem::Cloth shipped = physics.cloths.front();
            shipped.recipe.reset();
            session->Commit(edit::SetCloth(document, index, shipped));
        }
        constexpr std::pair<std::string_view, edit::ClothStep> kSteps[] = {
            {"edit-physics-cloth-step-faces", edit::ClothStep::Faces},
            {"edit-physics-cloth-step-hang", edit::ClothStep::Hang},
            {"edit-physics-cloth-step-collide", edit::ClothStep::Collide},
            {"edit-physics-cloth-step-feel", edit::ClothStep::Feel},
        };
        for (const auto& [name, step] : kSteps)
            if (panel == name)
                physicsPanel_.Cloth().OpenStep(*session, step);
        if (starts("edit-physics-wheel-"))
            physicsWheel_.HoldOpenForShot();
        return true;
    }
    return false;
}

bool ViewerUI::OpenProfilesForShot(std::string_view panel) {
    ViewerApp& app = ctx_.app;
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Profiles);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    const wem::ProfileId active = session->Profile();
    if (panel == "edit-profiles")
        return true;
    if (panel == "edit-profiles-add") {
        ribbon_.HoldPopupOpen("##profileadd");
        return true;
    }
    if (panel == "edit-profiles-cross") {
        const wem::ProfileId profile = wem::IsWc3(active) ? wem::ProfileId::Sc2 : wem::ProfileId::Wc3Reforged;
        profilePanel_.Select(profile);
        profilePanel_.RequestAdd(profile, active);
        return true;
    }
    if (panel == "edit-profiles-generic") {
        profilePanel_.Select(wem::ProfileId::Generic);
        return app.Edit().AddProfile(wem::ProfileId::Generic, active);
    }
    if (panel == "edit-profiles-generic-only") {
        profilePanel_.Select(wem::ProfileId::Generic);
        if (!session->Document().carries(wem::ProfileId::Generic) &&
            !app.Edit().AddProfile(wem::ProfileId::Generic, active))
            return false;
        if (!app.Edit().ActivateProfile(wem::ProfileId::Generic))
            return false;
        for (const wem::ProfileId wc3 :
             {wem::ProfileId::Wc3Classic, wem::ProfileId::Wc3Reforged, wem::ProfileId::Wc3Definitive})
            if (session->Document().carries(wc3) && !app.Edit().RemoveProfile(wc3))
                return false;
        // Delete leaves the rebuild to the next tick, which a shot does not run.
        return app.Edit().Apply();
    }
    // Convert's: the HD set under the other name, selected. A classic model
    // has none to rename, and shows the row it would be on.
    if (panel == "edit-profiles-definitive") {
        const wem::ProfileId to = active == wem::ProfileId::Wc3Definitive ? wem::ProfileId::Wc3Reforged
                                                                          : wem::ProfileId::Wc3Definitive;
        profilePanel_.Select(to);
        if (edit::CanConvertProfile(session->Document(), to) != edit::ProfileRefusal::None)
            return true;
        return app.Edit().ConvertProfile(to);
    }
    const wem::ProfileId other = wem::IsWc3Hd(active) ? wem::ProfileId::Wc3Classic : wem::ProfileId::Wc3Reforged;
    if (panel == "edit-profiles-switch") {
        if (!session->Document().carries(other) && !app.Edit().AddProfile(other, active))
            return false;
        profilePanel_.Select(other);
        return app.Edit().ActivateProfile(other);
    }
    if (panel == "edit-profiles-deleted") {
        profilePanel_.Select(other);
        return app.Edit().RemoveProfile(other);
    }
    return false;
}

// The Mesh workspace (EDIT_MODE_MESH_DESIGN.md §14, G20). The harness has no
// pointer, so the selection and the hover are set here. `edit-mesh` — and
// `-hd` on a Reforged model, `-wire` in Wireframe — selects the biggest mesh
// the view draws at rest and hovers the next; `-multi` selects three, wearing
// different materials where the model has them; `-hidden` draws the meshes
// the model hides as ghosts, first hiding the biggest when it hides none;
// `-merge` opens the popup over the first two meshes Merge accepts, preferring
// two it has something to say about.
bool ViewerUI::OpenMeshForShot(std::string_view panel) {
    ViewerApp& app = ctx_.app;
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Mesh);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    const u32 model = session->ModelIndex();
    const wem::Model& source = session->Document().models[model];
    // Every mesh (a document holds LOD 0 alone), and of those the ones the view
    // draws at rest, biggest first.
    std::vector<u32> shown;
    std::vector<u32> drawn;
    for (u32 m = 0; m < source.meshes.size(); ++m) {
        shown.push_back(m);
        if (edit::MeshDrawnAtRest(source, m, session->Profile()))
            drawn.push_back(m);
    }
    std::stable_sort(drawn.begin(), drawn.end(), [&](u32 a, u32 b) {
        return source.meshes[a].faceCount() > source.meshes[b].faceCount();
    });
    if (drawn.empty())
        return false;
    edit::MeshSelection& picks = session->MeshPicks();

    // A mesh left out of the drawn profile: its row greyed and out of reach,
    // and the picked one's Profiles boxes, the other Warcraft III profile
    // added so there are two. `-off` is the same, for a click on the drawn
    // profile's box: the pick leaves the profile under the form showing it.
    if (panel == "edit-mesh-mask" || panel == "edit-mesh-mask-off") {
        if (drawn.size() < 2 || !AddSiblingProfileForShot(*session))
            return false;
        const wem::ProfileMask bits = edit::ProfileMaskBits(session->Document(), session->Profile()) |
                                      wem::ProfileBit(session->DrawnProfile());
        const std::vector<u32> out = {drawn[1]};
        if (!session->Commit(edit::SetMeshProfiles(session->Document(), model, out, bits, false)))
            return false;
        meshPanel_.SelectForShot({drawn.front()});
        return app.Edit().Apply();
    }
    // A material in one profile (§6.1): the other Warcraft III profile added,
    // a second material made, and the picked mesh wearing it there alone, so
    // the form's two rows read differently.
    if (panel == "edit-mesh-material-profile") {
        const wem::ProfileId other = session->Profile() == wem::ProfileId::Wc3Classic ? wem::ProfileId::Wc3Reforged
                                                                                      : wem::ProfileId::Wc3Classic;
        if (!AddSiblingProfileForShot(*session) || !session->Document().carries(other))
            return false;
        edit::MaterialAddEdit made = edit::AddMaterial(session->Document(), model, 0);
        const u32 slot = made.slot;
        if (!session->Commit(std::move(made)))
            return false;
        std::vector<edit::SectionRef> sections;
        for (u32 s = 0; s < source.meshes[drawn.front()].sections.size(); ++s)
            sections.push_back({drawn.front(), s});
        session->BeginGroup("material in one profile");
        for (edit::ProfileMaterialEdit& one :
             edit::SetSectionMaterialsIn(session->Document(), model, sections, other, slot)) {
            session->Commit(std::move(one.own));
            session->Commit(std::move(one.block));
            session->Commit(std::move(one.sections));
        }
        session->EndGroup();
        meshPanel_.SelectForShot({drawn.front()});
        return app.Edit().Apply();
    }
    if (panel == "edit-mesh-hidden") {
        session->MeshView().hiddenMeshes = true;
        if (drawn.size() == shown.size()) {
            wem::Model& target = session->Document().models[model];
            const std::vector<u32> biggest = {drawn.front()};
            auto before = edit::CaptureMeshPropsOf(target, biggest);
            edit::WriteMeshProps(target, biggest, [](edit::MeshProps& p) { p.tint.hidden = true; });
            if (!session->Commit(edit::MakeMeshPropsEdit(target, std::move(before))))
                return false;
            // The shot harness settles at dt = 0, so Edit Mode's auto-rebuild
            // timer never reaches its delay and the capture would sit over the
            // actor this commit just made stale — drawn, where the ghosts this
            // shot is for want it hidden. Apply what a quarter second would.
            return app.Edit().Apply();
        }
        return true;
    }
    if (panel == "edit-mesh-multi") {
        std::vector<u32> three;
        std::vector<u32> slots;
        const auto slotOf = [&](u32 m) {
            return source.meshes[m].sections.empty() ? 0u : source.meshes[m].sections.front().materialSlot;
        };
        for (const u32 m : drawn) {
            if (three.size() < 3 && std::find(slots.begin(), slots.end(), slotOf(m)) == slots.end()) {
                three.push_back(m);
                slots.push_back(slotOf(m));
            }
        }
        for (const u32 m : drawn)
            if (three.size() < 3 && std::find(three.begin(), three.end(), m) == three.end())
                three.push_back(m);
        if (three.size() < 3)
            return false;
        meshPanel_.SelectForShot(three);
        return true;
    }
    // The panel's Create tab (§3.16): the five primitives and the shape they
    // are made with, at the Mesh level, where Create makes a new mesh.
    if (panel == "edit-mesh-create") {
        session->SetLevel(edit::MeshLevel::Mesh);
        meshPanel_.OpenCreateForShot();
        return true;
    }
    // The element levels (EDIT_MODE_MODELLING_PLAN.md MV0, MV1): the level's
    // chrome, every drawn mesh offered, and a loop selected once the views
    // are up.
    constexpr std::pair<std::string_view, edit::MeshLevel> kLevelShots[] = {
        {"edit-mesh-vertex", edit::MeshLevel::Vertex},
        {"edit-mesh-edge", edit::MeshLevel::Edge},
        {"edit-mesh-border", edit::MeshLevel::Border},
        {"edit-mesh-polygon", edit::MeshLevel::Polygon},
        // Fast Extrude's two (§5.3): the Polygon level's loop, and nothing
        // started -- `--ui-shot-hold shift` and a drag on the gizmo's arrow do
        // the rest, mid-flight and then dropped. A picture of these with a
        // caddy in it is the Shift-drag having gone back to the amount tool.
        {"edit-mesh-extrude-fast", edit::MeshLevel::Polygon},
        {"edit-mesh-extrude-fast-drop", edit::MeshLevel::Polygon},
    };
    for (const auto& [name, level] : kLevelShots) {
        if (panel == name) {
            session->SetLevel(level);
            picks.Clear();
            elementOverlay_.SelectLoopForShot();
            return true;
        }
    }
    // The Mesh wheel (§5.7): the Polygon ring with a loop selected, and the
    // three second rings worth looking at. Away from the middle, where the
    // gizmo is (reference_ui_shot_pointer_gizmo).
    constexpr std::pair<std::string_view, edit::MeshSubmenu> kWheelShots[] = {
        {"edit-mesh-wheel", edit::MeshSubmenu::None},
        {"edit-mesh-wheel-level", edit::MeshSubmenu::Level},
        {"edit-mesh-wheel-select", edit::MeshSubmenu::Select},
        {"edit-mesh-wheel-planar", edit::MeshSubmenu::Planar},
        {"edit-mesh-wheel-view", edit::MeshSubmenu::View},
    };
    for (const auto& [name, submenu] : kWheelShots) {
        if (panel == name) {
            session->SetLevel(edit::MeshLevel::Polygon);
            picks.Clear();
            elementOverlay_.SelectLoopForShot();
            meshWheel_.HoldOpenForShot(submenu, ImVec2(420.0f, 300.0f));
            return true;
        }
    }
    if (panel == "edit-mesh-see-through") {
        // The wheel's View ▸ (EDIT_MODE_MESH_DESIGN.md §2.5): the biggest mesh
        // see-through, the next frozen and dim, at the Mesh level.
        if (drawn.size() < 2)
            return false;
        session->SetLevel(edit::MeshLevel::Mesh);
        meshOverlay_.LookForShot(drawn[0], drawn[1]);
        return true;
    }
    if (panel == "edit-mesh-posed") {
        // The bar's pose (EDIT_MODE_MODELLING_DESIGN.md §4.6): the Polygon
        // level's loop, in a death clip half-way through -- the actor posed,
        // the cage and the gizmo with it, and the bar naming the clip.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        elementOverlay_.SelectLoopForShot();
        const wem::Document& document = session->Document();
        edit::MeshPose& pose = session->State<edit::MeshPose>();
        for (u32 c = 0; c < document.clips.size(); ++c) {
            if (document.clips[c].model != model)
                continue;
            std::string name = document.clips[c].name;
            std::transform(name.begin(), name.end(), name.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (pose.rest || name.find("death") != std::string::npos) {
                pose.clip = c;
                pose.rest = false;
                if (name.find("death") != std::string::npos)
                    break;
            }
        }
        if (pose.rest)
            return false;
        pose.ms = edit::ClipMs(document.clips[pose.clip]) / 2;
        return true;
    }
    // The side buttons' bars (ui/switch_bar.h) over the Polygon level's loop:
    // Forward's tools and Back's levels.
    if (panel == "edit-mesh-switch-tools" || panel == "edit-mesh-switch-levels") {
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        elementOverlay_.SelectLoopForShot();
        switchBar_.HoldOpenForShot(panel == "edit-mesh-switch-levels");
        return true;
    }
    if (panel == "edit-mesh-wheel-edge") {
        // The EDGE level's ring, which the shots above cannot show: they all
        // stand at the Polygon level. Extrude is a sector of it (§3.8), and
        // this is the picture that says so.
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        elementOverlay_.SelectLoopForShot();
        meshWheel_.HoldOpenForShot(edit::MeshSubmenu::None, ImVec2(420.0f, 300.0f));
        return true;
    }
    // The element levels' tools (MV2), driven as a drag would drive them: a
    // patch moved and left open (its live write on screen), the same move
    // journalled (the rebuild on screen), a point snapped onto its neighbour
    // with Weld on Snap, and To Quads' preview over the body.
    if (panel == "edit-mesh-move" || panel == "edit-mesh-moved" || panel == "edit-mesh-weld") {
        const bool weld = panel == "edit-mesh-weld";
        session->SetLevel(weld ? edit::MeshLevel::Vertex : edit::MeshLevel::Vertex);
        picks.Clear();
        elementOverlay_.SelectLoopForShot();
        elementOverlay_.MoveForShot(Vector3f{0.0f, 0.0f, 12.0f}, panel != "edit-mesh-move", weld);
        return true;
    }
    // The same move made twice: the second release keeps the actor
    // (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3), and its picture is the one
    // the rebuild draws.
    if (panel == "edit-mesh-moved-twice" || panel == "edit-mesh-moved-twice-rebuilt") {
        session->SetLevel(edit::MeshLevel::Vertex);
        picks.Clear();
        elementOverlay_.SelectLoopForShot();
        elementOverlay_.MoveForShot(Vector3f{0.0f, 0.0f, 6.0f}, true, false, 2,
                                    panel == "edit-mesh-moved-twice-rebuilt");
        return true;
    }
    if (panel == "edit-mesh-divide") {
        // Divide's cuts as ticks on the edges they land on (UX §6).
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.SelectLoopForShot();
        elementOverlay_.DivideForShot(4);
        return true;
    }
    if (panel == "edit-mesh-primitive") {
        // What Create will make, at the size it will make it (UX §7.6).
        session->SetLevel(edit::MeshLevel::Mesh);
        elementOverlay_.Primitive(edit::PrimitiveKind::Box);
        return true;
    }
    if (panel == "edit-mesh-weld-ring") {
        // Weld's threshold as rings, with the count of what would merge
        // (EDIT_MODE_MODELLING_UX_DESIGN.md §5.3).
        session->SetLevel(edit::MeshLevel::Vertex);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.WeldRingForShot(3.0f);
        return true;
    }
    if (panel == "edit-mesh-hold") {
        // The gesture AFTER the drag is let go, which is the thing that had no
        // gate and broke: with `--ui-shot-drag ... --ui-shot-drop` the button
        // goes down, the amount is dragged out and the button comes UP -- and
        // the picture must still show the preview standing and the caddy open
        // on it, because Apply is what commits and the hand has to be able to
        // reach it. A release that applied left this picture with no caddy.
        // The same band as `edit-mesh-extrude`, but opened at NO amount: the
        // drag is what sets it, so the picture is of a gesture the hand made
        // and then let go of, not one the harness typed a number into.
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.SelectLoopForShot();
        elementOverlay_.ExtrudeForShot(0.0f);
        return true;
    }
    if (panel == "edit-mesh-step-pick") {
        // A tool started with NOTHING selected: it asks for the faces it works
        // on rather than refusing, and the line beside the pointer says so
        // (UX §2). Needs `--ui-shot-pointer` over the model to have a pointer
        // to say it beside.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        elementOverlay_.Extrude();
        return true;
    }
    if (panel == "edit-mesh-step-aim") {
        // Slice's second step: the plane placed, and the pointer turning it.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.SliceForShot();
        return true;
    }
    if (panel == "edit-mesh-slice") {
        // The plane a Slice will cut on, its gizmo, and the cut line where it
        // meets the surface (EDIT_MODE_MODELLING_UX_DESIGN.md §5.1).
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.SliceForShot();
        return true;
    }
    if (panel == "edit-mesh-mirror") {
        // Symmetrize's plane, placed off the origin, with the source side shaded
        // and the mirrored half drawn (UX §5.2). Before this the plane could
        // only ever be the origin's, because the kernel took an axis.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.MirrorForShot(0); // across X, which halves a body
        return true;
    }
    if (panel == "edit-mesh-planar") {
        // Make Planar's own plane -- the FITTED one, which nothing could draw
        // before `FitPlane` -- and the way each point travels onto it (UX §5.2).
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.PlanarForShot(3);
        return true;
    }
    if (panel == "edit-mesh-dissolve") {
        // The edges To Polygons would take away, lit where they are (UX §7.5):
        // the counts line says how many and this says which.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.DissolveForShot(edit::ToolId::ToPolygons);
        return true;
    }
    if (panel == "edit-mesh-bridge") {
        // §3.16's Polygon form: two polygons a way apart, replaced by a band of
        // quads between their rims.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.BridgeFacesForShot();
        return true;
    }
    if (panel == "edit-mesh-gizmo") {
        // The Mesh level's own gizmo, standing on the selected mesh: it moves
        // every vertex of it, which is what that level is about (UX §7.5).
        session->SetLevel(edit::MeshLevel::Mesh);
        picks.Clear();
        picks.Set(drawn.front());
        session->Gizmo().tool = edit::TransformTool::Move;
        return true;
    }
    if (panel == "edit-mesh-space") {
        // The Polygon level's loop with the gizmo in Parent space: the bone the
        // loop hangs from turns the gizmo, and the ribbon's Space row says so.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        elementOverlay_.SelectLoopForShot();
        session->Gizmo().space = edit::TransformSpace::Parent;
        // The group collapses at the shot's 1280 px; held open, the rows show.
        ui::HoldGroupOpen(i18n::tr("ribbon.group.transform"));
        return true;
    }
    if (panel == "edit-mesh-lattice" || panel == "edit-mesh-lattice-mesh") {
        // The Control Gizmo: a 4x4x4 lattice round a patch of polygons, or round
        // a whole mesh, its far top corner pulled out so the bend is on screen.
        const bool whole = panel == "edit-mesh-lattice-mesh";
        session->SetLevel(whole ? edit::MeshLevel::Mesh : edit::MeshLevel::Polygon);
        picks.Clear();
        if (whole)
            picks.Set(drawn.front());
        else
            elementOverlay_.SelectLoopForShot();
        elementOverlay_.LatticeForShot(3, Vector3f{0.25f, 0.25f, 0.35f});
        return true;
    }
    if (panel == "edit-mesh-mirror-tool" || panel == "edit-mesh-mirrored") {
        // Mirror armed over one mesh across X from its own centre, the
        // reflection drawn; and the same applied as a copy.
        session->SetLevel(edit::MeshLevel::Mesh);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.MirrorToolForShot(0, panel == "edit-mesh-mirrored", true);
        return true;
    }
    if (panel == "edit-mesh-delete") {
        // And the question Delete asks before it takes one away (§7.5).
        session->SetLevel(edit::MeshLevel::Mesh);
        meshPanel_.SelectForShot({drawn.front()});
        meshPanel_.OpenDeleteForShot();
        return true;
    }
    if (panel == "edit-mesh-created") {
        // The mesh a Create MAKES: a box of its own, wearing no material, which
        // is what a new mesh wears until one is chosen for it (§6.1). The
        // selection and the rebuild are `EditAfterSettleForShot`'s, because the
        // mesh does not exist until the overlay has run.
        session->SetLevel(edit::MeshLevel::Mesh);
        picks.Clear();
        elementOverlay_.CreateNowForShot(edit::PrimitiveKind::Box);
        return true;
    }
    if (panel == "edit-mesh-create-mesh") {
        // The same steps at the MESH level, which is where a new mesh is most
        // often made and where Create was a press for a round too long: the
        // shape follows the pointer and waits for the click that places it.
        session->SetLevel(edit::MeshLevel::Mesh);
        meshPanel_.OpenCreateForShot(); // the tab the button was pressed on
        elementOverlay_.CreateStepForShot(edit::PrimitiveKind::Box);
        return true;
    }
    if (panel == "edit-mesh-create-place" || panel == "edit-mesh-create-base") {
        // Create armed, on its first step (UX §7.6). With a pointer alone the
        // shot is the shape following it, waiting to be placed; with
        // `--ui-shot-drag` the press places it and the move sizes its base, so
        // the two shots are the two halves of the same gesture.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.CreateStepForShot(edit::PrimitiveKind::Box);
        return true;
    }
    if (panel == "edit-mesh-shell") {
        // A primitive made INTO the selected mesh rather than as a mesh of its
        // own (§3.16), with the box drawn at its own three extents.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.ShellForShot(edit::PrimitiveKind::Cylinder);
        return true;
    }
    if (panel == "edit-mesh-connect") {
        // The loop's edges connected, the slide's grip riding one of them
        // (EDIT_MODE_MODELLING_UX_DESIGN.md §7.3).
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.SelectLoopForShot();
        elementOverlay_.ConnectForShot(0.4f, 2);
        return true;
    }
    if (panel == "edit-mesh-chamfer-vertex") {
        // The same loop's vertices cut off, 3ds Max's vertex chamfer, the
        // preview open.
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.SelectLoopForShot();
        elementOverlay_.ChamferVertexForShot();
        return true;
    }
    if (panel == "edit-mesh-chamfer") {
        // The loop's edges cut into strips, the preview open (MV6).
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.SelectLoopForShot();
        elementOverlay_.ChamferForShot(2.0f);
        return true;
    }
    if (panel == "edit-mesh-hinge-fast" || panel == "edit-mesh-hinge-fast-drop" ||
        panel == "edit-mesh-inset-fast" || panel == "edit-mesh-inset-fast-drop") {
        // The Polygon level's loop under the Rotate or the Scale gizmo, and
        // nothing started: `--ui-shot-hold shift` and a drag on a ring or on
        // the centre cube are what make the Fast Hinge and the Fast Inset
        // (§5.3), mid-flight and then dropped. A caddy in either picture is
        // the Shift-drag having gone back to the amount tool.
        session->SetLevel(edit::MeshLevel::Polygon);
        session->Gizmo().tool = panel.rfind("edit-mesh-hinge", 0) == 0 ? edit::TransformTool::Rotate
                                                                        : edit::TransformTool::Scale;
        picks.Clear();
        elementOverlay_.SelectLoopForShot();
        return true;
    }
    if (panel == "edit-mesh-hinge") {
        // The same band hinged on one of its boundary edges, the preview open
        // at 45 degrees (§3.8): the flap standing off the body on walls that
        // are triangles at the hinge, the caddy's Angle beside it.
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.SelectLoopForShot();
        elementOverlay_.HingeForShot(45.0f);
        return true;
    }
    if (panel == "edit-mesh-extrude" || panel == "edit-mesh-extruded" || panel == "edit-mesh-extruded-rebuilt") {
        // A band of the body lifted, the preview open at half its height (MV5);
        // or applied, its mesh redrawn in place, and that held against the
        // whole actor rebuilt (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3).
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.SelectLoopForShot();
        elementOverlay_.ExtrudeForShot(8.0f, panel == "edit-mesh-extruded"           ? 1
                                             : panel == "edit-mesh-extruded-rebuilt" ? 2
                                                                                     : 0);
        return true;
    }
    if (panel == "edit-mesh-edge-border") {
        // The same run of border edges, selected and left alone: the state the
        // Edge level's Extrude acts on, with nothing started. Driven with
        // `--ui-shot-key shift+e` it is what proves the key reaches the tool.
        session->SetLevel(edit::MeshLevel::Border);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.SelectLoopForShot();
        elementOverlay_.SelectBorderRunForShot();
        return true;
    }
    if (panel == "edit-mesh-extrude-edge") {
        // The Edge level's own extrude (§3.8): a strip grown from a run of
        // border edges, one quad each. The Border level is set so the shot's
        // loop hunt finds a border to begin with; the overlay then holds those
        // same edges at the Edge level, which is where the tool runs.
        session->SetLevel(edit::MeshLevel::Border);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.SelectLoopForShot();
        elementOverlay_.ExtrudeEdgeForShot(6.0f);
        return true;
    }
    if (panel == "edit-mesh-retopo") {
        // Retopologize over the first drawn mesh (EDIT_MODE_RETOPOLOGY_DESIGN.md
        // §3): the task lands during the settle, and the rebuild that shows it
        // is `EditAfterSettleForShot`'s.
        session->SetLevel(edit::MeshLevel::Mesh);
        picks.Clear();
        meshPanel_.SelectForShot({drawn.front()});
        elementOverlay_.Retopologize();
        return true;
    }
    if (panel == "edit-mesh-toquads" || panel == "edit-mesh-quads") {
        // The preview, and the same join applied: the cage of quads (MV3).
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        elementOverlay_.SelectLoopForShot();
        elementOverlay_.ToQuadsForShot(panel == "edit-mesh-quads");
        return true;
    }
    if (panel == "edit-mesh-lods-preview") {
        // The same section with Preview level on (§8.3): the actor is the
        // ladder's level 2, and the element levels are off.
        wem::LodExport lods = source.lodExport;
        lods.generate = true;
        session->Commit(edit::SetLodExport(session->Document(), model, lods));
        std::vector<u32> biggest(drawn.begin(), drawn.begin() + std::min<usize>(drawn.size(), 3));
        meshPanel_.SelectForShot(biggest);
        meshPanel_.OpenLodsForShot();
        app.Edit().SetLodPreview(2);
        return true;
    }
    if (panel == "edit-mesh-lod-bar") {
        // The viewport bar's LOD row over the same ladder: generation on,
        // level 2 picked, and the Shading plate open on it.
        wem::LodExport lods = source.lodExport;
        lods.generate = true;
        session->Commit(edit::SetLodExport(session->Document(), model, lods));
        app.Edit().SetLodPreview(2);
        viewportMenu_.HoldOpenForShot(ViewportMenu::Plate::Shading);
        return true;
    }
    if (panel == "edit-mesh-lods") {
        // EDIT_MODE_MODELLING_PLAN.md MX2: generation on, the three biggest
        // drawn meshes selected, and the section open with its counts.
        wem::LodExport lods = source.lodExport;
        lods.generate = true;
        session->Commit(edit::SetLodExport(session->Document(), model, lods));
        std::vector<u32> biggest(drawn.begin(), drawn.begin() + std::min<usize>(drawn.size(), 3));
        meshPanel_.SelectForShot(biggest);
        meshPanel_.OpenLodsForShot();
        return true;
    }
    if (panel == "edit-mesh-merge") {
        std::vector<u32> best;
        bool telling = false;
        for (usize a = 0; a < drawn.size() && !telling; ++a) {
            for (usize b = a + 1; b < drawn.size() && !telling; ++b) {
                edit::MeshSelection pair;
                pair.SetAll({drawn[a], drawn[b]});
                pair.Add(drawn[a]);
                if (edit::CanMerge(session->Document(), model, pair, session->DrawnProfile(),
                                   io::MdxVersionForWemProfile(session->DrawnProfile()))
                        .refusal != edit::MergeRefusal::None)
                    continue;
                if (best.empty())
                    best = {drawn[a], drawn[b]};
                if (!edit::MergeDifferences(session->Document(), model, pair).empty()) {
                    best = {drawn[a], drawn[b]};
                    telling = true;
                }
            }
        }
        if (best.empty())
            return false;
        meshPanel_.SelectForShot(best);
        meshPanel_.OpenMergeForShot();
        return true;
    }

    if (panel == "edit-mesh-wire") {
        // The wireframe: See-Through with Edges (VIEWPORT_MENU_REDESIGN.md §5.2).
        app.Views().Of(Workspace::Mesh).view = DebugView::SeeThrough;
        app.Views().Of(Workspace::Mesh).edges = true;
    }
    picks.Set(drawn.front());
    if (drawn.size() > 1)
        meshOverlay_.HoverForShot(drawn[1]);
    return true;
}

bool ViewerUI::ReposeAfterSettleForShot(std::string_view panel) {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    if (!session || !session->Nodes())
        return false;
    app.Service().SetActiveScene(app.Documents().ActiveScene());
    if (panel == "edit-nodes-repose-apply") {
        // The solve stood through the settle; the press empties the pose and
        // the rebuild draws the new rest, which the shot ticks cannot wait for.
        return app.Edit().MakeReposeRest() && app.Edit().Apply();
    }
    if (panel == "edit-nodes-repose-clip") {
        // Attack's middle taken as the pose, the frame the clip gate takes.
        const wem::Document& document = session->Document();
        ReposeState& repose = app.Edit().Repose();
        for (u32 c = 0; c < document.clips.size() && repose.clip == wem::kInvalidIndex; ++c) {
            std::string name = document.clips[c].name;
            for (char& ch : name)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (document.clips[c].model == session->ModelIndex() && name.rfind("attack", 0) == 0)
                repose.clip = c;
        }
        if (repose.clip == wem::kInvalidIndex)
            return false;
        repose.clipMs = edit::ClipMs(document.clips[repose.clip]) / 2;
        return app.Edit().TakeReposeClipFrame();
    }
    // A pad moved off what it hangs from — the first node the record calls a
    // Pad, else a Prop — as a free move with Auto IK on: it and the mesh it
    // holds follow the step, and nothing above it swings (§4).
    wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    const wem::NodeTree& tree = *session->Nodes();
    u32 pad = wem::kInvalidNode;
    for (const wem::RigRole role : {wem::RigRole::Pad, wem::RigRole::Prop})
        for (u32 n = 0; n < tree.size() && pad == wem::kInvalidNode; ++n)
            if (tree.nodes[n].rig.role == role)
                pad = n;
    if (pad == wem::kInvalidNode)
        return false;
    session->Selection().Set(pad);
    edit::ReposeGesture gesture =
        edit::BeginReposeGesture(document, model, std::span<const u32>(&pad, 1), pad, edit::TransformTool::Move,
                                 session->Gizmo().chainLength, true, app.Edit().Repose().mirrorDrag);
    if (!edit::ApplyReposeIk(document, model, gesture.drag, Matrix44f::translation(Vector3f{0, 0, 15})))
        return false;
    edit::SkinSetupEdit step = edit::EndReposeGesture(document, model, gesture);
    if (!step.empty())
        session->Commit(std::move(step));
    session->MarkWritten();
    return true;
}

// The Skin workspace (EDIT_MODE_SKIN_DESIGN.md §17, S8). The harness has no
// pointer, so the primary bone, the selection and the hover are set here.
//
//   edit-skin              the Bone view on the bone that moves the most points,
//                          a ring of its heaviest points selected;
//   edit-skin-influences   the Influences view, nothing selected;
//   edit-skin-problems     the Problems view, with the first kind that fired
//                          selected — a model with none shows an empty section,
//                          which is also worth seeing;
//   edit-skin-sd-group     the Count view on a classic file, where a group of
//                          more than four bones reads purple;
//   edit-skin-mech        the Influences view on the rigid islands of a
//                          building, where each part is one flat colour;
//   edit-skin-rigidisland  the Count view after Rigid per Island over the whole
//                          model: one influence everywhere, and nothing applied;
//   edit-skin-assign       the Assign group, held open, with a selection, so
//                          every button is in the state it would be clicked in;
//   edit-skin-generate     the same for Generate;
//   edit-skin-posed        the model at a third of the way into its first
//                          animation, with no edit -- the control;
//   edit-skin-handposed    the same pose with a bone turned BY HAND, which is
//                          what makes it a test pose (§11.2);
//   edit-skin-envelope     the Envelopes tool on the busiest bone: its capsule
//                          in the scene, its four handles, and the panel's
//                          radii, falloff and presets;
//   edit-skin-brush        the Paint tool up, with the Brush section;
//   edit-skin-radial       the same, with F's radial control up at
//                          `--ui-shot-pointer` (UX §10);
//   edit-skin-wheel        the Skin wheel held open over edit-skin's selection:
//                          the Selection ring (UX §4.2); `-wheel-empty` the
//                          Empty ring, `-wheel-paint` the Paint ring, and
//                          `-wheel-bones` Bones Here from the point under
//                          `--ui-shot-pointer` (UX §4.3);
//   edit-skin-classic     the panel's Classic section on a document that
//                          carries the classic profile (§12.6);
//   edit-skin-written-classic  the same, with Weights ▸ Written as ▸ Classic,
//                          so the viewport and the views show the classic file;
//   edit-skin-rigid        the same pose, with the first mesh sent Rigid to a
//                          bone and NOT applied, the whole mesh left selected.
//                          What it shows is the workspace AROUND a command --
//                          the bone counts, the weight rows, the selection and
//                          the frame it is camera-framed on. NOT the live skin:
//                          this hook runs before the first frame, and a geoset
//                          the loader has not uploaded yet has no writable bone
//                          stream, so the write is refused and the model does
//                          not move. `edit-skin-live` is the shot that makes
//                          that claim;
//   edit-skin-live         `edit-skin-posed` again, and then, once the model is
//                          on the GPU, the first mesh sent Rigid to a bone and
//                          NOT applied -- ending in the control's own state, so
//                          that the weights are the one thing left that can
//                          differ. The shot ticks dt = 0, so no rebuild can
//                          have carried it: this and the control differ by the
//                          live skin and nothing else (§11.6);
//   edit-skin-undone       `edit-skin-posed` again, and then, once the model
//                          is on the GPU (`EditAfterSettleForShot`), the same
//                          Rigid command and an undo of it, ending back in the
//                          control's own state -- no selection, the same
//                          primary bone. So this shot and `edit-skin-posed` are
//                          the same picture of the same model, and they agree
//                          only if the undo reached the RENDERER as well as the
//                          buffer. The shot ticks dt = 0, so no rebuild can
//                          have carried it: the undo has to send the live skin
//                          the way the command did (§11.6);
//   edit-skin-heat         the Influences view after Heat over the whole model,
//   edit-skin-geodesic     or Geodesic, run through the task the menu starts and
//                          applied once it has landed (§8.4-8.5). Beside
//                          `edit-skin-influences`, the shipped weights in the
//                          same view, they are S7's numbers as a picture.
std::optional<std::pair<std::string, ImVec2>> ViewerUI::SelectionScreenForShot() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    const u32 node = session ? session->Selection().Primary() : wem::kInvalidNode;
    const std::optional<ImVec2> at = nodeOverlay_.ScreenOf(node);
    if (!tree || node >= tree->size() || !at)
        return std::nullopt;
    return std::pair{tree->nodes[node].name, *at};
}

std::optional<ImVec2> ViewerUI::BoneScreenForShot(std::string_view name, bool dot) const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    for (u32 n = 0; tree && n < tree->size(); ++n) {
        if (tree->nodes[n].name != name)
            continue;
        if (dot)
            return physicsOverlay_.NodeScreenForShot(n);
        // A click is on the skin: the middle of the bone's own cloud, at rest.
        const std::vector<Vector3f> cloud =
            edit::fit::BoneCloud(session->Document().models[session->ModelIndex()], n, 0.25f);
        if (!cloud.empty()) {
            Vector3f sum{0, 0, 0};
            for (const Vector3f& p : cloud)
                sum = sum + p;
            return physicsOverlay_.PointScreenForShot(sum * (1.0f / static_cast<f32>(cloud.size())));
        }
        const std::optional<ImVec2> pivot = physicsOverlay_.NodeScreenForShot(n);
        if (!pivot)
            return std::nullopt;
        // Towards the bone the limb goes on to, through its twist bones; else
        // towards any child.
        std::optional<ImVec2> toward;
        for (u32 from = n, depth = 0; depth < 4 && from < tree->size(); ++depth) {
            u32 passenger = wem::kInvalidNode;
            bool found = false;
            for (u32 c = 0; c < tree->size() && !found; ++c) {
                if (tree->nodes[c].parent != from)
                    continue;
                const wem::RigRole role = tree->nodes[c].rig.role;
                if (role == wem::RigRole::Twist || role == wem::RigRole::Pad) {
                    passenger = passenger < tree->size() ? passenger : c;
                    continue;
                }
                const std::optional<ImVec2> at = physicsOverlay_.NodeScreenForShot(c);
                if (at && (role != wem::RigRole::None && role != wem::RigRole::Prop)) {
                    toward = at;
                    found = true;
                } else if (at && !toward && depth == 0) {
                    toward = at;
                }
            }
            if (found)
                break;
            from = passenger;
        }
        return toward ? ImVec2((pivot->x + toward->x) * 0.5f, (pivot->y + toward->y) * 0.5f) : *pivot;
    }
    return std::nullopt;
}

std::string ViewerUI::PhysicsStateForShot() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->ModelIndex() >= session->Document().models.size())
        return "no document";
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    static constexpr const char* kModes[] = {"Rig", "Cloth", "Test", "Simulate"};
    static constexpr const char* kTools[] = {"none", "Body", "Joint", "Field", "Auto"};
    static constexpr const char* kKinds[] = {"bone", "body", "joint", "ragdoll", "collider", "cloth", "field"};
    const usize mode = static_cast<usize>(session->PhysicsView().mode);
    const usize tool = static_cast<usize>(physicsPanel_.Rig().Lit());
    std::string out = std::string("mode ") + (mode < std::size(kModes) ? kModes[mode] : "?") + ", tool " +
                      (tool < std::size(kTools) ? kTools[tool] : "?") + ", " + std::to_string(model.physics.bodies.size()) +
                      " bodies, " + std::to_string(model.physics.joints.size()) + " joints, " +
                      std::to_string(model.physics.rigs.size()) + " ragdolls, " +
                      std::to_string(model.physics.cloths.size()) + " cloths, " +
                      std::to_string(model.physics.colliders.size()) + " colliders; filter " +
                      std::to_string(session->PhysicsView().filter);
    static constexpr const char* kSteps[] = {"Faces", "Hang", "Collide", "Feel"};
    if (const std::optional<edit::ClothStep> step = session->PhysicsView().clothStep)
        out += std::string(", step ") + (static_cast<usize>(*step) < std::size(kSteps) ? kSteps[static_cast<usize>(*step)] : "?");
    out += "; picked";
    const auto nodeName = [&](u32 node) { return node < model.nodes.size() ? model.nodes.nodes[node].name : "?"; };
    for (const edit::PhysicsPick& pick : session->PhysicsPicks().items) {
        const usize kind = static_cast<usize>(pick.kind);
        out += std::string(" ") + (kind < std::size(kKinds) ? kKinds[kind] : "?");
        if (pick.kind == edit::PhysicsPick::Kind::Bone)
            out += ":" + nodeName(pick.id);
        else if (const wem::PhysicsBody* body = model.physics.body(pick.id))
            out += ":" + nodeName(body->node);
        else if (const wem::PhysicsJoint* joint = model.physics.joint(pick.id))
            if (const wem::PhysicsBody* held = model.physics.body(joint->bodyB))
                out += ":" + nodeName(held->node);
    }
    if (session->PhysicsPicks().items.empty())
        out += " nothing";
    return out;
}

void ViewerUI::AdvancePhysicsForShot(f32 seconds) {
    ctx_.app.Edit().AdvancePhysicsPreview(seconds);
}

bool ViewerUI::EditAfterSettleForShot(std::string_view panel) {
    if (panel.rfind("edit-effects", 0) == 0 && panel != "edit-effects-empty") {
        f32 seconds = 1.0f;
        if (const char* advance = std::getenv("WDX_EFFECT_ADVANCE"))
            seconds = static_cast<f32>(std::atof(advance));
        effectStage_.AdvanceForShot(seconds);
        // -curves: the Curve Editor on the effect, once the stage has its animation.
        if (panel == "edit-effects-curves")
            curveEditor_.OpenTool({}, true);
        return true;
    }
    if (panel == "edit-nodes-repose-free-move" || panel == "edit-nodes-repose-apply" ||
        panel == "edit-nodes-repose-clip")
        return ReposeAfterSettleForShot(panel);
    // Soft Body's view of Simulate (`WDX_SOFT_SIMULATE`): the recording
    // finished, its soft pass with it, and the playhead at `WDX_SOFT_MS`.
    if (panel == "edit-workshop-soft-fx" && std::getenv("WDX_SOFT_SIMULATE") != nullptr) {
        EditService& editor = ctx_.app.Edit();
        editor.WaitSimulateForShot();
        if (const char* ms = std::getenv("WDX_SOFT_MS"))
            editor.SeekSimulate(static_cast<i32>(std::strtol(ms, nullptr, 10)));
        return true;
    }
    // The Soft Body tool's run over its clip is found on a worker: the frame
    // shot is one that has it.
    if (panel.rfind("edit-workshop-soft", 0) == 0) {
        // *Make the lumps real bones* bakes first, on the worker.
        if (const char* bones = std::getenv("WDX_SOFT_BONES"); bones != nullptr && *bones != 0)
            ctx_.app.Edit().WaitBakeForShot();
        ctx_.app.Edit().WaitSoftToolForShot();
        return true;
    }
    if (panel.rfind("edit-skin", 0) == 0)
        return EditSkinAfterSettleForShot(panel);
    if (panel.rfind("edit-uv", 0) == 0)
        return EditUvAfterSettleForShot(panel);
    // Simulate's recording, finished, and the playhead 40 % into the clip, or
    // at WDX_SIM_MS;
    // -keyed switches the first body there with K, -menu holds its row menu,
    // -chooser picks the ragdoll and opens *Choose animations…* on it.
    if (panel.rfind("edit-physics-simulate", 0) == 0 || panel.rfind("edit-physics-cloth-sim", 0) == 0 ||
        panel == "edit-physics-cloth-baked") {
        EditService& editor = ctx_.app.Edit();
        editor.WaitSimulateForShot();
        const edit::EditSession* session = editor.Session();
        if (!session || !editor.SimulateRecording())
            return false;
        const u32 ms = edit::ClipMs(session->Document().clips[session->Timeline().clip]);
        const char* at = std::getenv("WDX_SIM_MS");
        editor.SeekSimulate(at && *at ? std::atoi(at) : static_cast<i32>(ms * 2 / 5));
        if (panel == "edit-physics-simulate-keyed") {
            physicsTimeline_.SwitchSelection();
            editor.WaitSimulateForShot();
        }
        if (panel == "edit-physics-simulate-menu")
            physicsTimeline_.OpenMenuForShot();
        if (panel == "edit-physics-simulate-chooser") {
            // The ragdoll and its last body picked, as the view picks: every
            // member's row reads picked, and the strip scrolls to the last.
            edit::EditSession* picking = editor.Session();
            const wem::PhysicsSet& physics = picking->Document().models[picking->ModelIndex()].physics;
            if (!physics.rigs.empty() && !physics.rigs.front().bodies.empty())
                picking->PhysicsPicks().SetAll({{edit::PhysicsPick::Kind::Rig, physics.rigs.front().id},
                                                {edit::PhysicsPick::Kind::Body, physics.rigs.front().bodies.back()}});
            physicsTimeline_.OpenChooserForShot();
        }
        if (panel == "edit-physics-simulate-baked" || panel == "edit-physics-cloth-baked") {
            editor.StartBake({session->Timeline().clip});
            editor.WaitBakeForShot();
            editor.WaitSimulateForShot();
        }
        // As its keys play: the drivers drawn, the faces through them.
        if (panel == "edit-physics-cloth-baked")
            if (edit::EditSession* baked = editor.Session())
                baked->PhysicsView().sim.showBaked = true;
        return true;
    }
    // A second of the ragdoll falling: the shot's frames take no time.
    if (panel == "edit-physics-preview" || panel == "edit-physics-rest" || panel == "edit-physics-test-drop" ||
        panel == "edit-physics-wheel-test" || panel == "edit-physics-test-wind" ||
        panel == "edit-physics-constraint-test" || panel == "edit-physics-cloth-test") {
        ctx_.app.Edit().AdvancePhysicsPreview(panel == "edit-physics-rest" ? 5.0f
                                              : panel == "edit-physics-test-drop" || panel == "edit-physics-test-wind" ||
                                                        panel == "edit-physics-cloth-test"
                                                  ? 1.5f
                                                  : 1.0f);
        return true;
    }
    // The mesh Create made during the settle: selected, so the form under the
    // list shows its material -- none -- and the actor rebuilt, because the
    // shot ticks dt = 0 and the auto-rebuild's timer never reaches its delay.
    // `edit-new-mesh` is the same half, over a model that came from New rather
    // than from a file: the mesh has to be there and the rebuild has to draw it.
    if (panel == "edit-mesh-retopo") {
        // Unselected, so the shot shows the textures across the new quads.
        ViewerApp& app = ctx_.app;
        if (edit::EditSession* session = app.Edit().Session())
            session->MeshPicks().Clear();
        app.Service().SetActiveScene(app.Documents().ActiveScene());
        return app.Edit().Apply();
    }
    if (panel == "edit-mesh-created" || panel == "edit-new-mesh") {
        ViewerApp& app = ctx_.app;
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        if (model.meshes.empty())
            return false;
        meshPanel_.SelectForShot({static_cast<u32>(model.meshes.size() - 1)});
        app.Service().SetActiveScene(app.Documents().ActiveScene());
        return app.Edit().Apply();
    }
    return false;
}

bool ViewerUI::EditSkinAfterSettleForShot(std::string_view panel) {
    ViewerApp& app = ctx_.app;
    // The run landed during the settle; the rebuild is what shows all of it.
    // Between frames the active scene is whatever the last one left, so the
    // document's is named before anything is spawned into it.
    if (panel == "edit-skin-heat" || panel == "edit-skin-geodesic") {
        app.Service().SetActiveScene(app.Documents().ActiveScene());
        return app.Edit().Apply();
    }
    // F's radial control, begun as the key begins it: at wherever the pointer
    // stands, which is `--ui-shot-pointer` by now.
    if (panel == "edit-skin-radial") {
        skinOverlay_.BeginRadial(/*strength=*/false);
        return true;
    }
    const bool undo = panel == "edit-skin-undone";
    if (!undo && panel != "edit-skin-live")
        return false;
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    if (model.meshes.empty())
        return false;
    // This runs BETWEEN frames, and the active scene is whatever the last one
    // left set. Everything the live skin needs is found through the active
    // scene -- `FocusActor` most of all -- so it is named here rather than
    // assumed: without it the command writes the buffer, the overlay follows
    // it, and the model on screen does not move at all.
    app.Service().SetActiveScene(app.Documents().ActiveScene());
    if (!app.Playback().FocusActor())
        return false;

    // The same two bones `edit-skin-rigid` picks, found the same way.
    const std::span<const u32> counts = skinOverlay_.Frame().pointsPerBone;
    u32 best = wem::kInvalidNode;
    u32 most = 0;
    for (u32 n = 0; n < counts.size(); ++n) {
        if (counts[n] > most) {
            most = counts[n];
            best = n;
        }
    }
    u32 second = wem::kInvalidNode;
    u32 runnerUp = 0;
    for (u32 n = 0; n < counts.size(); ++n) {
        if (n != best && counts[n] > runnerUp) {
            runnerUp = counts[n];
            second = n;
        }
    }
    if (second == wem::kInvalidNode)
        return false;

    // The command, exactly as `edit-skin-rigid` runs it -- and now against a
    // model whose geosets are uploaded, so the live skin lands.
    session->SetPrimaryBone(second);
    std::vector<u32> all(model.meshes.front().vertexCount());
    for (u32 v = 0; v < all.size(); ++v)
        all[v] = v;
    skinOverlay_.SelectVertices(0, all);
    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Rigid;
    request.bone = second;
    skinOverlay_.RunCommand(request);

    // And back: the undo, then the control's own state, so that everything
    // left in the picture -- the camera, the heat, the selection -- is the
    // control's and the weights are the only thing that could still differ.
    // `edit-skin-live` stops before the undo, in the same state otherwise: it
    // is how big the difference is when nothing takes the command back.
    if (undo)
        session->Undo();
    session->SkinPicks().Clear();
    if (best != wem::kInvalidNode)
        session->SetPrimaryBone(best);
    return true;
}

bool ViewerUI::OpenSkinForShot(std::string_view panel) {
    ViewerApp& app = ctx_.app;
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Skin);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    edit::SkinViewOptions& view = session->SkinView();
    // The surface is a SAVED setting, so a shot would otherwise inherit
    // whatever the last session left in the ini. These shots are about the
    // weight picture over the shaded model, so they say so, exactly as
    // `edit-mesh-wire` says Wireframe.
    app.Views().Of(Workspace::Skin) = {};
    // The hook runs before the first frame, so the derived state is asked for
    // rather than waited on.
    skinOverlay_.RefreshForShot();

    // The bone that moves the most points is the one worth showing the heat of.
    const std::span<const u32> counts = skinOverlay_.Frame().pointsPerBone;
    u32 best = wem::kInvalidNode;
    u32 most = 0;
    for (u32 n = 0; n < counts.size(); ++n) {
        if (counts[n] > most) {
            most = counts[n];
            best = n;
        }
    }
    if (best != wem::kInvalidNode)
        session->SetPrimaryBone(best);

    // `edit-skin` shows the workspace as it OPENS, x-ray rig and all (§2.5).
    // The four view shots are about the weight picture, so they put the rig
    // away — a state the viewport menu reaches, and the only way the colours
    // can be judged on a rig of a hundred bones. `edit-skin-wheel` is the
    // workspace as it opens too, with the ring over it.
    if (panel != "edit-skin" && panel != "edit-skin-wheel") {
        view.depth = static_cast<u8>(edit::SkeletonDepth::Occlude);
        view.bones = false;
        // And they frame the model: a shot of a weight picture is no use at
        // whatever distance the file's own camera left the view at.
        skinOverlay_.FrameOnNextBuild();
    }

    if (panel == "edit-skin-assign" || panel == "edit-skin-generate") {
        // The ribbon collapses these groups at the shot's 1280 px, so the shot
        // holds the caret open: a group nothing can show is a group nothing
        // reviews.
        ui::HoldGroupOpen(i18n::tr(panel == "edit-skin-assign" ? "ribbon.group.skin.assign"
                                                               : "ribbon.group.skin.generate"));
        // With a selection, so the buttons are in their enabled state.
        if (!model.meshes.empty()) {
            std::vector<u32> all(model.meshes.front().vertexCount());
            for (u32 v = 0; v < all.size(); ++v)
                all[v] = v;
            skinOverlay_.SelectVertices(0, all);
        }
        return true;
    }
    if (panel == "edit-skin-posed" || panel == "edit-skin-rigid" ||
        panel == "edit-skin-undone") {
        // The pose strip on Animation, a third of the way into the first clip,
        // where a turret or an arm has moved off its rest (§11.1).
        const edit::TimelineClips clips =
            edit::ListTimelineClips(session->Document(), session->ModelIndex());
        if (clips.animations.empty())
            return true;
        edit::PoseStripState& pose = session->PoseStrip();
        edit::SetTestPose(pose, true);
        pose.rest = false;
        pose.clip = clips.animations.front();
        pose.ms = edit::ClipMs(session->Document().clips[pose.clip]) / 3;
        pose.playing = false;
        if (panel == "edit-skin-posed" || panel == "edit-skin-undone")
            return true;

        // And the edit, committed but NOT applied. The bone is the second
        // busiest, so the mesh has somewhere to move to.
        u32 second = wem::kInvalidNode;
        u32 runnerUp = 0;
        for (u32 n = 0; n < counts.size(); ++n) {
            if (n != best && counts[n] > runnerUp) {
                runnerUp = counts[n];
                second = n;
            }
        }
        if (second == wem::kInvalidNode || model.meshes.empty())
            return true;
        session->SetPrimaryBone(second);
        std::vector<u32> all(model.meshes.front().vertexCount());
        for (u32 v = 0; v < all.size(); ++v)
            all[v] = v;
        skinOverlay_.SelectVertices(0, all);
        edit::SkinOpRequest request;
        request.op = edit::SkinOp::Rigid;
        request.bone = second;
        skinOverlay_.RunCommand(request);
        return true;
    }
    if (panel == "edit-skin-handposed") {
        // A bone turned by hand, on top of the rest pose: the strip says Test
        // Pose, and nothing about it is in the document (§11.2).
        if (best == wem::kInvalidNode)
            return true;
        session->SetPrimaryBone(best);
        session->SkinTools().tool = edit::SkinTool::Pose;
        edit::SetTestPose(session->PoseStrip(), true);
        edit::SetDelta(session->PoseStrip().deltas,
                       {best, Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.6f), {0, 0, 0}});
        return true;
    }
    if (panel == "edit-skin-classic" || panel == "edit-skin-written-classic") {
        // The Classic section needs something selected for its Pin and
        // Quantize, and a pose for its tolerance to have anything to measure
        // (§12.6).
        if (!model.meshes.empty()) {
            std::vector<u32> all(model.meshes.front().vertexCount());
            for (u32 v = 0; v < all.size(); ++v)
                all[v] = v;
            skinOverlay_.SelectVertices(0, all);
        }
        const edit::TimelineClips clips =
            edit::ListTimelineClips(session->Document(), session->ModelIndex());
        if (!clips.animations.empty()) {
            edit::PoseStripState& pose = session->PoseStrip();
            edit::SetTestPose(pose, true);
            pose.rest = false;
            pose.clip = clips.animations.front();
            pose.ms = edit::ClipMs(session->Document().clips[pose.clip]) / 3;
        }
        // And the second shot switches the file the whole view is OF. That is
        // one REBUILD (§12.6), and the harness settles at dt = 0, so Edit Mode's
        // auto-rebuild timer never reaches its delay: without this the two
        // shots are the same picture.
        // Only where the document carries the profile, as the menu and the
        // panel are gated (C28): a shot that showed a file no export could
        // write would be showing something the UI refuses.
        if (!session->Document().carries(wem::ProfileId::Wc3Classic))
            return true;
        session->SkinView().writtenAsClassic = panel == "edit-skin-written-classic";
        session->MarkWritten();
        return app.Edit().Apply();
    }
    if (panel == "edit-skin-envelope") {
        // The Envelopes tool up on the busiest bone: its capsule is drawn in
        // the scene with its four handles, and the panel holds its radii, its
        // falloff and the three presets (§8.2).
        if (best == wem::kInvalidNode)
            return true;
        session->SetPrimaryBone(best);
        session->SkinTools().tool = edit::SkinTool::Envelopes;
        // The capsule takes the workspace's own rig depth (§8.2), which the
        // Skin workspace opens x-ray. The rig itself stays off, as it does for
        // every other view shot: a hundred bones over the capsule is a shot of
        // the rig, not of the envelope.
        view.depth = static_cast<u8>(edit::SkeletonDepth::Always);
        return true;
    }
    if (panel == "edit-skin-brush" || panel == "edit-skin-radial") {
        // The Paint tool up, with a bone to paint: the Brush section is what
        // the shot is of, since the ring itself follows a pointer the harness
        // does not have (§7.1). `-radial` raises F's control after the settle.
        if (best != wem::kInvalidNode)
            session->SetPrimaryBone(best);
        session->SkinTools().tool = edit::SkinTool::Paint;
        return true;
    }
    if (panel == "edit-skin-influences") {
        view.view = static_cast<u32>(renderer::core::WeightViewMode::Influences);
        return true;
    }
    if (panel == "edit-skin-mech") {
        view.view = static_cast<u32>(renderer::core::WeightViewMode::Influences);
        view.mode = static_cast<u8>(edit::SkinPickMode::Island);
        return true;
    }
    if (panel == "edit-skin-rigidisland" || panel == "edit-skin-rigidisland-applied") {
        // Rigid per Island over the WHOLE model, in the Count view: every point
        // it wrote binds exactly one bone, so a correct run is a model with no
        // blend left anywhere (§8.3). Not applied, so what is drawn is the
        // live skin.
        view.view = static_cast<u32>(renderer::core::WeightViewMode::Count);
        skinOverlay_.SelectNone();
        // The run is the subject here, not the question it would ask first.
        skinOverlay_.SilenceAsksForShot();
        skinOverlay_.RigidPerIsland(false);
        // `-applied` rebuilds, which is the way to tell a geoset the live skin
        // REFUSED (its new bone is outside the spawned palette, §11.6) from a
        // generator that left a blend behind.
        if (panel == "edit-skin-rigidisland-applied")
            app.Edit().Apply();
        return true;
    }
    if (panel == "edit-skin-heat" || panel == "edit-skin-geodesic") {
        // Heat or Geodesic over the whole model, through the very task the menu
        // starts (§8.1): the harness waits for it, its end commits the entry,
        // and `EditAfterSettleForShot` applies -- so what is drawn is the
        // rebuilt model, not the part of the answer the live skin could send.
        view.view = static_cast<u32>(renderer::core::WeightViewMode::Influences);
        skinOverlay_.SelectNone();
        skinOverlay_.SilenceAsksForShot();
        skinOverlay_.Generate(panel == "edit-skin-heat" ? edit::SkinGenerator::Heat
                                                        : edit::SkinGenerator::Geodesic);
        return true;
    }
    if (panel == "edit-skin-ask") {
        // Heat asked for with nothing selected, on a model that has weights:
        // UX §9's question, which is the one thing this shot is of.
        skinOverlay_.SelectNone();
        skinOverlay_.Generate(edit::SkinGenerator::Heat);
        return true;
    }
    if (panel == "edit-skin-sd-group") {
        view.view = static_cast<u32>(renderer::core::WeightViewMode::Count);
        return true;
    }
    if (panel == "edit-skin-problems") {
        view.view = static_cast<u32>(renderer::core::WeightViewMode::Problems);
        const edit::SkinProblems& problems = skinOverlay_.Frame().problems;
        for (u32 k = 0; k < edit::kSkinProblemKinds; ++k) {
            if (problems.points[k] == 0)
                continue;
            skinOverlay_.SelectProblem(edit::SkinProblemBit(k));
            break;
        }
        return true;
    }

    if (panel.rfind("edit-skin-wheel", 0) == 0) {
        // The Skin wheel held open (UX §4). Which ring follows the tool and the
        // selection, as a right click's does: `-wheel` takes edit-skin's own
        // selection below, and the rest select nothing. `-bones` opens Bones
        // Here from the point under `--ui-shot-pointer`.
        if (panel == "edit-skin-wheel-paint")
            session->SkinTools().tool = edit::SkinTool::Paint;
        // `-view` opens View, whose list ends in the rig's rows.
        skinWheel_.HoldOpenForShot(panel == "edit-skin-wheel-bones"  ? edit::SkinSubmenu::BonesHere
                                   : panel == "edit-skin-wheel-view" ? edit::SkinSubmenu::View
                                                                     : edit::SkinSubmenu::None);
        if (panel != "edit-skin-wheel")
            return true;
    }

    // `edit-skin` itself: the Bone view, with the points that bone moves most
    // selected, so the panel's table has rows and the view has dots.
    view.view = static_cast<u32>(renderer::core::WeightViewMode::Bone);
    if (best == wem::kInvalidNode)
        return true;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        std::vector<u32> heavy;
        for (u32 v = 0; v < mesh.skin.vertexCount() && heavy.size() < 40; ++v)
            for (const wem::geom::Influence& influence : mesh.skin.forVertex(v))
                if (influence.bone == best && influence.weight > 0.5f) {
                    heavy.push_back(v);
                    break;
                }
        if (!heavy.empty()) {
            skinPanel_.SelectForShot(m, std::move(heavy));
            break;
        }
    }
    return true;
}

bool ViewerUI::OpenCurvesForShot(std::string_view panel, u32 stand, u32 best) {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    app.Edit().SeekTimeline(edit::ClipMs(document.clips[stand]) * 2 / 5);
    const auto keys = [&](const wem::AnimChannel* channel) {
        return channel ? edit::KeyTimes(document, stand, channel->id).size() : usize{0};
    };

    if (panel == "edit-curves-track") {
        if (best == wem::kInvalidNode)
            return false;
        // The rotation when it has keys to compare, else the busiest channel.
        const wem::AnimChannel* channel = nullptr;
        for (const u8 kind : {edit::kTrsRotation, edit::kTrsTranslation, edit::kTrsScale}) {
            const wem::AnimChannel* candidate = edit::TrsChannel(document.models[model], best, kind);
            if (keys(candidate) >= 3 && (!channel || kind == edit::kTrsRotation))
                channel = candidate;
            if (channel)
                break;
        }
        if (!channel)
            return false;
        const edit::TrackRow row = edit::RowOfChannel(document, model, *channel);
        curveEditor_.OpenTrack(row);
        CurveWindow* window = curveEditor_.TrackWindow(row.target);
        if (!window)
            return false;
        window->SelectForShot(row.target, 1, 1);
        keyProperties_.Open({channel->id, edit::KeyTimes(document, stand, channel->id)[1]});
        return true;
    }

    // `edit-curves-clear`: Delete All Keys asked of the busiest bone's first
    // keyed transform.
    if (panel == "edit-curves-clear") {
        if (best == wem::kInvalidNode)
            return false;
        for (const u8 kind : {edit::kTrsTranslation, edit::kTrsRotation, edit::kTrsScale}) {
            const wem::AnimChannel* channel = edit::TrsChannel(document.models[model], best, kind);
            if (keys(channel) == 0)
                continue;
            const edit::TrackRow row = edit::RowOfChannel(document, model, *channel);
            curveEditor_.OpenTrack(row);
            CurveWindow* window = curveEditor_.TrackWindow(row.target);
            if (!window)
                return false;
            window->ClearForShot(row);
            return true;
        }
        return false;
    }

    if (panel == "edit-curves-rest") {
        // A track Stand does not key and could: the busiest bone's first, else
        // any node's.
        const wem::NodeTree* tree = session->Nodes();
        std::optional<edit::TrackRow> rest;
        const auto look = [&](u32 node) {
            for (const edit::TrackRow& row : edit::NodeTracks(document, model, node)) {
                const wem::AnimChannel* channel = edit::FindChannel(document.models[model], row.target);
                const wem::SubTrack* track = channel ? edit::FindSubTrack(document.clips[stand], channel->id) : nullptr;
                if ((!track || track->times.empty()) &&
                    edit::CanKeyTrack(document, model, stand, row.target).ok() &&
                    track_ui::KeyRefusal(*session, row).empty()) {
                    rest = row;
                    return;
                }
            }
        };
        if (best != wem::kInvalidNode)
            look(best);
        for (u32 n = 0; !rest && tree && n < tree->size(); ++n)
            look(n);
        if (!rest)
            return false;
        curveEditor_.OpenTrack(*rest);
        // And a track on a global loop's clock, where the model keys one.
        for (const u32 loop : edit::ListTimelineClips(document, model).globalLoops) {
            for (const wem::SubTrackContainer& container : document.clips[loop].containers) {
                for (const wem::SubTrack& track : container.subTracks) {
                    const wem::AnimChannel* channel = document.models[model].animChannels.find(track.channel);
                    if (!channel || track.times.empty())
                        continue;
                    // Under the first, so both can be seen.
                    const edit::TrackRow row = edit::RowOfChannel(document, model, *channel);
                    curveEditor_.OpenTrack(row);
                    if (CurveWindow* window = curveEditor_.TrackWindow(row.target))
                        window->PlaceForShot(ImVec2(ui::kCurveTrackWindowWidth * 0.55f,
                                                    ui::kCurveTrackWindowHeight + ImGui::GetFrameHeight() * 2.0f));
                    return true;
                }
            }
        }
        return true;
    }

    // `edit-curves-filters`: the tool window's tree on every node, nested,
    // listing rotations alone and leaving helpers out, so a helper with a bone
    // under it is listed dimmed.
    if (panel == "edit-curves-filters") {
        curveEditor_.OpenTool({}, false);
        CurveWindow* tool = curveEditor_.ToolWindow();
        if (!tool)
            return false;
        tool->Tree()->SetFollowSelection(false);
        tool->Tree()->SetFiltersForShot(CurveTree::kRotation,
                                        edit::kAllNodeFamilies & ~edit::NodeFamilyBit(edit::NodeFamily::Helper), false);
        // The busiest bone's rotation in the graph, its row revealed.
        std::vector<edit::TrackRow> rows;
        if (best != wem::kInvalidNode)
            for (const edit::TrackRow& row : edit::NodeTracks(document, model, best))
                if (row.target.channel == wem::Channel::Rotation)
                    rows.push_back(row);
        tool->Tree()->Select(rows);
        return true;
    }

    // `edit-curves-texture`: a layer's texture track in a track window on the
    // clock its keys run on, a global loop's included, its second key selected:
    // the key bar's texture, picked by name from the layer's set. A model that
    // keys none gets a keyed set on its first geoset's material.
    if (panel == "edit-curves-texture") {
        const wem::Model& source = document.models[model];
        const wem::AnimChannel* channel = nullptr;
        for (const wem::AnimChannel& each : source.animChannels.channels)
            if (!channel && edit::IsTextureTrack(each.target, each.valueType) &&
                each.target.material.profile == session->Profile() && wem::ClockOwner(document, model, each.id))
                channel = &each;
        u32 clip = stand;
        if (channel) {
            clip = static_cast<u32>(wem::ClockOwner(document, model, channel->id) - document.clips.data());
        } else {
            if (source.meshes.empty() || source.meshes[0].sections.empty() || document.textures.size() < 2)
                return false;
            const wem::TrackTarget target =
                edit::TextureTrack(session->Profile(), source.meshes[0].sections[0].materialSlot, 0, 0);
            session->Commit(edit::AnimateTrack(document, model, stand, target, wem::geom::AttrType::U32,
                                               edit::Controller::Step));
            const edit::AnimCapture capture = edit::CaptureClips(
                document, model, edit::ClipsForTrack(document, model, stand, target, wem::geom::AttrType::U32));
            const u32 texture = 1;
            const std::span<const u8> value(reinterpret_cast<const u8*>(&texture), sizeof(texture));
            edit::WriteTrackKey(document, model, stand, target, wem::geom::AttrType::U32,
                                edit::ClipMs(document.clips[stand]) / 2, value, value);
            session->Commit(edit::DiffClips(document, model, capture));
            channel = edit::FindChannel(document.models[model], target);
        }
        if (!channel)
            return false;
        app.Edit().SetTimelineClip(clip);
        const edit::TrackRow row = edit::RowOfChannel(document, model, *channel);
        curveEditor_.OpenTrack(row);
        CurveWindow* window = curveEditor_.TrackWindow(row.target);
        if (!window)
            return false;
        const wem::SubTrack* track = edit::FindSubTrack(document.clips[clip], channel->id);
        window->SelectForShot(row.target, track && track->times.size() > 1 ? 1 : 0, 1);
        return true;
    }

    // `edit-curves-visibility`: the first visibility Stand keys, in a track
    // window on its first key — the key bar's box and number — and `-multi`
    // on its first two, which take one value together.
    // `edit-curves-default`: the first visibility's Set Default Value, keyed
    // or not, asked of the animations named "stand".
    if (panel == "edit-curves-visibility" || panel == "edit-curves-visibility-multi" ||
        panel == "edit-curves-default") {
        const usize count = panel == "edit-curves-default" ? 0 : panel == "edit-curves-visibility" ? 1 : 2;
        const wem::NodeTree* nodes = session->Nodes();
        for (u32 n = 0; nodes && n < nodes->size(); ++n) {
            for (const edit::TrackRow& row : edit::NodeTracks(document, model, n)) {
                if (row.target.channel != wem::Channel::Visibility ||
                    keys(edit::FindChannel(document.models[model], row.target)) < count)
                    continue;
                curveEditor_.OpenTrack(row);
                CurveWindow* window = curveEditor_.TrackWindow(row.target);
                if (!window)
                    return false;
                if (panel == "edit-curves-default")
                    window->DefaultForShot(*session, row, "stand");
                else
                    window->SelectForShot(row.target, 0, count);
                return true;
            }
        }
        return false;
    }

    if (panel == "edit-curves") {
        if (best == wem::kInvalidNode)
            return false;
        // Handles are drawn on Hermite and Bezier keys: the translation made
        // Hermite when it is not one of them.
        const wem::AnimChannel* channel = edit::TrsChannel(document.models[model], best, edit::kTrsTranslation);
        if (keys(channel) < 3)
            return false;
        const edit::Controller controller = edit::ControllerOf(document, model, *channel);
        if (controller != edit::Controller::Hermite && controller != edit::Controller::Bezier &&
            !session->Commit(edit::SetController(document, model, channel->id, edit::Controller::Hermite)))
            return false;
        curveEditor_.OpenTool({}, true);
        CurveWindow* tool = curveEditor_.ToolWindow();
        if (!tool)
            return false;
        const wem::Node& node = session->Nodes()->nodes[best];
        tool->Tree()->SetSearch(node.name);
        tool->SelectForShot(edit::TrsTarget(best, edit::kTrsTranslation), 0, 3, true);
        return true;
    }

    // `edit-curves-normalized`: the first light's intensity and colour.
    const wem::NodeTree* tree = session->Nodes();
    for (u32 n = 0; tree && n < tree->size(); ++n) {
        if (tree->nodes[n].kind != wem::NodeKind::Light)
            continue;
        std::vector<edit::TrackRow> rows;
        for (const edit::TrackRow& row : edit::NodeTracks(document, model, n))
            if ((row.target.channel == wem::Channel::Intensity || row.target.channel == wem::Channel::Color) &&
                row.target.sub == 0)
                rows.push_back(row);
        if (rows.size() != 2)
            return false;
        // Keyed in Stand where the model does not key them: an intensity
        // swelling to twice its rest and back, and a colour warming, so two
        // ranges that share no axis are on one graph.
        const u32 end = edit::ClipMs(document.clips[stand]);
        for (const edit::TrackRow& row : rows) {
            const wem::AnimChannel* channel = edit::FindChannel(document.models[model], row.target);
            const wem::SubTrack* track = channel ? edit::FindSubTrack(document.clips[stand], channel->id) : nullptr;
            if (track && !track->times.empty())
                continue;
            const edit::AnimCapture capture = edit::CaptureClips(
                document, model, edit::ClipsForTrack(document, model, stand, row.target, row.type));
            const std::vector<u8> rest = edit::RestValue(document, model, row);
            std::vector<u8> peak = rest;
            if (row.type == wem::geom::AttrType::F32) {
                f32 v = 0.0f;
                std::memcpy(&v, rest.data(), sizeof(v));
                v = std::max(v, 1.0f) * 2.0f;
                std::memcpy(peak.data(), &v, sizeof(v));
            } else if (row.type == wem::geom::AttrType::F32x3) {
                const Vector3f warm{1.0f, 0.55f, 0.2f};
                std::memcpy(peak.data(), &warm, sizeof(warm));
            }
            edit::WriteTrackKey(document, model, stand, row.target, row.type, 0, rest, rest);
            edit::WriteTrackKey(document, model, stand, row.target, row.type, end / 2, peak, rest);
            edit::WriteTrackKey(document, model, stand, row.target, row.type, end, rest, rest);
            session->Commit(edit::DiffClips(document, model, capture));
        }
        session->Selection().Set(n);
        curveEditor_.OpenTool(rows);
        CurveWindow* tool = curveEditor_.ToolWindow();
        if (!tool)
            return false;
        tool->SetNormalize(true);
        return true;
    }
    return false;
}

} // namespace whiteout::flakes

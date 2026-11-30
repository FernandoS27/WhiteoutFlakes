#pragma once

// ============================================================================
// ViewerUI — the viewer's ImGui frame. Owns the panels and builds them in a
// fixed order each frame; the panels drive the app's subsystems, never engine
// internals.
// ============================================================================

#include "capture/export_window.h"
#include "harness/shots/shot_host.h"
#include "ui/about_window.h"
#include "ui/animation_panel.h"
#include "ui/animation_timeline.h"
#include "ui/animation_window.h"
#include "ui/auto_camera.h"
#include "ui/export_dialogs.h"
#include "ui/extents_overlay.h"
#include "ui/fracture_overlay.h"
#include "ui/game_stage_preview_overlay.h"
#include "ui/hotkeys_window.h"
#include "ui/interface_window.h"
#include "ui/layer_strip.h"
#include "ui/material_panel.h"
#include "ui/menu_bar.h"
#include "ui/mesh_panel.h"
#include "ui/mesh_wheel.h"
#include "ui/mouse_window.h"
#include "ui/new_model_dialog.h"
#include "ui/open_dialog.h"
#include "ui/portrait_overlay.h"
#include "ui/pose_strip.h"
#include "ui/profile_panel.h"
#include "ui/ribbon.h"
#include "ui/scene_merge_overlay.h"
#include "ui/scene_merge_window.h"
#include "ui/services/animation_manager.h"
#include "ui/services/create_key_dialog.h"
#include "ui/services/curve_editor.h"
#include "ui/services/element_overlay.h"
#include "ui/services/key_properties.h"
#include "ui/services/mesh_overlay.h"
#include "ui/services/node_list_window.h"
#include "ui/services/node_overlay.h"
#include "ui/services/node_panel.h"
#include "ui/services/node_paste_dialog.h"
#include "ui/services/node_wheel.h"
#include "ui/services/transform_bar.h"
#include "ui/settings_window.h"
#include "ui/skin_overlay.h"
#include "ui/skin_panel.h"
#include "ui/skin_wheel.h"
#include "ui/soft_overlay.h"
#include "ui/soft_strip.h"
#include "ui/switch_bar.h"
#include "ui/themes_window.h"
#include "ui/tvanim_window.h"
#include "ui/ui_context.h"
#include "ui/ui_frame.h"
#include "ui/viewport_menu.h"
#include "ui/workshop_panel.h"
#include "ui/workspaces/workspace_ui.h"

#include <array>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes {

struct ShortcutFrame;
class EffectStage;
class ViewerApp;

class ViewerUI {
public:
    explicit ViewerUI(ViewerApp& app);

    /// The Export Animation window, so the host can advance its live preview
    /// outside the ImGui frame.
    ExportWindow& Export() {
        return exportWindow_;
    }

    /// Between ImGui::NewFrame() and ImGui::Render(). Writes the settings file
    /// once at the end when a panel changed a persisted setting.
    void BuildFrame();

    /// After ImGui::Render(), before the main pass composites the draw data
    /// that samples them: the Materials workspace's images and preview cells.
    /// True when it changed the active scene, which the host re-publishes.
    bool RenderOffscreen(f32 dt) {
        const bool uv = Module(Workspace::Uv).RenderOffscreen(dt);
        tvAnimWindow_.EndFrame();
        const bool materials = materialPanel_.RenderOffscreen(dt);
        nodeInspector_.RenderOffscreen();
        const bool effects = Module(Workspace::Effects).RenderOffscreen(dt);
        return sceneMergeWindow_.RenderOffscreen(dt) || materials || effects || uv;
    }
    /// Free what the panels hold on the device, while it is alive.
    void Shutdown() {
        materialPanel_.Shutdown();
        sceneMergeWindow_.Shutdown();
        nodeInspector_.Shutdown();
        Module(Workspace::Effects).Shutdown();
    }

    /// The Effects workspace's stage, which the main view shows while it is up.
    EffectStage& Effects();
    /// What the mouse steers in place of the document's camera: the stage's,
    /// or Auto Animate Camera's stand-in for the model camera. Null for neither.
    renderer::Camera* SteeredCamera();

    /// The window's close button: true when nothing is unsaved and the viewer
    /// may close now. Otherwise the prompt asks about each unsaved tab, and
    /// closes the window itself once every one is answered.
    bool RequestQuit();
    /// A file handed to the viewer from outside it — dropped on the window,
    /// opened from the Finder — as File ▸ Open would open it. Raised between
    /// frames, so it waits for the next one.
    void OpenPath(std::filesystem::path path) {
        openQueue_.push_back(std::move(path));
    }

    /// The `--ui-shot` harness: put the UI in the state that shows @p panel (see
    /// harness/ui_shot.h for the names). False for an unknown name or one the
    /// loaded model cannot show. Nothing is persisted.
    bool OpenPanelForShot(std::string_view panel);

    /// The half of a shot that has to happen AFTER the model is on the GPU.
    ///
    /// `SetGeosetSkin` refuses a geoset the loader has not uploaded yet
    /// (EDIT_MODE_SKIN_DESIGN.md §11.6), and `OpenPanelForShot` runs before
    /// the first frame -- so a shot that makes an edit there is a shot of the
    /// OVERLAY following the edit while the model does not. A shot whose claim
    /// is about the live skin makes its edit here instead. True when this panel
    /// did something, so the harness settles again before capturing.
    bool EditAfterSettleForShot(std::string_view panel);

    /// The pose strip's last control's right edge and the strip's width, for
    /// the harness's fit line (EDIT_MODE_SKIN_UX_PLAN.md G-U6).
    std::pair<f32, f32> PoseStripFitForShot() const {
        return poseStrip_.Fit();
    }
    /// The primary selected node's name and where its marker stood, for the
    /// harness's selection line: a gizmo drag is read back by position.
    std::optional<std::pair<std::string, ImVec2>> SelectionScreenForShot() const;
    /// What the harness hands a scenario that is not a member of this class,
    /// and reads a walked use case's answers through (harness/shots/shot_host.h).
    shots::ShotHost Shots() const {
        return {ctx_.app, workspaces_};
    }
    /// The settings saved at the end of the next frame, as a changed setting
    /// has them saved (`--settings-round-trip`).
    void MarkSettingsDirty() {
        ctx_.MarkSettingsDirty();
    }

    /// §7.1: whether the node editor owns the left mouse button. The orbit
    /// camera stands down for it exactly as it does for ImGui.
    bool EditorWantsMouse() const {
        return nodeOverlay_.WantsMouse() || meshOverlay_.WantsMouse() ||
               elementOverlay_.WantsMouse() || skinOverlay_.WantsMouse() || Module(Workspace::Uv).WantsMouse() ||
               Module(Workspace::Normals).WantsMouse() || Module(Workspace::Physics).WantsMouse() ||
               sceneMergeOverlay_.WantsMouse() || portraitOverlay_.WantsMouse() ||
               fractureOverlay_.WantsMouse() || softOverlay_.WantsMouse() ||
               Module(Workspace::Effects).WantsMouse() || stagePreviewOverlay_.WantsMouse();
    }
    /// The wheel, which only the element levels ever take, and only while a
    /// Connect or Loop Cut preview is reading it as a segment count
    /// (EDIT_MODE_MODELLING_UX_DESIGN.md §7.3).
    bool EditorWantsScroll() const {
        return elementOverlay_.WantsScroll();
    }

private:
    /// `BuildFrame`'s phases (ui/viewer_frame.cpp), called in this order;
    /// between the first two are the keys, `HandleShortcuts`.
    void BuildChrome(UiFrame& frame);
    void BuildRibbonAndTabs(UiFrame& frame);
    void BuildPanels(UiFrame& frame);
    void BuildViewBar(UiFrame& frame);
    void BuildWindows(UiFrame& frame);
    ViewFrame BuildViewFrame(UiFrame& frame);
    void BuildViews(ViewFrame& viewFrame);
    void BuildModals(UiFrame& frame);
    void FinishFrame(UiFrame& frame);
    WorkspaceUi& Module(Workspace workspace) const {
        return *workspaces_[static_cast<usize>(workspace)];
    }
    /// A host-side widget the renderer has no notion of (imgui_viewcube.h),
    /// offset below the ribbon and, with documents open, the tab strip.
    void BuildViewCube();
    /// Every command key, through the hotkeys registry (ui/hotkeys.h): the
    /// file commands, undo and redo, and each workspace's own.
    void HandleShortcuts();
    /// `HandleShortcuts`' sections, called in its order. One that answers true
    /// took the frame's keys. The first three run before its guard: the shell's
    /// file and view keys, the hold-to-compare, a Mesh drag's Cancel.
    bool ShellFileKeys(const ImGuiIO& io, bool asking);
    void HoldReposeCompare(const DocumentState& state, const ImGuiIO& io);
    bool MeshDragCancelKey(const DocumentState& state, const ImGuiIO& io);
    bool DeleteKey(const ShortcutFrame& keys, CurveWindow* curves);
    bool CurveKeys(const ShortcutFrame& keys, CurveWindow* curves);
    bool AnimationManagerKeys(const ShortcutFrame& keys);
    bool MaterialKeys(const ShortcutFrame& keys);
    bool NodeToolKeys(const ShortcutFrame& keys);
    void TimelineKeys(const ShortcutFrame& keys);
    void SceneMergeToolKeys(const ShortcutFrame& keys);
    void PortraitToolKeys(const ShortcutFrame& keys);
    void SoftBodyToolKeys(const ShortcutFrame& keys);
    void FractureToolKeys(const ShortcutFrame& keys);
    void AnimLayersToolKeys(const ShortcutFrame& keys);
    bool NodeViewKeys(const ShortcutFrame& keys);
    bool MeshKeys(const ShortcutFrame& keys);
    bool SkinKeys(const ShortcutFrame& keys);
    void SaveUndoKeys(const ShortcutFrame& keys);
    /// Carry out last frame's go-to button (`UiContext::GoTo`): the object
    /// selected, its workspace up, on the tab that shows it.
    void FollowGoTo();
    /// Last in the frame, once its clicks and keys have done their work: the
    /// selection's journal (`EditSession::RecordSelection`) and the options a
    /// new tab opens with (`EditService::KeepDefaults`).
    void KeepEditState();
    /// Isolate Hold, isolating the selection while it is down (§6). Its own
    /// function because it runs BEFORE the guards the rest of the shortcuts
    /// take: a hold that misses its release is a mode stuck on.
    void HoldIsolateFocus(edit::EditSession& session, const DocumentState& state,
                          const ImGuiIO& io);
    /// The modelling tools' keys in the Mesh workspace
    /// (EDIT_MODE_MODELLING_DESIGN.md §5.2), true when one of them ran.
    bool HandleMeshToolKeys(edit::EditSession& session);
    /// What the unsaved-edits prompt is asking before: File ▸ Close Editor,
    /// which reloads the file from disk (§2.1), a tab's close button, or the
    /// viewer closing.
    enum class Closing : u8 { None, Editor, Tab, Viewer };
    /// Save, Don't Save or Cancel, raised by those three and asked only when
    /// the tab has unsaved edits.
    void BuildUnsavedModal();
    /// Put the prompt up about tab @p tab, which becomes the active one.
    void AskUnsaved(Closing kind, i32 tab);
    /// Tab @p tab to the close queue, once.
    void QueueTabClose(i32 tab);
    /// The `edit-curves*` shots (OpenPanelForShot): @p stand is the clip on
    /// the timeline and @p best the node with the most transform keys in it.
    bool OpenCurvesForShot(std::string_view panel, u32 stand, u32 best);
    /// The blocks of `OpenPanelForShot` that are a workspace's: each takes its own
    /// names and answers nothing for another's, so the chain goes on.
    std::optional<bool> OpenNodesForShot(std::string_view panel);
    std::optional<bool> OpenMaterialsForShot(std::string_view panel);
    std::optional<bool> OpenAnimationsForShot(std::string_view panel);
    /// The `edit-mesh*` shots (OpenPanelForShot).
    bool OpenMeshForShot(std::string_view panel);
    /// The Skin workspace's shots (EDIT_MODE_SKIN_DESIGN.md §17, S8).
    bool OpenSkinForShot(std::string_view panel);
    /// `edit-nodes-repose-free-move`, `-apply` and `-clip`: the gesture, the
    /// press and the take, once the actor is on the GPU.
    bool ReposeAfterSettleForShot(std::string_view panel);
    /// `EditAfterSettleForShot` for the Skin workspace.
    bool EditSkinAfterSettleForShot(std::string_view panel);
    /// The Profiles workspace's shots.
    bool OpenProfilesForShot(std::string_view panel);
    bool OpenWorkshopForShot(std::string_view panel);
    /// The workspace layout's shots: the panel dragged, floating, minimized,
    /// a window maximized, the rail reordered.
    bool OpenLayoutForShot(std::string_view panel);
    /// The TVAnim Editor's shots (EDIT_MODE_TVANIM_PLAN.md TV2).
    bool OpenTvAnimForShot(std::string_view panel);
    /// `--ui-shot-panel icons`: every ribbon glyph under its name, over
    /// everything else (EDIT_MODE_SKIN_UX_PLAN.md G-U0).
    void BuildIconSheet();

    // Declaration order is construction order: each panel takes the ones above it.
    UiContext ctx_;
    /// A window rather than a modal: its Viewport camera mode and its timeline
    /// scrubber both need the viewport reachable while it is open.
    ExportWindow exportWindow_;
    OpenDialog openDialog_;
    /// File ▸ New: which profile a model authored here is authored in, and the
    /// tab it opens (EDIT_MODE_DESIGN.md §1.3).
    NewModelDialog newModelDialog_;
    ExportDialogs exportDialogs_;
    SettingsWindow settings_;
    /// Preferences ▸ Hotkeys.
    HotkeysWindow hotkeys_;
    /// Preferences ▸ Mouse.
    MouseWindow mouseWindow_;
    InterfaceWindow interfaceWindow_{ctx_};
    /// Preferences ▸ Themes.
    ThemesWindow themesWindow_{ctx_};
    /// Help ▸ About.
    AboutWindow aboutWindow_{ctx_};
    AnimationWindow animationWindow_;
    /// Sequences (EDIT_MODE_ANIMATIONS_DESIGN.md §7), which the menu
    /// strip and the ribbon's Tools group both open.
    AnimationManager animationManager_;
    /// Key Properties and the Curve Editor's windows (EDIT_MODE_CURVE_EDITOR_
    /// DESIGN.md §3), before the menus, the ribbon and the panel that open them.
    KeyProperties keyProperties_;
    CurveEditor curveEditor_;
    MenuBar menuBar_;
    /// The Mesh workspace's view half (EDIT_MODE_MESH_DESIGN.md): picking and
    /// the view's hidden set, which the viewport menu's Geosets shares. Built
    /// last with the node overlay.
    MeshOverlay meshOverlay_;
    /// The element levels' view half (EDIT_MODE_MODELLING_DESIGN.md §4, §6.2),
    /// built after the mesh overlay, which stands down at a level.
    ElementOverlay elementOverlay_;
    /// The Animations workspace's TVAnim Editor, in the UV window's place.
    TvAnimWindow tvAnimWindow_;
    /// The Skin workspace's view half (EDIT_MODE_SKIN_DESIGN.md §3, §4): the
    /// posed pick, and the element states and weight view it hands the
    /// renderer. Declared before the menu and the panel, which both read it.
    SkinOverlay skinOverlay_;
    /// The Workshop's Scene Merger view: its groups picked and placed.
    SceneMergeOverlay sceneMergeOverlay_;
    /// Its Merge Options window, and the preview cell inside it.
    SceneMergeWindow sceneMergeWindow_;
    /// The Workshop's Portrait Maker view: the viewfinder through the portrait
    /// camera, and the portrait's lighting while it is up.
    PortraitOverlay portraitOverlay_;
    /// The Workshop's Fracture view: the meshes to break, then the draft's pieces.
    FractureOverlay fractureOverlay_;
    /// The Workshop's Extents view: the boxes the model states, around it.
    ExtentsOverlay extentsOverlay_;
    StagePreviewOverlay stagePreviewOverlay_;
    /// The Workshop's Soft Body view: the points chosen, then the body's
    /// softness and its lumps. Before the Workshop panel, which reads it.
    SoftOverlay softOverlay_;
    /// The label in the 3D view's corner and every display option behind it.
    ViewportMenu viewportMenu_;
    /// Animations' Auto Animate Camera: the model camera navigated and keyed.
    AutoCamera autoCamera_;
    /// The Nodes workspace: the viewport overlay, which the frame builds last
    /// of all — it hit-tests against what every panel has already claimed —
    /// and the right-edge inspector, whose Create tab arms the overlay's clicks.
    NodeOverlay nodeOverlay_;
    NodeInspector nodeInspector_;
    /// Select from List, which the Selection group opens.
    NodeListWindow nodeList_;
    /// The node wheel (EDIT_MODE_WHEEL_PLAN.md): a quick right click in the
    /// view. After the overlay, whose own right click — Create's cancel,
    /// Link's pick — comes first (§1).
    NodeWheel nodeWheel_;
    /// The Skin wheel (EDIT_MODE_SKIN_UX_DESIGN.md §4): the same quick right
    /// click in the Skin workspace. After the skin overlay, whose own claims on
    /// the button -- a stroke, the radial control, New Part -- come first.
    SkinWheel skinWheel_;
    /// The Mesh wheel (EDIT_MODE_MODELLING_DESIGN.md §5.7): the same quick right
    /// click in the Mesh workspace, holding the level's own tools. After the
    /// element overlay, whose own claims on the button -- cancelling a preview,
    /// ending or committing a click mode -- come first.
    MeshWheel meshWheel_;
    /// The tool bar and the level bar, the mouse's side buttons'. Before the
    /// shortcuts, which run what it takes.
    SwitchBar switchBar_;
    CreateKeyDialog createKey_;
    /// Paste in Nodes, and what it asks first about another model's materials.
    NodePasteDialog nodePaste_;
    /// The Materials workspace's right-edge panel, in the inspector's frame.
    MaterialPanel materialPanel_;
    /// The Animations workspace: its right-edge panel and the timeline under
    /// the view.
    AnimationPanel animationPanel_;
    AnimationTimeline animationTimeline_;
    LayerStrip layerStrip_;
    SoftStrip softStrip_;
    /// The Mesh workspace's right-edge panel.
    MeshPanel meshPanel_;
    /// The Skin workspace's, which prints what the overlay derived.
    SkinPanel skinPanel_;
    PoseStrip poseStrip_;
    /// Nodes' and Mesh's, in the same slot.
    TransformBar transformBar_;
    /// The Profiles workspace's right-edge panel, whose row the ribbon's
    /// Profiles group acts on.
    ProfilePanel profilePanel_;
    /// The Workshop workspace's: the Anim Transfer and its equivalence tree.
    WorkshopPanel workshopPanel_;
    /// Last: it hosts the menus and drives every panel above it.
    Ribbon ribbon_;
    /// A workspace's own panels, views and keys, in the enum's order. Made in
    /// the constructor, the one place that names every workspace.
    std::array<std::unique_ptr<WorkspaceUi>, kWorkspaceCount> workspaces_;
    /// Whether the KEY is what turned focus mode on, so releasing it turns off
    /// only what it turned on — the viewport menu latches the same bit, and a
    /// latch has to outlive a stray press of `Q` (§6).
    bool isolateByKey_ = false;
    /// The `icons` shot is up: BuildFrame draws the glyph sheet last.
    bool iconSheet_ = false;
    /// Which page of the sheet: the set outgrew one 800-pixel capture.
    i32 iconSheetPage_ = 0;
    Closing closing_ = Closing::None;
    /// The tab the prompt is asking about.
    i32 closingTab_ = -1;
    /// Quitting: the tabs answered Don't Save, which the walk over the rest
    /// skips, and whether it moves to the next one this frame.
    std::vector<i32> declined_;
    bool quitNext_ = false;
    /// Tabs a close button or the tab menu asked to close, by scene, since a
    /// close renumbers the tabs after it. Closed in turn; one with unsaved
    /// edits asks first, and Cancel drops the rest.
    std::vector<renderer::SceneId> closeQueue_;
    std::vector<std::filesystem::path> openQueue_;
    /// The `tab-menu` shot: the active tab's menu held open.
    bool tabMenuShot_ = false;
    /// The workspace and tab `KeepEditState` last saw: a frame that changes
    /// either selects nothing of the user's, whatever entering it chose.
    Workspace keptWorkspace_ = Workspace::Preview;
    u64 keptSession_ = 0;
};

} // namespace whiteout::flakes

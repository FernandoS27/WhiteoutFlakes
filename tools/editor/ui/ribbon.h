#pragma once

// ============================================================================
// The viewer's ribbon: the rail down the left edge (the File tile and the mode
// tabs), the menu row along the top, and the groups of commands under it —
// what used to be the main menu bar plus the toolbar strip.
//
// The widget itself is host-agnostic and lives in tools/common/imgui_ribbon.h;
// this is only what the viewer puts in it.
// ============================================================================

#include "documents/document.h"
#include "imgui_ribbon.h"

namespace whiteout::flakes {

class AnimationManager;
class CurveEditor;
class AnimationWindow;
class FaceLinesWindow;
class ExportDialogs;
class ExportWindow;
class MenuBar;
class OpenDialog;
class SettingsWindow;
struct UiContext;
struct UiFrame;

class Ribbon {
public:
    Ribbon(UiContext& ctx, MenuBar& menus, AnimationWindow& animationWindow, OpenDialog& openDialog,
           ExportDialogs& exportDialogs, ExportWindow& exportWindow, SettingsWindow& settings,
           AnimationManager& animationManager, CurveEditor& curveEditor, FaceLinesWindow& faceLines);

    /// The rail, then the groups: the shell's, and the shown workspace's from
    /// its module.
    void Build(UiFrame& frame);

    /// The active document's mode and workspace, which is what the rail draws
    /// and what decides the group list. Per document, like every other
    /// `DocumentState` field: switching tabs moves nothing.
    ViewerMode Mode() const;
    Workspace ActiveWorkspace() const;

    /// The `--ui-shot` harness: hold one of the shell's popups open ("##file",
    /// "##editmodel") — re-requested every frame, because a window appearing
    /// takes focus and closes popups.
    void HoldPopupOpen(const char* id) {
        shotPopupId_ = id;
    }

private:
    void BuildRail();
    void BuildDocumentGroup();
    /// Enter Edit Mode in Preview, and Apply / Undo / Redo once in it.
    void BuildEditGroup(UiFrame& frame);
    void BuildPlaybackGroup();
    /// Play or Pause, Restart, and a StarCraft II model's animation files: large
    /// buttons, or @p compact, one row of small ones inside the caller's rows.
    void BuildTransport(bool compact);
    /// Preview's: the animation, with the transport under it.
    void BuildSceneGroup();
    /// The animation alone, for the Scene group that is paired with Tools.
    void BuildSceneRows();
    void BuildAnimationCombo();
    /// A line for the focus actor's face, its voice and where it comes from.
    void BuildFaceGroup();
    void BuildToolsGroup();
    // ---- The Animations workspace ----
    /// The Animation group's buttons, which BuildToolsGroup places before
    /// Tools: Sequences, Curve Editor, TVAnim Editor and Reduce Keys.
    void BuildAnimationTools();
    bool ShotHolds(const char* popupId) const;

    UiContext& ctx_;
    MenuBar& menus_;
    AnimationWindow& animationWindow_;
    OpenDialog& openDialog_;
    ExportDialogs& exportDialogs_;
    ExportWindow& exportWindow_;
    SettingsWindow& settings_;
    /// The Animation group's Sequences and Curve Editor.
    AnimationManager& animationManager_;
    CurveEditor& curveEditor_;
    /// What the Face group's set opens.
    FaceLinesWindow& faceLines_;
    const char* shotPopupId_ = nullptr;
    /// What the Face group's line list is narrowed to while it is open.
    std::string faceFilter_;
    /// A rail tab was dragged to another place by this press: its release
    /// moves the tab, it does not open the workspace.
    bool railDragged_ = false;
};

} // namespace whiteout::flakes

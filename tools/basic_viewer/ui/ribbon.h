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
#include "ui/d3_equip_popup.h"

namespace whiteout::flakes {

class AnimationManager;
class CurveEditor;
class AnimationWindow;
class ExportDialogs;
class ExportWindow;
class MaterialPanel;
class MenuBar;
class MeshOverlay;
class SkinOverlay;
class MeshPanel;
class NodeListWindow;
class NodeOverlay;
class OpenDialog;
class ProfilePanel;
class SettingsWindow;
class WowAppearance;
struct UiContext;

class Ribbon {
public:
    Ribbon(UiContext& ctx, MenuBar& menus, AnimationWindow& animationWindow, OpenDialog& openDialog,
           ExportDialogs& exportDialogs, ExportWindow& exportWindow, SettingsWindow& settings,
           NodeOverlay& nodeOverlay, NodeListWindow& nodeList, MaterialPanel& materialPanel,
           AnimationManager& animationManager, CurveEditor& curveEditor, MeshPanel& meshPanel,
           MeshOverlay& meshOverlay, SkinOverlay& skinOverlay, ProfilePanel& profilePanel);

    void Build();

    /// The active document's mode and workspace, which is what the rail draws
    /// and what decides the group list. Per document, like every other
    /// `DocumentState` field: switching tabs moves nothing.
    ViewerMode Mode() const;
    Workspace ActiveWorkspace() const;

    /// The `--ui-shot` harness: hold one of the ribbon's popups open
    /// ("##file", "##export", "##d3equip", "##customize") — re-requested every
    /// frame, because a window appearing takes focus and closes popups.
    void HoldPopupOpen(const char* id) {
        shotPopupId_ = id;
    }

private:
    void BuildRail();
    void BuildDocumentGroup();
    /// Enter Edit Mode in Preview, and Apply / Undo / Redo once in it.
    void BuildEditGroup();
    void BuildPlaybackGroup();
    void BuildSceneGroup();
    void BuildLookGroup();
    void BuildToolsGroup();
    // ---- The Nodes workspace (EDIT_MODE_DESIGN.md §4) ----
    /// All, None, Invert, Subtree and List; and Delete, in Nodes only — in
    /// Animations, Del erases keys (EDIT_MODE_ANIMATIONS_DESIGN.md §2.3).
    void BuildSelectionGroup(bool withDelete);
    /// Link and Unlink: the selection's parent.
    void BuildHierarchyGroup();
    void BuildTransformGroup();
    // ---- The Materials workspace (EDIT_MODE_MATERIALS_DESIGN.md §2.3) ----
    /// New, Copy, Delete, Rename and Purge, for whichever list the panel shows.
    void BuildLibraryGroup();
    /// The sample's options: shape, backdrop, tiling, Animate and the view.
    void BuildPreviewGroup();
    // ---- The Mesh workspace (EDIT_MODE_MESH_DESIGN.md §2.3) ----
    /// All, None, Invert and By Material, over meshes.
    void BuildMeshSelectionGroup();
    /// Merge, disabled with its refusal as the tooltip while one applies.
    void BuildMeshGroup();
    // ---- The Skin workspace (EDIT_MODE_SKIN_DESIGN.md §2.3) ----
    /// Select, Paint, Envelopes, Pose: what a left drag in the view does.
    void BuildSkinToolGroup();
    /// The selection mode, and the commands over points.
    void BuildSkinSelectionGroup();
    /// Rigid, and the weight algebra's own commands (§6.3).
    void BuildSkinAssignGroup();
    /// Auto and its method, and what copies weights from somewhere else.
    void BuildSkinGenerateGroup();
    /// Replace Bone's second bone, picked from the model's Bones (§6.4).
    void BuildSkinReplace(f32 width);
    /// Sets ▾, the saved selections (§3.7).
    void BuildSkinSets(f32 width);
    // ---- The Profiles workspace ----
    /// Add, Make Active and Delete, on the panel's row.
    void BuildProfilesGroup();
    void BuildWowControls(WowAppearance& wow);
    void BuildD3Equip();
    /// The widest caption of the rows in one group, so its controls line up.
    f32 RowLabelWidth(const char* const* keys, i32 count) const;
    /// The width a column of small buttons needs for @p keys, so a stack of them
    /// is one block rather than a ragged edge.
    f32 ColumnWidth(const char* const* keys, i32 count) const;
    bool ShotHolds(const char* popupId) const;

    UiContext& ctx_;
    MenuBar& menus_;
    AnimationWindow& animationWindow_;
    OpenDialog& openDialog_;
    ExportDialogs& exportDialogs_;
    ExportWindow& exportWindow_;
    SettingsWindow& settings_;
    /// Link's pick lives in the viewport, and Select from List is a window of
    /// its own; the ribbon only starts them.
    NodeOverlay& nodeOverlay_;
    NodeListWindow& nodeList_;
    /// The Library group acts on the list this panel shows.
    MaterialPanel& materialPanel_;
    /// Tools ▸ Animations, in every Edit Mode workspace.
    AnimationManager& animationManager_;
    /// Tools ▸ Curve Editor, in Animations.
    CurveEditor& curveEditor_;
    /// Merge asks the panel, which owns the popup; framing asks the overlay.
    MeshPanel& meshPanel_;
    MeshOverlay& meshOverlay_;
    SkinOverlay& skinOverlay_;
    /// The row the Profiles group acts on, and what Add derives from.
    ProfilePanel& profilePanel_;
    /// What Add Bone gives the primary bone, and whether Rigid per Island drops
    /// the "a whole island goes to one bone" rule. Ribbon state, not the
    /// document's: they are how the buttons are set, not how the model is.
    f32 skinAmount_ = 0.5f;
    bool skinSplitIslands_ = false;
    /// The name Sets ▾ saves or renames under.
    char skinSetName_[64] = {};
    D3EquipPopup d3Equip_;
    const char* shotPopupId_ = nullptr;
};

} // namespace whiteout::flakes

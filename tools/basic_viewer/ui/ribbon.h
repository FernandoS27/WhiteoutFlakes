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
#include "edit/element_selection.h"
#include "imgui_ribbon.h"
#include "ui/bone_picker.h"
#include "ui/d3_equip_popup.h"

#include <vector>

namespace whiteout::flakes {

class AnimationManager;
class CurveEditor;
class AnimationWindow;
class ExportDialogs;
class ExportWindow;
class MaterialPanel;
class MenuBar;
class MeshOverlay;
class ElementOverlay;
class SkinOverlay;
class MeshPanel;
class NodeListWindow;
class NodeOverlay;
class OpenDialog;
class ProfilePanel;
class UvRibbon;
class NormalsRibbon;
class PhysicsRibbon;
class EffectRibbon;
class SettingsWindow;
class WowAppearance;
struct UiContext;

namespace edit {
struct TransformOptions;
}

class Ribbon {
public:
    Ribbon(UiContext& ctx, MenuBar& menus, AnimationWindow& animationWindow, OpenDialog& openDialog,
           ExportDialogs& exportDialogs, ExportWindow& exportWindow, SettingsWindow& settings,
           NodeOverlay& nodeOverlay, NodeListWindow& nodeList, MaterialPanel& materialPanel,
           AnimationManager& animationManager, CurveEditor& curveEditor, MeshPanel& meshPanel,
           MeshOverlay& meshOverlay, ElementOverlay& elementOverlay, SkinOverlay& skinOverlay,
           ProfilePanel& profilePanel, UvRibbon& uvRibbon, PhysicsRibbon& physicsRibbon,
           EffectRibbon& effectRibbon, NormalsRibbon& normalsRibbon);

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
    /// The Scene group's rows: the animation the model plays.
    void BuildSceneRows();
    void BuildLookGroup();
    void BuildWc3Look();
    void BuildToolsGroup();
    // ---- The Nodes workspace (EDIT_MODE_DESIGN.md §4) ----
    /// All, None, Invert, Subtree and List; and Delete, in Nodes only — in
    /// Animations, Del erases keys (EDIT_MODE_ANIMATIONS_DESIGN.md §2.3).
    void BuildSelectionGroup(bool withDelete);
    /// Link and Unlink: the selection's parent.
    void BuildHierarchyGroup();
    void BuildTransformGroup();
    // ---- The Animations workspace ----
    /// The Animation group's buttons, which BuildToolsGroup places before
    /// Tools: Sequences, Curve Editor, TVAnim Editor and Reduce Keys.
    void BuildAnimationTools();
    // ---- The Materials workspace (EDIT_MODE_MATERIALS_DESIGN.md §2.3) ----
    /// New, Copy, Delete, Rename and Purge, for whichever list the panel shows.
    void BuildLibraryGroup();
    /// The sample's options: shape, backdrop, tiling, Animate and the view.
    void BuildPreviewGroup();
    // ---- The Mesh workspace (EDIT_MODE_MESH_DESIGN.md §2.3) ----
    /// All, None, Invert and By Material, over meshes.
    void BuildMeshSelectionGroup();
    /// Merge, disabled with its refusal as the tooltip while one applies, and
    /// beside it Duplicate and Delete over the selected meshes (§7.5).
    void BuildMeshGroup();
    /// The Mesh level's gizmo: Move, Rotate, Scale, Space and the grid snap,
    /// over whole meshes (EDIT_MODE_MODELLING_UX_DESIGN.md §7.5).
    void BuildMeshTransformGroup();
    /// The Space and Snap rows Nodes has, for the Mesh workspace's gizmos: the
    /// same four spaces, Parent being the bone the selection is bound to.
    /// @p spaceTip is Space's tooltip; null has none.
    void BuildMeshSpaceRows(edit::TransformOptions& gizmo, bool live,
                            const char* spaceTip = "edit.space.mesh.tip");
    // ---- The Physics workspace (EDIT_MODE_PHYSICS_REDESIGN.md §10) ----
    /// Move, Rotate and Scale as glyphs beside Space and Snap, so Selection,
    /// Create and this stay open at 1280.
    void BuildCompactTransformGroup();
    // ---- The Mesh workspace's levels (EDIT_MODE_MODELLING_DESIGN.md §5.1) ----
    /// Mesh, Vertex, Edge, Border and Polygon: five toggles, keys 5 and 1-4.
    void BuildMeshLevelGroup();
    /// The Mesh level's Create, Topology and LODs groups.
    void BuildMeshLevelExtras();
    /// An element level's Selection, Transform and own groups.
    void BuildElementLevelGroups(edit::MeshLevel level);
    // ---- The Skin workspace (EDIT_MODE_SKIN_UX_DESIGN.md §3) ----
    /// Select, Paint, Envelopes, Pose: what a left drag in the view does.
    void BuildSkinToolGroup();
    /// What a click picks and a drag draws, then the commands over points.
    void BuildSkinSelectionGroup();
    /// Rigid, and the weight algebra's own commands (§6.3), as glyphs.
    void BuildSkinWeightsGroup();
    /// Auto as a split button, and what copies weights from somewhere else.
    void BuildSkinGenerateGroup();
    /// Replace ▾'s glyph and its popup: the second bone, from the bone picker.
    void BuildSkinReplace();
    /// Sets ▾'s popup, under @p anchor: the saved selections (§3.7).
    void BuildSkinSets(const ui::PopupAnchor& anchor);
    /// Mirror ▾'s popup: the axis, the direction, the walk, Select Mirror.
    void BuildSkinMirrorMenu();
    /// Transfer ▾'s popup: the source meshes, the reach, Transfer.
    void BuildSkinTransferMenu();
    /// The meshes Transfer reads as Transfer ▾ has them set.
    std::vector<u32> TransferSources(const edit::EditSession& session);
    // ---- The Profiles workspace ----
    /// Add, Make Active and Delete, on the panel's row.
    void BuildProfilesGroup();
    void BuildWorkshopGroup();
    void BuildWowControls(WowAppearance& wow);
    void BuildWmoDoodadSets(WowAppearance& wow);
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
    /// The Animation group's Sequences and Curve Editor.
    AnimationManager& animationManager_;
    CurveEditor& curveEditor_;
    /// Merge asks the panel, which owns the popup; framing asks the overlay.
    MeshPanel& meshPanel_;
    MeshOverlay& meshOverlay_;
    ElementOverlay& elementOverlay_;
    SkinOverlay& skinOverlay_;
    /// The row the Profiles group acts on, and what Add derives from.
    ProfilePanel& profilePanel_;
    /// The UV workspace's groups, which live beside its panel and overlay.
    UvRibbon& uvRibbon_;
    PhysicsRibbon& physicsRibbon_;
    EffectRibbon& effectRibbon_;
    NormalsRibbon& normalsRibbon_;
    /// Whether Rigid per Island drops the "a whole island goes to one bone"
    /// rule. Ribbon state, not the document's: it is how the menu is set, not
    /// how the model is.
    bool skinSplitIslands_ = false;
    /// The name Sets ▾ saves or renames under.
    char skinSetName_[64] = {};
    /// Transfer ▾'s source meshes, per mesh, and what they were chosen for: a
    /// merge renumbers the meshes, and another document has other ones.
    std::vector<u8> transferSources_;
    u32 transferFor_ = ~0u;
    u64 transferSession_ = 0;
    /// Replace ▾'s bone picker (UX §6.4).
    BonePicker bonePicker_;
    D3EquipPopup d3Equip_;
    const char* shotPopupId_ = nullptr;
    /// A rail tab was dragged to another place by this press: its release
    /// moves the tab, it does not open the workspace.
    bool railDragged_ = false;
};

} // namespace whiteout::flakes

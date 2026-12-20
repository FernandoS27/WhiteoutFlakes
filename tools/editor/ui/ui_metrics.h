#pragma once

// ============================================================================
// Sizes and colours the viewer's UI is laid out with, named by what they size.
//
// Widths are pixels at 100 % display scale: ApplyImGuiDpiScale scales fonts and
// style spacing but not these (BASIC_VIEWER_REFACTOR_PLAN.md B7).
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::ui {

inline constexpr const char* kWindowTitle = "WhiteoutFlakes+";
inline constexpr i32 kDefaultWindowWidth = 1024;
inline constexpr i32 kDefaultWindowHeight = 768;

/// The document tab strip: one frame height plus this. The ribbon sizes itself
/// (tools/common/imgui_ribbon.h).
inline constexpr f32 kStripPadding = 8.0f;

// ---- Modal dialogs ----
inline constexpr f32 kDialogButtonWidth = 120.0f;
inline constexpr f32 kDialogCancelWidth = 80.0f;

struct Rgba {
    f32 r, g, b, a;
};
/// A failed save or attach, said in the dialog that caused it.
inline constexpr Rgba kErrorText = {1.0f, 0.45f, 0.35f, 1.0f};
/// A choice that looks wrong but is the user's to keep, said beside it.
inline constexpr Rgba kCautionText = {1.0f, 0.75f, 0.35f, 1.0f};

// ---- The ribbon's controls ----
inline constexpr f32 kSequenceComboWidth = 220.0f;
inline constexpr f32 kCameraComboWidth = 140.0f;
inline constexpr f32 kSkinComboWidth = 160.0f;
inline constexpr f32 kLightingComboWidth = 120.0f;
inline constexpr f32 kCustomizeSliderWidth = 140.0f;

// ---- The viewport's menu ----
/// How far the label sits in from the 3D view's top-left corner.
inline constexpr f32 kViewportLabelInset = 8.0f;
/// Its plate: dark and see-through, because it sits over the model.
inline constexpr Rgba kViewportLabelPlate = {0.07f, 0.09f, 0.11f, 0.72f};
/// The rows the Geosets submenu grows to before it scrolls: a WoW or Diablo III
/// character has a hundred or more.
inline constexpr f32 kGeosetMenuRows = 20.0f;

// ---- Edit Mode (EDIT_MODE_DESIGN.md) ----
inline constexpr f32 kEditSpaceComboWidth = 96.0f;
inline constexpr f32 kEditSnapStepWidth = 76.0f;
/// The node inspector down the right edge; §11 pins it rather than letting a
/// saved layout move it.
inline constexpr f32 kNodePanelWidth = 320.0f;
/// The Workshop's panel, in the same place and wider: its equivalence tree is
/// two node names a row. Its donor picker's list.
inline constexpr f32 kWorkshopPanelWidth = 440.0f;
/// How narrow and how wide (a share of the window) a docked panel's left edge
/// drags it, and how near the right edge a floating one has to be let go to
/// dock (ui/workspace_layout.h).
inline constexpr f32 kSidePanelMinWidth = 240.0f;
inline constexpr f32 kSidePanelMaxShare = 0.6f;
inline constexpr f32 kSidePanelDockReach = 32.0f;
/// Anim Layers' weight graph, across the Workshop panel.
inline constexpr f32 kLayerGraphHeight = 160.0f;
/// Anim Layers' strip: the names column, and a bar's row in frame heights.
inline constexpr f32 kLayerStripNamesWidth = 230.0f;
inline constexpr f32 kLayerStripRowRows = 1.2f;
/// Physics ▸ Simulate's strip (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §5.1): the
/// names column, a lane in frame heights, the speed combo and the
/// recording's state.
inline constexpr f32 kPhysicsStripNamesWidth = 160.0f;
inline constexpr f32 kPhysicsStripRowRows = 0.95f;
inline constexpr f32 kPhysicsStripSpeedWidth = 52.0f;
inline constexpr f32 kPhysicsStripStateWidth = 130.0f;
inline constexpr f32 kWorkshopPickerWidth = 280.0f;
/// Select from List's first size; the user can pull it larger.
inline constexpr f32 kNodeListWidth = 340.0f;
inline constexpr f32 kNodeListHeight = 460.0f;
/// The Physics list's (EDIT_MODE_PHYSICS_REDESIGN.md §6): wider, for its columns.
inline constexpr f32 kPhysicsListWidth = 640.0f;
inline constexpr f32 kPhysicsListHeight = 480.0f;
/// Cloth ▾'s Targets: a section's or a stage's name.
inline constexpr f32 kPhysicsTargetComboWidth = 200.0f;
/// The gizmo's screen-constant radius, and the picker's tolerances, at 100 %.
inline constexpr f32 kGizmoRadius = 110.0f;
inline constexpr f32 kNodePickRadius = 9.0f;
inline constexpr f32 kNodeLinkPickRadius = 5.0f;
/// A body's edges — a collider's wireframe, an emitter's plane. Wider than a
/// link's: a collider is thin lines far from anything else, and it is the whole
/// of what there is to aim at.
inline constexpr f32 kNodeBodyPickRadius = 7.0f;
/// One marker unit, in pixels: what a helper's dummy box and a bone's joint
/// measure on screen before the view's own scale. The node bodies are 3D, so
/// this is the size they are kept AT — a helper is the same size on a footman
/// and on a siege engine.
inline constexpr f32 kNodeMarkerPixels = 15.0f;
/// A drag shorter than this is a click, not a marquee. The same few pixels
/// decide a quick RIGHT click from the orbit drag, in both the node wheel's
/// trigger and the orbit camera's dead zone (EDIT_MODE_WHEEL_PLAN.md §1, C3):
/// one constant, so the press that opens the menu cannot also move the view.
inline constexpr f32 kMarqueeThreshold = 4.0f;

/// The node wheel (EDIT_MODE_WHEEL_PLAN.md §6): where a sector's label sits,
/// the dead zone the pointer rests in, how far past the label the hovered wedge
/// is filled, and the overflow list's width.
inline constexpr f32 kNodeWheelRadius = 92.0f;
inline constexpr f32 kNodeWheelDeadZone = 26.0f;
inline constexpr f32 kNodeWheelReach = 44.0f;
inline constexpr f32 kNodeWheelRowWidth = 168.0f;
/// The Skin wheel (EDIT_MODE_SKIN_UX_DESIGN.md §4) keeps the node wheel's ring
/// and widens its list: a row names a Problems kind with its count, or a bone.
inline constexpr f32 kSkinWheelRowWidth = 220.0f;

// ---- The Animations workspace (EDIT_MODE_ANIMATIONS_DESIGN.md §6) ----
/// The timeline's rows, in frame heights, so the strip follows the DPI scale
/// the way the ribbon does: the time slider, the track bar's ruler and its
/// keys, and the controls. The keys are three lanes, one a kind (§6.3).
inline constexpr f32 kTimelineSliderRows = 1.0f;
inline constexpr f32 kTimelineRulerRows = 0.8f;
inline constexpr f32 kTimelineKeysRows = 1.5f;
inline constexpr f32 kTimelineControlsRows = 1.45f;
/// The dope sheet in the track bar's place (EDIT_MODE_ANIMATION_NEXT_PLAN.md
/// T3): a row in frame heights, and its names column.
inline constexpr f32 kDopeRowRows = 0.9f;
inline constexpr f32 kDopeNamesWidth = 170.0f;
/// The timeline's animation combo, its time field, its time scale and its snap
/// step.
inline constexpr f32 kTimelineClipComboWidth = 180.0f;
inline constexpr f32 kTimelineTimeFieldWidth = 80.0f;
inline constexpr f32 kTimelineScaleComboWidth = 80.0f;
inline constexpr f32 kTimelineSnapComboWidth = 80.0f;
/// Space between labels the ruler leaves at least (§6.2).
inline constexpr f32 kTimelineLabelSpacing = 60.0f;
/// Multicopy Keys' list of places: room for an animation's name beside its
/// three columns, this many rows before it scrolls, and a row's time field.
inline constexpr f32 kMulticopyListWidth = 440.0f;
inline constexpr f32 kMulticopyListRows = 10.0f;
inline constexpr f32 kMulticopyTimeWidth = 64.0f;
/// The Curve Editor (EDIT_MODE_CURVE_EDITOR_DESIGN.md §3.3, §4.2): a one-number
/// curve's amber (X, Y and Z wear the theme's key colours, ui/color_theme.h), a
/// track window's first size, and the tool window's tree before the divider
/// moves.
inline constexpr Rgba kCurveSingle = {0.95f, 0.70f, 0.20f, 1.0f};
/// An event's mark on its lane (§4.11): no curve's colour, since it has none.
inline constexpr Rgba kCurveEvent = {0.80f, 0.50f, 0.95f, 1.0f};
inline constexpr f32 kCurveTrackWindowWidth = 480.0f;
inline constexpr f32 kCurveTrackWindowHeight = 260.0f;
inline constexpr f32 kCurveTreeWidth = 300.0f;
/// Sequences' first size; the user can pull it larger.
inline constexpr f32 kAnimationManagerWidth = 560.0f;
inline constexpr f32 kAnimationManagerHeight = 420.0f;

// ---- Diablo III equip popup ----
inline constexpr f32 kRegistryProgressWidth = 320.0f;
inline constexpr f32 kOutfitPresetComboWidth = 150.0f;
inline constexpr f32 kOutfitPresetNameWidth = 120.0f;
inline constexpr f32 kOutfitItemComboWidth = 230.0f;
inline constexpr f32 kOutfitDyeComboWidth = 90.0f;
inline constexpr f32 kWardrobeSetComboWidth = 180.0f;
inline constexpr f32 kWardrobeItemComboWidth = 130.0f;
inline constexpr f32 kWardrobeLookComboWidth = 150.0f;

// ---- Settings window ----
inline constexpr f32 kSettingsWindowWidth = 660.0f;
inline constexpr f32 kSettingsWindowHeight = 560.0f;

// ---- Preferences ▸ Hotkeys ----
inline constexpr f32 kHotkeysWindowWidth = 760.0f;
inline constexpr f32 kHotkeysWindowHeight = 600.0f;
/// A binding's button, wide enough for Ctrl+Shift+PageDown.
inline constexpr f32 kHotkeyButtonWidth = 150.0f;
inline constexpr f32 kSettingsProfileListWidth = 170.0f;
/// The sliders, drags and combos on a settings page.
inline constexpr f32 kSettingsFieldWidth = 180.0f;
/// The Day/Night model and variant combos, whose entries are long names.
inline constexpr f32 kSettingsWideFieldWidth = 220.0f;
/// Room a path row leaves for its buttons and label (a negative item width).
inline constexpr f32 kPathRowReserve = 180.0f;
/// The same for the "add MPQ" row, which has one button.
inline constexpr f32 kAddMpqRowReserve = 140.0f;
/// Between the two checkboxes on the IO page's CASC row.
inline constexpr f32 kIoCheckboxGap = 24.0f;

// ---- Save As ----
inline constexpr f32 kTextureFormatComboWidth = 180.0f;

// ---- Animation capture dialog ----
inline constexpr f32 kCaptureWindowWidth = 720.0f;
inline constexpr f32 kCaptureWindowHeight = 780.0f;
/// Indent of the Output and Advanced sections under their headers.
inline constexpr f32 kCaptureSectionIndent = 12.0f;
/// The recipe preset and output format combos.
inline constexpr f32 kCapturePresetComboWidth = 220.0f;
/// A clip's sequence combo, and the fill mode's.
inline constexpr f32 kCaptureClipComboWidth = 190.0f;
inline constexpr f32 kCaptureRepeatsWidth = 70.0f;
inline constexpr f32 kCaptureSpeedWidth = 80.0f;
/// The millisecond and count drags: hold, blend, trims, fps, sheet columns,
/// pre-roll, frame step.
inline constexpr f32 kCaptureFieldWidth = 140.0f;
inline constexpr f32 kCaptureDurationWidth = 90.0f;
/// The camera preset and resolution combos.
inline constexpr f32 kCaptureWideComboWidth = 200.0f;
/// The orbit drags and the crop padding.
inline constexpr f32 kCaptureOrbitFieldWidth = 110.0f;
inline constexpr f32 kCaptureResolutionFieldWidth = 96.0f;
inline constexpr f32 kCaptureColorWidth = 160.0f;
/// The output folder and name template.
inline constexpr f32 kCapturePathWidth = 340.0f;
/// "Add clips": the search field and the list under it.
inline constexpr f32 kCaptureSearchWidth = 260.0f;
inline constexpr f32 kCaptureAddListWidth = 300.0f;
inline constexpr f32 kCaptureAddListHeight = 260.0f;
/// The footer: Preview on the left, Export and Close from this far off the right edge.
inline constexpr f32 kCaptureActionsReserve = 200.0f;
inline constexpr f32 kCaptureExportButtonWidth = 110.0f;

// ---- Face Lines ----
inline constexpr f32 kFaceLinesWidth = 760.0f;
inline constexpr f32 kFaceLinesHeight = 460.0f;
/// Stretch weights of the sets' pane beside the lines', and of its columns.
inline constexpr f32 kFaceSetsPaneWeight = 0.6f;
inline constexpr f32 kFaceLinesPaneWeight = 0.4f;
inline constexpr f32 kFaceSetNameWeight = 0.42f;
inline constexpr f32 kFaceSetPlaceWeight = 0.34f;
inline constexpr f32 kFaceSetRigWeight = 0.24f;

// ---- Animation window ----
inline constexpr f32 kAnimationWindowWidth = 560.0f;
inline constexpr f32 kAnimationWindowHeight = 420.0f;
/// Stretch weights of the track table's sequence, sub-track and weight columns.
inline constexpr f32 kTrackSequenceWeight = 0.40f;
inline constexpr f32 kTrackSubtrackWeight = 0.30f;
inline constexpr f32 kTrackWeightWeight = 0.18f;
/// Wide enough for the "Loop" header, not just the checkbox under it.
inline constexpr f32 kTrackLoopColumnWidth = 42.0f;
inline constexpr f32 kTrackRemoveColumnWidth = 24.0f;

} // namespace whiteout::flakes::ui

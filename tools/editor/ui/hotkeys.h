#pragma once

// ============================================================================
// The viewer's keyboard commands in one table: what each is called, where it
// is live, and the keys that run it.
//
// Every command key ViewerUI::HandleShortcuts and the overlays read goes
// through Pressed / Down here, and every tooltip that names a key asks Label,
// so a rebinding made in Preferences ▸ Hotkeys and the tooltip cannot
// disagree. The modifiers a GESTURE reads -- Shift adds to a click, Ctrl
// inverts the snap, Alt drives the camera -- are not commands and stay fixed.
//
// Overrides live in the settings ini's `[Hotkeys]` section, one line per
// command that differs from its defaults, so a default changed later still
// reaches everyone who never touched it.
// ============================================================================

#include "imgui_ribbon.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::hotkeys {

enum class Hotkey : u16 {
    // General
    New,
    Open,
    Save,
    SaveAs,
    Undo,
    Redo,
    Delete,
    Rename,
    Apply,
    ApplyRepeat,
    Cancel,
    // Transform
    Move,
    Rotate,
    Scale,
    Rigging,
    // View
    Hide,
    Isolate,
    ShowAll,
    Frame,
    FrameWindow,
    IsolateHold,
    CycleDepth,
    ReposeCompare,
    // Selection
    SelectAll,
    SelectNone,
    SelectInvert,
    SelectGrow,
    SelectShrink,
    SelectLinked,
    SelectLoop,
    SelectRing,
    WalkParent,
    WalkChild,
    WalkPrevious,
    WalkNext,
    // Levels
    Level1,
    Level2,
    Level3,
    Level4,
    LevelNone,
    LevelMesh,
    // Animation
    AutoIk,
    ChainLonger,
    ChainShorter,
    SetKey,
    GoToStart,
    GoToEnd,
    PlayPause,
    StepBack,
    StepForward,
    PreviousKey,
    NextKey,
    // Mesh tools
    Inset,
    Cut,
    Connect,
    Weld,
    TargetWeld,
    MakeFace,
    Remove,
    Detach,
    Extrude,
    Duplicate,
    Flip,
    ToQuads,
    Bridge,
    Chamfer,
    LoopCut,
    Hinge,
    Collapse,
    InsertVertex,
    Divide,
    Turn,
    Hard,
    Soft,
    Slice,
    Symmetrize,
    MakePlanar,
    Primitive,
    ToPolygons,
    EditTriangulation,
    Triangulate,
    Retriangulate,
    Retopologize,
    ControlGizmo,
    Mirror,
    // UV
    UvSelectTool,
    UvCutTool,
    UvMarkSeam,
    UvClearSeam,
    UvUnwrap,
    UvResolve,
    UvRelax,
    UvPin,
    UvPack,
    UvStackMirrored,
    UvLock,
    UvPath,
    UvMarkAround,
    UvStraighten,
    UvRectangle,
    UvOrient,
    UvMatchDensity,
    UvSetDensity,
    // Skin
    SkinSelectTool,
    SkinPaintTool,
    SkinEnvelopesTool,
    SkinPoseTool,
    SkinEyedropper,
    SkinPreviousBone,
    SkinRadius,
    SkinStrength,
    SkinRadiusDown,
    SkinRadiusUp,
    SkinStrengthDown,
    SkinStrengthUp,
    SkinCopy,
    SkinPaste,
    SkinLasso,
    SkinRigid,
    SkinSmooth,
    SkinSoften,
    SkinNormalize,
    SkinPrune,
    SkinMirror,
    SkinSelectMirror,
    // Physics
    PhysicsAddBody,
    PhysicsRagdoll,
    PhysicsAddCollider,
    PhysicsFit,
    PhysicsMirror,
    PhysicsPinBrush,
    PhysicsFreeBrush,
    PhysicsConnect,
    // Selection, appended so no saved position moves.
    SelectList,
    PhysicsLock,
    PhysicsGrow,
    PhysicsShrink,
    PhysicsSymmetric,
    PhysicsSwitch,
    // Camera, appended so no saved position moves.
    FlyForward,
    FlyBack,
    FlyLeft,
    FlyRight,
    FlyDown,
    FlyUp,
    // The Effects workspace, appended likewise.
    EffectsTool1,
    EffectsTool2,
    EffectsTool3,
    EffectsTool4,
    EffectsPrevious,
    EffectsNext,
    EffectsSlower,
    EffectsFaster,
    // The Workshop's Fracture, appended likewise.
    FractureStatic,
    FractureDynamic,
    FracturePickMeshes,
    FracturePickPieces,
    // The Normals workspace's, appended likewise (EDIT_MODE_NORMALS_DESIGN.md §12).
    NormalsSelectTool,
    NormalsAim,
    NormalsRotate,
    NormalsLevelAuto,
    NormalsAutoSmooth,
    NormalsGroup,
    NormalsFavor,
    NormalsReset,
    // The Curve Editor's tools and tangent commands, appended likewise
    // (EDIT_MODE_CURVE_EDITOR_DESIGN.md §10).
    CurveMove,
    CurveAdd,
    CurveScaleTime,
    CurveScaleValues,
    CurveSmooth,
    CurveFlat,
    CurveLinear,
    CurveNormalize,
    // The application's own, appended likewise. Bound on a Mac alone, where
    // Cmd+, and Cmd+W are every application's; elsewhere they wait for a key.
    Settings,
    CloseTab,
    // The TVAnim Editor's window, appended likewise; it waits for a key.
    TvAnimOpen,
    // Help ▸ Guide, appended likewise.
    Guide,
    // The viewport bar's (VIEWPORT_MENU_REDESIGN.md §11), appended likewise.
    ViewEdges,
    ViewWireframe,
    ViewOverlays,
    // The Workshop's Soft Body, appended likewise.
    SoftChoose,
    SoftPaint,
    // Animations' Copy Key (EDIT_MODE_READABILITY_DESIGN.md §10.7), appended likewise.
    CopyKey,
    // And its Multicopy Keys, appended likewise.
    MulticopyKeys,
    // A StarCraft II ribbon's Look and Field (EDIT_MODE_SC2_EFFECTS_PLAN.md
    // X8), appended likewise.
    EffectsTool5,
    EffectsTool6,
    // The bars the mouse's side buttons open (ui/switch_bar.h), appended
    // likewise.
    SwitchTool,
    SwitchLevel,
    // Nodes' Copy and Paste, which reach another model too
    // (edit/node_clipboard.h), appended likewise.
    CopyNodes,
    PasteNodes,
    // Mesh's, meshes or polygons likewise.
    CopyMeshes,
    PasteMeshes,
    // Animations' Tween (EDIT_MODE_ANIMATION_NEXT_PLAN.md P1), appended likewise.
    Tween,
    // And its Mirror Drag (K7) and blocking preview (T2), likewise.
    MirrorDrag,
    SteppedPreview,
    // The Physics workspace's four modes (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
    // §9), appended likewise.
    PhysicsModeRig,
    PhysicsModeCloth,
    PhysicsModeTest,
    PhysicsModeSimulate,
    // Rig's anchor (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.5), appended likewise.
    PhysicsAnchor,
    Count,
};

/// Where a command is live. Two commands on one key conflict only where their
/// scopes meet: W is Move in every editing workspace, and nothing else there.
enum Scope : u16 {
    kPreview = 1u << 0,
    kNodes = 1u << 1,
    kAnimations = 1u << 2,
    kMesh = 1u << 3,
    kUv = 1u << 4,
    kSkin = 1u << 5,
    kMaterials = 1u << 6,
    kProfiles = 1u << 7,
    kWorkshop = 1u << 8,
    kPhysics = 1u << 9,
    /// The camera's, while the right button is held in the view: the keys are
    /// its alone then, whatever they do elsewhere.
    kFly = 1u << 10,
    kEffects = 1u << 11,
    kNormals = 1u << 12,
    kEverywhere = 0xFFFFu,
};

/// The Hotkeys window's headings, in its order.
enum class Group : u8 {
    General,
    Transform,
    View,
    Selection,
    Levels,
    Animation,
    Mesh,
    Uv,
    Skin,
    Physics,
    Effects,
    Workshop,
    Normals,
    Count,
};

/// One key and its modifiers (Ctrl and Shift; Alt is the camera's), or a typed
/// character, which follows the keyboard layout: `/` is Shift+7 on a German
/// keyboard, where no key is ImGui's Slash. On a Mac, Dear ImGui's Ctrl is the
/// Command key and its Super the Control key, a third modifier there alone.
struct Binding {
    ImGuiKeyChord chord = ImGuiKey_None;
    char character = 0;

    bool Empty() const {
        return chord == ImGuiKey_None && character == 0;
    }
    bool operator==(const Binding&) const = default;
};

struct Command {
    Hotkey id;
    const char* name; ///< The ini key; `hotkey.<name>` is its catalog key.
    Group group;
    u16 scope;
    Binding defaults[2];
    /// Modifiers that do not take part in the match: pick-walk's Ctrl adds the
    /// hop rather than naming another command.
    ImGuiKeyChord loose = 0;
    /// Read with Down, as a mode held while the key is: never a character.
    bool held = false;
};

std::span<const Command> Commands();
const Command& Info(Hotkey hotkey);
std::optional<Hotkey> Find(std::string_view name);
/// The command's name in the active language.
std::string Name(Hotkey hotkey);
/// The catalog key of a heading's name.
const char* GroupKey(Group group);

std::span<const Binding> Bindings(Hotkey hotkey);
void SetBindings(Hotkey hotkey, std::vector<Binding> bindings);
/// What Reset puts back: the table's keys, or the Mac's own where it has them.
std::vector<Binding> Defaults(Hotkey hotkey);
bool IsDefault(Hotkey hotkey);
void ResetBindings(Hotkey hotkey);
void ResetAll();

/// Pressed this frame with exactly its modifiers (bar the loose ones). False
/// for everything while the Hotkeys window is listening for a key.
bool Pressed(Hotkey hotkey, bool repeat = false);
/// Held right now, for the commands that are modes rather than one-shots.
bool Down(Hotkey hotkey);
/// Claim @p hotkey's keys for @p owner this frame: ImGui's keyboard nav reads
/// the arrows unowned, and a claim made only on the press is seen a frame late.
void ClaimKeys(Hotkey hotkey, ImGuiID owner);
void SetCapturing(bool capturing);
bool Capturing();
/// The modifiers a binding can carry that are held now, for the Hotkeys
/// window's listening.
ImGuiKeyChord BindingModsHeld();
/// Run @p hotkey as its key would have: Pressed answers true for it through
/// the next frame. For a command raised from outside ImGui (the Mac's menu bar).
void Trigger(Hotkey hotkey);
/// Hold @p hotkey down as its key would be, until let go: Down answers true
/// for it meanwhile. For a mouse's side button (ui/mouse_setup.h).
void Hold(Hotkey hotkey, bool held);
/// That frame is over; once a frame, after the UI.
void EndFrame();

/// While the right button is held in the view (OrbitCameraInput), only the kFly
/// commands read as pressed or down.
void SetFlying(bool flying);
/// The right button's press, held or just let go, flew the camera: its release
/// is no click.
bool Flew();
void SetFlew(bool flew);

/// The ini's spelling, `Ctrl+Shift+Z` or `'/'`, in English whatever the UI is.
/// `Super+` is the Mac's Control key, and matches nothing anywhere else.
std::string Text(const Binding& binding);
std::optional<Binding> Parse(std::string_view text);
/// The UI's spelling, with the modifiers and named keys in the active language.
std::string Label(const Binding& binding);
/// Every binding of @p hotkey, joined; empty when it has none.
std::string Label(Hotkey hotkey);
/// "Shortcut: Ctrl+Z", the line a tooltip closes on; empty when unbound. It
/// opens with ui::kTooltipKeysMark, so show it with ui::Tooltip/TooltipText.
std::string KeysLine(Hotkey hotkey);
/// A tooltip's text with KeysLine under it, or the text alone when unbound.
std::string WithKeys(const char* text, Hotkey hotkey);
/// @p text with each `{name}` token replaced by that command's keys, for the
/// hints that name several in one sentence.
std::string Expand(const char* text);

/// The other commands @p binding already runs somewhere @p hotkey is live.
std::vector<Hotkey> Conflicts(Hotkey hotkey, const Binding& binding);

/// `[Hotkeys]` in the settings ini at @p file.
void Load(const std::filesystem::path& file);
void Save(const std::filesystem::path& file);

} // namespace whiteout::flakes::hotkeys

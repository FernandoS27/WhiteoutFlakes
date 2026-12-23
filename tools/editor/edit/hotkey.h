#pragma once

// The viewer's keyboard commands by name, apart from their table (ui/hotkeys.h),
// so a verb's row in edit/ can name its key without reaching ui/ or Dear ImGui.
// scripts/guide.py reads the enum here.

#include "whiteout/flakes/types.h"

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
    FrameAll,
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
    Symmetry,
    MakePlanar,
    Primitive,
    ToPolygons,
    EditTriangulation,
    Triangulate,
    Retriangulate,
    Retopologize,
    ControlGizmo,
    Mirror,
    RepeatExtrude,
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
    // The Workshop's animation, stepped.
    WorkshopPrevious,
    WorkshopNext,
    // Skin's Loop and Ring, whose usual keys are its lasso's.
    SkinSelectLoop,
    SkinSelectRing,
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
    // The Language menu's pack commands (LANGUAGE_PACKS_PLAN.md P3, P4), appended likewise.
    LanguageReload,
    LanguageInstall,
    LanguageTemplate,
    LanguageFolder,
    // Mesh's soft selection (EDIT_MODE_MODELLING_DESIGN.md §5.8), appended likewise.
    MeshSoftSelection,
    MeshSoftFalloff,
    MeshSoftRadiusDown,
    MeshSoftRadiusUp,
    // Its shaping tools, what turns work about and what moves snap to (§5.9,
    // §5.10), appended likewise.
    MeshRelax,
    MeshSetFlow,
    MeshConform,
    MeshSolidify,
    MeshStraighten,
    MeshSpaceEvenly,
    MeshCircularize,
    MeshPivotNext,
    MeshPivotPlace,
    MeshSnap,
    MeshSnapNext,
    // Soft Body's brush, on Skin's own keys (EDIT_MODE_REFINEMENT_PLAN.md §10), appended likewise.
    SoftRadiusDown,
    SoftRadiusUp,
    SoftStrengthDown,
    SoftStrengthUp,
    // Normals' clipboard, and the last command again in UV, Normals and Skin
    // (EDIT_MODE_REFINEMENT_PLAN.md §11.1), appended likewise.
    NormalsCopy,
    NormalsPaste,
    RepeatCommand,
    // The timeline's keys and a material's layers (§11.2), appended likewise.
    KeysCopy,
    KeysPaste,
    LayerCopy,
    LayerPaste,
    Count,
};

} // namespace whiteout::flakes::hotkeys

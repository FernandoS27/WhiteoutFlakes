#include "ui/hotkeys.h"

#include "ini_file.h"
#include "localization.h"

#include <imgui_internal.h> // SetKeyOwner

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes::hotkeys {

namespace {

constexpr ImGuiKeyChord kCtrl = ImGuiMod_Ctrl;
constexpr ImGuiKeyChord kShift = ImGuiMod_Shift;
#if defined(__APPLE__)
// Dear ImGui swaps the two on a Mac: kCtrl is the Command key, and its Super
// the Control key, which a binding may carry there and nowhere else.
constexpr ImGuiKeyChord kControl = ImGuiMod_Super;
constexpr ImGuiKeyChord kBindingMods = ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiMod_Super;
#else
constexpr ImGuiKeyChord kBindingMods = ImGuiMod_Ctrl | ImGuiMod_Shift;
#endif
constexpr ImGuiKeyChord kMods = kBindingMods | ImGuiMod_Alt;

constexpr Binding K(ImGuiKeyChord chord) {
    return {chord, 0};
}
constexpr Binding C(char character) {
    return {ImGuiKey_None, character};
}

constexpr u16 kEditing = kNodes | kAnimations | kMesh | kUv | kSkin | kPhysics;
constexpr u16 kRig = kNodes | kAnimations;
// Wherever there is a selection to take: in the Workshop, Fracture's.
constexpr u16 kSelecting = kEditing | kNormals | kWorkshop;
// Where See-Through with Edges is a key's: not UV or Normals, which open on a
// surface of their own, nor the Effects stage, which draws no model.
constexpr u16 kWire = kPreview | kNodes | kAnimations | kMesh | kSkin | kMaterials | kProfiles | kWorkshop | kPhysics;
// Where Shading has Edges.
constexpr u16 kEdges = kWire | kUv | kNormals;

using G = Group;
using H = Hotkey;

// In Hotkey's order; the static_assert below holds the two together.
constexpr Command kCommands[] = {
    {H::New, "file_new", G::General, kEverywhere, {K(kCtrl | ImGuiKey_N)}},
    {H::Open, "file_open", G::General, kEverywhere, {K(kCtrl | ImGuiKey_O)}},
    {H::Save, "file_save", G::General, kEverywhere, {K(kCtrl | ImGuiKey_S)}},
    {H::SaveAs, "file_save_as", G::General, kEverywhere, {K(kCtrl | kShift | ImGuiKey_S)}},
    {H::Undo, "undo", G::General, kEverywhere, {K(kCtrl | ImGuiKey_Z)}},
    // Windows expects the first, everything that grew up on a Mac the second.
    {H::Redo, "redo", G::General, kEverywhere, {K(kCtrl | ImGuiKey_Y), K(kCtrl | kShift | ImGuiKey_Z)}},
    {H::Delete, "delete", G::General,
     kNodes | kAnimations | kMesh | kMaterials | kProfiles | kWorkshop | kPhysics | kEffects, {K(ImGuiKey_Delete)}},
    {H::Rename, "rename", G::General, kMaterials | kEffects | kNodes | kWorkshop, {K(ImGuiKey_F2)}},
    {H::Apply, "apply", G::General, kMesh | kSkin | kUv | kPhysics | kWorkshop,
     {K(ImGuiKey_Enter), K(ImGuiKey_KeypadEnter)}},
    {H::ApplyRepeat, "apply_repeat", G::General, kMesh,
     {K(kCtrl | ImGuiKey_Enter), K(kCtrl | ImGuiKey_KeypadEnter)}},
    {H::Cancel, "cancel", G::General, kEverywhere, {K(ImGuiKey_Escape)}},

    // The Workshop's Scene Merger places a group with them.
    {H::Move, "move", G::Transform, kEditing | kWorkshop, {K(ImGuiKey_W)}},
    {H::Rotate, "rotate", G::Transform, kEditing | kWorkshop, {K(ImGuiKey_E)}},
    // In Nodes under StarCraft alone (`edit::ScalesRests`), which the handler asks.
    {H::Scale, "scale", G::Transform, kNodes | kAnimations | kMesh | kUv | kPhysics | kWorkshop, {K(ImGuiKey_R)}},
    // Bone Edit, 3ds Max's name for the same move (EDIT_MODE_RIGGING_DESIGN.md §1).
    {H::Rigging, "rigging", G::Transform, kNodes, {K(ImGuiKey_B)}},

    {H::Hide, "hide", G::View, kRig | kMesh | kUv | kSkin | kPhysics | kNormals, {K(ImGuiKey_H)}},
    {H::Isolate, "isolate", G::View, kRig | kMesh | kUv | kSkin | kPhysics | kNormals, {K(kShift | ImGuiKey_H)}},
    {H::ShowAll, "show_all", G::View, kRig | kMesh | kUv | kSkin | kPhysics | kNormals, {K(kCtrl | ImGuiKey_H)}},
    {H::Frame, "frame", G::View, kPreview | kEditing | kWorkshop | kEffects | kNormals, {K(ImGuiKey_Z)}},
    {H::FrameAll, "frame_all", G::View, kPreview | kEditing | kWorkshop | kEffects | kNormals, {K(kShift | ImGuiKey_Z)}},
    {H::FrameWindow, "frame_window", G::View, kAnimations | kUv, {K(ImGuiKey_F)}},
    {H::IsolateHold, "isolate_hold", G::View, kRig, {K(ImGuiKey_Q)}, 0, true},
    {H::CycleDepth, "cycle_depth", G::View, kRig, {K(ImGuiKey_X)}},
    {H::ReposeCompare, "repose_compare", G::View, kNodes, {K(ImGuiKey_Space)}, kMods, true},
    {H::Wardrobe, "wardrobe", G::View, kPreview, {K(ImGuiKey_I)}},

    // Wherever there is a selection to take them (select_glyphs.h).
    {H::SelectAll, "select_all", G::Selection, kSelecting,
     {K(kCtrl | ImGuiKey_A)}},
    {H::SelectNone, "select_none", G::Selection, kSelecting,
     {K(kCtrl | ImGuiKey_D)}},
    {H::SelectInvert, "select_invert", G::Selection, kSelecting,
     {K(kCtrl | ImGuiKey_I)}},
    {H::SelectGrow, "select_grow", G::Selection, kMesh | kUv | kSkin | kNormals, {K(kCtrl | ImGuiKey_PageUp)}},
    {H::SelectShrink, "select_shrink", G::Selection, kMesh | kUv | kSkin | kNormals, {K(kCtrl | ImGuiKey_PageDown)}},
    {H::SelectLinked, "select_linked", G::Selection, kMesh | kUv | kNormals, {K(ImGuiKey_L)}},
    {H::SelectLoop, "select_loop", G::Selection, kMesh | kUv | kNormals, {K(kShift | ImGuiKey_L)}},
    {H::SelectRing, "select_ring", G::Selection, kMesh | kUv | kNormals, {K(kCtrl | kShift | ImGuiKey_L)}},
    // Ctrl adds the hop to the selection instead of replacing it (Nodes).
    {H::WalkParent, "walk_parent", G::Selection, kRig | kSkin | kPhysics, {K(ImGuiKey_UpArrow)}, kCtrl},
    {H::WalkChild, "walk_child", G::Selection, kRig | kSkin | kPhysics, {K(ImGuiKey_DownArrow)}, kCtrl},
    {H::WalkPrevious, "walk_previous", G::Selection, kRig | kSkin | kPhysics, {K(ImGuiKey_LeftArrow)}, kCtrl},
    {H::WalkNext, "walk_next", G::Selection, kRig | kSkin | kPhysics, {K(ImGuiKey_RightArrow)}, kCtrl},

    // In Physics, the pick filter: bones, bodies, joints, everything.
    {H::Level1, "level_1", G::Levels, kMesh | kUv | kSkin | kPhysics | kNormals, {K(ImGuiKey_1)}},
    {H::Level2, "level_2", G::Levels, kMesh | kUv | kSkin | kPhysics | kNormals, {K(ImGuiKey_2)}},
    {H::Level3, "level_3", G::Levels, kMesh | kUv | kSkin | kPhysics | kNormals, {K(ImGuiKey_3)}},
    {H::Level4, "level_4", G::Levels, kMesh | kUv | kSkin | kPhysics | kNormals, {K(ImGuiKey_4)}},
    {H::LevelNone, "level_none", G::Levels, kMesh | kUv, {K(ImGuiKey_5)}},
    {H::LevelMesh, "level_mesh", G::Levels, kUv | kNormals, {K(ImGuiKey_6)}},

    // In Nodes too, where Reposing arms it (EDIT_MODE_REPOSING_PLAN.md §0 row 10).
    {H::AutoIk, "auto_ik", G::Animation, kRig, {K(ImGuiKey_T)}},
    {H::ChainLonger, "chain_longer", G::Animation, kAnimations, {K(ImGuiKey_PageUp)}},
    {H::ChainShorter, "chain_shorter", G::Animation, kAnimations, {K(ImGuiKey_PageDown)}},
    {H::SetKey, "set_key", G::Animation, kAnimations, {K(ImGuiKey_K)}},
    // Physics' preview: back to rest, and play or hold.
    {H::GoToStart, "go_to_start", G::Animation, kAnimations | kWorkshop | kPhysics | kEffects, {K(ImGuiKey_Home)}},
    {H::GoToEnd, "go_to_end", G::Animation, kAnimations | kWorkshop | kPhysics, {K(ImGuiKey_End)}},
    {H::PlayPause, "play_pause", G::Animation, kAnimations | kWorkshop | kPhysics | kEffects, {C('/')}},
    {H::StepBack, "step_back", G::Animation, kAnimations | kWorkshop | kPhysics | kEffects, {C(',')}},
    {H::StepForward, "step_forward", G::Animation, kAnimations | kWorkshop | kPhysics | kEffects, {C('.')}},
    {H::PreviousKey, "previous_key", G::Animation, kAnimations | kPhysics, {C('<')}},
    {H::NextKey, "next_key", G::Animation, kAnimations | kPhysics, {C('>')}},

    // The tools reached for all day are on a letter alone; a modifier is for the
    // rarer ones, and for the key a common one has in Blender.
    {H::Inset, "mesh_inset", G::Mesh, kMesh, {K(ImGuiKey_I)}},
    {H::Cut, "mesh_cut", G::Mesh, kMesh, {K(ImGuiKey_K)}},
    {H::Connect, "mesh_connect", G::Mesh, kMesh, {K(ImGuiKey_J)}},
    {H::Weld, "mesh_weld", G::Mesh, kMesh, {K(ImGuiKey_M)}},
    {H::TargetWeld, "mesh_target_weld", G::Mesh, kMesh, {K(ImGuiKey_T), K(kShift | ImGuiKey_M)}},
    {H::MakeFace, "mesh_make_face", G::Mesh, kMesh, {K(ImGuiKey_F)}},
    // X is Blender's, Backspace 3ds Max's.
    {H::Remove, "mesh_remove", G::Mesh, kMesh, {K(ImGuiKey_X), K(ImGuiKey_Backspace)}},
    {H::Detach, "mesh_detach", G::Mesh, kMesh, {K(ImGuiKey_P)}},
    {H::Extrude, "mesh_extrude", G::Mesh, kMesh, {K(ImGuiKey_A), K(kShift | ImGuiKey_E)}},
    {H::Duplicate, "mesh_duplicate", G::Mesh, kMesh, {K(kShift | ImGuiKey_D)}},
    {H::Flip, "mesh_flip", G::Mesh, kMesh | kNormals, {K(kShift | ImGuiKey_N)}},
    {H::ToQuads, "mesh_to_quads", G::Mesh, kMesh, {K(ImGuiKey_Q)}},
    {H::Bridge, "mesh_bridge", G::Mesh, kMesh, {K(ImGuiKey_N), K(kShift | ImGuiKey_B)}},
    {H::Chamfer, "mesh_chamfer", G::Mesh, kMesh, {K(ImGuiKey_B), K(kCtrl | ImGuiKey_B)}},
    {H::LoopCut, "mesh_loop_cut", G::Mesh, kMesh, {K(ImGuiKey_G), K(kCtrl | ImGuiKey_R)}},
    {H::Hinge, "mesh_hinge", G::Mesh, kMesh, {K(kCtrl | kShift | ImGuiKey_G)}},
    {H::Collapse, "mesh_collapse", G::Mesh, kMesh, {K(ImGuiKey_C)}},
    {H::InsertVertex, "mesh_insert_vertex", G::Mesh, kMesh, {K(ImGuiKey_V)}},
    {H::Divide, "mesh_divide", G::Mesh, kMesh, {K(ImGuiKey_D)}},
    {H::Turn, "mesh_turn", G::Mesh, kMesh, {K(kShift | ImGuiKey_T)}},
    {H::Hard, "mesh_hard", G::Mesh, kMesh | kNormals, {K(kShift | ImGuiKey_S)}},
    {H::Soft, "mesh_soft", G::Mesh, kMesh | kNormals, {K(ImGuiKey_S)}},
    // Slice is Cut's plane, Make Planar flattens what Make Face made.
    {H::Slice, "mesh_slice", G::Mesh, kMesh, {K(kShift | ImGuiKey_K)}},
    {H::Symmetrize, "mesh_symmetrize", G::Mesh, kMesh, {K(kCtrl | ImGuiKey_M)}},
    // By Remove's X: Blender's mirror editing is an X switch too.
    {H::Symmetry, "mesh_symmetry", G::Mesh, kMesh, {K(kShift | ImGuiKey_X)}},
    {H::MakePlanar, "mesh_make_planar", G::Mesh, kMesh, {K(kShift | ImGuiKey_F)}},
    // Blender's Add; the key makes the last shape made.
    {H::Primitive, "mesh_primitive", G::Mesh, kMesh, {K(kShift | ImGuiKey_A)}},
    {H::ToPolygons, "mesh_to_polygons", G::Mesh, kMesh, {K(kShift | ImGuiKey_Q)}},
    // Connect's J: a diagonal joins two corners as Connect does.
    {H::EditTriangulation, "mesh_edit_triangulation", G::Mesh, kMesh, {K(kShift | ImGuiKey_J)}},
    // Blender's Triangulate Faces.
    {H::Triangulate, "mesh_triangulate", G::Mesh, kMesh, {K(kCtrl | ImGuiKey_T)}},
    {H::Retriangulate, "mesh_retriangulate", G::Mesh, kMesh, {K(kCtrl | kShift | ImGuiKey_T)}},
    // Beside To Quads' Q and To Polygons' Shift+Q.
    {H::Retopologize, "mesh_retopologize", G::Mesh, kMesh, {K(kCtrl | kShift | ImGuiKey_Q)}},
    // G for the gizmo it puts up; Mirror sits by Symmetrize's Ctrl+M.
    {H::ControlGizmo, "mesh_control_gizmo", G::Mesh, kMesh, {K(kCtrl | ImGuiKey_G)}},
    {H::Mirror, "mesh_mirror", G::Mesh, kMesh, {K(kCtrl | kShift | ImGuiKey_M)}},
    // Blender's Repeat Last, which is how it extrudes again by the same height.
    {H::RepeatExtrude, "mesh_repeat_extrude", G::Mesh, kMesh, {K(kShift | ImGuiKey_R)}},

    {H::UvSelectTool, "uv_select_tool", G::Uv, kUv, {K(ImGuiKey_Q)}},
    {H::UvCutTool, "uv_cut_tool", G::Uv, kUv, {K(ImGuiKey_K)}},
    {H::UvMarkSeam, "uv_mark_seam", G::Uv, kUv, {K(ImGuiKey_C)}},
    {H::UvClearSeam, "uv_clear_seam", G::Uv, kUv, {K(kShift | ImGuiKey_C)}},
    {H::UvUnwrap, "uv_unwrap", G::Uv, kUv, {K(ImGuiKey_U)}},
    {H::UvResolve, "uv_resolve", G::Uv, kUv, {K(kCtrl | ImGuiKey_U)}},
    {H::UvRelax, "uv_relax", G::Uv, kUv, {K(kShift | ImGuiKey_U)}},
    {H::UvPin, "uv_pin", G::Uv, kUv, {K(ImGuiKey_P)}},
    {H::UvPack, "uv_pack", G::Uv, kUv, {K(kShift | ImGuiKey_P)}},
    {H::UvStackMirrored, "uv_stack_mirrored", G::Uv, kUv, {K(kShift | ImGuiKey_S)}},
    {H::UvLock, "uv_lock", G::Uv, kUv, {K(kCtrl | ImGuiKey_L)}},
    // Shift+click still extends the path while it is held.
    {H::UvPath, "uv_path", G::Uv, kUv, {K(ImGuiKey_J)}, kShift, true},
    {H::UvMarkAround, "uv_mark_around", G::Uv, kUv, {K(kCtrl | kShift | ImGuiKey_C)}},
    {H::UvStraighten, "uv_straighten", G::Uv, kUv, {K(ImGuiKey_T)}},
    {H::UvRectangle, "uv_rectangle", G::Uv, kUv, {K(kShift | ImGuiKey_T)}},
    {H::UvOrient, "uv_orient", G::Uv, kUv, {K(ImGuiKey_O)}},
    {H::UvMatchDensity, "uv_match_density", G::Uv, kUv, {K(ImGuiKey_D)}},
    {H::UvSetDensity, "uv_set_density", G::Uv, kUv, {K(kShift | ImGuiKey_D)}},

    {H::SkinSelectTool, "skin_select_tool", G::Skin, kSkin, {K(ImGuiKey_Q)}},
    {H::SkinPaintTool, "skin_paint_tool", G::Skin, kSkin, {K(ImGuiKey_B)}},
    {H::SkinEnvelopesTool, "skin_envelopes_tool", G::Skin, kSkin, {K(ImGuiKey_V)}},
    {H::SkinPoseTool, "skin_pose_tool", G::Skin, kSkin, {K(ImGuiKey_T)}},
    {H::SkinEyedropper, "skin_eyedropper", G::Skin, kSkin, {K(ImGuiKey_I)}},
    {H::SkinPreviousBone, "skin_previous_bone", G::Skin, kSkin, {K(ImGuiKey_X)}},
    {H::SkinRadius, "skin_radius", G::Skin, kSkin, {K(ImGuiKey_F)}},
    {H::SkinStrength, "skin_strength", G::Skin, kSkin, {K(kShift | ImGuiKey_F)}},
    {H::SkinRadiusDown, "skin_radius_down", G::Skin, kSkin, {K(ImGuiKey_LeftBracket)}},
    {H::SkinRadiusUp, "skin_radius_up", G::Skin, kSkin, {K(ImGuiKey_RightBracket)}},
    {H::SkinStrengthDown, "skin_strength_down", G::Skin, kSkin, {K(kShift | ImGuiKey_LeftBracket)}},
    {H::SkinStrengthUp, "skin_strength_up", G::Skin, kSkin, {K(kShift | ImGuiKey_RightBracket)}},
    {H::SkinCopy, "skin_copy", G::Skin, kSkin, {K(kCtrl | ImGuiKey_C)}},
    {H::SkinPaste, "skin_paste", G::Skin, kSkin, {K(kCtrl | ImGuiKey_V)}},
    // Held at the press, it makes that drag a lasso; a modifier still combines.
    {H::SkinLasso, "skin_lasso", G::Skin, kSkin, {K(ImGuiKey_L)}, kCtrl | kShift, true},
    {H::SkinRigid, "skin_rigid", G::Skin, kSkin, {K(ImGuiKey_R)}},
    {H::SkinSmooth, "skin_smooth", G::Skin, kSkin, {K(ImGuiKey_S)}},
    {H::SkinSoften, "skin_soften", G::Skin, kSkin, {K(kShift | ImGuiKey_S)}},
    {H::SkinNormalize, "skin_normalize", G::Skin, kSkin, {K(ImGuiKey_N)}},
    {H::SkinPrune, "skin_prune", G::Skin, kSkin, {K(ImGuiKey_P)}},
    {H::SkinMirror, "skin_mirror", G::Skin, kSkin, {K(ImGuiKey_M)}},
    {H::SkinSelectMirror, "skin_select_mirror", G::Skin, kSkin, {K(kShift | ImGuiKey_M)}},

    {H::PhysicsAddBody, "physics_add_body", G::Physics, kPhysics, {K(ImGuiKey_B)}},
    {H::PhysicsRagdoll, "physics_ragdoll", G::Physics, kPhysics, {K(kShift | ImGuiKey_B)}},
    {H::PhysicsAddCollider, "physics_add_collider", G::Physics, kPhysics, {K(ImGuiKey_C)}},
    {H::PhysicsFit, "physics_fit", G::Physics, kPhysics, {K(ImGuiKey_F)}},
    {H::PhysicsMirror, "physics_mirror", G::Physics, kPhysics, {K(ImGuiKey_M)}},
    {H::PhysicsPinBrush, "physics_pin_brush", G::Physics, kPhysics, {K(ImGuiKey_P)}},
    {H::PhysicsFreeBrush, "physics_free_brush", G::Physics, kPhysics, {K(kShift | ImGuiKey_P)}},
    {H::PhysicsConnect, "physics_connect", G::Physics, kPhysics, {K(ImGuiKey_J)}},
    // Select from List; Mesh and UV keep L for Select Linked, Skin for the lasso.
    {H::SelectList, "select_list", G::Selection, kRig | kPhysics, {K(ImGuiKey_L)}},
    {H::PhysicsLock, "physics_lock", G::Physics, kPhysics, {K(kCtrl | ImGuiKey_L)}},
    {H::PhysicsGrow, "physics_grow", G::Physics, kPhysics, {K(ImGuiKey_RightBracket)}},
    {H::PhysicsShrink, "physics_shrink", G::Physics, kPhysics, {K(ImGuiKey_LeftBracket)}},
    {H::PhysicsSymmetric, "physics_symmetric", G::Physics, kPhysics, {K(kShift | ImGuiKey_M)}},
    // Simulate's switch at the playhead (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §5.5).
    {H::PhysicsSwitch, "physics_switch", G::Physics, kPhysics, {K(ImGuiKey_K)}},
    // Held with the right button; Shift flies faster.
    {H::FlyForward, "fly_forward", G::View, kFly, {K(ImGuiKey_W)}, kShift, true},
    {H::FlyBack, "fly_back", G::View, kFly, {K(ImGuiKey_S)}, kShift, true},
    {H::FlyLeft, "fly_left", G::View, kFly, {K(ImGuiKey_A)}, kShift, true},
    {H::FlyRight, "fly_right", G::View, kFly, {K(ImGuiKey_D)}, kShift, true},
    {H::FlyDown, "fly_down", G::View, kFly, {K(ImGuiKey_Q)}, kShift, true},
    {H::FlyUp, "fly_up", G::View, kFly, {K(ImGuiKey_E)}, kShift, true},
    {H::EffectsTool1, "effects_tool_1", G::Effects, kEffects, {K(ImGuiKey_1)}},
    {H::EffectsTool2, "effects_tool_2", G::Effects, kEffects, {K(ImGuiKey_2)}},
    {H::EffectsTool3, "effects_tool_3", G::Effects, kEffects, {K(ImGuiKey_3)}},
    {H::EffectsTool4, "effects_tool_4", G::Effects, kEffects, {K(ImGuiKey_4)}},
    {H::EffectsPrevious, "effects_previous", G::Effects, kEffects, {K(ImGuiKey_PageUp)}},
    {H::EffectsNext, "effects_next", G::Effects, kEffects, {K(ImGuiKey_PageDown)}},
    {H::EffectsSlower, "effects_slower", G::Effects, kEffects, {C('[')}},
    {H::EffectsFaster, "effects_faster", G::Effects, kEffects, {C(']')}},
    {H::WorkshopPrevious, "workshop_previous", G::Workshop, kWorkshop, {K(ImGuiKey_PageUp)}},
    {H::WorkshopNext, "workshop_next", G::Workshop, kWorkshop, {K(ImGuiKey_PageDown)}},
    // No key of their own: L is the lasso's here.
    {H::SkinSelectLoop, "skin_select_loop", G::Skin, kSkin, {}},
    {H::SkinSelectRing, "skin_select_ring", G::Skin, kSkin, {}},
    {H::FractureStatic, "fracture_static", G::Workshop, kWorkshop, {K(ImGuiKey_S)}},
    {H::FractureDynamic, "fracture_dynamic", G::Workshop, kWorkshop, {K(ImGuiKey_D)}},
    // What a click in the Fracture's view picks, as Mesh's levels are keyed.
    {H::FracturePickMeshes, "fracture_pick_meshes", G::Workshop, kWorkshop, {K(ImGuiKey_1)}},
    {H::FracturePickPieces, "fracture_pick_pieces", G::Workshop, kWorkshop, {K(ImGuiKey_2)}},

    // The Normals workspace's own (EDIT_MODE_NORMALS_DESIGN.md §12). W and E
    // are Aim and Rotate here, which is why this scope stays out of kEditing;
    // the keys Mesh gives to tools that cannot exist here (Hinge, Make Face,
    // Remove) go to its own verbs.
    {H::NormalsSelectTool, "normals_select_tool", G::Normals, kNormals, {K(ImGuiKey_Q)}},
    {H::NormalsAim, "normals_aim", G::Normals, kNormals, {K(ImGuiKey_W)}},
    {H::NormalsRotate, "normals_rotate", G::Normals, kNormals, {K(ImGuiKey_E)}},
    {H::NormalsLevelAuto, "normals_level_auto", G::Normals, kNormals, {K(ImGuiKey_5)}},
    {H::NormalsAutoSmooth, "normals_auto_smooth", G::Normals, kNormals, {K(ImGuiKey_A)}},
    {H::NormalsGroup, "normals_group", G::Normals, kNormals, {K(ImGuiKey_G)}},
    {H::NormalsFavor, "normals_favor", G::Normals, kNormals, {K(ImGuiKey_F)}},
    {H::NormalsReset, "normals_reset", G::Normals, kNormals, {K(ImGuiKey_X)}},

    // The Curve Editor's, read only while a curve window has the keyboard
    // (EDIT_MODE_CURVE_EDITOR_DESIGN.md §10): its tools on a letter each, and
    // the tangent commands on Shift and their initial.
    {H::CurveMove, "curve_move", G::Animation, kAnimations | kEffects, {K(ImGuiKey_M)}},
    {H::CurveAdd, "curve_add", G::Animation, kAnimations | kEffects, {K(ImGuiKey_A)}},
    {H::CurveScaleTime, "curve_scale_time", G::Animation, kAnimations | kEffects, {K(ImGuiKey_S)}},
    {H::CurveScaleValues, "curve_scale_values", G::Animation, kAnimations | kEffects, {K(ImGuiKey_V)}},
    {H::CurveSmooth, "curve_smooth", G::Animation, kAnimations | kEffects, {K(kShift | ImGuiKey_S)}},
    {H::CurveFlat, "curve_flat", G::Animation, kAnimations | kEffects, {K(kShift | ImGuiKey_F)}},
    {H::CurveLinear, "curve_linear", G::Animation, kAnimations | kEffects, {K(kShift | ImGuiKey_L)}},
    {H::CurveNormalize, "curve_normalize", G::Animation, kAnimations | kEffects, {K(ImGuiKey_N)}},

    // Unbound here: the Mac's table below gives them its keys.
    {H::Settings, "settings", G::General, kEverywhere, {}},
    {H::CloseTab, "close_tab", G::General, kEverywhere, {}},

    // Unbound everywhere: the ribbon and the menu open it, and a key is the
    // user's to give.
    {H::TvAnimOpen, "tvanim_open", G::Animation, kAnimations, {}},

    // Help ▸ Guide, on the key help has everywhere.
    {H::Guide, "guide", G::General, kEverywhere, {K(ImGuiKey_F1)}},

    // The viewport bar's Shading. 3ds Max's keys: Edged Faces, and its
    // wireframe, which here is See-Through with Edges. Each where the
    // workspace's Shading has the rows (edit/viewport_profile.h).
    {H::ViewEdges, "view_edges", G::View, kEdges, {K(ImGuiKey_F4)}},
    {H::ViewWireframe, "view_wireframe", G::View, kWire, {K(ImGuiKey_F3)}},
    // The eye. Unbound: a key is the user's to give.
    {H::ViewOverlays, "view_overlays", G::View, kEverywhere, {}},

    // The Workshop's Soft Body: what a click in its view does.
    {H::SoftChoose, "soft_choose", G::Workshop, kWorkshop, {K(ImGuiKey_C)}},
    {H::SoftPaint, "soft_paint", G::Workshop, kWorkshop, {K(ImGuiKey_B)}},

    // Beside Set Key's K.
    {H::CopyKey, "copy_key", G::Animation, kAnimations, {K(kShift | ImGuiKey_K)}},
    {H::MulticopyKeys, "multicopy_keys", G::Animation, kAnimations, {K(kCtrl | kShift | ImGuiKey_K)}},

    // After the other four: a StarCraft II ribbon's tools take six.
    {H::EffectsTool5, "effects_tool_5", G::Effects, kEffects, {K(ImGuiKey_5)}},
    {H::EffectsTool6, "effects_tool_6", G::Effects, kEffects, {K(ImGuiKey_6)}},

    // The mouse's Forward and Back buttons run them; a key is the user's to give.
    {H::SwitchTool, "switch_tool", G::Transform, kEditing | kWorkshop | kNormals, {}},
    {H::SwitchLevel, "switch_level", G::Levels, kEditing | kWorkshop | kNormals, {}},

    // The system's keys; Skin's weights have them in Skin alone.
    {H::CopyNodes, "copy_nodes", G::General, kNodes, {K(kCtrl | ImGuiKey_C)}},
    {H::PasteNodes, "paste_nodes", G::General, kNodes, {K(kCtrl | ImGuiKey_V)}},
    {H::CopyMeshes, "copy_meshes", G::General, kMesh, {K(kCtrl | ImGuiKey_C)}},
    {H::PasteMeshes, "paste_meshes", G::General, kMesh, {K(kCtrl | ImGuiKey_V)}},

    // Beside Rotate's E, as Mesh's Extrude is: Tween starts a held breakdown.
    {H::Tween, "tween", G::Animation, kAnimations, {K(kShift | ImGuiKey_E)}},
    // Skin's and Physics' mirror is Shift+M in their own scopes; Animations'
    // Mirror Drag takes it here. The blocking preview steps, as `/` plays.
    {H::MirrorDrag, "mirror_drag", G::Animation, kAnimations, {K(kShift | ImGuiKey_M)}},
    {H::SteppedPreview, "stepped_preview", G::Animation, kAnimations, {K(kShift | ImGuiKey_P)}},
    // Ctrl and a digit: the digits alone stay the pick filter and the Back
    // bar's levels.
    {H::PhysicsModeRig, "physics_mode_rig", G::Physics, kPhysics, {K(kCtrl | ImGuiKey_1)}},
    {H::PhysicsModeCloth, "physics_mode_cloth", G::Physics, kPhysics, {K(kCtrl | ImGuiKey_2)}},
    {H::PhysicsModeTest, "physics_mode_test", G::Physics, kPhysics, {K(kCtrl | ImGuiKey_3)}},
    {H::PhysicsModeSimulate, "physics_mode_simulate", G::Physics, kPhysics, {K(kCtrl | ImGuiKey_4)}},
    {H::PhysicsAnchor, "physics_anchor", G::Physics, kPhysics, {K(ImGuiKey_A)}},
    // Unbound: a pack's translator reloads now and then, and a key is theirs to give.
    {H::LanguageReload, "language_reload", G::General, kEverywhere, {}},
    {H::LanguageInstall, "language_install", G::General, kEverywhere, {}},
    {H::LanguageTemplate, "language_template", G::General, kEverywhere, {}},
    {H::LanguageFolder, "language_folder", G::General, kEverywhere, {}},
    // Blender's O and Shift+O for its proportional editing, 3ds Max's brackets
    // for the reach.
    {H::MeshSoftSelection, "mesh_soft_selection", G::Mesh, kMesh, {K(ImGuiKey_O)}},
    {H::MeshSoftFalloff, "mesh_soft_falloff", G::Mesh, kMesh, {K(kShift | ImGuiKey_O)}},
    {H::MeshSoftRadiusDown, "mesh_soft_radius_down", G::Mesh, kMesh, {K(ImGuiKey_LeftBracket)}},
    {H::MeshSoftRadiusUp, "mesh_soft_radius_up", G::Mesh, kMesh, {K(ImGuiKey_RightBracket)}},
    // The UV workspace's key for its own Relax; the rest are the letters free.
    {H::MeshRelax, "mesh_relax", G::Mesh, kMesh, {K(kShift | ImGuiKey_U)}},
    {H::MeshSetFlow, "mesh_set_flow", G::Mesh, kMesh, {K(kShift | ImGuiKey_W)}},
    {H::MeshConform, "mesh_conform", G::Mesh, kMesh, {K(kShift | ImGuiKey_P)}},
    {H::MeshSolidify, "mesh_solidify", G::Mesh, kMesh, {K(kShift | ImGuiKey_G)}},
    {H::MeshStraighten, "mesh_straighten", G::Mesh, kMesh, {K(kShift | ImGuiKey_I)}},
    {H::MeshSpaceEvenly, "mesh_space_evenly", G::Mesh, kMesh, {K(kShift | ImGuiKey_V)}},
    {H::MeshCircularize, "mesh_circularize", G::Mesh, kMesh, {K(kShift | ImGuiKey_C)}},
    // Blender's period for the pivot; the comma beside it for the snap.
    {H::MeshPivotNext, "mesh_pivot_next", G::Mesh, kMesh, {K(ImGuiKey_Period)}},
    {H::MeshPivotPlace, "mesh_pivot_place", G::Mesh, kMesh, {K(kShift | ImGuiKey_Period)}},
    {H::MeshSnap, "mesh_snap", G::Mesh, kMesh, {K(ImGuiKey_Comma)}},
    {H::MeshSnapNext, "mesh_snap_next", G::Mesh, kMesh, {K(kShift | ImGuiKey_Comma)}},

    // Soft Body's brush, as Skin's.
    {H::SoftRadiusDown, "soft_radius_down", G::Workshop, kWorkshop, {K(ImGuiKey_LeftBracket)}},
    {H::SoftRadiusUp, "soft_radius_up", G::Workshop, kWorkshop, {K(ImGuiKey_RightBracket)}},
    {H::SoftStrengthDown, "soft_strength_down", G::Workshop, kWorkshop, {K(kShift | ImGuiKey_LeftBracket)}},
    {H::SoftStrengthUp, "soft_strength_up", G::Workshop, kWorkshop, {K(kShift | ImGuiKey_RightBracket)}},

    {H::NormalsCopy, "normals_copy", G::Normals, kNormals, {K(kCtrl | ImGuiKey_C)}},
    {H::NormalsPaste, "normals_paste", G::Normals, kNormals, {K(kCtrl | ImGuiKey_V)}},
    // Mesh's own key for the last extrude again.
    {H::RepeatCommand, "repeat_command", G::General, kUv | kNormals | kSkin, {K(kShift | ImGuiKey_R)}},
    {H::KeysCopy, "keys_copy", G::Animation, kAnimations, {K(kCtrl | ImGuiKey_C)}},
    {H::KeysPaste, "keys_paste", G::Animation, kAnimations, {K(kCtrl | ImGuiKey_V)}},
    {H::LayerCopy, "layer_copy", G::General, kMaterials, {K(kCtrl | ImGuiKey_C)}},
    {H::LayerPaste, "layer_paste", G::General, kMaterials, {K(kCtrl | ImGuiKey_V)}},
};

constexpr usize kCount = static_cast<usize>(Hotkey::Count);
static_assert(std::size(kCommands) == kCount);
static_assert([] {
    for (usize i = 0; i < kCount; ++i)
        if (static_cast<usize>(kCommands[i].id) != i)
            return false;
    return true;
}());

#if defined(__APPLE__)
struct MacDefaults {
    Hotkey id;
    Binding defaults[2];
};

// The commands whose keys a Mac spells differently. Cmd+H, Cmd+M and
// Shift+Cmd+Q never reach the window (Hide, Minimize, Log Out), so what sat on
// them moves to Control; Delete is Cmd+Backspace, the one key a laptop has.
constexpr MacDefaults kMacDefaults[] = {
    {H::Redo, {K(kCtrl | kShift | ImGuiKey_Z), K(kCtrl | ImGuiKey_Y)}},
    {H::Delete, {K(kCtrl | ImGuiKey_Backspace), K(ImGuiKey_Delete)}},
    {H::ShowAll, {K(kControl | ImGuiKey_H)}},
    {H::Symmetrize, {K(kControl | ImGuiKey_M)}},
    {H::Retopologize, {K(kControl | kShift | ImGuiKey_Q)}},
    {H::Mirror, {K(kControl | kShift | ImGuiKey_M)}},
    {H::Settings, {K(kCtrl | ImGuiKey_Comma)}},
    {H::CloseTab, {K(kCtrl | ImGuiKey_W)}},
};
#endif

struct State {
    std::array<std::vector<Binding>, kCount> bindings;
    std::array<bool, kCount> triggered{};
    std::array<bool, kCount> held{};
    bool capturing = false;
    bool flying = false;
    bool flew = false;
};

std::vector<Binding> Defaults(const Command& command) {
    const Binding* defaults = command.defaults;
#if defined(__APPLE__)
    for (const MacDefaults& mac : kMacDefaults)
        if (mac.id == command.id)
            defaults = mac.defaults;
#endif
    std::vector<Binding> out;
    for (usize i = 0; i < std::size(command.defaults); ++i)
        if (!defaults[i].Empty())
            out.push_back(defaults[i]);
    return out;
}

State& Live() {
    static State state = [] {
        State s;
        for (const Command& c : kCommands)
            s.bindings[static_cast<usize>(c.id)] = Defaults(c);
        return s;
    }();
    return state;
}

ImGuiKey KeyOf(const Binding& b) {
    return static_cast<ImGuiKey>(b.chord & ~ImGuiMod_Mask_);
}

ImGuiKeyChord ModsHeld() {
    const ImGuiIO& io = ImGui::GetIO();
    ImGuiKeyChord mods =
        (io.KeyCtrl ? ImGuiMod_Ctrl : 0) | (io.KeyShift ? ImGuiMod_Shift : 0) | (io.KeyAlt ? ImGuiMod_Alt : 0);
#if defined(__APPLE__)
    mods |= io.KeySuper ? ImGuiMod_Super : 0;
#endif
    return mods;
}

bool Matches(const Command& command, const Binding& b, bool repeat, bool down) {
    if (b.character != 0) {
        if (down)
            return false;
        for (const ImWchar typed : ImGui::GetIO().InputQueueCharacters)
            if (typed == static_cast<ImWchar>(static_cast<unsigned char>(b.character)))
                return true;
        return false;
    }
    const ImGuiKey key = KeyOf(b);
    if (key == ImGuiKey_None || ((ModsHeld() ^ (b.chord & ImGuiMod_Mask_)) & ~command.loose) != 0)
        return false;
    return down ? ImGui::IsKeyDown(key) : ImGui::IsKeyPressed(key, repeat);
}

/// Same key under the modifiers either side counts.
bool Same(const Binding& a, const Binding& b, ImGuiKeyChord loose) {
    if (a.character != 0 || b.character != 0)
        return a.character == b.character;
    return KeyOf(a) == KeyOf(b) && ((a.chord ^ b.chord) & ImGuiMod_Mask_ & ~loose) == 0;
}

/// The keys whose names the catalogs carry; everything else is its own name.
const char* KeyCatalogName(ImGuiKey key) {
    switch (key) {
    case ImGuiKey_PageUp: return "hotkey.key.page_up";
    case ImGuiKey_PageDown: return "hotkey.key.page_down";
    case ImGuiKey_Delete: return "hotkey.key.delete";
    case ImGuiKey_Backspace: return "hotkey.key.backspace";
    case ImGuiKey_Enter: return "hotkey.key.enter";
    case ImGuiKey_KeypadEnter: return "hotkey.key.keypad_enter";
    case ImGuiKey_Escape: return "hotkey.key.escape";
    case ImGuiKey_Space: return "hotkey.key.space";
    case ImGuiKey_Home: return "hotkey.key.home";
    case ImGuiKey_End: return "hotkey.key.end";
    case ImGuiKey_Insert: return "hotkey.key.insert";
    case ImGuiKey_Tab: return "hotkey.key.tab";
    case ImGuiKey_UpArrow: return "hotkey.key.up";
    case ImGuiKey_DownArrow: return "hotkey.key.down";
    case ImGuiKey_LeftArrow: return "hotkey.key.left";
    case ImGuiKey_RightArrow: return "hotkey.key.right";
    default: return nullptr;
    }
}

/// The punctuation keys, as the character a US layout prints on them.
const char* KeyGlyph(ImGuiKey key) {
    switch (key) {
    case ImGuiKey_Apostrophe: return "'";
    case ImGuiKey_Comma: return ",";
    case ImGuiKey_Minus: return "-";
    case ImGuiKey_Period: return ".";
    case ImGuiKey_Slash: return "/";
    case ImGuiKey_Semicolon: return ";";
    case ImGuiKey_Equal: return "=";
    case ImGuiKey_LeftBracket: return "[";
    case ImGuiKey_Backslash: return "\\";
    case ImGuiKey_RightBracket: return "]";
    case ImGuiKey_GraveAccent: return "`";
    default: return nullptr;
    }
}

#if defined(__APPLE__)
/// The keys a Mac's menus draw as a glyph. Escaped: the bytes are UTF-8
/// whatever the compiler takes the file for.
const char* MacKeyGlyph(ImGuiKey key) {
    switch (key) {
    case ImGuiKey_Backspace: return "\xE2\x8C\xAB";
    case ImGuiKey_Delete: return "\xE2\x8C\xA6";
    case ImGuiKey_Enter: return "\xE2\x86\xA9";
    case ImGuiKey_Tab: return "\xE2\x87\xA5";
    case ImGuiKey_PageUp: return "\xE2\x87\x9E";
    case ImGuiKey_PageDown: return "\xE2\x87\x9F";
    case ImGuiKey_Home: return "\xE2\x86\x96";
    case ImGuiKey_End: return "\xE2\x86\x98";
    case ImGuiKey_UpArrow: return "\xE2\x86\x91";
    case ImGuiKey_DownArrow: return "\xE2\x86\x93";
    case ImGuiKey_LeftArrow: return "\xE2\x86\x90";
    case ImGuiKey_RightArrow: return "\xE2\x86\x92";
    default: return nullptr;
    }
}
#endif

/// The modifiers before the key: words and a plus, or a Mac menu's glyphs in
/// its order, Control, Shift, Command.
std::string ModsLabel(ImGuiKeyChord chord) {
    std::string s;
#if defined(__APPLE__)
    if (chord & ImGuiMod_Super)
        s += "\xE2\x8C\x83";
    if (chord & ImGuiMod_Shift)
        s += "\xE2\x87\xA7";
    if (chord & ImGuiMod_Ctrl)
        s += "\xE2\x8C\x98";
#else
    // A Mac's Control key, out of an ini carried over: no key here answers it.
    if (chord & ImGuiMod_Super)
        s += "Super+";
    if (chord & ImGuiMod_Ctrl)
        s += std::string(i18n::tr("hotkey.mod.ctrl")) + "+";
    if (chord & ImGuiMod_Shift)
        s += std::string(i18n::tr("hotkey.mod.shift")) + "+";
#endif
    return s;
}

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
        s.remove_suffix(1);
    return s;
}

std::vector<Binding> ParseList(std::string_view text) {
    std::vector<Binding> out;
    usize at = 0;
    while (at < text.size()) {
        while (at < text.size() && (text[at] == ' ' || text[at] == ','))
            ++at;
        if (at >= text.size())
            break;
        // A quoted character may itself be the separator.
        usize end = text[at] == '\'' && at + 2 < text.size() && text[at + 2] == '\'' ? at + 3 : text.find(',', at);
        if (end == std::string_view::npos)
            end = text.size();
        if (const std::optional<Binding> b = Parse(text.substr(at, end - at)); b && !b->Empty())
            out.push_back(*b);
        at = end;
    }
    return out;
}

} // namespace

std::span<const Command> Commands() {
    return kCommands;
}

const Command& Info(Hotkey hotkey) {
    return kCommands[static_cast<usize>(hotkey)];
}

std::optional<Hotkey> Find(std::string_view name) {
    for (const Command& c : kCommands)
        if (name == c.name)
            return c.id;
    return std::nullopt;
}

std::string Name(Hotkey hotkey) {
    return i18n::tr((std::string("hotkey.") + Info(hotkey).name).c_str());
}

const char* GroupKey(Group group) {
    static constexpr const char* kGroupKeys[] = {
        "hotkey.group.general",   "hotkey.group.transform", "hotkey.group.view",
        "hotkey.group.selection", "hotkey.group.levels",    "hotkey.group.animation",
        "hotkey.group.mesh",      "hotkey.group.uv",        "hotkey.group.skin",
        "hotkey.group.physics",   "hotkey.group.effects",   "hotkey.group.workshop",
        "hotkey.group.normals",
    };
    static_assert(std::size(kGroupKeys) == static_cast<usize>(Group::Count));
    return kGroupKeys[static_cast<usize>(group)];
}

std::span<const Binding> Bindings(Hotkey hotkey) {
    // Count is "no command": a tooltip for a tool without a key asks for it.
    if (hotkey >= Hotkey::Count)
        return {};
    return Live().bindings[static_cast<usize>(hotkey)];
}

void SetBindings(Hotkey hotkey, std::vector<Binding> bindings) {
    std::erase_if(bindings, [](const Binding& b) { return b.Empty(); });
    Live().bindings[static_cast<usize>(hotkey)] = std::move(bindings);
}

std::vector<Binding> Defaults(Hotkey hotkey) {
    return Defaults(Info(hotkey));
}

bool IsDefault(Hotkey hotkey) {
    const std::span<const Binding> now = Bindings(hotkey);
    const std::vector<Binding> defaults = Defaults(Info(hotkey));
    return std::equal(now.begin(), now.end(), defaults.begin(), defaults.end());
}

void ResetBindings(Hotkey hotkey) {
    SetBindings(hotkey, Defaults(Info(hotkey)));
}

void ResetAll() {
    for (const Command& c : kCommands)
        ResetBindings(c.id);
}

bool Pressed(Hotkey hotkey, bool repeat) {
    if (Live().capturing || (Live().flying && Info(hotkey).scope != kFly))
        return false;
    if (Live().triggered[static_cast<usize>(hotkey)])
        return true;
    for (const Binding& b : Bindings(hotkey))
        if (Matches(Info(hotkey), b, repeat, false))
            return true;
    return false;
}

bool Down(Hotkey hotkey) {
    if (Live().capturing || (Live().flying && Info(hotkey).scope != kFly))
        return false;
    if (Live().held[static_cast<usize>(hotkey)])
        return true;
    for (const Binding& b : Bindings(hotkey))
        if (Matches(Info(hotkey), b, false, true))
            return true;
    return false;
}

void ClaimKeys(Hotkey hotkey, ImGuiID owner) {
    for (const Binding& b : Bindings(hotkey))
        if (b.character == 0 && KeyOf(b) != ImGuiKey_None)
            ImGui::SetKeyOwner(KeyOf(b), owner);
}

void SetCapturing(bool capturing) {
    Live().capturing = capturing;
}

bool Capturing() {
    return Live().capturing;
}

ImGuiKeyChord BindingModsHeld() {
    return ModsHeld() & kBindingMods;
}

void Trigger(Hotkey hotkey) {
    if (hotkey < Hotkey::Count)
        Live().triggered[static_cast<usize>(hotkey)] = true;
}

void Hold(Hotkey hotkey, bool held) {
    if (hotkey < Hotkey::Count)
        Live().held[static_cast<usize>(hotkey)] = held;
}

void EndFrame() {
    Live().triggered.fill(false);
}

void SetFlying(bool flying) {
    Live().flying = flying;
}

bool Flew() {
    return Live().flew;
}

void SetFlew(bool flew) {
    Live().flew = flew;
}

std::string Text(const Binding& binding) {
    if (binding.character != 0)
        return std::string("'") + binding.character + "'";
    if (KeyOf(binding) == ImGuiKey_None)
        return {};
    std::string s;
    if (binding.chord & ImGuiMod_Super)
        s += "Super+";
    if (binding.chord & ImGuiMod_Ctrl)
        s += "Ctrl+";
    if (binding.chord & ImGuiMod_Shift)
        s += "Shift+";
    return s + ImGui::GetKeyName(KeyOf(binding));
}

std::optional<Binding> Parse(std::string_view text) {
    text = Trim(text);
    if (text.empty())
        return Binding{};
    if (text.size() == 3 && text.front() == '\'' && text.back() == '\'')
        return C(text[1]);
    ImGuiKeyChord mods = 0;
    for (usize plus = text.find('+'); plus != std::string_view::npos; plus = text.find('+')) {
        const std::string_view mod = Trim(text.substr(0, plus));
        if (mod == "Ctrl")
            mods |= ImGuiMod_Ctrl;
        else if (mod == "Shift")
            mods |= ImGuiMod_Shift;
        else if (mod == "Super")
            mods |= ImGuiMod_Super;
        else
            return std::nullopt;
        text = Trim(text.substr(plus + 1));
    }
    for (i32 k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k)
        if (text == ImGui::GetKeyName(static_cast<ImGuiKey>(k)))
            return K(mods | k);
    return std::nullopt;
}

std::string Label(const Binding& binding) {
    if (binding.character != 0)
        return std::string(1, binding.character);
    const ImGuiKey key = KeyOf(binding);
    if (key == ImGuiKey_None)
        return {};
    const std::string s = ModsLabel(binding.chord);
#if defined(__APPLE__)
    if (const char* glyph = MacKeyGlyph(key))
        return s + glyph;
#endif
    if (const char* catalog = KeyCatalogName(key))
        return s + i18n::tr(catalog);
    if (const char* glyph = KeyGlyph(key))
        return s + glyph;
    return s + ImGui::GetKeyName(key);
}

std::string Label(Hotkey hotkey) {
    std::string s;
    for (const Binding& b : Bindings(hotkey)) {
        if (!s.empty())
            s += ", ";
        s += Label(b);
    }
    return s;
}

std::string KeysLine(Hotkey hotkey) {
    const std::string keys = Label(hotkey);
    if (keys.empty())
        return {};
    char line[160];
    std::snprintf(line, sizeof(line), i18n::tr("hotkey.tip"), keys.c_str());
    return ui::kTooltipKeysMark + std::string(line);
}

std::string WithKeys(const char* text, Hotkey hotkey) {
    const std::string line = KeysLine(hotkey);
    return line.empty() ? std::string(text) : std::string(text) + "\n" + line;
}

std::string Expand(const char* text) {
    std::string out;
    for (const char* at = text; *at;) {
        const char* close = *at == '{' ? std::strchr(at, '}') : nullptr;
        const std::optional<Hotkey> hotkey = close ? Find(std::string_view(at + 1, close - at - 1)) : std::nullopt;
        if (!hotkey) {
            out += *at++;
            continue;
        }
        const std::string keys = Label(*hotkey);
        out += keys.empty() ? i18n::tr("hotkey.none") : keys;
        at = close + 1;
    }
    return out;
}

std::vector<Hotkey> Conflicts(Hotkey hotkey, const Binding& binding) {
    std::vector<Hotkey> out;
    const Command& self = Info(hotkey);
    for (const Command& other : kCommands) {
        if (other.id == hotkey || (other.scope & self.scope) == 0)
            continue;
        for (const Binding& b : Bindings(other.id))
            if (Same(binding, b, self.loose | other.loose)) {
                out.push_back(other.id);
                break;
            }
    }
    return out;
}

void Load(const std::filesystem::path& file) {
    ini::IniMap ini;
    ini.Load(file);
    // An id renamed since a binding was saved under it is read under its old
    // name while the new one is absent; the next Save writes the new name.
    static constexpr std::pair<Hotkey, const char*> kRenamed[] = {{Hotkey::ReposeCompare, "tpose_compare"}};
    for (const Command& c : kCommands) {
        const std::string* value = ini.Get(std::string("Hotkeys.") + c.name);
        for (const auto& [id, old] : kRenamed)
            if (value == nullptr && id == c.id)
                value = ini.Get(std::string("Hotkeys.") + old);
        if (value != nullptr)
            SetBindings(c.id, ParseList(*value));
    }
}

void Save(const std::filesystem::path& file) {
    ini::IniMap ini;
    ini.Load(file);
    ini.RemovePrefix("Hotkeys.");
    for (const Command& c : kCommands) {
        if (IsDefault(c.id))
            continue;
        std::string value;
        for (const Binding& b : Bindings(c.id))
            value += (value.empty() ? "" : ", ") + Text(b);
        ini.Set(std::string("Hotkeys.") + c.name, value);
    }
    ini.Save(file);
}

} // namespace whiteout::flakes::hotkeys

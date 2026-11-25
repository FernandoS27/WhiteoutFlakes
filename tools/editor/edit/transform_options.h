#pragma once

// ============================================================================
// The gizmo's tool, space and snaps, per document (`EditSession::Gizmo`).
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

/// `View` is the screen's right and up and the way to the eye, as Blender's.
/// Last, because the value is what the settings ini holds.
enum class TransformSpace : u8 { Local, Parent, World, View };
/// Scale exists in Animations and Physics, and in Nodes under StarCraft alone
/// (`ScalesRests`): a Warcraft III rest has no scale to write
/// (EDIT_MODE_ANIMATIONS_DESIGN.md §2.3).
/// `Chain` is the Animations workspace's alone (EDIT_MODE_READABILITY_DESIGN.md
/// §10.6): no gizmo, and dragging a bone's marker turns the two bones above it
/// so it reaches the pointer.
enum class TransformTool : u8 { Move, Rotate, Scale };

/// The transform controls in the ribbon's Transform group.
struct TransformOptions {
    TransformTool tool = TransformTool::Move;
    TransformSpace space = TransformSpace::World;
    bool snapTranslate = false;
    f32 translateStep = 1.0f;
    bool snapRotate = false;
    f32 rotateStepDeg = 15.0f;
    /// Scale's snap, a percentage: the factor steps by it (§5.2).
    bool snapScale = false;
    f32 scaleStepPct = 10.0f;
    /// Auto IK (EDIT_MODE_AUTO_IK_DESIGN.md §4): a switch on Move and Rotate,
    /// in Animations, where it writes keys; `T` toggles it there.
    bool autoIk = false;
    /// Reposing's own (EDIT_MODE_REPOSING_DESIGN.md Q5), on: a pose is set
    /// by its chains, and the keys Animations writes are not. `T` toggles it
    /// while Reposing is armed.
    bool reposeAutoIk = true;
    /// Animations' Mirror Drag (EDIT_MODE_ANIMATION_NEXT_PLAN.md K7): a drag on
    /// one side keys the other side's partner too, seen across the figure.
    /// Off, and not saved, as Reposing's is (its 2026-10-07 rule).
    bool mirrorDrag = false;
    /// How many joints a node that is not a limb reaches with (§4): 1 to 8,
    /// PageUp and PageDown wherever Auto IK is.
    u32 chainLength = 2;
    /// Rigging (EDIT_MODE_RIGGING_DESIGN.md §1): in Nodes, Move moves the
    /// selected nodes alone and their children keep where they stand, at rest
    /// and under Reposing alike. `B` toggles it; off until asked for.
    bool rigging = false;
};

} // namespace whiteout::flakes::edit

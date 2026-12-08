#pragma once

// ============================================================================
// One handle for a chain under IK (EDIT_MODE_LIMB_IK_DESIGN.md §4.2): what a
// drag on its End, its Lower, its goal or its pole keys, by the stage's weight
// at the key time. Auto IK's planner reads it, and so Hold in Place.
//
//   You grab       weight 1                weight 0
//   the End        the goal                the bones (Auto IK's Reach)
//   the goal       the goal                the bones, as if the End
//   the Lower      the pole                the bones (the swivel)
//   the pole       the pole                the bones, as if the Lower
//
// Between the two, both, each to the pose the drag leaves. Under Rotate only
// the End is a handle, and only where the goal turns it (`wem::IkGoalTurnsEnd`).
//
// A chain held along its length (EDIT_MODE_IK_SOLVERS_DESIGN.md §4.5):
//
//   a control, or the joint it holds   that control           the chain's joints
//   a joint between two controls       the next control       the chain's joints
//                                      toward the tip
//
// A chain laid along a curve (§14.5):
//
//   a point of the curve               that point             the chain's joints
//   a joint of the chain               the point nearest it   the chain's joints
//                                      along the chain
//
// A chain that looks at its target (§6.3): the target under Move; under Rotate
// its End, which keys the target out on the new line of sight.
// ============================================================================

#include "edit/anim_sample.h"
#include "edit/transform_options.h"

#include <vector>

namespace whiteout::models::wem {
enum class StageKind : u8;
}

namespace whiteout::flakes::edit {

/// What a press grabbed, as its stage sees it: End and Goal are a joint a
/// control holds and that control, the chain's End and its goal among them.
enum class IkPart : u8 { None, End, Lower, Goal, Pole, Between };

struct IkHandle {
    /// The stage; `wem::kInvalidIndex` when none takes the press.
    u32 stage = wem::kInvalidIndex;
    IkPart part = IkPart::None;
    /// The stage's weight at the key time.
    f32 weight = 0.0f;
    /// The stage's End, goal and pole (`wem::kInvalidNode` without one).
    u32 end = wem::kInvalidNode;
    u32 goal = wem::kInvalidNode;
    u32 pole = wem::kInvalidNode;
    /// The control the drag is for and the joint it holds: the goal and the
    /// End, or, on a chain held along its length, the pair grabbed.
    u32 control = wem::kInvalidNode;
    u32 held = wem::kInvalidNode;
    /// Every control the drag may key.
    std::vector<u32> controls;
    /// Above weight 0 the goal, or the pole, is keyed; below 1 the chain. A
    /// stage without a pole has its knee keyed on the chain at any weight:
    /// its solve bends the way the chain's own keys do.
    bool keysControls = false;
    bool keysBones = false;
};

/// Whether a drag on a @p kind stage's chain is the stage's own solve over
/// what is shown (`ApplyKeptHandle`): a chain that plays under its solve, or
/// one with controls along it.
bool SolvesOwnDrags(wem::StageKind kind);

/// The handle a press on @p node under @p tool takes at @p when: the first
/// enabled IK stage that @p node is the End, the Lower, the goal or the pole
/// of. None outside an animation, and for any other node or tool.
IkHandle IkHandleOf(const wem::Document& document, u32 model, u32 node, TransformTool tool, const PoseTime& when);

} // namespace whiteout::flakes::edit

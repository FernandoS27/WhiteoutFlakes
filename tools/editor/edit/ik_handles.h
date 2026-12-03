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
// the End is a handle, and only where the goal turns it (`orient`).
// ============================================================================

#include "edit/anim_sample.h"
#include "edit/transform_options.h"

namespace whiteout::flakes::edit {

/// What a press grabbed, as its stage sees it.
enum class IkPart : u8 { None, End, Lower, Goal, Pole };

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
    /// Above weight 0 the goal, or the pole, is keyed; below 1 the chain. A
    /// stage without a pole has its knee keyed on the chain at any weight:
    /// its solve bends the way the chain's own keys do.
    bool keysControls = false;
    bool keysBones = false;
};

/// The handle a press on @p node under @p tool takes at @p when: the first
/// enabled IK stage that @p node is the End, the Lower, the goal or the pole
/// of. None outside an animation, and for any other node or tool.
IkHandle IkHandleOf(const wem::Document& document, u32 model, u32 node, TransformTool tool, const PoseTime& when);

} // namespace whiteout::flakes::edit

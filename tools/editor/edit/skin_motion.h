#pragma once

// ============================================================================
// How a bone is moved by hand, and the motions that move it for testing
// (EDIT_MODE_SKIN_DESIGN.md §11.2, §11.3).
//
// Device-free, and free of the actor: the host sampler composes a delta
// (`PoseNodes`), so this has to be reachable from `anim_sample` without
// dragging the renderer in behind it. `skin_pose.h` is the half that poses an
// ACTOR, and it includes this one.
//
// None of it is the document. A bone moved to look at a weight is not an edit
// and is never journalled; only SAVING a pose writes, and that is a
// `SkinSetupEdit` (§11.5).
// ============================================================================

#include "whiteout/flakes/pose_request.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/tree.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/rigging/limb_setup.h>
#include <whiteout/models/wem/skinning/setup.h>

#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

struct NodePose;

/**
 * @brief One bone moved by hand (§11.2).
 *
 * The Pose tool's drag, a Flex motion and a recalled test pose all leave one of
 * these behind. It is written to the SESSION, never to the document, and the
 * host sampler composes it (`PoseNodes`), so the skin matrices, the markers and
 * the CPU skin all show the same test pose.
 *
 * A pose is a TEST pose exactly when any bone has one of these. There is no
 * third radio button for it (§11.1), and Reset is `deltas.clear()`.
 */
struct NodeDelta {
    u32 node = ::whiteout::models::wem::kInvalidNode;
    /// About the node's own pivot, in the parent's space — the space its
    /// rotation track already lives in, so the two simply compose.
    Quaternion rotation{0, 0, 0, 1};
    Vector3f translation{0, 0, 0};

    bool Identity() const;
};

/// @p node's entry in @p deltas, or null. Linear: a hand pose is a handful of
/// bones, never the rig.
const NodeDelta* FindDelta(std::span<const NodeDelta> deltas, u32 node);

/// Set @p node's delta, replacing the entry it has. An identity delta REMOVES
/// the entry, so `deltas.empty()` is exactly "no bone has been moved by hand"
/// and a drag returned to where it started leaves no test pose behind.
void SetDelta(std::vector<NodeDelta>& deltas, const NodeDelta& delta);

/**
 * @brief Take the entries for @p nodes off @p overrides, leaving every other
 *        writer's in place.
 *
 * Two writers share `Actor::hostOverrides`: the Animations live mesh, and this
 * workspace's hand-posed bones (§11.2). Either emptying the whole vector takes
 * the other's work with it — a drag held in Animations and a switch across
 * would drop the test pose — so both go through here.
 *
 * @p nodes are RENDERER hierarchy indices, which is what an override names.
 */
void ForgetOverrides(std::vector<NodeOverride>& overrides, std::span<const i32> nodes);

/// The strip's Flex axis (§11.3): `wem::JointAxis`, plus Across — perpendicular
/// to the bone's segment and to the view. Across depends on the camera, so it
/// is not something a joint can hold, and Save as Joint is disabled on it
/// (§9.3). The first four match `wem::JointAxis` value for value.
enum class FlexAxis : u8 { X, Y, Z, Along, Across };

/// Flex: a motion played on the selected bones, for testing (§11.3).
struct FlexState {
    ::whiteout::models::wem::JointMotion motion = ::whiteout::models::wem::JointMotion::Bend;
    FlexAxis axis = FlexAxis::X;
    bool parentSpace = false;
    /// Degrees, or the model's units for Slide. Spin reads neither.
    f32 low = -45.0f;
    f32 high = 45.0f;
    /// ▶: the motion runs, two seconds to the cycle.
    bool playing = false;
    /// Where in that cycle, 0..1. ▶ advances it; the strip's slider scrubs it
    /// while ▶ is off, which is how a bone is held at one moment to look at.
    f32 phase = 0.0f;
    /// The stress test's own Across axis, in the model's space, or zero for
    /// "ask the view". Set only by `StressStages`, so a run reads the same from
    /// every camera — a list of what tore that changes when the user orbits
    /// would be no list at all (§11.3).
    Vector3f stressAxis{0, 0, 0};
    /// Whether Flex writes deltas at all. Off leaves the hand moves alone.
    bool on = false;
};

/// The bone's own length: its pivot to its first child BONE's pivot, in the
/// model's space. A zero vector for a leaf, which has no segment — Twist and
/// the Along axis then have nothing to turn about and leave the bone alone
/// (§11.3). The library's, which a stage's hinge reads too.
using ::whiteout::models::wem::BoneSegment;

/**
 * @brief The axis @p node's joint bends about at @p pose, in the model's space
 *        (EDIT_MODE_AUTO_IK_PLAN.md P5).
 *
 * A knee's hinge turns with the thigh, so the joint's axis at bind is carried by
 * the PARENT's turn from bind to @p pose. At the rest pose that turn is none and
 * this is exactly the axis Flex bends the node about; Flex, the stress test,
 * Auto IK and a limb stage read one record for how a bone moves
 * (`wem::JointHingeAxis`). Zero when the node has no Bend joint.
 */
Vector3f JointHingeAxis(const ::whiteout::models::wem::NodeTree& tree, const NodePose& pose,
                        u32 node);

/// How far @p node is bent about its joint's axis at @p pose: degrees from its
/// bind, the angle Flex's Bend swings and its limits bound. Zero with no Bend
/// joint.
f32 JointBendDeg(const ::whiteout::models::wem::NodeTree& tree, const NodePose& pose, u32 node);

/// Where Flex's motion stands at `flex.phase`, as one bone's delta (§11.3).
///
/// Bend, Twist and Slide swing between the two limits, which `A · sin(ωt)` is
/// the symmetric case of; Spin turns a whole revolution over the cycle and
/// reads no limit. @p across is the Across axis in the MODEL's space — it is
/// perpendicular to the segment and to the view, so only the caller knows it.
NodeDelta FlexDelta(const ::whiteout::models::wem::NodeTree& tree, const NodePose& pose, u32 bone,
                    const FlexState& flex, const Vector3f& across);

/// The strip filled from a bone's saved joint, and the joint a strip saves
/// (§9.3). Across has no joint form — it depends on the view — so `JointOfFlex`
/// refuses it, which is what disables Save as Joint.
FlexState FlexOfJoint(const ::whiteout::models::wem::Joint& joint);
bool JointOfFlex(const FlexState& flex, ::whiteout::models::wem::Joint& joint);

/// One bone's run in the stress test (§11.3): what a bone WITH a joint moves
/// through is its joint alone, and what any other moves through is a bend about
/// each of the two axes across it, then a twist. One second each.
std::vector<FlexState> StressStages(const ::whiteout::models::wem::NodeTree& tree, u32 bone,
                                    const ::whiteout::models::wem::NodeSkinSetup& setup);

/// What the stress test found for one bone, worst first in the panel (§11.3).
struct StressRow {
    u32 bone = ::whiteout::models::wem::kInvalidNode;
    /// The worst face's signed stretch: +0.5 is half again as long, -0.4 is
    /// squashed to three fifths.
    f32 stretch = 0.0f;
    /// How far the classic file put a point from where the weights put it, at
    /// that same moment. Zero unless the classic file is being shown (§12.6).
    f32 classic = 0.0f;
    /// The moment it happened, so a click can pose the bone there again.
    FlexState at;
    /// The worst faces' vertices: mesh, then vertex. What a click selects.
    std::vector<std::pair<u32, u32>> points;
};

/// The stress test while it runs (§11.3). Session state, like the rest of the
/// pose: it writes deltas, never the document.
struct StressState {
    bool running = false;
    /// The bones it walks, in order.
    std::vector<u32> bones;
    usize at = 0;   ///< Which bone.
    u8 stage = 0;   ///< Which of that bone's motions.
    f32 phase = 0.0f;
    std::vector<StressRow> rows;
    /// The weight view the workspace was on when it started: the run puts
    /// Stretch up, and putting the old one back is the least surprising end.
    u32 viewBefore = 0;
    /// And the strip's own Flex, which the run writes over stage by stage. A
    /// test that silently rewrote the motion the user had set up would cost
    /// them that setup every time they ran it.
    FlexState flexBefore;
    /// And the hand moves, which the run clears to walk one bone at a time.
    std::vector<NodeDelta> deltasBefore;
    bool restore = false;
};

/// Before Flex writes @p bone's delta: remember what the bone carried, once.
void HoldForFlex(std::vector<NodeDelta>& held, std::span<const NodeDelta> deltas, u32 bone);
/// Flex stopping: every bone it wrote goes back to what it carried before.
void ReleaseFlex(std::vector<NodeDelta>& deltas, std::vector<NodeDelta>& held);

} // namespace whiteout::flakes::edit

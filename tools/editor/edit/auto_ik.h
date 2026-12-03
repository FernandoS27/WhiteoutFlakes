#pragma once

// ============================================================================
// Auto IK (EDIT_MODE_AUTO_IK_DESIGN.md §4, §6, §7; EDIT_MODE_AUTO_IK_PLAN.md
// A3–A5): a switch on Move and Rotate that reads the rig record and turns a
// drag into ordinary keys.
//
// What a press does is decided once, by §4's table over the rig record, and
// every frame replays the drag from the press over a `KeyDrag`'s base, as every
// key drag does — so the journal, the refusals and the export see nothing new.
// The solves are the library's (`wem/rigging/ik.h`). Rotation keys only, except
// a Body's move and a rider carried with what it rides: only a figure's top
// translates — a root, or a child of the stage root HD rigs hang their figures
// from.
//
//   You grab       Move                               Rotate
//   a limb's End   Reach: the limb turns, the End     the End turns (FK)
//                  keeps its world rotation
//   Upper, Lower   Swivel round the hip-to-foot line  FK
//   the Body       every Body root of the figure      the figure turns
//                  moves; planted limbs hold          about the Body; they hold
//   anything else  Reach with a chain of N            FK
// ============================================================================

#include "edit/anim_key_write.h"
#include "edit/anim_sample.h"
#include "edit/edit_session.h"
#include "edit/ik_handles.h"
#include "edit/transform_options.h"
#include <whiteout/models/wem/rigging/ik.h>
#include <whiteout/models/wem/rigging/limbs.h>

#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

// ---- The library's solves and limb walk, under the names the editor uses ---------
//
// Both moved to WhiteoutLib so the T-pose solve can call them
// (EDIT_MODE_TPOSE_PLAN.md T0); every call site here reads as it always did.

using wem::ChainAbove;
using wem::Limb;
using wem::LimbOf;

using wem::ChainSolve;
using wem::FallbackHinge;
using wem::IkGoal;
using wem::kChainIterations;
using wem::kChainTolerance;
using wem::kSoftReach;
using wem::LimbPress;
using wem::LimbSetup;
using wem::LimbSolve;
using wem::Rotate;
using wem::SolveChain;
using wem::SolveLimb;
using wem::SwivelLimb;

/// The plan's P7: the Body roots that move with @p body — every Body root
/// riding what it rides. The rider's pelvis and turret are one figure, the
/// mount's two another.
std::vector<u32> FigureOf(const wem::NodeTree& tree, u32 body);

/// §4's table, for one node.
enum class AutoIkAction : u8 { Reach, Swivel, Body, ChainReach, Fk };
AutoIkAction ActionOf(const wem::NodeTree& tree, u32 node, TransformTool tool);

/// The joint a press on @p node acts for under @p tool: an attachment on a hand
/// or a foot stands for that End, and a node the legs hang from, under the
/// Body, for the Body — where a press on a hand or a pelvis lands. Only when
/// that joint has a gesture under @p tool; otherwise @p node.
u32 IkStandIn(const wem::NodeTree& tree, u32 node, TransformTool tool);

/// The rig's height at rest: its joints' extent up +Z. What a tolerance that
/// should not depend on the model's scale is a share of.
f32 RigHeight(const wem::NodeTree& tree);

/// A chain's length: 1 to 8, PageUp and PageDown.
inline constexpr u32 kChainLengthMin = 1;
inline constexpr u32 kChainLengthMax = 8;

/// Whether @p end holds its place at @p pose (§6): its plant, By role
/// resolving by limb — a Leg's End is On the ground, anything else Free — and
/// On the ground holding while it stands no higher above the grid than its
/// rest height plus 5% of its figure's rest pelvis height (the plan's P6).
bool Planted(const wem::NodeTree& tree, u32 end, const NodePose& pose);

/// One Auto IK drag, planned on the press and replayed from it every frame.
struct AutoIkDrag {
    AutoIkAction action = AutoIkAction::Fk;
    /// Rotate on the Body: the figure turns about its first Body root.
    bool turn = false;
    /// Reach: each End's limb. Swivel: the one limb.
    std::vector<Limb> limbs;
    /// Body: the figure's Body roots.
    std::vector<u32> bodies;
    /// ChainReach: the joints that turn, root first, and the node that reaches.
    std::vector<u32> chain;
    u32 tip = wem::kInvalidNode;
    /// The limbs held at their press place: planted Ends below what moves, and
    /// the Ends selected with a Body (the plan's P9), whatever their plant.
    std::vector<Limb> holds;
    /// The rider roots carried with their host, hosts first (§4): each one
    /// sitting near where it sits on its host at rest — a rider thrown off, or
    /// lying where it fell, is not carried.
    std::vector<u32> riders;
    /// Reposing's Mirror: each limb's partner, which takes the drag seen
    /// across the figure's plane (Reach and Swivel only).
    std::vector<Limb> mirrored;
    /// That plane's normal, unit (`MirrorNormalOf`, taken at the press).
    Vector3f across{0, 1, 0};
    /// The key time: the playhead, or a trail dot's own time.
    PoseTime when;
    /// A Reach asked for by a call (MCP_NEXT_PLAN.md 8.1): the point the
    /// dragged limb's knee or elbow swings toward once it has reached, and the
    /// End's world rotation in place of the one it had at the press.
    std::optional<Vector3f> pole;
    std::optional<Quaternion> endOrientation;
    /// Per node, the share of its End's twist a forearm twist bone takes
    /// (EDIT_MODE_ANIMATION_NEXT_PLAN.md K5, `TwistShares`): set by the caller
    /// after planning. Empty, or all 0: no twist bone is keyed.
    std::vector<f32> twistShares;
    /// Foot roll (K6): the world point a leg's End turns about. A Reach with
    /// one takes the drag's whole delta, turn and all, and with @ref holdToes
    /// its Toe keeps its world rotation.
    std::optional<Vector3f> pivot;
    bool holdToes = false;
    /// Heads whose world rotation is put back once what they hang from has
    /// moved (K7): one planted Always under the Body or a chain, or one
    /// selected with a Body.
    std::vector<u32> turnHolds;
    /// A chain under an IK stage (EDIT_MODE_LIMB_IK_DESIGN.md §4.2): what its
    /// weight says is keyed, the goal or the pole and the chain, each to the
    /// pose the drag leaves.
    std::optional<IkHandle> ik;
};

/**
 * @brief What a press on @p nodes (the selection, @p primary its primary) does
 *        under @p tool (the plan's P9).
 *
 * One node reads §4's table. Several Ends each reach by the same delta; a Body
 * with Ends moves the figure and holds those Ends; any other mix is plain FK. A
 * chain with nothing above it to turn is planned empty, which the caller
 * refuses: a bone dragged away from its parent is what Auto IK never does.
 *
 * @p atPress finds the plants and the riders too — at the press, so a foot
 * lifting mid-drag does not change what holds. Without it the plan is cheap
 * enough to ask every frame, for the hover plate and the gizmo's refusal.
 */
AutoIkDrag PlanAutoIk(const wem::Document& document, u32 model, std::span<const u32> nodes,
                      u32 primary, TransformTool tool, u32 chainLength, const PoseTime& when,
                      bool atPress, bool mirrored = false);

/// Whether a press on @p nodes takes an IK stage's handle, which it does with
/// Auto IK on or off (EDIT_MODE_LIMB_IK_DESIGN.md §4.2): one node, a goal or a
/// pole, or an End or a Lower where IK is on at @p when. `PlanAutoIk` then
/// plans it.
bool TakesIkHandle(const wem::Document& document, u32 model, std::span<const u32> nodes, u32 primary,
                   TransformTool tool, const PoseTime& when);

/// Under an IK stage above weight 0 at @p drag's time, @p drag, a Reach on
/// @p end (a foot roll), takes the stage's handle: its goal is keyed too.
void AttachIkHandle(const wem::Document& document, u32 model, AutoIkDrag& drag, u32 end, TransformTool tool);

/// Mirror Drag (K7): each Reach's or Swivel's limb's partner across the
/// figure, which takes the drag seen across its plane at the press — the
/// plane of the hips, else the shoulders, at @p press.
void AddMirroredLimbs(const wem::Document& document, u32 model, AutoIkDrag& drag, const NodePose& press);

/// A drag's world @p delta seen across the plane of unit normal @p across: its
/// step reflected, its turn about the reflected axis the other way round.
Matrix44f MirroredDelta(const Matrix44f& delta, const Vector3f& across);

/// The figure's plane at @p pose, as `MirrorNormalOf` reads the pending repose.
Vector3f MirrorNormalAt(const wem::Document& document, u32 model, const NodePose& pose);

/// Foot roll (K6): @p drag, a Rotate on the leg's End @p end, made a Reach
/// that turns it about the world point @p pivot, holding its Toe's world
/// rotation with @p holdToes. False, unchanged, when @p end closes no limb.
bool PlanFootRoll(const wem::NodeTree& tree, AutoIkDrag& drag, u32 end, const Vector3f& pivot, bool holdToes);

/// Every node @p drag can write a key on: what the live mesh follows and what
/// the key gates check.
std::vector<u32> AutoIkNodes(const wem::NodeTree& tree, const AutoIkDrag& drag);

/**
 * @brief One frame of @p drag, replayed from the press over @p keys' base.
 *
 * @p delta is the drag's total world delta in document space: a translation
 * for Move, a turn for Rotate. Reach, Swivel and a chain take its translation;
 * the Body takes all of it. Then every held limb is solved back to its press
 * place, and every rider carried. False, with the base restored, when the
 * drag's own solve refuses.
 *
 * With @p blendMs, Blend ± ms (§7): every key time strictly inside the window
 * around the playhead is solved on its own, holds included, with the drag
 * scaled by `½(1 + cos(π·|t − playhead| / blendMs))`. At 0 the drag keys the
 * playhead alone, as it did before Blend.
 *
 * Under an IK stage (`ik`), the chain is solved with the stage off and only
 * below weight 1; above 0 the goal or the pole is keyed at the playhead.
 */
bool ApplyAutoIk(wem::Document& document, u32 model, const KeyDrag& keys, const AutoIkDrag& drag,
                 const Matrix44f& delta, u32 blendMs = 0, bool* reached = nullptr);

// ---- The keying the solves write through -------------------------------------------

/// @p q about @p origin, as the gizmo hands a delta over: world space, rows.
Matrix44f TurnAboutPoint(const Quaternion& q, const Vector3f& origin);

/// @p node's rotation keyed at @p when to where @p delta turns it, measured
/// from @p pose; "before" is what it showed there. @p onCurve as `WriteKey`.
void KeyTurn(wem::Document& document, u32 model, u32 clip, u32 node, const PoseTime& when,
             const NodePose& pose, const Matrix44f& delta, bool onCurve = false);

/// @p node's translation keyed at @p when so its origin steps by @p step
/// (document space).
void KeyStep(wem::Document& document, u32 model, u32 clip, u32 node, const PoseTime& when,
             const NodePose& pose, const Vector3f& step, bool onCurve = false);

} // namespace whiteout::flakes::edit

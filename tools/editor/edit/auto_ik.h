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

#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "edit/edit_session.h"
#include "edit/skin_edits.h"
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
                      bool atPress);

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
 */
bool ApplyAutoIk(wem::Document& document, u32 model, const KeyDrag& keys, const AutoIkDrag& drag,
                 const Matrix44f& delta, u32 blendMs = 0, bool* reached = nullptr);

// ---- Reposing's drags (EDIT_MODE_REPOSING_DESIGN.md §4) ----------------------------
//
// §4's table over the pending repose instead of a clip — the plan and the
// solve are Animations' own, so a press on a chain does here what it does
// there — with two changes: the Body may move, and a node in no chain moves
// itself. Nothing is refused. The press is the pose the preview draws; an IK
// move is Auto IK's solve writing turns into it — an IK chain never stretches
// a bone — and the Body's step is the one translation it writes. A free move
// is the translation half of the node's own delta.

/// What a press does in Reposing: what the plate names before it.
enum class ReposeAction : u8 { Reach, Swivel, Body, Chain, Free, Turn };

/// Whether @p node is part of a chain, so a press on it solves as it does in
/// Animations: it carries one of the ten roles that solve (Q4) — Body, Spine,
/// Neck, Head, Clavicle, Upper, Lower, Hock, End, Toe — or it is a link of a
/// run of joints the record names no part of (a finger, a plume, a twist bone
/// a limb runs through): one with a joint under it, or the one joint its
/// parent goes on with. A Pad, a Prop, a joint alone beside its siblings and
/// every node that is not a joint move freely.
bool InChain(const wem::NodeTree& tree, u32 node);

struct ReposeDrag {
    /// Auto IK's plan, when a role solves the press; `Fk` otherwise.
    AutoIkDrag plan;
    /// Move with nothing to solve: each topmost selected node steps itself.
    bool free = false;
    /// Rotate with nothing to solve: each turns about its own pivot.
    bool turn = false;
    /// Free and turn: the topmost selected nodes, and per one the mirror
    /// partner that takes its step or its turn reflected — `kInvalidNode` for
    /// none, and for one the drag already moves or that carries a mover.
    std::vector<u32> movers;
    std::vector<u32> partners;
    /// The normal of the plane a free move or turn is reflected across (§0 row 11).
    Vector3f across{0, 1, 0};
    /// The pose the press stood in: every frame replays from it.
    NodePose press;
    /// Every node the drag writes, with its delta and source at the press.
    std::vector<u32> nodes;
    std::vector<wem::PoseDelta> deltas;
    std::vector<wem::TPoseSource> sources;

    ReposeAction action() const;
    bool active() const { return free || turn || plan.action != AutoIkAction::Fk; }
};

/**
 * @brief What a press on @p nodes (the selection, @p primary its primary)
 *        does to @p model's pending repose under @p tool. Never refuses.
 *
 * With @p autoIk off, Move is free and Rotate turns, for every topmost selected
 * node. With it on and every one of them in a chain (`InChain`), Animations'
 * plan answers (`PlanAutoIk`) — the Body's move included, and every End or
 * Body picked under them held — and an FK answer, or a chain with nothing
 * above it to turn, is free as well.
 * @p mirrored takes a reaching or swivelling limb's partner along, and a free
 * mover's or turner's; a chain and the Body have none. @p atPress takes the
 * pose, the plants, the riders a moved host carries and the press's deltas;
 * without it the plan is cheap enough to ask every frame, for the plate.
 */
ReposeDrag PlanReposeIk(const wem::Document& document, u32 model, std::span<const u32> nodes, u32 primary,
                        TransformTool tool, u32 chainLength, bool autoIk, bool mirrored, bool atPress);

/// One frame of @p drag from its press: @p delta is the drag's total world
/// delta in document space, as `ApplyAutoIk` takes it. False, with the press
/// restored, when the drag's own solve refuses.
bool ApplyReposeIk(wem::Document& document, u32 model, const ReposeDrag& drag, const Matrix44f& delta);

/// A gesture over the pending repose: the plan, and the capture its one entry
/// is made from.
struct ReposeGesture {
    ReposeDrag drag;
    SkinSetupCapture capture;
};

/**
 * @brief The press. With no slot yet the capture takes the pose list and every
 *        node and the slot is made (§0 row 7), so the gesture's entry takes it
 *        away again on undo; otherwise it takes the nodes the drag writes.
 *
 * Inactive, and nothing written, when @p tool is neither Move nor Rotate.
 */
ReposeGesture BeginReposeGesture(wem::Document& document, u32 model, std::span<const u32> nodes, u32 primary,
                                 TransformTool tool, u32 chainLength, bool autoIk, bool mirrored);

/// The release: the one entry. Empty, with the press put back, when every
/// delta the gesture writes is where the press found it.
SkinSetupEdit EndReposeGesture(wem::Document& document, u32 model, ReposeGesture& gesture);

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

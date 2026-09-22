#pragma once

// ============================================================================
// Auto IK (EDIT_MODE_AUTO_IK_DESIGN.md §4, §6, §7; EDIT_MODE_AUTO_IK_PLAN.md
// A3–A5): a switch on Move and Rotate that reads the rig record and turns a
// drag into ordinary keys.
//
// What a press does is decided once, by §4's table over the rig record, and
// every frame replays the drag from the press over a `KeyDrag`'s base, as every
// key drag does — so the journal, the refusals and the export see nothing new.
// The solves are ik_solve's. Rotation keys only, except a Body's move and a
// rider carried with what it rides: only a figure's top translates — a root,
// or a child of the stage root HD rigs hang their figures from.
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
#include "edit/ik_solve.h"

#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

/// A limb as the record names it (§3.3): Upper, Lower, the Hocks of a
/// three-joint leg, and the End, with the Twist bones between them riding.
struct Limb {
    u32 upper = wem::kInvalidNode;
    u32 lower = wem::kInvalidNode;
    /// The Hock nearest the Lower; every joint from it to the End rides it.
    u32 hock = wem::kInvalidNode;
    u32 end = wem::kInvalidNode;
    /// What lies between and rides: the Twist bones, and any Hock after the
    /// first. Never keyed.
    std::vector<u32> riders;
};

/// @p node's limb when it is one of a limb's joints (Upper, Lower, Hock or
/// End) and the record names the whole of it, the Twist bones skipped.
std::optional<Limb> LimbOf(const wem::NodeTree& tree, u32 node);

/// The joints a chain of @p length above @p tip turns, top first: bones and
/// helpers, Twist bones skipped, and never a Body or a root — those move the
/// figure, they do not reach.
std::vector<u32> ChainAbove(const wem::NodeTree& tree, u32 tip, u32 length);

/// The plan's P7: the Body roots that move with @p body — every Body root
/// riding what it rides. The rider's pelvis and turret are one figure, the
/// mount's two another.
std::vector<u32> FigureOf(const wem::NodeTree& tree, u32 body);

/// §4's table, for one node.
enum class AutoIkAction : u8 { Reach, Swivel, Body, ChainReach, Fk };
AutoIkAction ActionOf(const wem::NodeTree& tree, u32 node, TransformTool tool);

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
    /// The key time: the playhead, or a trail dot's own time.
    PoseTime when;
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
                 const Matrix44f& delta, u32 blendMs = 0);

// ---- The keying the solves write through -------------------------------------------

/// @p q about @p origin, as the gizmo hands a delta over: world space, rows.
Matrix44f TurnAboutPoint(const Quaternion& q, const Vector3f& origin);

/// @p node's rotation keyed at @p when to where @p delta turns it, measured
/// from @p pose; "before" is what it showed there.
void KeyTurn(wem::Document& document, u32 model, u32 clip, u32 node, const PoseTime& when,
             const NodePose& pose, const Matrix44f& delta);

/// @p node's translation keyed at @p when so its origin steps by @p step
/// (document space).
void KeyStep(wem::Document& document, u32 model, u32 clip, u32 node, const PoseTime& when,
             const NodePose& pose, const Vector3f& step);

} // namespace whiteout::flakes::edit

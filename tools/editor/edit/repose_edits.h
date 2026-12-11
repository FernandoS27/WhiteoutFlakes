#pragma once

// ============================================================================
// The pending repose (EDIT_MODE_REPOSING_DESIGN.md §3, §5): the pose the mode
// wears, written node by node in both halves, read back as the rest `Rebind`
// takes, and made the rest in one entry.
//
// Storage is a test pose, as the T-pose's always was: `Model::tPose` names the
// slot, or one is adopted by its name (`ReposeSlotOf`), and each node holds one
// `PoseDelta` and one `TPoseSource` there. The T-pose solver is one author of it
// (`tpose_edits.h`), a gesture another, a clip frame a third; each writes
// through `WriteReposeDelta`, and the press empties it (`MakeRestPose`).
// ============================================================================

#include "edit/anim_sample.h"
#include "edit/extent_edits.h"
#include "edit/skin_setup_edit.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/rigging/rebind.h>
#include <whiteout/models/wem/rigging/tpose.h>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

/// The name a new slot is saved under. One per model.
inline constexpr const char* kReposeName = "Repose";

/// Where the pending repose is kept, or `kInvalidIndex`: the model's own answer
/// when it has one, otherwise a pose already named "Repose" — or "T-Pose", as a
/// file saved before the rename calls it — so it is adopted, not doubled.
u32 ReposeSlotOf(const wem::Model& model);

/// The slot, made if there is none: a pose on the rest (a repose is what the
/// rig SHOULD rest in, so a clip frame under it would be a pose of a pose),
/// every node's lists sized for it at the identity and `None`. The caller
/// captures the pose list and every node first.
u32 AddReposeSlot(wem::Model& model);

/// Whether the pose holds a delta for @p node. Not a pivot rig's camera: it
/// stands outside the hierarchy and skins nothing, and a re-bind would drag its
/// look-at point along.
bool ReposeHolds(const wem::Model& model, u32 node);

/// @p node's delta at the slot, both halves, under @p source. No capture and
/// no entry: what a drag writes every frame, since the entry spans the gesture.
/// False when there is no slot, or the pose does not hold the node and the
/// delta is not the identity: one it does not hold can still be cleared.
bool WriteReposeDelta(wem::Model& model, u32 node, const wem::PoseDelta& delta,
                      wem::TPoseSource source = wem::TPoseSource::You);

/// The delta and the source @p node holds at the slot: the identity and `None`
/// where it holds none.
wem::PoseDelta ReposeDeltaOf(const wem::Model& model, u32 node);
wem::TPoseSource ReposeSourceOf(const wem::Model& model, u32 node);

/// Every node's delta at the slot, the identity where it holds none: what
/// *take the change* carries into the clips (`RebindOptions::carry`).
std::vector<wem::PoseDelta> ReposeDeltas(const wem::Model& model);

/// The pending repose as the preview draws it: the slot's deltas over the
/// rest, constraints on and no global loop playing.
NodePose PoseRepose(const wem::Document& document, u32 model);

/**
 * @brief @p node turned by @p turn — a world turn about where @p posed stands
 *        it — written into the slot as yours.
 *
 * The rotation half only: the delta lives in the parent's space, so the
 * parent's posed frame carries the world turn into it, everything below
 * follows rigidly, and the translation the node already holds stands. False
 * when there is no slot.
 */
bool TurnReposeJoint(wem::Model& model, u32 node, const NodePose& posed, const Quaternion& turn);

/**
 * @brief @p node moved by the world @p step, from @p base — its delta at the
 *        press — written into the slot as yours.
 *
 * The free move (§4): the step comes into the parent's posed frame through the
 * node's own translate basis in @p press, so it and every vertex it holds
 * follow the gizmo exactly. Replayed from the press every frame, as a key drag
 * is. False when there is no slot.
 */
bool StepReposeJoint(wem::Model& model, u32 node, const NodePose& press, const wem::PoseDelta& base,
                     const Vector3f& step);

/// One node's delta back to the identity, and its source with it: the solve's
/// and yours alike. Empty when there was nothing to reset.
SkinSetupEdit ResetReposeJoint(wem::Model& model, u32 node);
/// One node's delta kept as it stands and marked yours, so a re-solve leaves
/// it. Empty when it already was.
SkinSetupEdit LockReposeJoint(wem::Model& model, u32 node);
/// Every one of @p nodes back to the identity, in one entry (Zero; over every
/// node, Discard the pose).
SkinSetupEdit ZeroReposeJoints(wem::Model& model, std::span<const u32> nodes);

/**
 * @brief The rest the pending repose makes: per node, where the preview's frame
 *        stands (the new pivot) and how it is turned.
 *
 * One reading (§5.2): the frames `PoseRepose` draws, constraints included. At
 * the new rest a constraint that runs again reads its sources there and stands
 * the node where it already is; read before it, the rest would lose what it did
 * (measured 6.3e-02 of the model, `[repose][reading]`). Empty when the model is
 * not there.
 */
std::vector<wem::Transform> RestOfPose(const wem::Document& document, u32 model);

/// The normal of the plane the figure mirrors across, unit length: the posed
/// Body's hip axis, as `SquareFigure` squares it, else its shoulders', else
/// the model's Y. On a DE rig bound yawed the model's own plane is 26-60° off
/// (EDIT_MODE_TPOSE_REDESIGN_PLAN.md §13, R3).
Vector3f MirrorNormalOf(const wem::Document& document, u32 model);

/// What taking a clip frame did: the entry, and the nodes whose scale it left.
struct ClipFrameTaken {
    SkinSetupEdit edit;
    /// Scaled beyond 1e-4 at that frame: a re-bind never stretches, so their
    /// scale is not taken, and the panel names them.
    std::vector<u32> scaled;
};

/**
 * @brief From a clip (§6.2): @p clip's frame at @p ms as the whole pending
 *        repose, source `Clips`, in one entry.
 *
 * In a pivot rig a rest local is the identity, so a frame's keyed locals ARE
 * the pose: each node's delta is its sampled rotation and translation — the
 * keys, not what the constraint stages make of them, since the preview runs
 * those again over the deltas. An explicit-bind rig keys whole locals, so its
 * delta is what takes the rest local to the frame's, as `PoseNodes` lays one
 * on. The entry takes the pose list and every node, and makes the slot when
 * there is none.
 */
ClipFrameTaken TakeClipFrame(wem::Document& document, u32 model, u32 clip, u32 ms);

// ---- Make this the rest pose (§5) ------------------------------------------------

/**
 * @brief The whole re-bind as one journal entry.
 *
 * Before and after IMAGES, not an inverse: a re-bind rewrites vertices,
 * normals, pivots, keys, bind frames and collision shapes at once, and running
 * it backwards would not come back byte-identical in float32 — which is what
 * the gate asks for. It is the shape `MeshMergeEdit` already uses, for the same
 * reason.
 *
 * The images are the model and its own clips, because that is exactly what
 * `Rebind` touches: a narrower diff would be a second enumeration of "what a
 * re-bind reaches", kept in step with the first by hand. The pose the press
 * empties is on the model's nodes, so the images hold it too.
 */
struct RebindEdit {
    wem::Model before;
    wem::Model after;
    /// The model's clips, by index. Parallel.
    std::vector<std::pair<u32, wem::Clip>> clipsBefore;
    std::vector<std::pair<u32, wem::Clip>> clipsAfter;
    /// Recomputed in the same entry: the extents are a union over the clips,
    /// and a re-bind moves every one of them.
    ExtentEdit extents;

    bool empty() const {
        return before.nodes.empty() && clipsBefore.empty();
    }
};

void Undo(wem::Document& document, const RebindEdit& edit, u32 model);
void Redo(wem::Document& document, const RebindEdit& edit, u32 model);

/// What "Make this the rest pose" did: the entry, and the report.
struct RebindOutcome {
    RebindEdit edit;
    wem::RebindResult result;
};

/**
 * @brief Moves @p model's rest to @p rest, empties the pose at @p slot, and
 *        recomputes the extents, as one entry.
 *
 * @p rest is `RestOfPose`'s, with the grid lift on top when asked for. The
 * slot is emptied after the re-bind and before the after-image — every delta
 * the identity, every source `None` — so undo brings back the old rest and the
 * pose together (§5.4); `kInvalidIndex` empties nothing. A refused re-bind
 * leaves the document alone and the entry empty, with the reason in
 * `result.diagnostics`.
 */
RebindOutcome MakeRestPose(wem::Document& document, u32 model, std::span<const wem::Transform> rest,
                           const wem::RebindOptions& options = {}, u32 slot = wem::kInvalidIndex);

/// Everything `Rebind` reads, and nothing else: @p model and its own clips,
/// renumbered to model 0. What a dry run re-binds, taken on the thread that
/// owns the document so the re-bind itself can run off it.
wem::Document ReposeScratch(const wem::Document& document, u32 model);

/**
 * @brief What `MakeRestPose` would report, without touching @p document.
 *
 * The report comes first (§5.5): `Rebind` on `ReposeScratch`, whole, on the
 * caller's thread. `EditService::RefreshReposeReport` runs the same two halves
 * apart — the copy where the document is owned, the re-bind on the task runner.
 */
wem::RebindResult DryRunRebind(const wem::Document& document, u32 model,
                               std::span<const wem::Transform> rest, const wem::RebindOptions& options = {});

} // namespace whiteout::flakes::edit

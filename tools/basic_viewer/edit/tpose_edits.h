#pragma once

// ============================================================================
// Storing a recovered T-pose (EDIT_MODE_TPOSE_DESIGN.md §7; EDIT_MODE_TPOSE_PLAN.md
// T3): the solve's turns as a saved pose, and a correction made by hand.
//
// It is a `SkinSetupEdit` and not an edit of its own: a T-pose IS one of
// `Model::testPoses` with a delta on every node, which is the shape that edit
// already restores — the pose list, every node's `skin`, and now `Model::tPose`
// with it. The one thing this adds is the source beside each delta, so a
// re-solve can leave alone what a person moved (§3.1).
// ============================================================================

#include "edit/anim_sample.h"
#include "edit/extent_edits.h"
#include "edit/skin_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/rigging/rebind.h>
#include <whiteout/models/wem/rigging/tpose.h>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

/// The name a recovered pose is saved under. One per model: re-solving
/// replaces it rather than growing the list.
inline constexpr const char* kTPoseName = "T-Pose";

/// @p result stored on @p model as the T-pose, replacing the one it has.
/// Every node gets a delta and a source, the identity and `None` where the
/// solve did not reach it. Empty when the result is.
SkinSetupEdit StoreTPose(wem::Model& model, const wem::TPoseResult& result);

/// One node's turn set by hand while the section is open (§6, the plan's P4):
/// the delta goes in the stored pose with source `You`, which a re-solve then
/// leaves alone. @p turn is the node's `PoseDelta`: about its pivot, in its
/// parent's space. Empty when there is no stored pose.
SkinSetupEdit CorrectTPose(wem::Model& model, u32 node, const Quaternion& turn);

/// The same write with no capture and no entry, under @p source: what a drag
/// calls every frame, because the entry spans the gesture rather than the
/// frame. False when the model has no stored pose to correct.
bool WriteTPoseCorrection(wem::Model& model, u32 node, const Quaternion& turn,
                          wem::TPoseSource source = wem::TPoseSource::You);

/// The delta @p node holds in the stored T-pose, the identity where it holds
/// none.
Quaternion TPoseTurnOf(const wem::Model& model, u32 node);

/// The stored T-pose as the preview draws it: the test pose, over the rest.
NodePose PoseTPose(const wem::Document& document, u32 model);

/**
 * @brief @p node turned by @p turn — a world turn about where @p posed stands
 *        it — written into the stored pose as yours.
 *
 * What every drag writes through, as `KeyTurn` is for keys: the delta lives in
 * the parent's space, so the parent's posed frame carries the world turn into
 * it, and everything below follows rigidly. False when there is no stored pose.
 */
bool TurnTPoseJoint(wem::Model& model, u32 node, const NodePose& posed, const Quaternion& turn);

/// One node's turn back to nothing, and its source with it: the solve's and
/// yours alike (R§4.2's [reset]). Empty when there was nothing to reset.
SkinSetupEdit ResetTPoseJoint(wem::Model& model, u32 node);
/// One node's turn kept as it stands and marked yours, so a re-solve leaves
/// it (R§4.2's [lock]). Empty when it already was.
SkinSetupEdit LockTPoseJoint(wem::Model& model, u32 node);

// ---- The wheel's T-Pose ▸ (R§4.4) ------------------------------------------------
// Each is one entry over the selection, marked yours, so a click and a drag
// are the same write.

/// Every selected node's turn back to nothing (Zero).
SkinSetupEdit ZeroTPoseJoints(wem::Model& model, std::span<const u32> nodes);
/// Every limb a selected node belongs to takes its mirror partner's turns,
/// reflected across the figure's plane (Mirror from the other side).
SkinSetupEdit MirrorTPoseLimbs(wem::Model& model, std::span<const u32> nodes);
/// Every limb a selected node belongs to straightened along the line it
/// stands on now, its End sent to the limb's full reach; a foot keeps the
/// rotation it stood in (Straighten).
SkinSetupEdit StraightenTPoseLimbs(wem::Document& document, u32 model, std::span<const u32> nodes);
/// The Upper, Lower and End of every limb a selected node belongs to, so a
/// verb acts on the limb whichever of its joints was picked.
std::vector<u32> TPoseLimbJoints(const wem::Model& model, std::span<const u32> nodes);

/// @p model's stored T-pose read back as the solve would hand it over, so the
/// preview and the re-bind take one shape whether the pose was just solved or
/// opened with the file. Empty when the model has none.
wem::TPoseResult StoredTPose(const wem::Model& model);

// ---- Make this the rest pose (§5; the plan's T6) ---------------------------------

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
 * re-bind reaches", kept in step with the first by hand.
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

/// What "Make this the rest pose" did: the entry, and the report the panel
/// showed before it ran.
struct RebindOutcome {
    RebindEdit edit;
    wem::RebindResult result;
};

/**
 * @brief Moves @p model's rest to @p rest and recomputes its extents, as one
 *        entry.
 *
 * @p rest is `TPoseRest`'s, or a sampled clip frame for "bake this pose". A
 * refused re-bind leaves the document alone and the entry empty, with the
 * reason in `result.diagnostics`.
 */
RebindOutcome MakeRestPose(wem::Document& document, u32 model,
                           std::span<const wem::Transform> rest,
                           const wem::RebindOptions& options = {});

} // namespace whiteout::flakes::edit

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

#include "edit/extent_edits.h"
#include "edit/skin_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/rigging/ik.h>
#include <whiteout/models/wem/rigging/limbs.h>
#include <whiteout/models/wem/rigging/rebind.h>
#include <whiteout/models/wem/rigging/tpose.h>
#include <array>
#include <optional>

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
/// leaves alone. @p turn is a rotation about the node's rest point, the same
/// shape an Auto IK drag hands back. Empty when there is no stored pose.
SkinSetupEdit CorrectTPose(wem::Model& model, u32 node, const Quaternion& turn);

/// The same write with no capture and no entry: what a correction DRAG calls
/// every frame, because the entry spans the gesture rather than the frame.
/// False when the model has no stored pose to correct.
bool WriteTPoseCorrection(wem::Model& model, u32 node, const Quaternion& turn);

/// The turn @p node holds in the stored T-pose, the identity where it holds
/// none — what a correction drag composes its own delta onto.
Quaternion TPoseTurnOf(const wem::Model& model, u32 node);

/// One node's turn back to nothing, and its source with it: the solve's and
/// yours alike (R§4.2's [reset]). Empty when there was nothing to reset.
SkinSetupEdit ResetTPoseJoint(wem::Model& model, u32 node);
/// One node's turn kept as it stands and marked yours, so a re-solve leaves
/// it (R§4.2's [lock]). Empty when it already was.
SkinSetupEdit LockTPoseJoint(wem::Model& model, u32 node);

// ---- Drag an End (R§4.3; the redesign plan's R7) -----------------------------------

/// A hand or a foot dragged by hand, its limb following: the press taken once,
/// `SolveLimb` run from it every frame, three turns written. The mirror
/// partner, when asked for, is its own limb solved toward the mirrored goal,
/// so an asymmetric rig still lands both hands where they are dragged.
struct TPoseLimbDrag {
    struct Side {
        wem::Limb limb;
        wem::LimbPress press;
        wem::LimbSetup setup;
        /// The stored turns of the Upper, the Lower and the End at the press.
        std::array<Quaternion, 3> rows{};
        /// A foot keeps the rotation it stands in; a hand rides the arm.
        bool foot = false;
    };
    std::optional<Side> own;
    std::optional<Side> mirror;

    bool active() const { return own.has_value(); }
    /// Every node the drag can write, for the one entry the gesture makes.
    std::vector<u32> Nodes() const;
};

// ---- The wheel's T-Pose ▸ (R§4.4) ------------------------------------------------
// Each is one entry over the selection, marked yours, so a click and a drag
// are the same write.

/// Every selected node's turn back to nothing (Zero).
SkinSetupEdit ZeroTPoseJoints(wem::Model& model, std::span<const u32> nodes);
/// Every limb a selected node belongs to takes its mirror partner's turns,
/// reflected across the figure's plane (Mirror from the other side).
SkinSetupEdit MirrorTPoseLimbs(wem::Model& model, std::span<const u32> nodes);
/// Every limb a selected node belongs to straightened along the line it
/// stands on now, its End sent to the limb's full reach (Straighten).
SkinSetupEdit StraightenTPoseLimbs(wem::Model& model, std::span<const u32> nodes);
/// The Upper, Lower and End of every limb a selected node belongs to, so a
/// verb acts on the limb whichever of its joints was picked.
std::vector<u32> TPoseLimbJoints(const wem::Model& model, std::span<const u32> nodes);

/// Whether @p node is an End a drag can take: the record names its whole limb
/// and there is a stored pose to correct. Cheap enough to ask every frame.
bool CanDragTPoseEnd(const wem::Model& model, u32 node);
/// @p end's limb, pressed where the stored pose stands it; inactive when @p end
/// is not an End whose whole limb the record names, or there is no stored
/// pose. @p mirrored takes the partner along.
TPoseLimbDrag BeginTPoseLimbDrag(const wem::Model& model, u32 end, bool mirrored);
/// The End sent to @p goal, in the model's space, and the partner to the
/// mirrored goal; the turns written as corrections, marked yours. False when
/// the limb could not be solved.
bool ApplyTPoseLimbDrag(wem::Model& model, const TPoseLimbDrag& drag, const Vector3f& goal);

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

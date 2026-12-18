#pragma once

// ============================================================================
// The model side of the FaceFX actor a model names, as it is edited
// (FACEFX_WRITER_DESIGN.md §5, §8): the model as the game binds the actor's
// bones to it, and the model the actor was last fitted to. Reading the actor,
// planning the fit and writing it back go through FrostFace
// (`face/face_fit.h`), which the host links.
//
// A re-parented node, or a bind that moved, can only be carried with the rig
// the actor was fitted to, so that rig is remembered here by the actor's path:
// the model's own actor against the model as Edit Mode opened it, and each
// regenerated actor against the model it was made from. Undo pointing the node
// back at the old actor finds the old rig again. An actor picked from
// elsewhere has none, and is checked by name alone.
//
// A bone re-oriented or moved in Nodes is carried for an actor this model's
// Regenerate wrote, from the frames it was fitted at, which the tree keeps
// (`kFaceFxFitRow`); a shipped actor is left alone, and its face turns with
// the bone (the user's Q3, EDIT_MODE_BIND_ORIENTATION_PLAN.md BO7).
//
// Device-free: the host reads the actor, writes the file and commits the path.
// ============================================================================

#include "edit/node_edits.h"
#include "face/bind_model.h"

#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace whiteout::flakes::edit {

class EditSession;

/// The edited model as the game binds an actor by it: every node its file
/// writes but cameras and the FaceFX entries, each under the nearest such node
/// above it, at the bind frame `BPOS` will hold (the identity at its pivot
/// without one), and at the frame its own actor was fitted at where the tree
/// remembers one.
face::BindModel FaceFxRigOf(const EditSession& session);
/// The same for a document's @p tree outside Edit Mode: every node not removed.
face::BindModel FaceFxRigOf(const wem::NodeTree& tree);

/// Gives @p tree the FaceFX fit row, every node's value its bind frame: what
/// entering Edit Mode says of the actor the model has.
void SeedFaceFxFit(wem::NodeTree& tree);

/// The fit row set to the bind frames again, for the actor Regenerate just
/// fitted: one rest edit, committed in the step that repoints the actor.
NodeRestEdit ResetFaceFxFit(wem::NodeTree& tree);

/// Whether the actor at @p actorPath is the model's own (P7): the file a
/// Regenerate of the model named @p modelStem writes and writes over, a bare
/// `<stem>.facefx` or `<stem>_<n>.facefx` beside it, or such a `.wfd`. Never
/// a game path.
bool IsOwnFaceFxActor(std::string_view modelStem, std::string_view actorPath);

/// The model's actor fits the model as it stands: what entering Edit Mode
/// says of the actor the model names.
void NoteFaceFxRig(EditSession& session);
/// The actor at @p path was just fitted to the model as it stands.
void NoteFaceFxRig(EditSession& session, std::string_view path);
/// The rig the actor at @p path was last fitted to here; null when none is
/// known.
const face::BindModel* FittedFaceFxRig(EditSession& session, std::string_view path);

/// What a fit of the actor at @p path plans from: the model it was last
/// fitted to here, and the model as it stands. An actor nothing was fitted to
/// here has the model as it stands for both, and is checked by name alone.
struct FaceFxFitModels {
    face::BindModel before;
    face::BindModel after;
};
FaceFxFitModels FaceFxFitModelsOf(EditSession& session, std::string_view path);

/// What Align to Actor did, or why it would not.
struct FaceFxAlignment {
    u32 oriented = 0; ///< Bones whose frame turned.
    u32 skipped = 0;  ///< Bound bones the game aims, left as they are.
    /// The first refusal (`OrientRefusal`), a catalog key; null when none.
    const char* refused = nullptr;
};

/// Each model bone an actor binds oriented as the actor rests on it (P11,
/// EDIT_MODE_BIND_ORIENTATION_DESIGN.md §5), @p rests being the actor's bones
/// at rest (`face::RestsOf`): its bind turn the rest's turn composed with its
/// parent's, parents first, the turn alone. A bone the game aims keeps its
/// frame (`wem::IsWarcraftLookAtBoneName`), and a turn the profile refuses
/// (the user's Q4) refuses the whole. One rest edit, applied; without
/// @p apply, nothing is written and @p report says what would be.
NodeRestEdit AlignToFaceFxActor(EditSession& session, std::span<const face::BoneRest> rests,
                                FaceFxAlignment* report, bool apply = true);

/// Where a regenerated actor for the model named @p modelStem goes, as the
/// model stores it: `<stem>.facefx` beside the model, the file @p current
/// names when that is it, else the first `<stem>_<n>.facefx` that @p taken
/// says no file holds. Never a game path, so no other model's actor changes.
/// @p extension `.wfd` names the face's document instead.
std::string RegeneratedActorPath(std::string_view modelStem, std::string_view current,
                                 const std::function<bool(const std::string&)>& taken,
                                 std::string_view extension = ".facefx");

/// The model's first FaceFX node named @p path, a face just fitted to the
/// model as it stands and saved there: the name and the fit row reset, one
/// undo step labelled @p label. False when the model has no such node.
bool PointFaceFxAt(EditSession& session, std::string_view path, std::string label);

/// What a model stores for the actor file picked at @p picked: its `.facefx`
/// name, as shipped models do, which the game also opens as `.facefx_ingame`.
std::string StoredFaceFxPath(std::string_view picked);

} // namespace whiteout::flakes::edit

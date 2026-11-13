#pragma once

// ============================================================================
// The FaceFX actor a model names, against the model as it is edited
// (FACEFX_WRITER_DESIGN.md §5): whether the actor still fits, and the actor
// regenerated to fit.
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
#include "io/facefx_archive.h"
#include "io/facefx_fit.h"

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {

class EditSession;

/// The edited model as the game binds an actor by it: every node its file
/// writes but cameras and the FaceFX entries, each under the nearest such node
/// above it, at the bind frame `BPOS` will hold (the identity at its pivot
/// without one), and at the frame its own actor was fitted at where the tree
/// remembers one.
io::FaceFxRig FaceFxRigOf(const EditSession& session);

/// Gives @p tree the FaceFX fit row, every node's value its bind frame: what
/// entering Edit Mode says of the actor the model has.
void SeedFaceFxFit(wem::NodeTree& tree);

/// The fit row set to the bind frames again, for the actor Regenerate just
/// fitted: one rest edit, committed in the step that repoints the actor.
NodeRestEdit ResetFaceFxFit(wem::NodeTree& tree);

/// Whether the actor at @p actorPath is the model's own (P7): the file a
/// Regenerate of the model named @p modelStem writes and writes over, a bare
/// `<stem>.facefx` or `<stem>_<n>.facefx` beside it. Never a game path.
bool IsOwnFaceFxActor(std::string_view modelStem, std::string_view actorPath);

/// The model's actor fits the model as it stands: what entering Edit Mode
/// says of the actor the model names.
void NoteFaceFxRig(EditSession& session);
/// The actor at @p path was just fitted to the model as it stands.
void NoteFaceFxRig(EditSession& session, std::string_view path);
/// The rig the actor at @p path was last fitted to here; null when none is
/// known.
const io::FaceFxRig* FittedFaceFxRig(EditSession& session, std::string_view path);

/// What fitting the actor at @p path, whose bones are @p bones, to the model
/// takes. Bones re-bound in Nodes are carried for the model's @p own actor
/// only; for any other they are counted (`FaceFxBoneFit::turnsWithBone`).
io::FaceFxFit CheckFaceFxActor(EditSession& session, std::string_view path, std::span<const std::string> bones,
                               bool own = false);

/// The actor at @p path fitted to the model, as a file, and what the fit did.
struct FaceFxRegenerated {
    std::vector<u8> bytes;
    io::FaceFxFit fit;
};
/// Nothing when @p archive's bones are not those the fit was planned for.
std::optional<FaceFxRegenerated> RegenerateFaceFxActor(EditSession& session, std::string_view path,
                                                       io::FaceFxArchive archive, bool own = false);

/// What Align to Actor did, or why it would not.
struct FaceFxAlignment {
    u32 oriented = 0; ///< Bones whose frame turned.
    u32 skipped = 0;  ///< Bound bones the game aims, left as they are.
    /// The first refusal (`OrientRefusal`), a catalog key; null when none.
    const char* refused = nullptr;
};

/// Each model bone @p archive binds oriented as the actor rests on it (P11,
/// EDIT_MODE_BIND_ORIENTATION_DESIGN.md §5): its bind turn the actor's rest
/// turn composed with its parent's, parents first, the turn alone. A bone the
/// game aims keeps its frame (`wem::IsWarcraftLookAtBoneName`), and a turn the
/// profile refuses (the user's Q4) refuses the whole. One rest edit, applied;
/// without @p apply, nothing is written and @p report says what would be.
NodeRestEdit AlignToFaceFxActor(EditSession& session, const io::FaceFxArchive& archive, FaceFxAlignment* report,
                                bool apply = true);

/// Where a regenerated actor for the model named @p modelStem goes, as the
/// model stores it: `<stem>.facefx` beside the model, the file @p current
/// names when that is it, else the first `<stem>_<n>.facefx` that @p taken
/// says no file holds. Never a game path, so no other model's actor changes.
std::string RegeneratedActorPath(std::string_view modelStem, std::string_view current,
                                 const std::function<bool(const std::string&)>& taken);

} // namespace whiteout::flakes::edit

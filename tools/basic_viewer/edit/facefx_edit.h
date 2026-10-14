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
// Device-free: the host reads the actor, writes the file and commits the path.
// ============================================================================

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
/// above it, at the bind frame `BPOS` will hold (identity without one).
io::FaceFxRig FaceFxRigOf(const EditSession& session);

/// The model's actor fits the model as it stands: what entering Edit Mode
/// says of the actor the model names.
void NoteFaceFxRig(EditSession& session);
/// The actor at @p path was just fitted to the model as it stands.
void NoteFaceFxRig(EditSession& session, std::string_view path);
/// The rig the actor at @p path was last fitted to here; null when none is
/// known.
const io::FaceFxRig* FittedFaceFxRig(EditSession& session, std::string_view path);

/// What fitting the actor at @p path, whose bones are @p bones, to the model
/// takes.
io::FaceFxFit CheckFaceFxActor(EditSession& session, std::string_view path, std::span<const std::string> bones);

/// The actor at @p path fitted to the model, as a file, and what the fit did.
struct FaceFxRegenerated {
    std::vector<u8> bytes;
    io::FaceFxFit fit;
};
/// Nothing when @p archive's bones are not those the fit was planned for.
std::optional<FaceFxRegenerated> RegenerateFaceFxActor(EditSession& session, std::string_view path,
                                                       io::FaceFxArchive archive);

/// Where a regenerated actor for the model named @p modelStem goes, as the
/// model stores it: `<stem>.facefx` beside the model, the file @p current
/// names when that is it, else the first `<stem>_<n>.facefx` that @p taken
/// says no file holds. Never a game path, so no other model's actor changes.
std::string RegeneratedActorPath(std::string_view modelStem, std::string_view current,
                                 const std::function<bool(const std::string&)>& taken);

} // namespace whiteout::flakes::edit

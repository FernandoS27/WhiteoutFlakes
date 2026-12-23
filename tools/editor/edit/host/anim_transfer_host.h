#pragma once

// Anim Transfer's side of the Workshop (anim_transfer_host.cpp), as the other
// Workshop tools and the preview's switch call it.

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <string>

namespace whiteout::models::wem {
struct Document;
}

namespace whiteout::flakes {

struct DocumentState;
struct WorkshopState;

namespace edit {
class EditSession;
struct DonorModel;
struct NodeEquivalence;
} // namespace edit

/// The rig a donor is restated as: the edited model's (S3.3).
::whiteout::models::wem::RigConvention DonorRig(const edit::EditSession* session);

/// @p ws's equivalence for @p session as it stands: remade, with the hand's
/// changes laid over it by name, whenever the session or its numbering moved.
const edit::NodeEquivalence& EquivalenceNow(WorkshopState& ws, const edit::EditSession& session);

/// Why @p donor could not be read, with what its reader said.
std::string DonorRefused(const edit::DonorModel& donor);

/// The previewed donor animation brought into @p staged, a copy of the model.
void StageAnimTransferPreview(DocumentState& state, ::whiteout::models::wem::Document& staged);

} // namespace whiteout::flakes

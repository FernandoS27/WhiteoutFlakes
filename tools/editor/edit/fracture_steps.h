#pragma once

// ============================================================================
// The Fracture tool's settings as its undo steps them
// (EDIT_MODE_REFINEMENT_PLAN.md §4.2, §4.3): with the fracture they were
// opened from, and what finds their meshes, clip, filling and texture again
// after the model is renumbered.
// ============================================================================

#include "edit/fracture_settings.h"
#include "edit/index_follower.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes::edit {

struct FractureStep {
    FractureSettings settings;
    /// The rig of the fracture they were opened from, by its id, or `~0u`.
    u32 madeRig = ~0u;
    IndexFollower follow;
};

/// @p step's numbers brought to @p session's model as it stands. What is gone
/// is let go -- a mesh leaves the list, a clip, a filling or a texture goes
/// back to its default -- and named in the answer.
std::vector<std::string> FollowFracture(const EditSession& session, FractureStep& step);

/// @p step's numbers are of the model as it stands: after an edit of the
/// tool's own, which knows where it put its meshes.
void AnchorFracture(const EditSession& session, FractureStep& step);

} // namespace whiteout::flakes::edit

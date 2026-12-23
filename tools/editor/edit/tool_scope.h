#pragma once

// ============================================================================
// What a Workshop tool works over: every animation or the ticked ones, every
// node or the ones taken from the selection. Reduce Keys and Fit Curves each
// keep one (EDIT_MODE_REFINEMENT_PLAN.md §5.2 and §7.3).
// ============================================================================

#include "edit/index_follower.h"
#include "edit/run_key.h"
#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::edit {

struct ToolScope {
    bool allClips = true;
    std::vector<u32> picked; ///< Document clip indices, when not all.
    /// Only `nodes`' channels; the rest stay as they are.
    bool selectedNodes = false;
    /// Taken from the selection when the row was ticked, or by its button:
    /// selecting another node to look at it does not move the scope.
    std::vector<u32> nodes;
    /// Moves with every option and scope change; a run is for one.
    u32 serial = 1;
    /// Where no run starts by itself: what an Apply or a Cancel left.
    RunKey rest;

    IndexFollower followClips;
    IndexFollower followNodes;
};

/// Keeps @p scope on its animations and nodes; those deleted leave it.
void FollowScope(ToolScope& scope, const EditSession& session);

} // namespace whiteout::flakes::edit

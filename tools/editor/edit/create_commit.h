#pragma once

// ============================================================================
// A node Create made, committed with what it needs beside it as one step
// (EDIT_MODE_SC2_PROFILE_PLAN.md S5.6): a StarCraft II emitter's particle
// material, and a spline ribbon's end point. The Create tab, Effects' New and
// `node_add` commit through here.
// ============================================================================

#include "edit/node_create.h"
#include "whiteout/flakes/types.h"

#include <string>

namespace whiteout::flakes::edit {

class EditSession;

/// Whether @p tool's node is made with others beside it.
bool CreatesCompanions(CreateTool tool);

/// Commit @p draft's node, labelled @p label. A `PAR_`, `RIB_` or `PROJ` draws
/// with a new particle material made first; a spline ribbon's `SRIB` rides a helper
/// made at `draft.end`, under the ribbon's parent. One undo step. The node
/// made, or invalid when the tree refused it.
u32 CommitCreated(EditSession& session, NodeDraft draft, std::string label);

} // namespace whiteout::flakes::edit

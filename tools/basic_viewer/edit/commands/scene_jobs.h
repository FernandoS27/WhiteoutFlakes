#pragma once

// ============================================================================
// scene_edit's two that the MCP tool runs its own way (MCP_NEXT_PLAN.md 5.8):
// a merge, whose donor the tool reads inside the roots and rebases beside the
// edited model, and a retopology, which it solves on a task. The plan and the
// finish are here, so the registry command and the tool run one path.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/retopo_edits.h"
#include "edit/workshop_donor.h"

#include <optional>
#include <string>

namespace whiteout::flakes::edit::commands {

/// `scene_merge` on a donor already read: the plan the intent opens on, the
/// call's choices patched over it, and its review. A dry run answers with the
/// plan and the review and changes nothing; otherwise the merge is one entry.
CommandResult MergeDonor(EditSession& session, const DonorModel& donor, const json::Value& args);

struct RetopoPrepared {
    RetopoJob job;
    /// What the finish checks: the session, and its generation at the prepare.
    u64 serial = 0;
    u32 generation = 0;
};

/// `mesh_retopo`'s prepare: the meshes copied with the call's settings over
/// the tool's. @p solver empty is the library's own quantizer.
std::optional<RetopoPrepared> PrepareRetopoCommand(CommandContext& context, const json::Value& args,
                                                   retopo::QuantizeSolver solver, std::string& error);

/// The finish, on the thread that owns the session: one geometry entry, or a
/// failure when the model moved while it solved or nothing came out.
CommandResult FinishRetopoCommand(EditSession& session, const RetopoPrepared& prepared);

} // namespace whiteout::flakes::edit::commands

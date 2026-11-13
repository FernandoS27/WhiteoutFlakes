#pragma once

// ============================================================================
// `soft_bake` in three steps, as skin_jobs.h has `skin_auto`, so one code path
// serves both callers: the registry command bakes inline, and the MCP job
// adapter watches a `BakeWorker` from a task, then finishes on the main thread.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/physics_simulate.h"

#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes::edit::commands {

struct SoftBakeJob {
    std::vector<u32> clips;
    bool dry = false;
};

/// `soft_bake {clips?, all?, dry_run?}`'s prepare: the clips it bakes. Nothing
/// when @p error says why.
std::optional<SoftBakeJob> PrepareSoftBake(CommandContext& context, const json::Value& args, std::string& error);

/// The finish, on the thread that owns the session: @p worker's bake of
/// @p prepared's clips polled into the document (a dry run's into a copy),
/// committed as one entry and read as the command's answer.
CommandResult FinishSoftBake(EditSession& session, const SoftBakeJob& prepared, BakeWorker& worker);

} // namespace whiteout::flakes::edit::commands

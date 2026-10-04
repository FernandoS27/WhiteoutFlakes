#pragma once

// ============================================================================
// `skin_auto`'s heat and geodesic runs in three steps (MCP_SERVER_PLAN.md
// M3.1), so one code path serves both callers: the registry command solves
// inline, and the MCP job adapter solves on a task, then finishes on the main
// thread only when the document is still the one the job was taken from.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/skin_edits.h"

#include <optional>
#include <string>

namespace whiteout::flakes::edit::commands {

struct SkinAutoJob {
    SkinGenerateJob job;
    /// What the finish checks: the session, and its generation at the prepare
    /// (a commit, an undo or a live write all move it).
    u64 serial = 0;
    u32 generation = 0;
};

/// `skin_auto {mode: heat | geodesic, mesh?, where?}`'s prepare: the scope
/// read, the job taken. Nothing when @p error says why.
std::optional<SkinAutoJob> PrepareSkinAuto(CommandContext& context, const json::Value& args, std::string& error);

/// The finish, on the thread that owns the session: one whole-binding entry,
/// or a failure when the model moved while it solved.
CommandResult FinishSkinAuto(EditSession& session, const SkinAutoJob& prepared);

} // namespace whiteout::flakes::edit::commands

#pragma once

// ============================================================================
// Running registry commands for the MCP layer (MCP_SERVER_PLAN.md M1.2, M1.7):
// one validated call, the tool-and-op that names a command, and edit_batch's
// sequence of them as one journal group. Device-free: it needs a session and
// the registry, not the app, so command_registry_test runs it headless.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "mcp/json_rpc.h"

#include <string>
#include <string_view>

namespace whiteout::flakes::mcp {

namespace commands = ::whiteout::flakes::edit::commands;

/// @p args checked against @p spec's schema, then run, with no group around
/// it: the inside of every call. A job command's long modes are refused unless
/// @p curated: its own curated tool calls, which runs them as a job.
commands::CommandResult Invoke(edit::EditSession& session, const commands::CommandSpec& spec, const json::Value& args,
                               bool curated = false);

/// The command a curated tool names with these arguments: a router's `op`
/// (whose argument is dropped from @p commandArgs, and whose preset is merged
/// under them), or a direct tool. Null, with @p error, for neither. @p label is
/// the journal group's name.
const commands::CommandSpec* CommandOf(std::string_view tool, const json::Value& args, json::Value& commandArgs,
                                       std::string& label, std::string& error);

/// @p args over @p preset: a member the call lacks is taken from the preset,
/// and two objects merge member by member; the call wins everywhere else.
json::Value MergeUnder(const json::Value& preset, const json::Value& args);

/// One call as one journal group named @p label; a failure takes back what it
/// did. @p steps receives how many entries the group kept.
commands::CommandResult RunGrouped(edit::EditSession& session, const commands::CommandSpec& spec,
                                   const json::Value& args, const std::string& label, usize* steps = nullptr,
                                   bool curated = false);

struct BatchOutcome {
    bool applied = false;
    u32 ran = 0;
    u32 failed = 0;
    /// Per op: ok, text or error, result.
    json::Value ops = json::Value::array();
    json::Value before;
    json::Value after;
    /// The failure that stopped an atomic batch.
    std::string error;
};

/// edit_batch: @p ops in one group named @p label. Atomic, the first failure
/// aborts the group; a dry run aborts it at the end. `"$id.path"` strings in
/// an op's arguments take an earlier op's result.
BatchOutcome RunBatch(edit::EditSession& session, const json::Value& ops, bool atomic, bool dryRun,
                      const std::string& label);

/// What the document holds, counted: what a dry run reports moved.
json::Value DocumentCounts(const edit::EditSession& session);

} // namespace whiteout::flakes::mcp

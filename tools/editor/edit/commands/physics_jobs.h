#pragma once

// ============================================================================
// physics_sim test as the MCP tool runs it with `render: true`
// (MCP_NEXT_PLAN.md 9.5): the command's own run, which also keeps the poses
// the tool draws, so the strip shows the run the numbers measured.
// ============================================================================

#include "edit/anim_sample.h"
#include "edit/commands/command_registry.h"

#include <vector>

namespace whiteout::flakes::edit::commands {

/// `physics_sim_test` on @p args. With @p poses, the run's pose at @p frames
/// times evenly over it, the first and the last included, and those times in
/// @p times (ms).
CommandResult RunPhysicsTest(EditSession& session, const json::Value& args, u32 frames = 0,
                             std::vector<NodePose>* poses = nullptr, std::vector<u32>* times = nullptr);

} // namespace whiteout::flakes::edit::commands

#pragma once

// The curated tools that front the command registry (MCP_SERVER_PLAN.md M1.5):
// each takes an `op` and the op's own arguments, and runs one registry
// command. One table, read by the tool definitions (which build each tool's
// schema from its commands') and by the run that routes a call.

#include <span>
#include <string_view>

namespace whiteout::flakes::mcp {

struct RouterOp {
    std::string_view op;
    std::string_view command;
    /// A JSON object merged under the call's arguments (`MergeUnder`): what
    /// makes `physics_body set` a `record_set` of kind physics. Empty: none.
    std::string_view preset = {};
};

struct Router {
    std::string_view tool;
    std::string_view title;
    std::string_view description;
    std::span<const RouterOp> ops;
};

/// The routers (node_edit, material_set, clip_edit, mesh_op, ...), in
/// tools/list order.
std::span<const Router> Routers();
const Router* FindRouter(std::string_view tool);

/// Curated tools that are one registry command each (`select`, `transform`):
/// the tool name and the command it runs.
struct DirectTool {
    std::string_view tool;
    std::string_view command;
    std::string_view title;
    std::string_view description;
};
std::span<const DirectTool> DirectTools();
const DirectTool* FindDirectTool(std::string_view tool);

} // namespace whiteout::flakes::mcp

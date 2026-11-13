#pragma once

// ============================================================================
// The curated tools' metadata (MCP_SERVER_PLAN.md M0.2): name, title, the
// description the model reads, the input schema and the hints. Data only --
// no app code -- so mcp_schema_test links these files alone. mcp_host binds
// each name to the function that runs it.
//
// The order is tools/list's order, and it never changes between runs: a
// client caches the list, and the model's prompt cache keys on it.
// ============================================================================

#include "mcp/mcp_server.h"

#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::mcp {

/// Every curated tool, in tools/list order. A schema that fails to parse is
/// left out and named in @p errors (mcp_schema_test fails on any).
std::vector<ToolDef> BuildCuratedTools(std::vector<std::string>* errors = nullptr);

/// The pieces each tool_defs_*.cpp contributes, in order.
void AppendReadTools(std::vector<ToolDef>& out, std::vector<std::string>& errors);
/// M1: the routers and direct tools over the command registry, history,
/// edit_batch, the documents and the router (tool_defs_edit.cpp).
void AppendEditTools(std::vector<ToolDef>& out, std::vector<std::string>& errors);

/// Every registry command as a tool of its own, `cmd_<name>`, in the
/// registry's order, each with its area: what `/mcp?ext=all` lists after the
/// curated tools, and `?ext=<area>` a part of (Q5).
std::vector<ToolDef> BuildExtendedTools();

/// Parses @p schema into @p tool.inputSchema; false, with a reason appended to
/// @p errors, when it is not JSON.
bool SetSchema(ToolDef& tool, std::string_view schema, std::vector<std::string>& errors);

} // namespace whiteout::flakes::mcp

#pragma once

// ============================================================================
// The subset of JSON Schema the tool schemas use, and nothing more
// (MCP_SERVER_PLAN.md M0.2): type, properties, required, enum, minimum,
// maximum, minLength, maxLength, items, minItems, maxItems,
// additionalProperties, oneOf, and the annotations default, description and
// title. A tool schema that reaches for anything else fails mcp_schema_test, so
// what the checker enforces and what the client reads stay the same thing.
// ============================================================================

#include "mcp/json_rpc.h"

#include <optional>
#include <string>

namespace whiteout::flakes::mcp {

struct SchemaError {
    /// Where, as `args.views[2]`; `args` for the root.
    std::string path;
    /// What was wrong and what would be right, written for the model to act on.
    std::string message;
};

/// The first way @p value fails @p schema, or nothing.
std::optional<SchemaError> ValidateAgainst(const json::Value& schema, const json::Value& value);

/// Empty when @p schema keeps to the subset; otherwise the first keyword that
/// does not, with its path.
std::string CheckSchemaSubset(const json::Value& schema);

/// A short JSON rendering of @p value for error messages, capped at @p limit.
std::string Excerpt(const json::Value& value, usize limit = 60);

} // namespace whiteout::flakes::mcp

#pragma once

// ============================================================================
// What an HTTP request must show before its body reaches the server
// (MCP_SERVER_PLAN.md M0.4, R§8). A pure function over the headers, so
// mcp_guard_test runs the whole matrix with no socket:
//
//   Host       127.0.0.1:<port> or localhost:<port>, else 403 (DNS rebinding)
//   Origin     absent or loopback, else 403
//   token      `Authorization: Bearer <token>`, else 401
//   version    MCP-Protocol-Version, when given, one we speak, else 400
//   Accept     both application/json and text/event-stream, else 406
//
// and, once the body is parsed, 2026-07-28's mirrored headers (Mcp-Method,
// Mcp-Name, MCP-Protocol-Version against the body), else 400 HeaderMismatch.
// ============================================================================

#include "mcp/json_rpc.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace whiteout::flakes::mcp {

/// A header's value by case-insensitive name; nothing when absent.
using HeaderLookup = std::function<std::optional<std::string>(std::string_view name)>;

struct GuardConfig {
    u16 port = 0;
    /// Empty only for a run that asked for no token (tests on a private port).
    std::string token;
};

struct GuardVerdict {
    /// 0 lets the request through.
    i32 status = 0;
    /// A JSON-RPC error body, or null for none.
    json::Value body;
    std::string reason;
    bool Passed() const {
        return status == 0;
    }
};

GuardVerdict CheckRequest(const HeaderLookup& header, const GuardConfig& config);

/// The mirrored headers of a parsed request. Legacy requests (no `_meta`
/// version and no 2026 header) and notifications pass untouched.
GuardVerdict CheckMirroredHeaders(const HeaderLookup& header, const Message& message);

/// `=?base64?...?=` decoded, anything else as it is; nothing for a malformed
/// sentinel.
std::optional<std::string> DecodeHeaderValue(std::string_view value);

} // namespace whiteout::flakes::mcp

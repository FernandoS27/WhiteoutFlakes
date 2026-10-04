#pragma once

// ============================================================================
// JSON-RPC 2.0 framing for the MCP server (MCP_SERVER_PLAN.md M0.2): one frame
// classified as a request, a notification or a response, and the reply bodies
// built back. No transport and no MCP methods; those live in mcp_server.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/gltf/json.h>

#include <string>
#include <string_view>

namespace whiteout::flakes::mcp {

namespace json = ::whiteout::models::gltf::json;

namespace rpc {
inline constexpr i32 kParseError = -32700;
inline constexpr i32 kInvalidRequest = -32600;
inline constexpr i32 kMethodNotFound = -32601;
inline constexpr i32 kInvalidParams = -32602;
inline constexpr i32 kInternalError = -32603;
/// The legacy revisions' resource-not-found; 2026-07-28 uses kInvalidParams.
inline constexpr i32 kResourceNotFoundLegacy = -32002;
/// 2026-07-28's reserved range (-32020 to -32099).
inline constexpr i32 kHeaderMismatch = -32020;
inline constexpr i32 kUnsupportedProtocolVersion = -32022;
/// Ours, from the implementation-defined range (-32000 to -32019).
inline constexpr i32 kAccessDenied = -32010;
} // namespace rpc

enum class MessageKind : u8 { Invalid, Request, Notification, Response };

struct Message {
    MessageKind kind = MessageKind::Invalid;
    /// A string or a number for a request; null for a notification.
    json::Value id;
    std::string method;
    /// An object, or null when the frame had none.
    json::Value params;
    /// Why the frame is Invalid, and the code it is answered with.
    i32 errorCode = 0;
    std::string error;
};

/// One frame off the wire. A JSON array is a batch, which left the protocol in
/// 2025-06-18: Invalid with kInvalidRequest.
Message ParseMessage(std::string_view body);

json::Value MakeResult(const json::Value& id, json::Value result);
json::Value MakeError(const json::Value& id, i32 code, std::string_view message, json::Value data = {});
json::Value MakeNotification(std::string_view method, json::Value params);

/// `params._meta[key]`, or null.
const json::Value* MetaOf(const Message& message, std::string_view key);

} // namespace whiteout::flakes::mcp

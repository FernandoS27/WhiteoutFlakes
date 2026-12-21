#pragma once

// ============================================================================
// The MCP methods, both eras (MCP_SERVER_PLAN.md M0.2): the legacy `initialize`
// handshake (2025-06-18, 2025-11-25) and the stateless 2026-07-28 revision,
// which carries its version in every request's `_meta`. No transport, no
// device and no app: the tool table and the backend that runs a call are
// handed in, so mcp_protocol_test drives this with a fake table.
//
// Thread-safe by construction: everything here is read-only after the
// constructor, and Handle runs on whichever transport thread calls it.
// ============================================================================

#include "mcp/json_rpc.h"

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::mcp {

inline constexpr std::string_view kModernVersion = "2026-07-28";
/// Newest first; an `initialize` asking for anything else gets the first.
inline constexpr std::string_view kLegacyVersions[] = {"2025-11-25", "2025-06-18"};

inline constexpr std::string_view kMetaProtocolVersion = "io.modelcontextprotocol/protocolVersion";
inline constexpr std::string_view kMetaClientInfo = "io.modelcontextprotocol/clientInfo";
inline constexpr std::string_view kMetaServerInfo = "io.modelcontextprotocol/serverInfo";

/// True for a version this server speaks, in either era.
bool IsSupportedVersion(std::string_view version);

struct ToolAnnotations {
    bool readOnly = false;
    bool destructive = false;
    bool idempotent = false;
    bool openWorld = false;
};

/// One curated tool's metadata. Pure data: tool_defs_*.cpp build these from
/// JSON literals, and mcp_host binds each name to its run function.
struct ToolDef {
    std::string name;
    std::string title;
    std::string description;
    json::Value inputSchema;
    /// Null when the tool declares none.
    json::Value outputSchema;
    ToolAnnotations annotations;
    /// Changes the document: waits for the user's gesture to end (Q9).
    bool mutates = false;
    /// Needs the offscreen slot of the frame.
    bool render = false;
    /// Claude Code's `anthropic/alwaysLoad`: kept out of deferred tool search.
    bool alwaysLoad = false;
    /// Claude Code's `anthropic/maxResultSizeChars`; 0 leaves the default.
    u32 maxResultChars = 0;
    /// Claude Code's `anthropic/requiresUserInteraction`, over HTTP only (C7).
    bool requiresUserInteraction = false;
    /// A `mutates` tool's `action` values that only read (`history list`):
    /// they never wait for the user's gesture.
    std::vector<std::string> readOnlyActions;
    /// An extended tool's registry area, which `?ext=<area>` lists.
    std::string area;
    /// The server gave it `document` (and, if it writes, `revision`) and
    /// takes them out of its arguments.
    bool pinned = false;
};

struct ResourceDef {
    std::string uri;
    std::string name;
    std::string title;
    std::string description;
    std::string mimeType = "text/markdown";
};

struct ToolResult {
    /// Content blocks: `{type:"text", text}`, `{type:"image", data, mimeType}`.
    json::Value content = json::Value::array();
    /// Null for none.
    json::Value structured;
    bool isError = false;
};

ToolResult TextResult(std::string text, json::Value structured = {});
ToolResult ErrorResult(std::string text);

enum class Transport : u8 { Stdio, Http };

/// What the transport knows about one request.
struct RequestContext {
    Transport transport = Transport::Stdio;
    /// The client as the transport knows it; a modern request's own
    /// `clientInfo` replaces it.
    std::string clientName;
    /// Sends a notification tied to this request on the request's own stream.
    /// Empty when the reply cannot carry any (an HTTP JSON body).
    std::function<void(const json::Value&)> notify;
    /// False once the client stopped listening: an SSE stream that closed,
    /// which 2026-07-28 makes the cancellation signal.
    std::function<bool()> listening;
    /// `/mcp?ext=all` or `?ext=<area>,...`: registry commands are tools of
    /// their own as well (Q5), every one or those of @ref areas.
    bool extended = false;
    std::vector<std::string> areas;
};

/// The `ext` query parameter into @p context: `all`, or areas by comma.
void ParseExt(std::string_view value, RequestContext& context);

/// Everything a run needs about the call it serves.
struct CallInfo {
    RequestContext* context = nullptr;
    json::Value requestId;
    /// Null when the client asked for no progress.
    json::Value progressToken;
    std::string clientName;
    bool modern = false;
    /// `wait_s`, which the server takes out of the arguments; below 0 when
    /// the call gave none.
    f64 waitSeconds = -1.0;
    /// `document` and `revision`, taken out the same way: the document the
    /// call is for and its revision as the agent last saw it. Empty and below
    /// 0 when the call gave none.
    std::string document;
    i64 revision = -1;
};

/// What a pinned call is checked against when it is about to run.
struct PinState {
    std::string active;      ///< The active document's id; empty when none is open.
    std::string activeTitle;
    i64 revision = -1;       ///< Its revision; below 0 outside Edit Mode.
    /// The title of the document the call names, when it is open but not active.
    std::string pinnedTitle;
};

/// Why a call pinned to @p document at @p revision (CallInfo's) may not run
/// now, as the agent reads it; nothing when it may.
std::optional<std::string> PinRefusal(const PinState& now, const std::string& document, i64 revision);

/// Runs validated calls. mcp_host implements it over the main-thread queue.
class ToolBackend {
public:
    virtual ~ToolBackend() = default;
    /// Blocks the calling transport thread until the call completes.
    virtual ToolResult CallTool(const ToolDef& tool, json::Value arguments, CallInfo& info) = 0;
    /// `notifications/cancelled` for an in-flight request of @p transport.
    virtual void Cancel(Transport transport, const json::Value& requestId) = 0;
    /// False when no resource has @p uri.
    virtual bool ReadResource(std::string_view uri, std::string& mimeType, std::string& text) = 0;
};

struct ServerIdentity {
    std::string name = "whiteoutflakes";
    std::string title = "WhiteoutFlakes+ Editor";
    std::string version = "1.0";
    /// At most 2,048 characters: Claude Code truncates past that.
    std::string instructions;
};

struct Reply {
    /// False for a notification or a response: HTTP answers 202, stdio nothing.
    bool hasBody = true;
    json::Value body;
    i32 httpStatus = 200;
};

class McpServer {
public:
    /// @p extended follows @p tools in a list that asked for them.
    McpServer(ServerIdentity identity, std::vector<ToolDef> tools, std::vector<ResourceDef> resources,
              ToolBackend& backend, std::vector<ToolDef> extended = {});

    Reply Handle(std::string_view body, RequestContext& context) const;

    const std::vector<ToolDef>& Tools() const {
        return tools_;
    }
    const ToolDef* FindTool(std::string_view name, bool extended = false) const;
    /// The extended tools @p context lists: all for `ext=all`, else its areas'.
    bool Lists(const ToolDef& extended, const RequestContext& context) const;
    /// A curated tool, or an extended one @p context lists.
    const ToolDef* FindTool(std::string_view name, const RequestContext& context) const;
    const ServerIdentity& Identity() const {
        return identity_;
    }

private:
    json::Value ServerInfo() const;
    json::Value Capabilities() const;
    json::Value ToolJson(const ToolDef& tool, Transport transport) const;

    ServerIdentity identity_;
    std::vector<ToolDef> tools_;
    std::vector<ToolDef> extended_;
    std::vector<ResourceDef> resources_;
    ToolBackend& backend_;
};

} // namespace whiteout::flakes::mcp

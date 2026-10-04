#pragma once

// ============================================================================
// Streamable HTTP on 127.0.0.1 (MCP_SERVER_PLAN.md M0.4, C5): one `POST /mcp`
// endpoint on cpp-httplib's own thread pool. Each POST passes HttpGuard, then
// the server; a `tools/call` that asked for progress is answered as an SSE
// stream, so its notifications travel ahead of the result, and closing that
// stream cancels the call (2026-07-28). GET and DELETE get 405: there are no
// sessions and no standalone stream.
// ============================================================================

#include "mcp/http_guard.h"
#include "mcp/mcp_server.h"

#include <atomic>
#include <memory>
#include <string>
#include <thread>

namespace httplib {
class Server;
}

namespace whiteout::flakes::mcp {

class HttpTransport {
public:
    HttpTransport(const McpServer& server, GuardConfig guard);
    ~HttpTransport();

    HttpTransport(const HttpTransport&) = delete;
    HttpTransport& operator=(const HttpTransport&) = delete;

    /// Binds 127.0.0.1:@p port (0 = any free port) and starts serving. False,
    /// with @p error set, when the port is taken.
    bool Start(u16 port, std::string& error);
    void Stop();
    bool Running() const {
        return running_;
    }
    /// The bound port, for a run that asked for any.
    u16 Port() const {
        return guard_.port;
    }

private:
    const McpServer& server_;
    GuardConfig guard_;
    std::unique_ptr<httplib::Server> http_;
    std::thread thread_;
    std::atomic<bool> running_{false};
};

} // namespace whiteout::flakes::mcp

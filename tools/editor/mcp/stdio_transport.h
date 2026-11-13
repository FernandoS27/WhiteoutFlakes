#pragma once

// ============================================================================
// MCP over stdio (MCP_SERVER_PLAN.md M0.4): newline-delimited JSON-RPC on the
// fds TakeStdioFds kept. A reader thread splits the input on '\n'; a request
// that runs on the main thread (`tools/call`) gets a worker of its own, so a
// `notifications/cancelled` behind it is still read. Every message goes out as
// one line under the writer's lock. EOF on the input is the client leaving.
// ============================================================================

#include "mcp/mcp_server.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace whiteout::flakes::mcp {

class StdioTransport {
public:
    StdioTransport(int inFd, int outFd, const McpServer& server);
    ~StdioTransport();

    StdioTransport(const StdioTransport&) = delete;
    StdioTransport& operator=(const StdioTransport&) = delete;

    void Start();
    /// True once the client closed our input.
    bool Closed() const {
        return closed_;
    }
    /// Waits for the workers to write their replies, at most @p timeout.
    void WaitIdle(std::chrono::milliseconds timeout);
    /// WaitIdle, then the reader: joined once it saw EOF, otherwise left to the
    /// process exit, which follows a client that still holds the pipe.
    void Stop();

private:
    void ReadLoop();
    void Serve(const std::string& line);
    void Write(const json::Value& message);

    int in_;
    int out_;
    const McpServer& server_;
    std::thread reader_;
    std::atomic<bool> closed_{false};
    std::atomic<bool> readerDone_{false};
    /// The client's name from `initialize`; written by the reader thread
    /// before any worker that reads it starts.
    std::string clientName_;

    std::mutex writeMutex_;
    /// Workers still running; they are detached and counted rather than held.
    std::mutex workersMutex_;
    std::condition_variable workersDone_;
    int workers_ = 0;
};

} // namespace whiteout::flakes::mcp

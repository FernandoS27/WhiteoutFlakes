#include "mcp/stdio_transport.h"

#include <algorithm>
#include <cstdio>

#if defined(_WIN32)
#include <io.h>
#define WF_READ _read
#define WF_WRITE _write
#else
#include <unistd.h>
#define WF_READ read
#define WF_WRITE write
#endif

namespace whiteout::flakes::mcp {

namespace {

/// A line past this is not a message we would accept; it is skipped whole.
constexpr usize kMaxLine = 64u << 20;

bool RunsOnMainThread(const std::string& line) {
    // Cheap and safe to over-match: a worker for a request that did not need
    // one costs a thread, never correctness.
    return line.find("\"tools/call\"") != std::string::npos;
}

} // namespace

StdioTransport::StdioTransport(int inFd, int outFd, const McpServer& server)
    : in_(inFd), out_(outFd), server_(server) {}

StdioTransport::~StdioTransport() {
    Stop();
}

void StdioTransport::Start() {
    reader_ = std::thread([this] { ReadLoop(); });
}

void StdioTransport::WaitIdle(std::chrono::milliseconds timeout) {
    std::unique_lock lock(workersMutex_);
    workersDone_.wait_for(lock, timeout, [&] { return workers_ == 0; });
}

void StdioTransport::Stop() {
    WaitIdle(std::chrono::seconds(2));
    if (!reader_.joinable())
        return;
    if (readerDone_)
        reader_.join();
    else
        reader_.detach();
}

void StdioTransport::ReadLoop() {
    std::string pending;
    char buffer[16384];
    bool skipping = false;
    for (;;) {
        const int n = WF_READ(in_, buffer, sizeof(buffer));
        if (n <= 0)
            break;
        pending.append(buffer, static_cast<usize>(n));
        usize start = 0;
        for (usize nl; (nl = pending.find('\n', start)) != std::string::npos; start = nl + 1) {
            if (skipping) {
                skipping = false;
                continue;
            }
            std::string line = pending.substr(start, nl - start);
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.find_first_not_of(" \t") != std::string::npos)
                Serve(line);
        }
        pending.erase(0, start);
        if (pending.size() > kMaxLine) {
            std::fprintf(stderr, "[mcp] stdio: a message past %zu bytes was dropped\n", kMaxLine);
            pending.clear();
            skipping = true;
        }
    }
    readerDone_ = true;
    closed_ = true;
}

void StdioTransport::Serve(const std::string& line) {
    if (!RunsOnMainThread(line)) {
        RequestContext context;
        context.transport = Transport::Stdio;
        context.clientName = clientName_;
        const Reply reply = server_.Handle(line, context);
        // `initialize` names the client for every later request.
        if (!context.clientName.empty())
            clientName_ = context.clientName;
        if (reply.hasBody)
            Write(reply.body);
        return;
    }
    {
        std::lock_guard lock(workersMutex_);
        ++workers_;
    }
    std::thread([this, line, client = clientName_] {
        RequestContext context;
        context.transport = Transport::Stdio;
        context.clientName = client;
        context.notify = [this](const json::Value& message) { Write(message); };
        const Reply reply = server_.Handle(line, context);
        if (reply.hasBody)
            Write(reply.body);
        {
            std::lock_guard lock(workersMutex_);
            --workers_;
        }
        workersDone_.notify_all();
    }).detach();
}

void StdioTransport::Write(const json::Value& message) {
    std::string text = json::Write(message);
    text += '\n';
    std::lock_guard lock(writeMutex_);
    const char* data = text.data();
    usize left = text.size();
    while (left > 0) {
        const int n = WF_WRITE(out_, data, static_cast<unsigned>((std::min)(left, usize{1} << 20)));
        if (n <= 0)
            return; // the client is gone; its EOF ends the reader
        data += n;
        left -= static_cast<usize>(n);
    }
}

} // namespace whiteout::flakes::mcp

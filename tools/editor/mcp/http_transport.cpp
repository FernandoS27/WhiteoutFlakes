#include "mcp/http_transport.h"

#if defined(_WIN32)
// httplib maps files with three functions of Windows 8, and a program that
// imports one does not start on Windows 7. The same calls there:
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>

static HANDLE WdxCreateFile2(LPCWSTR name, DWORD access, DWORD share, DWORD disposition,
                             LPCREATEFILE2_EXTENDED_PARAMETERS) {
    return ::CreateFileW(name, access, share, nullptr, disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
}

static HANDLE WdxCreateFileMapping(HANDLE file, PSECURITY_ATTRIBUTES security, ULONG protection, ULONG64 size,
                                   PCWSTR name) {
    return ::CreateFileMappingW(file, security, protection, static_cast<DWORD>(size >> 32),
                                static_cast<DWORD>(size), name);
}

static PVOID WdxMapViewOfFile(HANDLE mapping, ULONG access, ULONG64 offset, SIZE_T bytes) {
    return ::MapViewOfFile(mapping, access, static_cast<DWORD>(offset >> 32), static_cast<DWORD>(offset), bytes);
}

#define CreateFile2 WdxCreateFile2
#define CreateFileMappingFromApp WdxCreateFileMapping
#define MapViewOfFileFromApp WdxMapViewOfFile
#endif

#include <httplib.h>

#if defined(_WIN32)
#undef CreateFile2
#undef CreateFileMappingFromApp
#undef MapViewOfFileFromApp
#endif

#include <cstdio>
#include <deque>
#include <mutex>

namespace whiteout::flakes::mcp {

namespace {

/// Large enough for `mesh_create`'s arrays.
constexpr usize kMaxBody = 64u << 20;
/// Idle keep-alive connections hold a worker each, so a few spare.
constexpr usize kWorkers = 8;

HeaderLookup LookupOf(const httplib::Request& request) {
    return [&request](std::string_view name) -> std::optional<std::string> {
        const std::string key(name);
        if (!request.has_header(key))
            return std::nullopt;
        return request.get_header_value(key);
    };
}

void SendJson(httplib::Response& response, i32 status, const json::Value& body) {
    response.status = status;
    if (body.isNull())
        response.set_content("", "text/plain");
    else
        response.set_content(json::Write(body), "application/json");
}

/// What an SSE call's provider and its request thread share: the events the
/// call posted, and the final reply.
struct SseStream {
    std::mutex mutex;
    std::deque<std::string> frames;
    bool finished = false;
    std::condition_variable changed;
};

std::string SseFrame(const json::Value& message) {
    return "event: message\ndata: " + json::Write(message) + "\n\n";
}

} // namespace

HttpTransport::HttpTransport(const McpServer& server, GuardConfig guard) : server_(server), guard_(std::move(guard)) {}

HttpTransport::~HttpTransport() {
    Stop();
}

bool HttpTransport::Start(u16 port, std::string& error) {
    http_ = std::make_unique<httplib::Server>();
    httplib::Server& http = *http_;
    http.new_task_queue = [] { return new httplib::ThreadPool(kWorkers); };
    http.set_payload_max_length(kMaxBody);

    http.Post("/mcp", [this](const httplib::Request& request, httplib::Response& response) {
        const HeaderLookup header = LookupOf(request);
        GuardVerdict verdict = CheckRequest(header, guard_);
        if (verdict.Passed()) {
            const Message message = ParseMessage(request.body);
            verdict = CheckMirroredHeaders(header, message);
        }
        if (!verdict.Passed()) {
            if (verdict.status == 401)
                response.set_header("WWW-Authenticate", "Bearer");
            std::fprintf(stderr, "[mcp] http: %d %s\n", verdict.status, verdict.reason.c_str());
            SendJson(response, verdict.status, verdict.body);
            return;
        }

        RequestContext context;
        context.transport = Transport::Http;
        // A legacy request names no client after `initialize`; its user agent
        // is the closest stable name, and the approval is keyed by it.
        std::string agent = request.get_header_value("User-Agent");
        if (const usize slash = agent.find_first_of("/ "); slash != std::string::npos)
            agent.resize(slash);
        context.clientName = agent.empty() ? "an HTTP client" : agent;
        ParseExt(request.get_param_value("ext"), context);

        // A call that asked for progress streams; anything else is one body.
        const bool streams = request.body.find("\"progressToken\"") != std::string::npos &&
                             request.body.find("\"tools/call\"") != std::string::npos;
        if (!streams) {
            const Reply reply = server_.Handle(request.body, context);
            if (!reply.hasBody) {
                response.status = reply.httpStatus == 200 ? 202 : reply.httpStatus;
                return;
            }
            SendJson(response, reply.httpStatus, reply.body);
            return;
        }

        // The provider runs on this same worker after the handler returns, so
        // the call runs on its own thread and the provider drains its frames.
        auto stream = std::make_shared<SseStream>();
        auto open = std::make_shared<std::atomic<bool>>(true);
        context.notify = [stream](const json::Value& message) {
            {
                std::lock_guard lock(stream->mutex);
                stream->frames.push_back(SseFrame(message));
            }
            stream->changed.notify_all();
        };
        context.listening = [open] { return open->load(); };
        std::thread call([this, body = request.body, context, stream]() mutable {
            const Reply reply = server_.Handle(body, context);
            {
                std::lock_guard lock(stream->mutex);
                if (reply.hasBody)
                    stream->frames.push_back(SseFrame(reply.body));
                stream->finished = true;
            }
            stream->changed.notify_all();
        });
        auto worker = std::make_shared<std::thread>(std::move(call));
        response.set_header("Cache-Control", "no-cache");
        response.set_header("X-Accel-Buffering", "no");
        response.set_chunked_content_provider(
            "text/event-stream",
            [stream, open](size_t, httplib::DataSink& sink) {
                std::unique_lock lock(stream->mutex);
                stream->changed.wait_for(lock, std::chrono::milliseconds(250),
                                         [&] { return !stream->frames.empty() || stream->finished; });
                while (!stream->frames.empty()) {
                    const std::string frame = std::move(stream->frames.front());
                    stream->frames.pop_front();
                    lock.unlock();
                    if (!sink.write(frame.data(), frame.size())) {
                        *open = false;
                        return false;
                    }
                    lock.lock();
                }
                if (!sink.is_writable()) {
                    *open = false;
                    return false;
                }
                if (stream->finished) {
                    lock.unlock();
                    sink.done();
                }
                return true;
            },
            [worker, open](bool) {
                // A client that left mid-call cancels it; the call notices
                // through `listening` and the join below waits it out.
                *open = false;
                if (worker->joinable())
                    worker->join();
            });
    });
    http.Get("/mcp", [](const httplib::Request&, httplib::Response& response) {
        response.status = 405;
        response.set_header("Allow", "POST");
    });
    http.Delete("/mcp", [](const httplib::Request&, httplib::Response& response) {
        response.status = 405;
        response.set_header("Allow", "POST");
    });

    if (port == 0) {
        const int bound = http.bind_to_any_port("127.0.0.1");
        if (bound <= 0) {
            error = "cannot bind 127.0.0.1";
            http_.reset();
            return false;
        }
        port = static_cast<u16>(bound);
    } else if (!http.bind_to_port("127.0.0.1", port)) {
        error = "port " + std::to_string(port) + " is in use";
        http_.reset();
        return false;
    }
    guard_.port = port;
    running_ = true;
    thread_ = std::thread([this] {
        http_->listen_after_bind();
        running_ = false;
    });
    std::fprintf(stderr, "[mcp] http 127.0.0.1:%u\n", static_cast<unsigned>(port));
    return true;
}

void HttpTransport::Stop() {
    if (http_)
        http_->stop();
    if (thread_.joinable())
        thread_.join();
    http_.reset();
    running_ = false;
}

} // namespace whiteout::flakes::mcp

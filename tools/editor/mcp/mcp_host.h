#pragma once

// ============================================================================
// The MCP server inside the app (MCP_SERVER_PLAN.md M0.5): it owns the server,
// the transports and the queue, implements ToolBackend over the queue, and
// runs the calls on the main thread from two hooks in ViewerApp::Tick:
//
//   Drain()         right before `edit_.Tick`, outside the ImGui frame -- a
//                   call may rebuild the actor, which the frame must not see.
//   RenderParked()  in the offscreen slot beside the UI's own offscreen
//                   passes, for calls that need pixels.
//
// A call that changes the document waits while the user is mid-gesture, 10 s
// or its `wait_s` (at most 120), then fails with retry advice; it never cancels
// the user's drag (Q9).
// ============================================================================

#include "mcp/mcp_queue.h"
#include "mcp/mcp_server.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {
class ViewerApp;
}

namespace whiteout::flakes::edit {
struct CheckpointData;
}

namespace whiteout::flakes::mcp {

class AgentRenderer;
class AgentScene;
class HttpTransport;
class StdioTransport;
class McpHost;

struct McpOptions {
    bool http = false;
    /// 0 binds any free port; unset takes the settings' (13390 by default).
    std::optional<u16> port;
    bool stdio = false;
    /// No user to ask: the hidden `--mcp-stdio` instance (C7).
    bool hidden = false;
    /// The hidden instance's HTTP side takes calls with no token. Honoured
    /// only with @ref hidden: a test switch, never a user setting.
    bool noToken = false;
    /// Folders saves may write into (`--mcp-root`), UTF-8.
    std::vector<std::string> roots;
};

inline constexpr u16 kDefaultPort = 13390;

/// One call as the main thread runs it.
struct ToolContext {
    ViewerApp& app;
    McpHost& host;
    CallSlot& slot;
    const json::Value& args;
    /// The slot, for a run that answers on a later frame (a job).
    std::shared_ptr<CallSlot> owner;
};

/// A long call (M3.1): its solve runs on a task, which writes only the
/// atomics; the main thread owns the rest, posts the progress and answers.
struct JobState {
    std::string id;
    std::string tool;
    std::shared_ptr<CallSlot> slot;
    Clock::time_point started;
    std::atomic<u32> done{0};
    std::atomic<u32> total{0};
    u32 posted = ~0u; ///< The `done` last sent as a notification.
    bool finished = false;
    bool failed = false;
    std::string outcome;
};

/// What a run hands back: a result now, a render for the frame's offscreen
/// slot that produces it, or a job that answers through `McpHost::FinishJob`.
struct ToolOutcome {
    ToolResult result;
    std::function<ToolResult()> render;
    std::shared_ptr<JobState> job;
};

using ToolRun = ToolOutcome (*)(ToolContext& context);

/// A journal position `history` can return to (M1.7), and what the model held
/// there, for `diff` and a scoped `restore` (MCP_NEXT_PLAN.md 7.4); only the
/// last few keep that.
struct Checkpoint {
    std::string id;
    u64 session = 0;
    usize cursor = 0;
    std::shared_ptr<const edit::CheckpointData> data;
};

/// One row of the MCP log (M1.8).
struct CallRecord {
    u64 serial = 0;
    std::string time;
    std::string client;
    std::string tool;
    std::string arguments;
    std::string outcome;
    f32 ms = 0.0f;
    bool error = false;
    /// The commands a script ran: rows under this one.
    std::vector<ChildCall> children;
};

class McpHost final : public ToolBackend {
public:
    explicit McpHost(ViewerApp& app);
    ~McpHost() override;

    McpHost(const McpHost&) = delete;
    McpHost& operator=(const McpHost&) = delete;

    /// Starts what @p options ask for. False, with @p error, when nothing could
    /// be started; a transport that fails beside one that runs is logged.
    bool Start(const McpOptions& options, std::string& error);
    /// Preferences' toggle: the HTTP side alone, at runtime.
    bool StartHttp(u16 port, std::string& error);
    void StopHttp();
    /// Every call failed, every transport stopped. Idempotent.
    void Shutdown();

    // ---- The frame (main thread) ----
    void Drain();
    /// True when it rendered: the active scene must be re-published after.
    bool RenderParked();
    /// Nothing queued, deferred or parked.
    bool Idle() const;
    /// The hidden loop's wait: returns at the next call or after @p timeout.
    void WaitForWork(std::chrono::milliseconds timeout);
    /// The stdio client closed our input: the hidden instance exits.
    bool StdinClosed() const;
    /// Writes nothing pending on stdio is left behind; before `_Exit`.
    void Flush();

    // ---- Presence (main thread) ----
    bool HttpRunning() const;
    u16 HttpPort() const;
    bool Hidden() const {
        return options_.hidden;
    }
    /// The clients seen this run, most recent first.
    const std::vector<std::string>& Clients() const {
        return clients_;
    }
    const std::vector<CallRecord>& Log() const {
        return log_;
    }
    void ClearLog() {
        log_.clear();
    }
    /// A call is running or waiting.
    bool Busy() const;
    /// The user is mid-gesture: a drag, an open tool, a held button. Calls that
    /// change the document wait for it (Q9).
    bool UserBusy() const;
    /// Stop: the queued calls fail, the running one is cancelled.
    void StopCalls();
    /// A progress notification for @p slot's client (main thread).
    void Progress(CallSlot& slot, f64 progress, f64 total, const std::string& message);

    // ---- Jobs (main thread) ----
    /// A record for a run that answers on a later frame.
    std::shared_ptr<JobState> StartJob(const std::string& tool, const std::shared_ptr<CallSlot>& slot);
    /// Its answer, from its task's completion.
    void FinishJob(const std::shared_ptr<JobState>& job, ToolResult result);
    /// The recent jobs, oldest first: what `job_status` reads.
    const std::vector<std::shared_ptr<JobState>>& Jobs() const {
        return jobs_;
    }

    // ---- Approval (main thread, the modal) ----
    std::optional<std::string> PendingApproval() const;
    void AnswerApproval(const std::string& client, Approval answer);
    void ForgetApprovals();

    // ---- ToolBackend (transport threads) ----
    ToolResult CallTool(const ToolDef& tool, json::Value arguments, CallInfo& info) override;
    void Cancel(Transport transport, const json::Value& requestId) override;
    bool ReadResource(std::string_view uri, std::string& mimeType, std::string& text) override;

    /// The renderer agent views share (M0.6).
    AgentRenderer& Renderer();
    /// The private scene poses and weight views render in (M3.2).
    AgentScene& Scene();

    /// `history`'s checkpoints, main thread.
    const Checkpoint& AddCheckpoint(u64 session, usize cursor, std::shared_ptr<const edit::CheckpointData> data = {});
    const Checkpoint* FindCheckpoint(std::string_view id) const;
    /// The folders `doc_save` may write into besides the document's own:
    /// `--mcp-root`, and the settings' `Mcp.Roots` as they stand now.
    std::vector<std::string> Roots() const;
    const McpServer& Server() const {
        return *server_;
    }

private:
    struct Parked {
        std::shared_ptr<CallSlot> slot;
        std::function<ToolResult()> render;
        Clock::time_point started;
    };

    void Run(const std::shared_ptr<CallSlot>& slot);
    /// The documents as @p slot's pin is checked against them now.
    PinState PinNow(const CallSlot& slot) const;
    /// The id and revision of the document @p slot ran on, as it stands now,
    /// added to @p result's structured content.
    void StampDocument(const CallSlot& slot, ToolResult& result) const;
    void Finish(CallSlot& slot, ToolResult result, Clock::time_point started);
    /// The user's steps since @p slot's client last heard back, added to
    /// @p result when there are any (7.7), and the count taken again.
    void NoteUserSteps(const CallSlot& slot, ToolResult& result);
    void Record(const CallSlot& slot, const ToolResult& result, f32 ms);
    void NoteClient(const std::string& client);
    ToolRun Find(const std::string& name) const;

    ViewerApp& app_;
    McpOptions options_;
    McpQueue queue_;
    std::unique_ptr<McpServer> server_;
    std::unique_ptr<HttpTransport> http_;
    std::unique_ptr<StdioTransport> stdio_;
    std::unique_ptr<AgentRenderer> renderer_;
    std::unique_ptr<AgentScene> scene_;
    std::vector<std::pair<std::string, ToolRun>> runs_;
    /// Mutating calls waiting for the user's gesture to end (main thread).
    std::vector<std::shared_ptr<CallSlot>> deferred_;
    std::vector<Parked> parked_;
    /// The running call, for Stop.
    std::shared_ptr<CallSlot> running_;
    std::atomic<u64> nextSerial_{1};
    std::atomic<bool> shutdown_{false};
    std::vector<std::string> clients_;
    std::vector<CallRecord> log_;
    std::vector<Checkpoint> checkpoints_;
    /// Per client: the session and its user counters when it last heard back.
    struct SeenJournal {
        u64 session = 0;
        u64 pushes = 0;
        u64 selections = 0;
    };
    std::vector<std::pair<std::string, SeenJournal>> seen_;
    std::vector<std::shared_ptr<JobState>> jobs_;
    u32 nextJob_ = 1;
};

} // namespace whiteout::flakes::mcp

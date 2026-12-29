#pragma once

// ============================================================================
// The hand-over between the transport threads and the main thread
// (MCP_SERVER_PLAN.md M0.3). A transport thread validates a call, pushes a
// slot and waits on it; the main thread drains the slots right before
// `edit_.Tick`, runs them and completes them. The slot is co-owned, so a
// client that gives up never leaves the main thread holding a dangling one.
//
// This mutex is the MCP server's only lock that more than one subsystem
// reaches (the no-overlocking rule): the edit layer and LoadTaskRunner gain
// none. Approval requests ride on it too, being a call waiting for the user.
// ============================================================================

#include "mcp/mcp_server.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::mcp {

using Clock = std::chrono::steady_clock;

/// How long a call that changes the document waits for the user's gesture,
/// unless its `wait_s` says otherwise; and the most `wait_s` may ask.
inline constexpr auto kUserWait = std::chrono::seconds(10);
inline constexpr auto kUserWaitMost = std::chrono::seconds(120);

/// A command a call ran inside it (a script's), for the MCP Log's child rows.
struct ChildCall {
    std::string tool;
    std::string arguments;
    std::string outcome;
    f32 ms = 0.0f;
    bool error = false;
};

struct CallSlot {
    const ToolDef* tool = nullptr;
    json::Value arguments;
    Transport transport = Transport::Stdio;
    json::Value requestId;
    json::Value progressToken;
    std::string clientName;
    bool modern = false;
    Clock::time_point enqueued;
    /// The log's row and the job's number.
    u64 serial = 0;
    /// How long it waits for the user's gesture (`wait_s`), and when the
    /// wait last told the client it is alive (main thread).
    Clock::duration userWait = kUserWait;
    Clock::time_point keptAlive;
    /// `document` and `revision` as the call gave them (CallInfo), and the
    /// scene of the document it ran on, whose id and revision its result
    /// carries back; 0 before it runs (main thread).
    std::string document;
    i64 revision = -1;
    u32 ranOn = 0;

    /// Set by any thread; the main thread checks it between steps.
    std::atomic<bool> cancelled{false};
    /// What the call ran inside it (main thread).
    std::vector<ChildCall> children;

    // ---- Guarded by the queue's mutex ----
    /// Notifications for the waiting transport thread to write.
    std::vector<json::Value> events;
    bool done = false;
    ToolResult result;
};

enum class Approval : u8 { Unknown, Allowed, Denied };

class McpQueue {
public:
    /// Run on the transport's thread after a call or an ask is queued, so that
    /// a main thread asleep between two frames comes for it. Set before the
    /// transports start.
    void SetOnQueued(std::function<void()> queued) {
        onQueued_ = std::move(queued);
    }

    /// Transport side.
    void Push(std::shared_ptr<CallSlot> slot);
    /// Waits until @p slot is done or has events, at most @p timeout; moves the
    /// events out. True once done.
    bool Wait(CallSlot& slot, std::vector<json::Value>& events, std::chrono::milliseconds timeout);
    /// `notifications/cancelled`: marks the matching in-flight slot.
    void Cancel(Transport transport, const json::Value& requestId);

    /// Main-thread side. Null when nothing is queued.
    std::shared_ptr<CallSlot> Pop();
    bool Empty() const;
    void Complete(CallSlot& slot, ToolResult result);
    /// A notification for the slot's transport thread to send.
    void Post(CallSlot& slot, json::Value event);
    /// Every queued slot, for Stop and shutdown; each must still be completed.
    std::vector<std::shared_ptr<CallSlot>> TakeQueued();
    /// The hidden instance's idle wait: returns at the next push or wake.
    void WaitForWork(std::chrono::milliseconds timeout);
    void Wake();

    /// Approval (MCP_SERVER_PLAN.md M0.7). A transport thread asks and waits up
    /// to @p timeout; an unanswered ask counts as Denied for that call only.
    Approval Ask(const std::string& client, std::chrono::milliseconds timeout);
    /// The client waiting for an answer, for the UI's modal.
    std::optional<std::string> PendingApproval() const;
    /// @p remember: Allowed or Denied for the rest of this run; otherwise this
    /// call only.
    void Answer(const std::string& client, Approval answer, bool remember);
    /// Clients allowed before this run (the ini's `Mcp.Allowed`).
    void SetAllowed(const std::vector<std::string>& clients);
    void ForgetApprovals();
    Approval Known(const std::string& client) const;

private:
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<std::shared_ptr<CallSlot>> queued_;
    std::vector<std::weak_ptr<CallSlot>> inflight_;
    bool woken_ = false;
    std::function<void()> onQueued_;

    struct Decision {
        std::string client;
        Approval approval = Approval::Unknown;
    };
    std::vector<Decision> decisions_;
    /// Asks in order; the front one is shown.
    std::deque<std::string> asking_;
    /// A one-shot answer for the front ask.
    std::optional<Decision> once_;
};

} // namespace whiteout::flakes::mcp

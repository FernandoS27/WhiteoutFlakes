#include "mcp/mcp_queue.h"

#include <algorithm>

namespace whiteout::flakes::mcp {

namespace {

bool SameId(const json::Value& a, const json::Value& b) {
    if (a.isString() && b.isString())
        return a.asString() == b.asString();
    if (a.isNumber() && b.isNumber())
        return a.asNumber() == b.asNumber();
    return false;
}

} // namespace

void McpQueue::Push(std::shared_ptr<CallSlot> slot) {
    {
        std::lock_guard lock(mutex_);
        std::erase_if(inflight_, [](const std::weak_ptr<CallSlot>& w) { return w.expired(); });
        inflight_.push_back(slot);
        queued_.push_back(std::move(slot));
    }
    changed_.notify_all();
    if (onQueued_)
        onQueued_();
}

bool McpQueue::Wait(CallSlot& slot, std::vector<json::Value>& events, std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    changed_.wait_for(lock, timeout, [&] { return slot.done || !slot.events.empty(); });
    events = std::move(slot.events);
    slot.events.clear();
    return slot.done;
}

void McpQueue::Cancel(Transport transport, const json::Value& requestId) {
    std::lock_guard lock(mutex_);
    for (const std::weak_ptr<CallSlot>& weak : inflight_)
        if (std::shared_ptr<CallSlot> slot = weak.lock())
            if (slot->transport == transport && !slot->done && SameId(slot->requestId, requestId))
                slot->cancelled = true;
}

std::shared_ptr<CallSlot> McpQueue::Pop() {
    std::lock_guard lock(mutex_);
    if (queued_.empty())
        return nullptr;
    std::shared_ptr<CallSlot> slot = std::move(queued_.front());
    queued_.pop_front();
    return slot;
}

bool McpQueue::Empty() const {
    std::lock_guard lock(mutex_);
    return queued_.empty();
}

void McpQueue::Complete(CallSlot& slot, ToolResult result) {
    {
        std::lock_guard lock(mutex_);
        slot.result = std::move(result);
        slot.done = true;
    }
    changed_.notify_all();
}

void McpQueue::Post(CallSlot& slot, json::Value event) {
    {
        std::lock_guard lock(mutex_);
        slot.events.push_back(std::move(event));
    }
    changed_.notify_all();
}

std::vector<std::shared_ptr<CallSlot>> McpQueue::TakeQueued() {
    std::lock_guard lock(mutex_);
    std::vector<std::shared_ptr<CallSlot>> out(queued_.begin(), queued_.end());
    queued_.clear();
    return out;
}

void McpQueue::WaitForWork(std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    changed_.wait_for(lock, timeout, [&] { return !queued_.empty() || woken_; });
    woken_ = false;
}

void McpQueue::Wake() {
    {
        std::lock_guard lock(mutex_);
        woken_ = true;
    }
    changed_.notify_all();
}

Approval McpQueue::Ask(const std::string& client, std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    const auto known = [&] {
        for (const Decision& d : decisions_)
            if (d.client == client)
                return d.approval;
        return Approval::Unknown;
    };
    if (const Approval a = known(); a != Approval::Unknown)
        return a;
    asking_.push_back(client);
    lock.unlock();
    changed_.notify_all();
    if (onQueued_)
        onQueued_();
    lock.lock();
    const auto deadline = Clock::now() + timeout;
    Approval answer = Approval::Unknown;
    while (answer == Approval::Unknown) {
        if (const Approval a = known(); a != Approval::Unknown) {
            answer = a;
            break;
        }
        if (once_ && once_->client == client) {
            answer = once_->approval;
            once_.reset();
            break;
        }
        if (changed_.wait_until(lock, deadline) == std::cv_status::timeout) {
            answer = Approval::Denied;
            break;
        }
    }
    if (auto it = std::find(asking_.begin(), asking_.end(), client); it != asking_.end())
        asking_.erase(it);
    lock.unlock();
    changed_.notify_all();
    return answer;
}

std::optional<std::string> McpQueue::PendingApproval() const {
    std::lock_guard lock(mutex_);
    if (asking_.empty())
        return std::nullopt;
    return asking_.front();
}

void McpQueue::Answer(const std::string& client, Approval answer, bool remember) {
    {
        std::lock_guard lock(mutex_);
        if (remember)
            decisions_.push_back({client, answer});
        else
            once_ = Decision{client, answer};
    }
    changed_.notify_all();
}

void McpQueue::SetAllowed(const std::vector<std::string>& clients) {
    std::lock_guard lock(mutex_);
    for (const std::string& client : clients)
        decisions_.push_back({client, Approval::Allowed});
}

void McpQueue::ForgetApprovals() {
    std::lock_guard lock(mutex_);
    decisions_.clear();
}

Approval McpQueue::Known(const std::string& client) const {
    std::lock_guard lock(mutex_);
    for (const Decision& d : decisions_)
        if (d.client == client)
            return d.approval;
    return Approval::Unknown;
}

} // namespace whiteout::flakes::mcp

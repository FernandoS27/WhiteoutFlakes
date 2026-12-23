#pragma once

// ============================================================================
// The run of a tool that measures a copy of the model off the UI thread:
// Reduce Keys, Fit Curves and Reduce Bones. It starts by itself when a setting
// is let go, stops the one it replaces, and rests after an Apply or a Cancel
// until something it depends on moves or *Run Again* is pressed.
// ============================================================================

#include "edit/run_key.h"
#include "io/load_task.h"

#include <atomic>
#include <functional>
#include <memory>

namespace whiteout::flakes {

struct UiContext;

class ToolRun {
public:
    explicit ToolRun(UiContext& ctx) : ctx_(ctx) {}

    /// Its work, on the task thread; the second argument says to stop.
    using Body = std::function<void(io::ProgressMonitor&, const std::function<bool()>&)>;

    /// Whether to start one for @p now, asked each frame: not while a setting
    /// is @p held, nor where the tool @p rest s, nor for what is @p current.
    /// Stops the one in the air when it is for anything else.
    bool Wants(const edit::RunKey& now, bool current, const edit::RunKey& rest, bool held);

    /// @p done runs on the host thread once the body has: false when it could
    /// not finish. A run that was stopped never calls it.
    void Start(const edit::RunKey& key, const char* titleKey, Body body, std::function<void(bool)> done);

    /// Stops the one in the air; what it found is thrown away.
    void Stop();

    bool Running() const {
        return stop_ != nullptr;
    }

    /// Why what the run found cannot be written yet, a catalog key: it is still
    /// being found, or waits to be asked for. Null while it is @p current.
    const char* Refusal(const edit::RunKey& now, bool current, const edit::RunKey& rest) const {
        return current ? nullptr : !stop_ && rest == now ? "tool.run.refused.rest" : "tool.run.refused.running";
    }

    /// The tool's row: the progress and *Cancel*, *Run Again* where it rests,
    /// or that the result is the settings'. Always one row tall. True on the
    /// frame Cancel was pressed; both write @p rest.
    bool Row(const edit::RunKey& now, bool current, edit::RunKey& rest);

private:
    UiContext& ctx_;
    edit::RunKey key_;
    io::TaskId task_ = io::kInvalidTaskId;
    const char* titleKey_ = "";
    /// The run's own word to stop: another task may be the one running. Null
    /// when none is in the air.
    std::shared_ptr<std::atomic<bool>> stop_;
};

} // namespace whiteout::flakes

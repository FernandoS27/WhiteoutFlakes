#pragma once

// Many files of a provider, several at once and in order.

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/content_ref.h"

#include <functional>
#include <span>

namespace whiteout::flakes::io {

class ProgressMonitor;

struct ReadFilesOptions {
    /// How many are held at once.
    usize window = 256;
    /// Counts each file, and ends the reading early once it is cancelled.
    ProgressMonitor* progress = nullptr;
    /// Asked between two windows; true ends the reading early.
    std::function<bool()> cancelled;
};

/// Reads @p refs through @p provider and hands each to @p each on the calling
/// thread, in order, a miss as a result that is not ok. The process's workers
/// share the reading where the provider reads directly; elsewhere the window's
/// requests are made together, and this must not be called from a thread the
/// provider's Pump waits for. False when it ended early.
bool ReadFiles(IContentProvider& provider, std::span<const ContentRef> refs,
               const std::function<void(usize, RequestResult&&)>& each, const ReadFilesOptions& options = {});

} // namespace whiteout::flakes::io

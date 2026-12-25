#include "io/smart/read_files.h"

#include "io/progress.h"
#include "io/worker_pool.h"

#include <whiteout/utils/task_chain.h>

#include <algorithm>
#include <atomic>
#include <thread>

namespace whiteout::flakes::io {

bool ForEachFile(usize count, ProgressMonitor& progress, const std::function<void(usize)>& each) {
    constexpr usize kRun = 32; // one file is too small for a task
    const std::thread::id caller = std::this_thread::get_id();
    std::atomic<usize> done{0};
    std::atomic<bool> stop{false};
    usize told = 0;
    ::whiteout::utils::parallelFor(
        SharedWorkerPool().get(), (count + kRun - 1) / kRun,
        [&](usize run) {
            if (stop.load(std::memory_order_relaxed))
                return;
            const usize first = run * kRun, last = std::min(first + kRun, count);
            for (usize i = first; i < last; ++i)
                each(i);
            const usize now = done.fetch_add(last - first) + last - first;
            if (std::this_thread::get_id() != caller)
                return;
            if (progress.Cancelled())
                stop = true;
            progress.Worked(now - told);
            told = now;
        },
        /*background=*/true);
    if (stop || progress.Cancelled())
        return false;
    progress.Worked(count - told);
    return true;
}

} // namespace whiteout::flakes::io

#include "io/read_files.h"

#include "io/progress.h"
#include "io/worker_pool.h"

#include <whiteout/utils/task_chain.h>

#include <algorithm>
#include <memory>
#include <vector>

namespace whiteout::flakes::io {

namespace {

/// A window's files, by requests made together.
void RequestAll(IContentProvider& provider, std::span<const ContentRef> refs, std::vector<RequestResult>& into) {
    // Shared, so a callback's target outlives this call whatever becomes of it.
    const auto results = std::make_shared<std::vector<RequestResult>>(refs.size());
    std::vector<RequestId> ids(refs.size(), kInvalidRequestId);
    for (usize i = 0; i < refs.size(); ++i)
        ids[i] = provider.Request(refs[i], [results, i](RequestResult&& r) { (*results)[i] = std::move(r); });
    for (const RequestId id : ids)
        if (id != kInvalidRequestId)
            provider.Wait(id);
    into = std::move(*results);
}

} // namespace

bool ReadFiles(IContentProvider& provider, std::span<const ContentRef> refs,
               const std::function<void(usize, RequestResult&&)>& each, const ReadFilesOptions& options) {
    const bool direct = provider.ReadsDirect();
    const Wc3ArtTier tier = provider.ArtTier();
    const auto pool = direct ? SharedWorkerPool() : nullptr;
    const usize most = std::max<usize>(options.window, 1);
    for (usize base = 0; base < refs.size(); base += most) {
        // Between windows only: a request already made still calls back.
        if ((options.progress && options.progress->Cancelled()) || (options.cancelled && options.cancelled()))
            return false;
        const std::span<const ContentRef> window = refs.subspan(base, std::min(most, refs.size() - base));
        std::vector<RequestResult> results(window.size());
        if (direct) {
            // The read that opens the install is made here, not by a worker.
            usize begun = 0;
            for (; begun < window.size() && !provider.ReadsAtOnce(); ++begun)
                results[begun] = provider.ReadDirect(window[begun], tier);
            ::whiteout::utils::parallelFor(pool.get(), window.size() - begun, [&](usize i) {
                results[begun + i] = provider.ReadDirect(window[begun + i], tier);
            });
        } else {
            RequestAll(provider, window, results);
        }
        for (usize i = 0; i < window.size(); ++i)
            each(base + i, std::move(results[i]));
        if (options.progress)
            options.progress->Worked(window.size());
    }
    return true;
}

} // namespace whiteout::flakes::io

#include "io/ow/ow_files.h"

#include "io/file_content_provider.h"
#include "io/ow/ow_paths.h"
#include "io/progress.h"
#include "whiteout/flakes/content_provider.h"

#include <algorithm>
#include <memory>

namespace whiteout::flakes::io {

namespace {
/// Requests in flight. A task's wait ends only when the host pumps, once a
/// frame, so a window has to be worth a frame.
constexpr usize kWindow = 1024;
} // namespace

void OwReadFiles(IContentProvider& provider, std::span<const ow::Guid> guids,
                 const std::function<void(usize, std::vector<u8>&&)>& each,
                 ProgressMonitor* progress) {
    // An install on this machine is read directly: a request is delivered only
    // when the host pumps, and that is most of the time a small file takes.
    if (const auto* files = dynamic_cast<const FileContentProvider*>(&provider)) {
        std::vector<std::string> paths;
        paths.reserve(guids.size());
        for (const ow::Guid guid : guids)
            paths.push_back(OwAssetPath(guid));
        files->ReadFiles(paths, each, progress);
        return;
    }
    struct Slot {
        RequestId id = kInvalidRequestId;
        std::shared_ptr<std::vector<u8>> bytes = std::make_shared<std::vector<u8>>();
    };
    for (usize base = 0; base < guids.size(); base += kWindow) {
        // Between windows only: a request already made still calls back.
        if (progress && progress->Cancelled())
            return;
        std::vector<Slot> window(std::min(kWindow, guids.size() - base));
        for (usize i = 0; i < window.size(); ++i)
            window[i].id = provider.Request(OwAssetPath(guids[base + i]),
                                            [bytes = window[i].bytes](RequestResult&& r) {
                                                if (r.ok)
                                                    *bytes = std::move(r.data);
                                            });
        for (usize i = 0; i < window.size(); ++i) {
            if (window[i].id != kInvalidRequestId)
                provider.Wait(window[i].id);
            each(base + i, std::move(*window[i].bytes));
        }
        if (progress)
            progress->Worked(window.size());
    }
}

} // namespace whiteout::flakes::io

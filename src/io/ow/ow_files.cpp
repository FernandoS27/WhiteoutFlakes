#include "io/ow/ow_files.h"

#include "io/ow/ow_paths.h"
#include "io/read_files.h"
#include "whiteout/flakes/content_provider.h"

#include <utility>
#include <vector>

namespace whiteout::flakes::io {

void OwReadFiles(IContentProvider& provider, std::span<const ow::Guid> guids,
                 const std::function<void(usize, std::vector<u8>&&)>& each,
                 ProgressMonitor* progress) {
    std::vector<ContentRef> refs;
    refs.reserve(guids.size());
    for (const ow::Guid guid : guids)
        refs.push_back(ContentRef::FromPath(OwAssetPath(guid)));
    // Small files, a wide window: where a request waits for the host's Pump,
    // once a frame, a window has to be worth a frame.
    ReadFiles(provider, refs, [&](usize i, RequestResult&& r) { each(i, std::move(r.data)); },
              {.window = 1024, .progress = progress});
}

} // namespace whiteout::flakes::io

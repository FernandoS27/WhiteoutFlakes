#pragma once

// Reading many of Overwatch's files at once. What a model draws with is spread
// over dozens of small files, and a read that waits for each is mostly waiting.

#include <whiteout/models/ow/guid.h>

#include "whiteout/flakes/types.h"

#include <functional>
#include <span>
#include <vector>

namespace whiteout::flakes::io {

class IContentProvider;
class ProgressMonitor;

/// @brief Read every file of @p guids and hand each to @p each, in order: its
///        index and its bytes, empty when the storage cannot give it. A cancelled
///        @p progress ends the read early.
/// @param window How many are held at once. The files are small, so it is wide:
///        where a request waits for the host's Pump, once a frame, a window has
///        to be worth a frame.
///
/// From the pump thread, or from a task while the host keeps pumping
/// (io/load_task.h).
void OwReadFiles(IContentProvider& provider, std::span<const models::ow::Guid> guids,
                 const std::function<void(usize, std::vector<u8>&&)>& each,
                 ProgressMonitor* progress = nullptr, usize window = 1024);

} // namespace whiteout::flakes::io

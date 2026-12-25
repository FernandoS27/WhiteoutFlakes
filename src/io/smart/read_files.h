#pragma once

// Reading a game's small files by the ten thousand, on half of the process's workers.

#include "whiteout/flakes/types.h"

#include <functional>

namespace whiteout::flakes::io {

class ProgressMonitor;

/// @brief Call @p each with every index below @p count, several at a time and in
///        no order. Returns when all are done; false when it was cancelled first.
///        @p progress is written from this thread alone, and counts them.
bool ForEachFile(usize count, ProgressMonitor& progress, const std::function<void(usize)>& each);

} // namespace whiteout::flakes::io

#pragma once

// ============================================================================
// The process's one worker pool.
//
// The storages fan index parsing and decompression across it, and a host hands
// it to whatever else works in the background. One for the process rather than
// one a reader: each would have its own idea of how many threads are right.
//
// Whoever uses it owns a share, and the last share gone ends its threads. Not
// a static: the 3ds Max plugin's would join them while Windows unloads it.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/utils/simple_thread_pool.h>

#include <memory>

namespace whiteout::flakes::io {

/// The pool, made by the first share taken. Null in the web build, which has no
/// threads: whoever takes a pool does the work itself without one.
std::shared_ptr<::whiteout::utils::SimpleThreadPool> SharedWorkerPool();

/// How many threads the next pool made has. A host that owns the computer's
/// attention asks for most of its cores before anything opens; without it
/// there are two to four, enough for a guest in another program.
void SetWorkerThreads(u32 count);

/// Every core but two: what a host that draws by itself leaves to its own
/// threads and the graphics driver's.
u32 MostWorkerThreads();

} // namespace whiteout::flakes::io

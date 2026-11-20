#pragma once

// ============================================================================
// The worker pool every opened storage shares.
//
// CASC fans index parsing and BLTE decompression across it; MPQ decodes the
// sectors of a large file on it. Both hold a non-owning pointer, so the pool
// is owned by the sources that use it and outlives the last of them by
// construction. One pool for the process rather than one per reader is the
// same argument as the storage itself: the work is the install's, not the
// reader's.
// ============================================================================

#include <whiteout/utils/simple_thread_pool.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <thread>

namespace whiteout::flakes::io {

inline std::shared_ptr<whiteout::utils::SimpleThreadPool> SharedStoragePool() {
    // Its own lock, not a registry's: two *different* installs opening at
    // once hold different slot mutexes and would otherwise race here.
    static std::mutex mu;
    static std::weak_ptr<whiteout::utils::SimpleThreadPool> weak;
    std::lock_guard lk(mu);
    if (auto pool = weak.lock())
        return pool;
    // 2–4 threads: enough to overlap index parsing and large-file
    // decompression without oversubscribing the callers' own request pools.
    const unsigned hw = std::thread::hardware_concurrency();
    auto pool = std::make_shared<whiteout::utils::SimpleThreadPool>(
        std::clamp<unsigned>(hw ? hw : 4u, 2u, 4u));
    weak = pool;
    return pool;
}

} // namespace whiteout::flakes::io

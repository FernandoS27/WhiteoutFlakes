#include "io/worker_pool.h"

#include <algorithm>
#include <mutex>
#include <thread>

namespace whiteout::flakes::io {

namespace {

std::mutex mutex;
std::weak_ptr<::whiteout::utils::SimpleThreadPool> shared;
u32 threads = 0;

} // namespace

std::shared_ptr<::whiteout::utils::SimpleThreadPool> SharedWorkerPool() {
#if defined(__EMSCRIPTEN__)
    return nullptr;
#else
    // Two installs may open at once.
    std::lock_guard lock(mutex);
    if (auto pool = shared.lock())
        return pool;
    const u32 cores = std::thread::hardware_concurrency();
    auto pool = std::make_shared<::whiteout::utils::SimpleThreadPool>(
        threads != 0 ? threads : std::clamp(cores != 0 ? cores : 4u, 2u, 4u));
    shared = pool;
    return pool;
#endif
}

void SetWorkerThreads(u32 count) {
    std::lock_guard lock(mutex);
    threads = count;
}

u32 MostWorkerThreads() {
    // Counted in hardware threads, of which a core mostly has two; a small
    // computer spares a quarter.
    const u32 cores = std::max(std::thread::hardware_concurrency(), 4u);
    return cores - std::clamp(cores / 4u, 2u, 4u);
}

} // namespace whiteout::flakes::io

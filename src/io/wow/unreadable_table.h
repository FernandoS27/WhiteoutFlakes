#pragma once

#include <mutex>
#include <set>
#include <string>

namespace whiteout::flakes::io::wow {

/// True the first time the client table @p path cannot be read. Every model
/// tries again, so that a listfile set meanwhile is taken up, and would
/// otherwise log the same line again: a building's doodads did, thousands of
/// times.
inline bool FirstReportOf(const char* path) {
    static std::mutex mutex;
    static std::set<std::string> reported;
    const std::lock_guard lock(mutex);
    return reported.insert(path).second;
}

} // namespace whiteout::flakes::io::wow

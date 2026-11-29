#pragma once

// ============================================================================
// The time work took, as the editor shows it (a fracture's draft, a
// retopology, a generated skin) and weighs it against a budget (the Effects
// stage following edits on release). `--ui-shot` pins it at zero, so that a
// picture holds what the work made and not how fast the machine made it
// (MAINTAINABILITY_REDESIGN_PLAN.md §3.2, step 6).
// ============================================================================

#include <atomic>
#include <chrono>

namespace whiteout::flakes::edit {

inline std::atomic<bool> g_workTimesPinned{false};

/// Every WorkSeconds after this is zero. The harness calls it before the
/// shot's scenario starts any work.
inline void PinWorkTimesForShot() {
    g_workTimesPinned = true;
}

/// The seconds since @p started.
inline double WorkSeconds(std::chrono::steady_clock::time_point started) {
    if (g_workTimesPinned)
        return 0.0;
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
}

} // namespace whiteout::flakes::edit

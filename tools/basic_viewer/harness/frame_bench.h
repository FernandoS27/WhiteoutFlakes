#pragma once

// ============================================================================
// `--bench <clip> [--bench-frames <n>] [--bench-storage <archive path>]
// [--bench-explorer]` — frame cost of one clip in a hidden window. The full app
// ticks at a fixed 60 Hz step so the clip plays the same on every run; each
// frame's CPU tick and its wait on the GPU (vsync pacing included) are timed
// apart, and the scene's live effect counts are printed beside them.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <string>

namespace whiteout::flakes {

class ViewerApp;

struct FrameBenchOptions {
    /// A clip name (case-insensitive) or index. Empty means not benchmarking.
    std::string clip;
    i32 frames = 600;
    /// An archive path opened as a Storage Explorer double-click opens it: the
    /// panel's own provider, not the shared one the command line reads through.
    std::string storagePath;
    /// Open the Storage Explorer and let its thumbnails load first.
    bool explorerFirst = false;
};

/// Settles, selects the clip, times the frames. 0 on success, 2 for an unknown
/// clip, 3 when the scene never settled.
i32 RunFrameBench(ViewerApp& app, const FrameBenchOptions& options);

} // namespace whiteout::flakes

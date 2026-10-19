#pragma once

// ============================================================================
// The Workshop's Reduce Bones tool (BONE_REDUCTION_RESEARCH.md §7.3): which
// bones can go at the quality asked, found on a copy of the edit buffer off
// the UI thread whenever the tool is up and the last finding was not for the
// buffer and the options as they stand. The buffer changes only on Apply, as
// one undo step.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/skinning/reduce.h>

#include <memory>
#include <string>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// One finding, and what it was found for.
struct BoneReduceRun {
    std::shared_ptr<const wem::skinning::BoneReducePlan> plan;
    u64 session = 0;    ///< `EditSession::Serial`.
    u32 revision = ~0u; ///< `EditSession::Revision`.
    u32 serial = 0;     ///< `BoneReduceState::serial`.
};

/// The tool's per-document state: its quality, its count, and the last run.
struct BoneReduceState {
    i32 quality = 1;     ///< Low, Medium, High, Ultra.
    bool capped = false; ///< Also stop at `keep` bones.
    i32 keep = 32;
    /// Moves with every option change; a run is for one.
    u32 serial = 1;
    BoneReduceRun result;
    std::string status;
};

/// Whether @p run is for @p session at @p revision with options @p serial.
bool CurrentRun(const BoneReduceRun& run, u64 session, u32 revision, u32 serial);

/// The library's options for @p quality (0 Low to 3 Ultra: the vertices'
/// errors as shares of the model's height, §7.4), stopping at @p keep bones
/// as well unless 0.
wem::skinning::BoneReduceOptions BoneReduceOptionsOf(i32 quality, u32 keep);

} // namespace whiteout::flakes::edit

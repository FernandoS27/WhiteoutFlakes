#pragma once

// ============================================================================
// Where the journal stands, in numbers no undo ever repeats. The cursor is not
// one of them: it comes back to the same place after an undo and a new edit,
// so it cannot say which of two things was done last.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <algorithm>
#include <span>

namespace whiteout::flakes::edit {

/// Every entry gets a serial as it is pushed, counted from 1.
struct JournalClock {
    u64 undo = 0;   ///< The entry Undo would step, or 0.
    u64 redo = 0;   ///< The entry Redo would step, or 0.
    u64 issued = 0; ///< The last serial given out.
    /// A gesture is open: Undo and Redo cancel it and step nothing.
    bool gesture = false;
    /// The last serial dropped for room: it and those before it stay applied,
    /// since nothing can undo them any more.
    u64 dropped = 0;
    /// The other applied entries' serials, in order; good until the journal moves.
    std::span<const u64> applied;

    bool Applied(u64 serial) const {
        return (serial != 0 && serial <= dropped) || std::binary_search(applied.begin(), applied.end(), serial);
    }
};

} // namespace whiteout::flakes::edit

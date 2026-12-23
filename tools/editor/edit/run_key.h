#pragma once

// ============================================================================
// What a Workshop tool's run is made for: Reduce Keys, Fit Curves and Reduce
// Bones each measure a copy of the model on a task, and start again when any
// part of this moves (EDIT_MODE_REFINEMENT_PLAN.md §5.2 and §10).
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

struct RunKey {
    u64 session = 0;    ///< `EditSession::Serial`.
    u32 revision = ~0u; ///< `EditSession::Revision`.
    u32 serial = 0;     ///< The tool's own: moves with every option and scope change.

    friend bool operator==(const RunKey&, const RunKey&) = default;
};

} // namespace whiteout::flakes::edit

#pragma once

// What a view keeps of the last Shift-click's path (select_combine.h has the
// rule). Apart from it, so an overlay's header can hold one without the rest.

#include "edit/index_selection.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

/// What a Shift-click's path was added to, until the selection changes: the
/// double-click whose first click it was puts that back.
struct ShiftPath {
    u32 mesh = ~0u;
    u32 serial = ~0u; ///< The selection's, after the path went in.
    IndexSelection before;

    bool Current(u32 selectionSerial) const {
        return mesh != ~0u && serial == selectionSerial;
    }
};

} // namespace whiteout::flakes::edit

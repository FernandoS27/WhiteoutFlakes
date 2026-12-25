#pragma once

// The undo step of the reference planes (edit/reference_planes.h): the
// document's whole setup either side, a handful of short records. Device-free.

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/reference_planes.h>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// The journal's entry. The view reads the setup each frame, the actor never
/// (`ReadsNothing`).
struct ReferenceEdit {
    wem::ReferenceSetup before;
    wem::ReferenceSetup after;

    bool empty() const;
};

void Undo(wem::Document& document, const ReferenceEdit& edit, u32 model);
void Redo(wem::Document& document, const ReferenceEdit& edit, u32 model);

} // namespace whiteout::flakes::edit

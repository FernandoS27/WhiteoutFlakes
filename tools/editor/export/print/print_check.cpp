// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// Check (PRINT_EXPORT_DESIGN.md §12): the report, on the coordinates the file
// will hold.

#include "print_draft.h"

#include <whiteout/models/wem/geometry/print/check.h>

namespace whiteout::flakes::print {

bool CheckForPrint(PrintDraft& draft) {
    gp::CheckOptions check;
    check.wall = draft.request.options.wallMm;
    draft.report.check = gp::CheckSolid(draft.surface, check);
    return true;
}

} // namespace whiteout::flakes::print

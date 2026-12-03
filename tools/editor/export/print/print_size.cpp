// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// Size (PRINT_EXPORT_DESIGN.md §10): the printed parts scaled to the height
// asked for, and turned into the file's frame, before any stage measures a
// wall in millimetres.

#include "print_draft.h"

#include <whiteout/models/wem/interchange.h>

#include <algorithm>
#include <limits>

namespace whiteout::flakes::print {

bool SizeForPrint(PrintDraft& draft) {
    gp::Surface& surface = draft.surface;
    f32 low = std::numeric_limits<f32>::max();
    f32 high = std::numeric_limits<f32>::lowest();
    for (const Vector3f& p : surface.points) {
        low = std::min(low, p.z);
        high = std::max(high, p.z);
    }
    const f32 height = high - low;
    if (!(height > 0.0f)) {
        draft.report.error = "the printed parts have no height";
        return false;
    }
    const f32 heightMm = std::max(draft.request.options.heightMm, 1.0f);
    draft.scale = heightMm / height;
    // The staged document is in centimetres.
    draft.report.modelCmPerMm = 1.0f / draft.scale;
    const wem::AxisBasis frame = wem::AxisBasis::FromPreset(wem::AxisPreset::ZUpMax);
    for (Vector3f& p : surface.points)
        p = frame.toFile(p * draft.scale);
    for (Vector3f& n : surface.normal)
        n = frame.toFile(n);
    return true;
}

} // namespace whiteout::flakes::print

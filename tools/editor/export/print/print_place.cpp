// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// Place (PRINT_EXPORT_DESIGN.md §10): the plate and the file's grid. The base
// is added before the solid, so the union joins it to the feet.

#include "print_draft.h"

#include <whiteout/models/wem/geometry/print/place.h>

#include <algorithm>

namespace whiteout::flakes::print {

namespace {

/// The grid the file is written on: a tenth of a micron while a coordinate
/// stored in centimetres in a float still lands back on it, else a micron.
constexpr f32 kFineGridMm = 0.0001f;
constexpr f32 kCoarseGridMm = 0.001f;
constexpr f32 kFineGridReachMm = 800.0f;

} // namespace

bool PlaceForPrint(PrintDraft& draft) {
    gp::PutOnGround(draft.surface);
    Vector3f high{0.0f, 0.0f, 0.0f};
    for (const Vector3f& p : draft.surface.points)
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    const f32 reach = std::max({high.x, high.y, high.z});
    gp::SnapToGrid(draft.surface, reach < kFineGridReachMm ? kFineGridMm : kCoarseGridMm);
    draft.report.sizeMm = high;
    return true;
}

} // namespace whiteout::flakes::print

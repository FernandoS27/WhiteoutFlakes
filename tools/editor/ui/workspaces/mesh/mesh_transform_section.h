#pragma once

// The controls of what a move snaps to and what a turn works about that stand
// in two places: the panel's Snapping and Pivot sections
// (`MeshPanel::BuildSnapSection`, `BuildPivotSection`) and the ribbon's menus
// (EDIT_MODE_MODELLING_DESIGN.md §5.10).

#include "edit/transform_pivot.h"

namespace whiteout::flakes::mesh_transform {

/// Every target in a combo or a popup, what it is in its tooltip. True when one
/// was picked.
bool SnapRows(edit::SnapFeature& feature);
/// Every pivot, the same.
bool PivotRows(edit::PivotMode& mode);

} // namespace whiteout::flakes::mesh_transform

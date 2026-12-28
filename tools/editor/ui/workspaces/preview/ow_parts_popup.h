#pragma once

// ============================================================================
// The toolbar's Parts popup for an Overwatch model: the looks to choose from,
// and a box for each thing it carries, for each part group of its own mesh and
// for what is left out of it.
// ============================================================================

#include "features/ow_parts.h"

namespace whiteout::flakes {

/// Inside the popup's Begin/End. @p rows are read once by the toolbar to decide
/// whether the button shows at all.
void BuildOwPartsPopup(OwParts& parts, const OwParts::Rows& rows);

} // namespace whiteout::flakes

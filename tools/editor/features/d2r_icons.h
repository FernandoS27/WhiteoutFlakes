#pragma once

// Diablo II Resurrected's own icons: one `.sprite` a model of item, given the
// item's colour here (features/icon_reader.h cuts them).

#include "features/d2r_icon_colours.h"
#include "features/d2r_wardrobe_catalog.h"
#include "features/icon_reader.h"

#include <memory>
#include <span>
#include <vector>

namespace whiteout::flakes {

/// @p handles, all of one model's items, no edge over @p maxEdge; in no colour
/// without @p colours.
std::vector<IconImage> CutD2rIcons(const D2rWardrobeCatalog& catalog, const D2rIconColours* colours,
                                   const D2rWardrobeCatalog::ReadFn& read, std::span<const u32> handles, i32 maxEdge);

std::unique_ptr<IconReader> MakeD2rIconReader(std::shared_ptr<const D2rWardrobeCatalog> catalog,
                                              D2rWardrobeCatalog::ReadFn read, i32 maxEdge);

} // namespace whiteout::flakes

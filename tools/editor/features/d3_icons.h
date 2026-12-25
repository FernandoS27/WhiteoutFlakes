#pragma once

// Diablo III's own icons: frames of the interface's atlases, as
// D3WardrobeCatalog says where they are (features/icon_reader.h cuts them).

#include "features/d3_wardrobe_catalog.h"
#include "features/icon_reader.h"

#include <memory>
#include <span>
#include <vector>

namespace whiteout::flakes {

/// @p handles, all of one atlas, no edge over @p maxEdge.
std::vector<IconImage> CutD3Icons(const D3WardrobeCatalog& catalog, const D3WardrobeCatalog::ReadFn& read, i32 atlas,
                                  std::span<const u32> handles, i32 maxEdge);

std::unique_ptr<IconReader> MakeD3IconReader(std::shared_ptr<const D3WardrobeCatalog> catalog,
                                             D3WardrobeCatalog::ReadFn read, i32 maxEdge);

} // namespace whiteout::flakes

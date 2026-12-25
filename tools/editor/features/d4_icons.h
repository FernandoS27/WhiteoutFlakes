#pragma once

// Diablo IV's icons for the wardrobe: the frames of its interface's atlases.

#include "features/d4_wardrobe_catalog.h"
#include "features/icon_reader.h"

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

/// @p handles' frames of the Texture named @p atlas, none larger than
/// @p maxEdge; one entry each, in order. Reads and decodes once.
std::vector<IconImage> CutD4Icons(const D4WardrobeCatalog& catalog, const D4WardrobeCatalog::ReadFn& read,
                                  const std::string& atlas, std::span<const u32> handles, i32 maxEdge);

std::unique_ptr<IconReader> MakeD4IconReader(std::shared_ptr<const D4WardrobeCatalog> catalog,
                                             D4WardrobeCatalog::ReadFn read, i32 maxEdge);

} // namespace whiteout::flakes

#pragma once

// The World of Warcraft wardrobe's pictures by handle: an item's icon is a file
// of its own and goes by its fileDataID; a portrait or a slot's glyph is a piece
// of an interface atlas; a version's colours are read off the look's own
// textures (features/wow_wardrobe_catalog.h has the numbers).

#include "features/icon_reader.h"
#include "features/wow_wardrobe_catalog.h"

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace whiteout::flakes {

using WowReadFn = std::function<std::optional<std::vector<u8>>(u32 fileId)>;

/// The @p most colours @p pixels (RGBA) is mostly of, the ones an eye goes to
/// first: a bright and a strong one counts for more than a grey one.
std::vector<std::array<u8, 3>> MainColours(std::span<const u8> pixels, usize most);

/// @p read is called on any of the reader's threads.
std::unique_ptr<IconReader> MakeWowIconReader(std::shared_ptr<const WowWardrobeCatalog> catalog, WowReadFn read,
                                              i32 maxEdge);

} // namespace whiteout::flakes

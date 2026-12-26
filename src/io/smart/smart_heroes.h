#pragma once

// Heroes of the Storm's view: a folder for each hero, with the skins, the other
// shapes, the pets and the effects that are the hero's. The rest stays in the folders
// the storage has, but for what its name says is another kind of thing.

#include "io/smart/smart_rows.h"

#include <span>

namespace whiteout::flakes::io {

/// @param places By folder of `list.raw`; those without files are not looked at.
StorageViewPtr SmartViewOfHeroes(const StorageList& list, const SmartWords& words, std::span<const SmartPlace> places);

} // namespace whiteout::flakes::io

#pragma once

// StarCraft II's view: a folder for each unit and building with all its looks in
// it, and one row for a look with everything that is part of it.

#include "io/smart/smart_rows.h"

#include <span>

namespace whiteout::flakes::io {

/// @param places By folder of `list.raw`; those without files are not looked at.
StorageViewPtr SmartViewOfSc2(const StorageList& list, const SmartWords& words, std::span<const SmartPlace> places);

} // namespace whiteout::flakes::io

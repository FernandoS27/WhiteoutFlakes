#pragma once

#include "io/smart/smart_words.h"

namespace whiteout::flakes::io::d4::smart {

/// @brief The names of Diablo IV's folders and headings that are ours, for the
///        catalogs. The rest are the game's own words (Records::Local).
std::span<const SmartNameRow> OwnNameRows();

} // namespace whiteout::flakes::io::d4::smart

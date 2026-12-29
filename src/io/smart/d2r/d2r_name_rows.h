#pragma once

#include "io/smart/smart_words.h"

namespace whiteout::flakes::io::d2r::smart {

/// @brief The names of Diablo II's folders, headings and variants that are ours, for the
///        catalogs. The rest are the game's own texts (Records::Local).
std::span<const SmartNameRow> OwnNameRows();

} // namespace whiteout::flakes::io::d2r::smart

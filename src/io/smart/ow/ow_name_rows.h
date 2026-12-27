#pragma once

#include "io/smart/smart_words.h"

namespace whiteout::flakes::io::overwatch {

/// @brief The names of Overwatch's folders, headings and variants that are ours, for
///        the catalogs. The rest are the game's own texts, or the listfile's.
std::span<const SmartNameRow> OwnNameRows();

} // namespace whiteout::flakes::io::overwatch

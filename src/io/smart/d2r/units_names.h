#pragma once

// What the units of Diablo II Resurrected are called that the game has no name for.

#include <string_view>

namespace whiteout::flakes::io::d2r::smart {

/// @brief Our name for @p unit; empty where the game has one.
std::string_view OwnUnitName(std::string_view unit);

} // namespace whiteout::flakes::io::d2r::smart

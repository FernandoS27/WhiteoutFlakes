#pragma once

// Folders out of levels: a row says what it is, `World objects`, `Plants`,
// `Trees`, and this decides which of those are worth a folder, for all rows at
// once. What is too small for one becomes a heading in the folder above, so that
// nothing is deep and nothing nearly empty.

#include "whiteout/flakes/types.h"

#include <array>
#include <span>
#include <vector>

namespace whiteout::flakes::io {

struct LevelRules {
    usize deepest = 3;    ///< Folders above each other, the top one included.
    usize smallest = 10;  ///< Rows a folder has at least.
    usize whole = 250;    ///< Up to so many rows a folder is not divided.
    double most = 0.8;    ///< A part with more of the rows than that divides nothing.
    usize heading = 3;    ///< Rows a heading has at least.
};

/// What a row says of itself, as numbers of names; 0 is none.
struct LevelsIn {
    static constexpr usize kMost = 5;
    std::array<u32, kMost> levels{};
    u32 soft = 0; ///< A heading where the levels say no more. Never a folder.
};

/// Where it goes.
struct LevelsOut {
    std::array<u32, LevelsIn::kMost> folders{};
    u32 heading = 0;
    /// It would have been under this one, which has too few rows: @p heading is
    /// the one of the rest then, or 0 where the folder has no headings.
    u32 lost = 0;
};

/// @param other The heading of what has none, where others have.
std::vector<LevelsOut> FoldersOfLevels(std::span<const LevelsIn> rows, u32 other, const LevelRules& rules = {});

} // namespace whiteout::flakes::io

#pragma once

// Folders for more names than a list is good for, made from the names' first
// words: `Spider_Adult_Rare` goes to `Spider`, then to `Adult` when there are
// still too many. No game has such folders, so they are marked where they show.

#include "whiteout/flakes/types.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

/// A folder longer than this is cut up...
inline constexpr usize kLongFolder = 2000;
/// ...into ones of about this many.
inline constexpr usize kCutFolder = 500;

struct NameGroup {
    std::string name; ///< Empty for the names that go with no other (the caller's word for "Other").
    std::vector<u32> rows;
    std::vector<NameGroup> groups;
};

/// @brief Sort @p names into groups by their words. The result itself holds
///        every row when they have nothing to be told apart by.
///
/// Words end at `_`, `-`, a space, a dot, or where a capital follows a small
/// letter. A word nearly all names share is passed over, and names without a word
/// in common go by their first letters.
NameGroup GroupByName(std::span<const std::string_view> names);

/// @brief @p fileName without its extension.
std::string_view NameStem(std::string_view fileName);

} // namespace whiteout::flakes::io

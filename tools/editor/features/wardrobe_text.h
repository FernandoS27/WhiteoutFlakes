#pragma once

// The words of a wardrobe's lists: a game's own texts, in the language and the
// alphabet the user has it in.

#include "whiteout/flakes/types.h"

#include <initializer_list>
#include <string>
#include <string_view>

namespace whiteout::flakes {

/// The character of UTF-8 @p s at @p at, which moves past it.
char32_t NextChar(std::string_view s, usize& at);
/// @p s in lower case, whichever alphabet.
std::u32string Folded(std::string_view s);

/// Whether one of @p texts has @p search in it, case ignored; an empty one is
/// in each.
bool MatchesSearch(std::initializer_list<std::string_view> texts, std::string_view search);

/// The CASC locale of an interface language ("pt-br": "ptBR"); empty for one
/// Blizzard's games have no text in.
std::string_view GameLocaleOf(std::string_view languageCode);

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// The rules of a Diablo II Resurrected outfit: what goes in which hand, the
// stance the weapons ask for, what the character is told to draw, and the
// outfit as words.
//
//   head:The Face of Horror,body:gth,body_dye:lgld,righthand:hax,stance:1hs
//
// A slot is head, body, righthand or lefthand; an item goes by its code or its
// name in the game's tables. Alone, an item goes where it fits. `bare` takes
// everything off, `set:<name>` puts a whole set on, `dye:<colour>` colours all
// that takes one, `none` empties a slot, and `travel` lets the clips move the
// character. Device-free.
// ============================================================================

#include "documents/d2r_wardrobe_state.h"
#include "features/d2r_wardrobe_catalog.h"
#include "io/d2r/d2r_outfit.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

/// By D2rPlace: what the words call each.
inline constexpr std::array<const char*, kD2rPlaces> kD2rPlaceWords = {"head", "body", "righthand", "lefthand"};
constexpr bool IsD2rHand(usize place) {
    return place >= static_cast<usize>(D2rPlace::Right);
}

/// Wear @p item, null for nothing. What the other hand cannot hold with it is
/// put away.
void D2rPutOn(const D2rWardrobeCatalog& catalog, i32 cls, D2rWorn& worn, D2rPlace place,
              const D2rWardrobeCatalog::Item* item);
/// Its pieces that @p cls may wear, each in its place; two weapons are one for
/// each hand where the class holds two.
void D2rPutOn(const D2rWardrobeCatalog& catalog, i32 cls, D2rWorn& worn, const D2rWardrobeCatalog::Set& set);
/// Give everything worn that takes a colour @p colour, -1 for its own.
void D2rColourAll(const D2rWardrobeCatalog& catalog, D2rWorn& worn, i32 colour);

/// The weapon class the hands ask for (`hth` with nothing in them).
std::string D2rStanceOf(const D2rWardrobeCatalog& catalog, i32 cls, const D2rWorn& worn);
/// @p worn as the character is told it.
io::D2rOutfit D2rOutfitOf(const D2rWardrobeCatalog& catalog, i32 cls, const D2rWorn& worn);

std::string D2rWords(const D2rWorn& worn);
/// @p words over @p from. What names nothing is @p issues.
D2rWorn D2rParseWords(const D2rWardrobeCatalog& catalog, i32 cls, std::string_view words,
                      std::vector<std::string>* issues = nullptr, const D2rWorn& from = {});

} // namespace whiteout::flakes

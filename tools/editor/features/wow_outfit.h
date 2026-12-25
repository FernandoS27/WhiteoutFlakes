#pragma once

// ============================================================================
// The rules of a World of Warcraft outfit: what goes in which hand, where a
// weapon hangs, the clip the weapons ask for, and the outfit as words.
//
//   race:nightelf,body:2,class:druid,option9:3817,head:i249952/1,chest:86331,
//   mainhand:Gorehowl,mainhand_enchant:5862,sheathed,sheathe:side
//   race:troll,class:druid,form:bear,option901:10058
//
// A place goes by the game's word for it (kWowGlyphs), an item by the number of
// its look in the game's own outfit text, by `i` and the item's number with a
// version after a stroke, or by its name. `set:<number or name>` puts a whole
// set on, `bare` takes everything off, and `none` empties a place. The game's
// own text, `/customset v1 …`, is read whole wherever it stands. Device-free.
// ============================================================================

#include "documents/wow_wardrobe_state.h"
#include "features/wow_wardrobe_catalog.h"
#include "io/wow/chr_customization_table.h"

#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

/// The places as the game's window has them.
inline constexpr std::array<i32, 13> kWowSlotOrder = {0, 1, 9, 3, 2, 10, 7, 8, 4, 5, 6, kWowMainHand, kWowOffHand};

/// Wear @p wearer at @p place, 0 for nothing. A two-hander and the other hand's
/// empty each other, but for a warrior's axes, maces and swords.
void WowPutOn(const WowWardrobeCatalog& catalog, WowWorn& worn, i32 place, u32 wearer);
/// Its pieces, each at its place, and the rest stays. Weapons, the shirt and
/// the tabard are the set's only without @p leaveOthers.
void WowPutOn(const WowWardrobeCatalog& catalog, WowWorn& worn, const io::wow::ItemSet& set, bool leaveOthers);
/// Everything off; the body stays.
void WowUndress(WowWorn& worn);

/// @p worn as the character is dressed in it, less the places of @p barred, a
/// bit each: what its race shows nothing on.
io::wow::CharacterOutfit WowOutfitOf(const WowWardrobeCatalog& catalog, const WowWorn& worn, u32 barred = 0);

/// Which weapon of @ref io::wow::CharacterOutfit::held is the one of @p hand: a
/// bow is the main hand's and held in the left.
usize WowHeldAt(const WowWardrobeCatalog& catalog, const WowWorn& worn, i32 hand);

/// The AnimationData id a character with these weapons stands in.
u16 WowReadyAnimation(const WowWardrobeCatalog& catalog, const WowWorn& worn);

/// Make @p choice the one of @p option of @p body, or leave it to the others
/// with 0. One that shows anyway is not kept: a body nobody changed has none.
/// One that does not go with the others is, and shows once it does.
void WowChoose(WowWorn& worn, const io::wow::ChrModelInfo& body, const io::wow::CustomizationOption& option,
               u32 choice, i32 raceBit = -1);
/// The choice of @p option that was made, or null.
const io::wow::CustomizationChoice* WowMadeOf(const WowWorn& worn, const io::wow::CustomizationOption& option);
/// An option's name without the remark the tables have after it.
std::string_view WowPlainName(std::string_view name);

// ---- As text ----

/// Whose body it is.
struct WowWho {
    u32 race = 0; ///< A ChrRaces id
    u32 sex = 0;  ///< 0 for Body 1
    std::string form; ///< A word of the wardrobe's; empty for the first body.
    bool operator==(const WowWho&) const = default;
};

/// What an outfit's options are of: the body and what a druid has turned into,
/// null for none, and the race that has some to itself.
struct WowBodies {
    const io::wow::ChrModelInfo* body = nullptr;
    const io::wow::ChrModelInfo* animal = nullptr;
    i32 raceBit = -1;
};

// ---- A druid's animals ----

inline constexpr u32 kWowDruid = 11;
/// The SpellShapeshiftForm @p word is, 0 for none, and back.
u32 WowFormOf(std::string_view word);
std::string WowFormWord(u32 form);

std::string WowWords(const WowWardrobeCatalog& catalog, const WowWho& who, const WowWorn& worn,
                     const WowBodies& bodies);
/// The body @p words name, over @p from.
WowWho WowWhoOf(const WowWardrobeCatalog& catalog, std::string_view words, std::vector<std::string>* issues,
                const WowWho& from);
/// All else of @p words over @p from, on @p bodies. What names nothing is @p issues.
WowWorn WowParseWords(const WowWardrobeCatalog& catalog, std::string_view words, const WowBodies& bodies,
                      std::vector<std::string>* issues, const WowWorn& from);

/// The outfit as the game copies one: `/customset v1 ` and 17 numbers.
std::string WowGameText(const WowWardrobeCatalog& catalog, const WowWorn& worn);
/// Whether there is one in @p text, which then is @p worn's.
bool WowReadGameText(const WowWardrobeCatalog& catalog, std::string_view text, WowWorn& worn,
                     std::vector<std::string>* issues);

} // namespace whiteout::flakes

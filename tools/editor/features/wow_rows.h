#pragma once

// ============================================================================
// The World of Warcraft wardrobe's rows (features/wardrobe.h) off its catalogue
// and the character tables: looks, versions, sets, races, the body's choices
// and the menus that narrow a list. Plain values in, plain values out; what is
// on screen is features/wow_wardrobe.cpp's.
// ============================================================================

#include "features/wow_outfit.h"
#include "features/wow_wardrobe.h"
#include "features/wow_wardrobe_catalog.h"
#include "io/wow/chr_customization_table.h"

#include <array>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

// ---- Looks ----

/// What a long list shows of @p wearer; @ref WowTell says the rest.
Wardrobe::Cell WowCellOf(const WowWardrobeCatalog& catalog, const WowWardrobeCatalog::Wearer& wearer);
void WowTell(const WowWardrobeCatalog& catalog, Wardrobe::Cell& cell);
/// A version of a shape or a set: its name, else @p number, and its colours.
Wardrobe::Cell WowVersionCell(const WowWardrobeCatalog& catalog, const WowWardrobeCatalog::Wearer& wearer,
                              usize number);
Wardrobe::Cell WowEnchantCell(const io::wow::EnchantLook& enchant);

/// The catalog keys of the looks' kinds, WowWardrobeCatalog::Kind's.
extern const std::array<const char*, WowWardrobeCatalog::kKinds> kWowKindKeys;
/// Those of the places' names, by their number.
extern const std::array<const char*, kWowPlaces> kWowPlaceKeys;

// ---- The menus over a list ----

enum : i32 { kWowFilterKind, kWowFilterClass, kWowFilterExpansion, kWowFilterSmall };
/// Those of @p place, or of the sets for Wardrobe::kSets, as @p state has them.
/// @p weapons are the kinds of weapon there are for a hand.
std::vector<Wardrobe::Filter> WowFilters(const WowWardrobeCatalog& catalog, const WowWardrobeState& state, i32 place,
                                         std::span<const u8> weapons);
void WowSetFilter(const WowWardrobeCatalog& catalog, WowWardrobeState& state, i32 place, std::span<const u8> weapons,
                  i32 filter, i32 value);
/// What they ask of the list at @p place.
WowWardrobeCatalog::Query WowQueryOf(const WowWardrobeCatalog& catalog, const WowWardrobeState& state, i32 place);

// ---- Sets ----

std::vector<Wardrobe::SetEntry> WowSetEntries(const WowWardrobeCatalog& catalog, const WowWardrobeState& state,
                                              std::string_view search);
const io::wow::ItemSet* WowSetById(const WowWardrobeCatalog& catalog, u32 id);
std::string WowSetName(const WowWardrobeCatalog& catalog, const io::wow::ItemSet& set);
std::vector<Wardrobe::SetPiece> WowSetPieces(const WowWardrobeCatalog& catalog, const io::wow::ItemSet& set,
                                             const WowWorn& worn);
/// Of the sets with the look at @p place the one most of which is worn; null
/// where it is of none.
const io::wow::ItemSet* WowSetAt(const WowWardrobeCatalog& catalog, const WowWorn& worn, i32 place);

// ---- Bodies ----

/// Whose body a model is: the race a player picks, and whether it is that
/// race's other form.
struct WowBodyOf {
    const io::wow::RosterRace* race = nullptr;
    bool second = false;
};
WowBodyOf WowRaceOfBody(const io::wow::CharacterRoster& roster, const io::wow::ChrCustomizationTable& tables,
                        const io::wow::ChrModelInfo& body);
/// The model of @p race's body, the other form's for @p second; the one there
/// is where @p sex has none of its own.
const io::wow::ChrModelInfo* WowBodyFor(const io::wow::CharacterRoster& roster,
                                        const io::wow::ChrCustomizationTable& tables, u32 race, u32 sex, bool second);
std::vector<WowWardrobe::RaceRow> WowRaces(const WowWardrobeCatalog& catalog,
                                           const io::wow::ChrCustomizationTable& tables, u32 sex);
/// What the other form of @p race is called, and its word.
WowWardrobe::FormRow WowOtherForm(const WowWardrobeCatalog& catalog, const io::wow::RosterRace& race, u32 sex);
/// Everything a @p classId of @p race can be, itself first; none where that is all.
std::vector<WowWardrobe::FormRow> WowForms(const WowWardrobeCatalog& catalog,
                                           const io::wow::ChrCustomizationTable& tables,
                                           const io::wow::RosterRace& race, u32 sex, u32 classId);

/// The choices of @p option @p worn's class and the race of @p raceBit may make
/// beside the @p shown ones, in the tables' order.
std::vector<const io::wow::CustomizationChoice*> WowOffered(const io::wow::CustomizationOption& option,
                                                            const WowWorn& worn, i32 raceBit,
                                                            std::span<const u32> shown);
/// The body's options with something to pick, group by group.
std::vector<WowWardrobe::BodyOption> WowBodyOptions(const io::wow::CharacterRoster& roster,
                                                    const io::wow::ChrModelInfo& body, const WowWorn& worn,
                                                    i32 raceBit);
/// The looks of the druid's @p form, and what there is to choose of the one
/// that shows.
std::vector<WowWardrobe::BodyOption> WowFormOptions(const io::wow::CharacterRoster& roster,
                                                    const io::wow::ChrModelInfo& animal, u32 form,
                                                    const WowWorn& worn, i32 raceBit);
std::vector<WowWardrobe::Group> WowGroups(const WowWardrobeCatalog& catalog,
                                          std::span<const WowWardrobe::BodyOption> options);
/// @p worn on another body, of the race of @p raceBit: a choice both have stays,
/// by its name or its place.
/// What was chosen of any other body, a druid's bear, stays as it is.
WowWorn WowCarriedOver(const WowWorn& worn, const io::wow::ChrModelInfo& from, const io::wow::ChrModelInfo& to,
                       i32 raceBit);
/// Any choice of each option there is something to pick of, that go together.
void WowRollBody(WowWorn& worn, const io::wow::ChrModelInfo& body, i32 raceBit, std::mt19937& dice);
/// Without the choices its class may not have.
void WowDropBarred(WowWorn& worn, const io::wow::ChrModelInfo& body);

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// The rules of a Diablo III outfit: what goes in which hand, the stance the
// weapons ask for, and the outfit as words.
//
//   head:Unique_Helm_001,head_dye:7,righthand:x1_flail1H_norm_base_01,sheathed,
//   stance:one_hand,hair:Hair_HLM1,extra:MonkM_decap_geo
//
// A slot goes by its command-line name (d3_visual_slots.h), an item by its
// record's name, or its Actor's where it has no record. Alone, an item goes
// where it fits. `bare` takes everything off, `set:<key or name>` puts a whole
// set on, `dye:<number or name>` dyes all that takes one, and `none` empties a
// slot. Device-free.
// ============================================================================

#include "documents/d3_wardrobe_state.h"
#include "features/d3_wardrobe_catalog.h"
#include "io/d3/d3_cosmetics.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

/// The slots head to foot, then the right hand and the left, the wings and the
/// pennant.
inline constexpr std::array<i32, io::kD3WornSlots> kD3SlotOrder = {0, 6, 1, 3, 7, 2, 4, 5, io::kD3WingsSlot,
                                                                   io::kD3PennantSlot};
constexpr bool IsD3Hand(i32 slot) {
    return slot == 4 || slot == 5;
}
constexpr bool TakesD3Dye(i32 slot) {
    return slot >= 0 && slot < 8 && !IsD3Hand(slot);
}

/// Wear the item of gbid @p item, 0 for nothing. A two-hander and the other
/// hand's empty each other, but for a bow's quiver and a Crusader's shield.
void D3PutOn(const D3WardrobeCatalog& catalog, D3WardrobeCatalog::PlayerClass cls, D3Worn& worn, i32 slot, u32 item);
/// Its pieces, each in its slot; the other slots keep what they have.
void D3PutOn(const D3WardrobeCatalog& catalog, D3WardrobeCatalog::PlayerClass cls, D3Worn& worn,
             const D3WardrobeCatalog::Set& set);
/// Give everything worn that takes a dye @p dye.
void D3DyeAll(D3Worn& worn, i32 dye);

/// The stance @p worn stands in, -1 for the core clips.
i32 D3StanceOf(const D3WardrobeCatalog& catalog, D3WardrobeCatalog::PlayerClass cls, const D3Worn& worn);
/// What the words call stance @p weaponClass.
std::string_view D3StanceWord(i32 weaponClass);

std::string D3Words(const D3WardrobeCatalog& catalog, const D3Worn& worn);
/// @p words over @p from. What names nothing is @p issues.
D3Worn D3ParseWords(const D3WardrobeCatalog& catalog, D3WardrobeCatalog::PlayerClass cls, std::string_view words,
                    std::vector<std::string>* issues = nullptr, const D3Worn& from = {});

} // namespace whiteout::flakes

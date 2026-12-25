#pragma once

// ============================================================================
// Diablo III's wings and pennants. The client's tables have no items for them
// but some nameless tests: each is an effect group, `cos_wings_bat_02_master.efg`,
// and a name in Items.stl, `Cosmetic_Wings_bat_02`, which go together here.
//
// The group picks by class and then by gender, and what it plays is a system
// that spawns one Actor on a hardpoint and keeps it there: all 1,260 of the
// install do that and nothing else. So one is worn as a helm is, a model of its
// own on the character.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/sno/d3/native/character.h>

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace whiteout::flakes::io {

class D3SnoCache;
namespace d3n = ::whiteout::sno::d3::native;

/// Where they are worn, past the eight of `EVisualSlot`: the engine keeps all
/// its cosmetics under one.
inline constexpr i32 kD3WingsSlot = 8, kD3PennantSlot = 9;
/// Every slot an outfit has.
inline constexpr usize kD3WornSlots = 10;
constexpr bool IsD3Cosmetic(i32 slot) {
    return slot == kD3WingsSlot || slot == kD3PennantSlot;
}

struct D3Cosmetic {
    i32 slot = kD3WingsSlot;
    std::string_view group;   ///< Its effect group's name without `_master`
    std::string_view nameKey; ///< In Items.stl
    std::string_view icon;    ///< An atlas frame's name; empty where the game has none
};
/// Those the retail install has, a kind of wing after another.
std::span<const D3Cosmetic> D3Cosmetics();
/// The storage's path of @p cosmetic's effect group.
std::string D3CosmeticPath(const D3Cosmetic& cosmetic);

struct D3CosmeticModel {
    i32 snoActor = -1;
    std::string hardpoint;
    f32 scale = 1.0f;
};
/// What @p effectGroup hangs on that character; nothing when it spawns no Actor.
std::optional<D3CosmeticModel> ResolveD3Cosmetic(i32 effectGroup, d3n::PlayerClass cls, d3n::Gender gender,
                                                 D3SnoCache& cache);

} // namespace whiteout::flakes::io

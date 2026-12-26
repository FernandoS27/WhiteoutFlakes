#pragma once

// What the file name of a spell's effect says: `cfx_mage_pyroblast_missile_blue02`
// is a mage's, called `pyroblast`, flies, is blue and is the second of its kind.

#include "whiteout/flakes/types.h"

#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io::wow::smart {

/// What an effect does in its spell.
enum class EffectRole : u32 { None, Precast, Cast, Missile, Impact, Aura, Area, Channel, Beam, Object, Count };
/// @brief `missile`, for a note.
std::string_view RoleWord(EffectRole role);
/// @brief Its folder, `Missiles`.
std::string_view RoleFolder(EffectRole role);

struct EffectName {
    std::string_view stem;
    std::string_view plain; ///< The stem without the mark in front, `7fx_`.
    /// The expansion the number in front stands for, `7fx_`: 6 for it. 0 without one.
    u32 expansion = 0;
    u32 forClass = 0; ///< Its id in ChrClasses.
    std::vector<std::string_view> core; ///< What it is called, and often whose it is.
    EffectRole role = EffectRole::None;
    std::string_view place; ///< Where on the body: `hand`.
    std::string_view race;  ///< `Dwarf F`: one of the copies for each race.
    std::vector<std::string_view> colours, qualities;
    std::string number;
    bool ofHits = false; ///< `ifx_`: what a weapon's hit throws up.
    bool isTest = false;

    /// @brief What sets it apart from its row's others: `missile, blue, 2`.
    std::string Variant(bool withRole) const;
    /// @brief Whether it is plainer than @p other, and so what a row opens with.
    bool PlainerThan(const EffectName& other) const;
};

EffectName ReadEffectName(std::string_view stem);

/// @brief The id in ChrClasses that @p word means, `dk`, or 0.
u32 ClassOfWord(std::string_view word);
/// @brief The covenant or system of @p word, `nightfae`; empty for others.
std::string_view CovenantOfWord(std::string_view word);

} // namespace whiteout::flakes::io::wow::smart

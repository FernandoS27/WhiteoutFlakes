#pragma once

// ============================================================================
// Which of a character's 28 stances its weapons ask for: `GetWeaponClassForAnim`
// (retail 0xABD8B0, with 0xAEE7A0 and 0xABFD10). The number is a map of the anim
// set's (io::D3ModelAdapter::SetWeaponClass), each a full or a partial list of
// clips that stand in for the core ones.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/sno/d3/native/character.h>

#include <string_view>

namespace whiteout::flakes::io {

inline constexpr i32 kD3WeaponClasses = 28;

/// What a hand holds, as the rule asks of it.
struct D3Held {
    bool any = false;
    i32 holdType = -1;     ///< Tag 0x10081 of its Actor
    std::string_view type; ///< Its type's name without a class
};

/// -1 for the core clips alone: nothing in hand that has a stance.
i32 D3WeaponClassFor(::whiteout::sno::d3::native::PlayerClass cls, const D3Held& right, const D3Held& left);

} // namespace whiteout::flakes::io

#pragma once

// ============================================================================
// The wardrobe's rows made of the catalogue for one player or mount, and the
// outfits it makes up itself: an iconic look, a random one. Device-free
// (features/d4_wardrobe.cpp puts them on screen).
// ============================================================================

#include "features/d4_wardrobe.h"
#include "features/d4_wardrobe_catalog.h"
#include "io/d4/d4_player.h"

#include <whiteout/sno/d4/player.h>

#include <optional>
#include <random>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {
class D4Animation;
}

namespace whiteout::flakes {

/// Who the rows are for.
struct D4Wearer {
    const sno::d4::Game& game;
    const sno::d4::Actor& actor;
    /// Null until it is read: a cell then goes by its file alone.
    const D4WardrobeCatalog* catalog = nullptr;

    bool Female() const;
};

/// What @p outfit wears at body slot @p slot; null when it is no slot of ours.
i32* D4ItemAt(io::D4PlayerDesc& outfit, i32 slot);
i32 D4ItemAt(const io::D4PlayerDesc& outfit, i32 slot);
/// The entry of @p outfit's body that @p body names.
i32& D4BodyAt(io::D4PlayerDesc& outfit, D4Wardrobe::Body body);

/// The body slots @p actor dresses, in the wardrobe's order.
std::vector<i32> D4SlotsOf(const sno::d4::Actor& actor);
/// The game's icon for @p slot with nothing in it.
u32 D4SlotGlyph(i32 slot);
/// What an outfit's words call it (io::D4PlayerDesc::Parse).
const char* D4SlotWord(i32 slot);

D4Wardrobe::Cell D4ItemCell(const D4Wearer& who, i32 item);
D4Wardrobe::Cell D4DyeCell(const D4Wearer& who, i32 dye);
/// A character of the game's own by its hair, its hair's colour and its skin's.
D4Wardrobe::Cell D4IconicCell(const D4Wearer& who, const sno::d4::IconicLook& look);
std::vector<D4WardrobeCatalog::Look> D4LooksAt(const D4Wearer& who, i32 slot);
std::vector<D4Wardrobe::Cell> D4LookCells(const D4Wearer& who, i32 slot, std::string_view search, u32 origins);
std::vector<D4Wardrobe::Cell> D4BodyCells(const D4Wearer& who, D4Wardrobe::Body body);

/// @brief Put @p item in @p slot of @p outfit: a two-hander takes the other
///        hand's place, and a weapon's set is the one in hand.
void D4PutOn(const D4Wearer& who, io::D4PlayerDesc& outfit, i32 slot, i32 item);

/// @brief @p look, body and outfit; a druid stays in @p form.
io::D4PlayerDesc D4IconicOutfit(const D4Wearer& who, const sno::d4::IconicLook& look, io::D4Form form);
/// @brief Another body, a set or a mix of looks, and a weapon, out of what
///        @p who may have; as the game's own creation offers the body.
io::D4PlayerDesc D4RandomOutfit(const D4Wearer& who, std::mt19937& rng, io::D4Form form);

/// @brief The weapon class the game's anim sets go by for a pair of hands, of
///        the two weapons' own (`eWeaponClass`, -1 for an empty hand).
i32 D4StanceClass(i32 mainHand, i32 offHand);
/// @brief The idle of @p who's `*_ui_wardrobe` anim set for what @p outfit has
///        in hand, among @p clips' sequences; -1 when no set serves it.
i32 D4StandSequence(const D4Wearer& who, const io::D4PlayerDesc& outfit, const io::D4Animation& clips);

} // namespace whiteout::flakes

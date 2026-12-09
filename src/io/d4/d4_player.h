#pragma once

// ============================================================================
// D4 player assembly (D4_SUPPORT_PLAN.md P8.2, design §3.6).
//
// Which appearances a player draws, and which of their sub-objects show with
// what material and dye, in the game's order:
//   1. parts: the actor's appearance, then each set appearance whose name infos
//      the state asks for (`ActorGfx_LoadSetPiecesForSlotStyle` 0x140F54B40);
//   2. each body slot's pieces at its item's style, else at style 0, logging
//      the game's "missing component(s)" (`ActorGfx_ShowSlotStyle` 0x140F512A0);
//   3. hair, beard, head, stubble shell, jewellery, eyes and mouth by the
//      customisation and the helm's hair state, and skin pieces in the face's
//      persona material (`ActorGfx_RefreshCustomizationVisibility` 0x140F59450);
//   4. drawn: visible in the look, and type 0 or shown
//      (`ActorGfx_RebuildRenderList` 0x140F58120);
//   5. each hand's weapon on its hardpoint (`Item_GetAttachHardpoint`
//      0x1416BDF40), moved by the worn items' offsets
//      (`ApplyItemHardpointOffsets` 0x140B27D50).
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/sno/d4/appearance.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::sno::d4 {
class Game;
struct Actor;
struct ItemTier;
struct PlayerClass;
} // namespace whiteout::sno::d4

namespace whiteout::flakes::io {

/// The body slots that dress the body, in the game's slot-table order
/// (0x14337AE10).
enum class D4Slot : u8 { Chest, Legs, Gloves, Boots, Helm, MountBody };
inline constexpr usize kD4Slots = 6;

/// "trs", "leg", "glv", "bts", "hlm", "bdy".
const char* D4SlotCode(D4Slot slot);
/// The `eBodySlot` an item type lists for it: 8, 17, 16, 18, 7, 30.
i32 D4BodySlot(D4Slot slot);
/// The slot an item type's body slot dresses; nullopt for any other.
std::optional<D4Slot> D4SlotOfBodySlot(i32 bodySlot);

/// What a player wears. Every id is a SNO, -1 for none.
struct D4PlayerDesc {
    struct Slot {
        i32 item = -1;
        i32 dye = -1;
        bool operator==(const Slot&) const = default;
    };
    std::array<Slot, kD4Slots> slots{};
    /// Face, HairStyle, FacialHair and Jewelry entries.
    i32 face = -1, hairStyle = -1, facialHair = -1, jewelry = -1;
    Slot mainHand, offHand;
    bool sheathed = false;
    /// An NPC's generated look (`tGeneratedLooks`), from 0.
    i32 npcLook = 0;

    bool operator==(const D4PlayerDesc&) const = default;

    /// @brief A plain actor as it opens: every slot empty, the first Face and
    ///        HairStyle its class may use, no beard and no jewellery.
    static D4PlayerDesc Bare(const sno::d4::Game& game, const sno::d4::Actor& actor);
    /// @brief @ref Bare in one of the class's `arItemTiers`, its dye on every
    ///        slot; a two-handed weapon when the tier has no one-handed one.
    static D4PlayerDesc Tier(const sno::d4::Game& game, const sno::d4::Actor& actor, const sno::d4::ItemTier& tier);
    /// @brief An outfit from text, comma-separated words over @ref Bare:
    ///        `tier:<n>` (the class's `arItemTiers`, from 0), `look:<n>` (an
    ///        NPC's generated look), `dye:<Dye>` (every worn armour slot),
    ///        `sheathed`, or an item's name, worn in the slot its type dresses
    ///        (a weapon in the main hand, then the off hand). A word that names
    ///        nothing is an issue.
    static D4PlayerDesc Parse(const sno::d4::Game& game, const sno::d4::Actor& actor, std::string_view spec,
                              std::vector<std::string>* issues = nullptr);
};

/// What a dressed actor draws.
struct D4Assembly {
    struct Part {
        i32 snoId = -1;
        sno::d4::Appearance appearance;
        size_t look = 0;
    };
    /// [0] the actor's own appearance, then the set appearances loaded.
    std::vector<Part> parts;

    /// One drawn LOD-0 sub-object.
    struct Piece {
        u32 part = 0;
        u32 chunk = 0;
        u32 subObject = 0;
        i32 material = -1;    ///< Its SOA's, the persona's for a skin piece, the shell's for a stubble shell
        i32 effectGroup = -1; ///< Its SOA's
        i32 dye = -1;         ///< Its slot's
        i32 slot = -1;        ///< D4Slot, -1 when no slot showed it
    };
    std::vector<Piece> pieces;

    /// The slots that fell back to style 0, as the game logs them
    /// ("slot:trs style:196").
    std::vector<std::string> missing;
    /// The slots whose style showed no piece, fallback included.
    std::vector<D4Slot> empty;

    /// A weapon in hand or sheathed.
    struct Attachment {
        i32 actor = -1;     ///< The item's actor, or the class's visual for it
        u32 hardpoint = 0;  ///< The player's hardpoint it rides
        bool offHand = false;
        /// The worn items' offsets on that hardpoint, applied in order.
        std::vector<sno::d4::Prs> offsets;
    };
    std::vector<Attachment> attachments;
};

/// @brief Whether @p actor is dressed from a desc: a player, or a mount by
///        its body slot alone.
bool IsD4Dressed(const sno::d4::Actor& actor);

/// @brief @p actor in @p desc; nullopt, with an issue, when its appearance
///        does not read.
std::optional<D4Assembly> AssembleD4Player(const sno::d4::Game& game, const sno::d4::Actor& actor,
                                           const D4PlayerDesc& desc, std::vector<std::string>* issues = nullptr);

/// @brief The PlayerClass whose actors include @p actor; nullopt for any other.
std::optional<sno::d4::PlayerClass> D4ClassOf(const sno::d4::Game& game, const sno::d4::Actor& actor);

/// @brief Whether @p actor is built from an NPC component set.
bool IsD4Npc(const sno::d4::Actor& actor);

/// @brief An NPC in generated look @p look, or each component type's first
///        where it has none (`ActorGfx_ApplyNPCComponents` 0x140F57540):
///        the set's appearances that carry a chosen component, each piece of
///        its type's component shown in its dye, a conditional one replacing
///        its kind while another type wears the component it names.
std::optional<D4Assembly> AssembleD4Npc(const sno::d4::Game& game, const sno::d4::Actor& actor, i32 look = 0,
                                        std::vector<std::string>* issues = nullptr);

} // namespace whiteout::flakes::io

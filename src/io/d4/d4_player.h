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
//      (`ActorGfx_RebuildRenderList` 0x140F58120), and for a druid shown in
//      its form (sub_141716540, which the draw calls at 0x140E72401);
//   5. each equipment slot's item on its hardpoint (`Item_GetAttachHardpoint`
//      0x1416BDF40), the set in hand drawn and the others stowed
//      (`ActorGfx_EquipWeaponVisual` 0x140B28A80), moved by the worn items'
//      offsets (`ApplyItemHardpointOffsets` 0x140B27D50).
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/sno/d4/appearance.h>

#include <array>
#include <memory>
#include <optional>
#include <span>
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
/// @brief Its name in an outfit's words.
const char* D4SlotName(D4Slot slot);

/// What hangs off a hand or the body, by the game's equipment slots: its
/// `eBodySlot`s 10, 9, 11, 12, 13, 14, 15, 22 and 31 (sub_1416BDC80).
enum class D4Arm : u8 { MainHand, OffHand, Bludgeoning, Slashing, Ranged, DualMain, DualOff, Back, Trophy };
inline constexpr usize kD4Arms = 9;
/// "main", "off", "bludgeoning", "slashing", "ranged", "dual_main", "dual_off", "back", "trophy".
const char* D4ArmName(D4Arm arm);
i32 D4BodySlot(D4Arm arm);
/// @brief Those @p actor has, in the game's order (sub_140B2A260): two
///        two-handers and a pair for a barbarian, a bow and a pair for a
///        rogue, two hands for any other class, each with the back; a mount's
///        trophy.
std::span<const D4Arm> D4ArmsOf(const sno::d4::Actor& actor);

/// A druid's shapeshift form, by the game's numbers (the actor's form state,
/// which `CBActor [62].x` carries).
enum class D4Form : u8 { Human, Werebear, Werewolf };
inline constexpr usize kD4Forms = 3;
/// Whether @p actor is a druid (PlayerClass 1), the one class with forms.
bool IsD4Druid(const sno::d4::Actor& actor);
/// "human", "werebear", "werewolf".
const char* D4FormName(D4Form form);
/// The weapon class whose anim sets play @p form: the druid's beast sets list
/// 23 and 24, its unarmed ones 0.
i32 D4FormWeaponClass(D4Form form);
/// @brief Whether a piece shows in form @p form changing from @p from (equal
///        at rest), by its look's `dwFlags` and whether its name info's type
///        is not 0 (sub_141716540: 0x20000 human only, 0x40000 the bear's,
///        0x80000 the wolf's, 0x100000 only during a change).
bool D4FormShows(D4Form form, D4Form from, u32 lookFlags, bool notBody);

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
    /// By D4Arm; they take no dye.
    std::array<i32, kD4Arms> arms{-1, -1, -1, -1, -1, -1, -1, -1, -1};
    /// The slot whose weapon is in hand, for a class that carries more than one
    /// set (@ref InHand); a pair is its first.
    D4Arm drawn = D4Arm::MainHand;
    bool sheathed = false;
    /// The helm is worn and not shown.
    bool hideHelm = false;
    /// The body's colours; -1 leaves the game's fallback. The skin is a place
    /// in the actor's `arSkinColors`, the others are HairColor, EyeColor,
    /// MarkingShape, MarkingColor (-1: the shape's own) and Makeup entries.
    i32 skin = -1, hairColor = -1, eyeColor = -1, marking = -1, markingColor = -1, makeup = -1;
    /// An NPC's generated look (`tGeneratedLooks`), from 0.
    i32 npcLook = 0;
    /// A druid's form; every other class stays human.
    D4Form form = D4Form::Human;

    bool operator==(const D4PlayerDesc&) const = default;

    i32 Arm(D4Arm arm) const {
        return arms[static_cast<usize>(arm)];
    }
    /// @brief Whether @p o differs from this in colours alone: the slots' dyes
    ///        and the body's. The same meshes draw either.
    bool SameShape(const D4PlayerDesc& o) const;
    /// @brief The slot whose weapon @p actor holds: @ref drawn when something
    ///        is in it, else its first weapon slot that has one.
    D4Arm InHand(const sno::d4::Actor& actor) const;
    /// @brief Put on @p item where its type goes on @p actor: the body slot it
    ///        dresses, else the first empty equipment slot its type lists (the
    ///        last of them when none is), else a hand. The slot when it is one
    ///        of @ref arms. False for an item nothing wears.
    bool Wear(const sno::d4::Game& game, const sno::d4::Actor& actor, i32 item, std::optional<D4Arm>* arm = nullptr);

    /// @brief A plain actor as it opens: every slot empty, the first Face and
    ///        HairStyle its class may use, no beard and no jewellery.
    static D4PlayerDesc Bare(const sno::d4::Game& game, const sno::d4::Actor& actor);
    /// @brief @ref Bare in one of the class's `arItemTiers`, its dye on every
    ///        slot; a two-handed weapon when the tier has no one-handed one.
    static D4PlayerDesc Tier(const sno::d4::Game& game, const sno::d4::Actor& actor, const sno::d4::ItemTier& tier);
    /// @brief An outfit from text, comma-separated words over @p over, else
    ///        over @ref Bare: `bare`, `tier:<n>` (the class's `arItemTiers`,
    ///        from 0), `look:<n>` (an NPC's generated look), `dye:<Dye>` (every
    ///        worn armour slot), `sheathed`, `unsheathed`, `hide_helm`,
    ///        `show_helm`, `form:<human|werebear|werewolf>` (a druid's),
    ///        `face:`, `hair:`, `beard:`, `jewelry:`, `hair_color:`, `eyes:`,
    ///        `marking:`, `marking_color:` and `makeup:` with an entry's name or
    ///        `none`, `skin:<n>` (from 0) or `skin:none`, `<slot>:<item>` and
    ///        `<slot>_dye:<Dye>` (helm, chest, gloves, legs, boots, barding),
    ///        `<D4ArmName>:<item>`, `draw:<D4ArmName>` (the set in hand), or an
    ///        item's name, put on by @ref Wear. The first weapon named is the
    ///        one in hand. A word that names nothing is an issue.
    static D4PlayerDesc Parse(const sno::d4::Game& game, const sno::d4::Actor& actor, std::string_view spec,
                              std::vector<std::string>* issues = nullptr, const D4PlayerDesc* over = nullptr);
    /// @brief The same on the actor of a storage path, `base:meta\Actor\barbarianM.acr`;
    ///        null, with an issue, when that is none.
    static std::shared_ptr<const D4PlayerDesc> ParseFor(const sno::d4::Game& game, std::string_view actorPath,
                                                        std::string_view spec,
                                                        std::vector<std::string>* issues = nullptr);
    /// @brief The words @ref Parse makes this outfit of on @p actor.
    std::string Words(const sno::d4::Game& game, const sno::d4::Actor& actor) const;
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
    /// The form it was dressed in: a druid's, else Human.
    D4Form form = D4Form::Human;

    /// One drawn LOD-0 sub-object.
    struct Piece {
        u32 part = 0;
        u32 chunk = 0;
        u32 subObject = 0;
        /// Its SOA's, the persona's for a skin piece, the shell's for a stubble
        /// shell; -1 for a cloth's simulated mesh, which draws nothing.
        i32 material = -1;
        i32 effectGroup = -1; ///< Its SOA's
        i32 dye = -1;         ///< Its slot's
        i32 slot = -1;        ///< D4Slot, -1 when no slot showed it
        i32 cloth = -1;       ///< Its SOA's Cloth SNO
        u32 lookFlags = 0;    ///< Its SOA's dwFlags
    };
    std::vector<Piece> pieces;

    /// The slots that fell back to style 0, as the game logs them
    /// ("slot:trs style:196").
    std::vector<std::string> missing;
    /// The slots whose style showed no piece, fallback included.
    std::vector<D4Slot> empty;

    /// A weapon in hand or stowed, a back item or a trophy.
    struct Attachment {
        i32 actor = -1;     ///< The item's actor, or the class's visual for it
        u32 hardpoint = 0;  ///< The wearer's hardpoint it rides
        D4Arm arm = D4Arm::MainHand;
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

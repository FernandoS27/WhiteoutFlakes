#pragma once

// ============================================================================
// What a Diablo IV player or mount on screen wears (D4_SUPPORT_PLAN.md P8.7):
// an item and a dye per body slot, the weapons and whether they are sheathed,
// the face, hair, beard and jewellery, the class's ready-made outfits, and
// whole outfits saved by name in `d4_outfits.ini`; and which generated look
// an NPC built of components wears.
//
// The outfit is kept per actor in the install's D4AssetCache; a change sets it
// there and reloads the model, which reads it back. Addressed through the
// focus actor. Abstract so a build without Diablo IV has no implementation to
// link: MakeD4Wardrobe returns null there.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes {

class DocumentLoader;
class DocumentManager;

class D4Wardrobe {
public:
    virtual ~D4Wardrobe() = default;

    /// The rows' ids: io::D4Slot's, then the two hands.
    static constexpr i32 kChest = 0;
    static constexpr i32 kLegs = 1;
    static constexpr i32 kGloves = 2;
    static constexpr i32 kBoots = 3;
    static constexpr i32 kHelm = 4;
    static constexpr i32 kBarding = 5;
    static constexpr i32 kMainHand = 6;
    static constexpr i32 kOffHand = 7;
    /// Customisation groups.
    enum class Look : u8 { Face, Hair, Beard, Jewelry };

    /// One choice: its SNO's name, and the SNO.
    struct Entry {
        std::string label;
        i32 snoId = -1;
    };
    struct SlotRow {
        i32 slot = 0;
        Entry item;        ///< snoId -1 when the slot is empty
        Entry dye;         ///< snoId -1 for the item's own colours
        bool dyed = false; ///< Whether the row takes a dye (armour does, weapons do not)
    };
    /// Empty unless the focus actor is a Diablo IV player or mount.
    virtual std::vector<SlotRow> Slots() const = 0;
    /// Up to @p max items row @p slot takes whose name contains @p filter
    /// (case ignored), the focus class's only.
    virtual std::vector<Entry> Items(i32 slot, std::string_view filter, usize max) = 0;
    virtual std::vector<Entry> Dyes() = 0;
    virtual void SetItem(i32 slot, i32 snoId) = 0;
    virtual void SetDye(i32 slot, i32 snoId) = 0;

    struct LookRow {
        Look look = Look::Face;
        std::vector<Entry> choices;
        i32 selected = -1; ///< A SNO, -1 for none
    };
    /// A player's; empty for a mount.
    virtual std::vector<LookRow> Looks() const = 0;
    virtual void SetLook(Look look, i32 snoId) = 0;

    virtual bool Sheathed() const = 0;
    virtual void SetSheathed(bool sheathed) = 0;

    /// A druid's form, io::D4Form's number (0 human, 1 werebear, 2 werewolf);
    /// -1 for any other actor.
    virtual i32 Form() const = 0;
    /// Kept when another outfit is worn.
    virtual void SetForm(i32 form) = 0;

    /// How many ready-made outfits (`arItemTiers`) the class has; 0 for a mount.
    virtual usize TierCount() const = 0;
    virtual void WearTier(usize tier) = 0;
    /// Every slot empty, the class's first face and hair.
    virtual void Undress() = 0;

    /// An NPC's generated looks (unnamed: the game keeps their names as
    /// hashes); 0 for anything else.
    virtual usize NpcLookCount() const = 0;
    virtual i32 NpcLook() const = 0;
    virtual void SetNpcLook(i32 look) = 0;

    /// The game's "missing component(s)" lines for what the model wears.
    virtual std::vector<std::string> Missing() const = 0;

    /// Whole outfits by name in `d4_outfits.ini` beside the viewer settings.
    virtual std::vector<std::string> PresetNames() const = 0;
    virtual bool SavePreset(std::string_view name) = 0;
    /// Unknown names are skipped. False when the preset names nothing.
    virtual bool LoadPreset(std::string_view name) = 0;

    /// The outfit the actor at @p path (a storage path or its name) opens in,
    /// from text as io::D4PlayerDesc::Parse reads it, set before it opens.
    /// False when no actor of the open install has that name; words that name
    /// nothing are @p issues.
    virtual bool DressOnOpen(std::string_view path, std::string_view outfit, std::vector<std::string>& issues) = 0;
};

/// Null without Diablo IV support.
std::unique_ptr<D4Wardrobe> MakeD4Wardrobe(renderer::RenderService& service, DocumentManager& documents,
                                           DocumentLoader& loader);

} // namespace whiteout::flakes

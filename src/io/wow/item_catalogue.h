#pragma once

// ============================================================================
// ItemCatalogue — every look an item can have, with what the game says of it.
//
// The names behind character_equipment.h's numbers, for lists and searches.
// Read once per install on a worker, joined, and only what a list needs kept:
// the tables are 90 MB, this is a few.
//
//   ItemAppearance              a look: its display, icon, place in the list
//   ItemModifiedAppearance      (item, version) → the look. Its id is what an
//                               outfit is written down with, in the game too
//   Item, ItemSparse            the item: kind, name, quality, classes
//   ItemNameDescription         "Mythic", "Season 4 Elite"
//   TransmogSet and two more    sets, their versions and their pieces; ItemSet for
//                               a client without those, Classic Era
//   TransmogIllusion, SpellItemEnchantment
//                               enchant looks
//   JournalEncounterItem, JournalEncounter, JournalInstance
//                               who drops it, and where
//
// Names are in the install's language, the only one its tables carry.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
class ProgressMonitor;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::io::wow {

/// Item.ClassID, the two a character wears.
inline constexpr u8 kItemWeapon = 2, kItemArmour = 4;
inline constexpr u8 kShieldSubclass = 6;

/// How a look is come by: ItemModifiedAppearance.TransmogSourceTypeEnum.
enum class ItemSource : u8 {
    None = 0,
    Boss = 1,
    Quest = 2,
    Vendor = 3,
    WorldDrop = 4,
    HiddenUntilCollected = 5,
    CannotCollect = 6,
    Achievement = 7,
    Profession = 8,
    NotForTransmog = 9,
    TradingPost = 10,
};

/// A piece of text in the catalogue's pool.
struct PooledText {
    u32 at = 0;
    u32 size = 0;
};

struct CatalogueItem {
    u32 id = 0;
    PooledText name;
    i32 classMask = -1; ///< A bit per class, from bit 0 for class 1; -1 is all.
    u16 description = 0; ///< ItemNameDescription id.
    u16 encounter = 0;   ///< JournalEncounter id of whoever drops it.
    u8 kind = 0;         ///< Item.ClassID.
    u8 subclass = 0;
    u8 inventoryType = 0;
    u8 sheathe = 0;
    u8 quality = 0;
    u8 expansion = 0xFF; ///< 0 is the first game; 0xFF belongs to none.
    bool named = false; ///< False: the install has no record of it, only a look.
};

/// One way to wear a look: an item in one of its versions.
struct LookWearer {
    u32 id = 0; ///< ItemModifiedAppearance id.
    u32 appearance = 0;
    u32 item = 0; ///< Index into @ref ItemCatalogue::items.
    u8 modifier = 0; ///< 0 normal, 1 heroic, 3 mythic, 4 raid finder, others.
    ItemSource source = ItemSource::None;
    u8 weaponSubclass = 0xFF; ///< Shown as this kind instead of the item's.
    u8 inventoryType = 0xFF;  ///< Likewise.
    u8 sheathe = 0;           ///< Likewise; 0 leaves the item's.
};

struct ItemLook {
    u32 id = 0; ///< ItemAppearance id.
    u32 display = 0;
    u32 icon = 0;
    i32 order = 0;  ///< The game's own order, highest first.
    u8 type = 0;    ///< DisplayType: a WornSlot below 11, above it held.
    u32 first = 0;  ///< Its run in @ref ItemCatalogue::wearers.
    u32 count = 0;
};

struct ItemSet {
    u32 id = 0;
    std::string name;
    i32 classMask = 0;
    u32 flags = 0;
    u32 group = 0;       ///< TransmogSetGroup: "The Voidspire".
    u32 description = 0; ///< ItemNameDescription id: which version it is.
    u32 parent = 0;      ///< The set this is a version of; 0 is one of its own.
    u32 expansion = 0;
    u32 patch = 0;
    i32 order = 0;
    /// ItemModifiedAppearance ids, the main piece of each slot first.
    std::vector<u32> pieces;
};

struct EnchantLook {
    u32 id = 0; ///< TransmogIllusion id.
    u32 enchantment = 0; ///< SpellItemEnchantment id, which the outfit text uses.
    u32 visual = 0;      ///< ItemVisuals id.
    u32 icon = 0;
    u32 flags = 0;
    std::string name;
};

/// A plain value: a test fills it by hand and calls @ref Index.
struct ItemCatalogue {
    std::vector<CatalogueItem> items;
    std::vector<LookWearer> wearers; ///< By appearance, then as the game lists them.
    std::vector<ItemLook> looks;     ///< By id.
    std::vector<ItemSet> sets;
    std::vector<EnchantLook> enchants;
    std::unordered_map<u32, std::string> descriptions; ///< ItemNameDescription.
    std::unordered_map<u32, std::string> setGroups;
    struct Encounter {
        std::string name;
        std::string place;
    };
    std::unordered_map<u32, Encounter> encounters;
    /// ItemSubclass names, by `ClassID * 256 + SubClassID`.
    std::unordered_map<u32, std::string> subclasses;
    /// The words of the game's own interface this uses, by their tag.
    std::unordered_map<std::string, std::string> words;
    std::string text; ///< What every @ref PooledText points into.

    /// Read and join everything. False when the install cannot give a list at
    /// all; a missing side table (sets, journal) only leaves its part empty.
    bool Load(IContentProvider& provider, ProgressMonitor* progress = nullptr);
    /// Sort the rows and link them. Load does it; so must whoever fills them.
    void Index();
    bool Loaded() const noexcept {
        return !looks.empty();
    }

    const ItemLook* Look(u32 appearance) const;
    /// The wearer with ItemModifiedAppearance id @p id, or null.
    const LookWearer* Wearer(u32 id) const;
    std::span<const LookWearer> Wearers(const ItemLook& look) const;
    const CatalogueItem& Item(const LookWearer& wearer) const {
        return items[wearer.item];
    }
    std::string_view Text(PooledText t) const {
        return std::string_view(text).substr(t.at, t.size);
    }
    PooledText Pool(std::string_view s);
    std::string_view Description(u32 id) const;
    std::string_view Word(const std::string& tag) const;
    std::string_view Subclass(u8 kind, u8 subclass) const;

private:
    std::unordered_map<u32, u32> wearerAt_;
};

/// A look nobody was meant to see: a placeholder, a test, a leftover. Told by
/// the name the makers gave it.
bool IsPlaceholderName(std::string_view name);

} // namespace whiteout::flakes::io::wow

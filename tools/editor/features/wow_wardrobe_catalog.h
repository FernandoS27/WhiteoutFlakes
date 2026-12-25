#pragma once

// ============================================================================
// What the World of Warcraft wardrobe lists of one install (specs/
// WOW_WARDROBE_MODE_DESIGN.md §4): the looks of each place, those of one shape
// together; the sets with their versions; the enchant looks; the races, the
// classes and the interface's own pictures.
//
// An outfit is written down in the numbers of the game's own outfit text,
// ItemModifiedAppearance ids ("wearers"): an item in one of its versions.
//
// Read on a worker; immutable after, so any thread may ask.
// ============================================================================

#include "io/wow/character_equipment.h"
#include "io/wow/character_roster.h"
#include "io/wow/item_catalogue.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
class ProgressMonitor;
} // namespace whiteout::flakes::io

namespace whiteout::flakes {

/// Where something is worn: io::wow::WornSlot, then the left shoulder of a
/// character whose two differ.
inline constexpr i32 kWowMainHand = 11, kWowOffHand = 12, kWowLeftShoulder = 13;
inline constexpr usize kWowPlaces = 14;
/// The word of a Dracthyr's other form, and what its portraits have after the
/// race's name.
inline constexpr const char* kWowVisage = "visage";
/// The game's words for the places, in their numbers' order, then an enchant's.
inline constexpr std::array<std::string_view, 15> kWowGlyphs = {
    "head",  "shoulders", "shirt", "chest",  "waist",    "legs",    "feet",      "wrist",
    "hands", "back",      "tabard", "mainhand", "offhand", "shoulders", "enchant"};
constexpr bool IsWowHand(i32 place) {
    return place == kWowMainHand || place == kWowOffHand;
}

class WowWardrobeCatalog {
public:
    using Items = io::wow::ItemCatalogue;
    using Wearer = io::wow::LookWearer;

    /// Null when the install cannot give a list at all.
    static std::shared_ptr<const WowWardrobeCatalog> Read(io::IContentProvider& provider,
                                                          io::ProgressMonitor* progress);
    /// Off tables that are there already: a test's.
    static std::shared_ptr<const WowWardrobeCatalog> Make(Items items,
                                                          std::shared_ptr<const io::wow::EquipmentTables> equipment,
                                                          io::wow::CharacterRoster roster);

    const Items& All() const {
        return items_;
    }
    const std::shared_ptr<const io::wow::EquipmentTables>& Equipment() const {
        return equipment_;
    }
    const io::wow::CharacterRoster& Roster() const {
        return roster_;
    }

    // ---- What a look may be, a bit each ----

    enum class Kind : u8 {
        Other, Boss, Quest, Vendor, WorldDrop, Achievement, Profession, TradingPost, NotCollected, // where from
        Common, Uncommon, Rare, Epic, Legendary, Artifact, Heirloom,                              // how good
        Placeholder,
    };
    static constexpr usize kKinds = 17;
    static constexpr u32 kSourceKinds = 0x1FF, kQualityKinds = 0xFE00;
    static Kind SourceOf(const Wearer& wearer);
    static Kind QualityOf(const io::wow::CatalogueItem& item);

    // ---- Lists ----

    struct Query {
        i32 place = 0;
        u32 classId = 0;
        bool everyClass = false; ///< Also what @ref classId may not wear.
        /// An armour or a weapon subclass, -1 for any.
        i32 subclass = -1;
        i32 expansion = -1; ///< -1 for any.
        u32 kinds = ~0u;    ///< Bits of @ref Kind.
        std::string search;
        bool operator==(const Query&) const = default;
    };
    /// Looks of one shape: one icon, one model, other colours.
    struct Shape {
        u32 wearer = 0;            ///< Who stands for it: the first that was asked for.
        std::vector<u32> versions; ///< A wearer a look, itself among them.
    };
    /// In the game's order, the newest first.
    std::vector<Shape> Shapes(const Query& query) const;
    /// Which shape @p wearer's look is of, by a number of its own.
    u32 ShapeOf(const Wearer& wearer) const {
        return shapeOf_[LookIndex(wearer)];
    }
    /// Every look of @p wearer's shape that goes there, itself among them: one
    /// of whoever wears it, in the game's order.
    std::vector<u32> Versions(const Wearer& wearer, i32 place, u32 classId, bool everyClass) const;
    /// Whether @p wearer goes on @p place at all, for @p classId.
    bool GoesOn(const Wearer& wearer, i32 place, u32 classId) const;
    /// The kinds of weapon there are for @p hand, by name.
    std::vector<u8> WeaponKinds(i32 hand) const;

    /// The kind an item is shown as, which a version may change.
    static u8 SubclassOf(const Items& items, const Wearer& wearer);
    static u8 InventoryTypeOf(const Items& items, const Wearer& wearer);
    /// How it is put away: a number of io::wow::SheathedAt's.
    static u8 SheatheOf(const Items& items, const Wearer& wearer);
    bool TwoHanded(const Wearer& wearer) const;

    std::string_view NameOf(const Wearer& wearer) const {
        return items_.Text(items_.Item(wearer).name);
    }
    /// "Mythic", "Gladiator": which version of its item or its set it is; empty
    /// where nothing says.
    std::string VersionOf(const Wearer& wearer) const;
    /// Who drops it and where; empty for what no journal has.
    std::string DropOf(const Wearer& wearer) const;
    /// A model or a picture it uses, as the files are called.
    const std::string& FileOf(const Wearer& wearer) const;
    const io::wow::ItemLook& LookOf(const Wearer& wearer) const {
        return *items_.Look(wearer.appearance);
    }
    u32 DisplayOf(u32 wearer) const;
    /// The first of an item, in the version its number alone means.
    const Wearer* OfItem(u32 itemId, i32 modifier = -1) const;
    /// By its item's name, case ignored, and without what an outfit's words
    /// part on.
    const Wearer* ByName(std::string_view name) const;

    // ---- Sets ----

    struct Set {
        /// Indices into @ref Items::sets, in the game's order.
        std::vector<u32> versions;
        i32 expansion = -1;
        std::string_view place;
        i32 classMask = 0;
        usize pieces = 0; ///< Places the fullest version covers.
    };
    /// Newest first. Each with a version @p classId may wear, or all for 0.
    std::vector<const Set*> Sets(u32 classId, i32 expansion, bool small, std::string_view search) const;
    /// Under this many pieces a set is a small one.
    static constexpr usize kWholeSet = 4;
    const std::vector<Set>& AllSets() const {
        return sets_;
    }
    /// What a set puts on each place, 0 for nothing.
    std::array<u32, kWowPlaces> Pieces(const io::wow::ItemSet& set) const;
    std::string SetVersionOf(const io::wow::ItemSet& set) const;
    /// The sets, as indices into @ref Items::sets, that have @p wearer's look.
    std::vector<u32> SetsWith(const Wearer& wearer) const;

    /// The enchant looks to choose from, by name.
    const std::vector<u32>& Enchants() const {
        return enchants_;
    }
    const io::wow::EnchantLook* Enchant(u32 enchantment) const;

    std::string ExpansionName(i32 expansion) const;
    i32 Expansions() const {
        return expansions_;
    }

    // ---- Pictures ----

    /// An atlas piece's handle, a colour strip's, and an icon file's own number.
    static constexpr u32 kPieceHandle = 0x80000000u, kPaletteHandle = 0x40000000u;
    u32 PieceHandle(const io::wow::AtlasPiece& piece) const;
    /// The game's picture of an empty place, by its word of @ref kWowGlyphs.
    u32 GlyphOf(std::string_view slot) const;
    /// Its picture for showing nothing.
    u32 HiddenGlyph() const;
    const io::wow::AtlasPiece* PieceOf(u32 handle) const;
    /// The colours @p wearer's look is in; 0 where it has no picture to read
    /// them off.
    u32 PaletteOf(const Wearer& wearer) const;
    /// The images to read them off, by an @ref PaletteOf handle.
    std::vector<u32> PaletteFiles(u32 handle) const;

private:
    void Finish();
    bool Shown(const Wearer& wearer, const Query& query, const std::u32string& search, u32 itemNumber) const;
    u32 LookIndex(const Wearer& wearer) const;

    Items items_;
    std::shared_ptr<const io::wow::EquipmentTables> equipment_;
    io::wow::CharacterRoster roster_;
    std::array<std::vector<u32>, 16> byType_; ///< Look indices by DisplayType, in the game's order.
    std::vector<u32> shapeOf_;                ///< By look index: which shape.
    std::vector<std::string> files_;          ///< By look index.
    std::vector<bool> several_;               ///< By item: whether it comes in versions.
    std::vector<Set> sets_;
    std::vector<std::pair<u32, u32>> setsByLook_; ///< (appearance, set), sorted.
    std::vector<u32> enchants_;
    i32 expansions_ = 0;
    std::vector<io::wow::AtlasPiece> pieces_;
};

} // namespace whiteout::flakes

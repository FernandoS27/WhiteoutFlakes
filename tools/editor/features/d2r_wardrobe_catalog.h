#pragma once

// ============================================================================
// What the Diablo II Resurrected wardrobe lists of one install (specs/
// D2R_WARDROBE_MODE_DESIGN.md §4): what a player can put on that shows, by the
// game's own tables, each with its model, its colour and its icon; the looks of
// a class by place; and the item sets.
//
// A look is a model and a colour. The items that have both alike draw the same,
// and the first of them names it. Immutable, so any thread may ask.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::models::d2r {
struct ItemTransforms;
}

namespace whiteout::flakes {

/// Where a player wears what shows; the index of a D2rWorn slot.
enum class D2rPlace : u8 { Head, Body, Right, Left };
inline constexpr usize kD2rPlaces = 4;

/// The six slots a body armour fills, as a character file names them.
inline constexpr std::array<const char*, 6> kD2rBodyParts = {"torso", "legs", "rarm", "larm", "special1", "special2"};

class D2rWardrobeCatalog {
public:
    /// Reads a file by its game path (`data/global/excel/armor.txt`).
    using ReadFn = std::function<std::optional<std::vector<u8>>(const std::string& path)>;

    /// @p locale is the names' (`enUS`); English where the game has none in it.
    static std::shared_ptr<const D2rWardrobeCatalog> Make(const ReadFn& read, std::string_view locale);

    /// models::d2r::PlayerClass's.
    static constexpr usize kClasses = 8;
    static constexpr usize kColours = 21;

    enum class Kind : u8 { Plain, Unique, Set };
    static constexpr usize kKinds = 3;
    enum class Sort : u8 { Helm, Armour, Shield, Weapon };

    struct Item {
        /// A plain one's code (`hax`), another's row in its table (`The Gnasher`).
        std::string key;
        std::string name;
        std::string asset; ///< Its unit file and its icon: `weapon/axe/hand_axe`
        u32 plain = 0;     ///< In @ref Items: what it is but for its powers
        Kind kind = Kind::Plain;
        Sort sort = Sort::Weapon;
        i32 set = -1;       ///< In @ref Sets
        u32 classes = 0xFF; ///< A bit for each that may wear it
        /// The settings its colours take, on the model and in the inventory,
        /// and which colours those are; -1 for none (models::d2r::ItemTransforms).
        i32 material = 0, iconMaterial = 0;
        i32 colour = -1, iconColour = -1;
        /// An armour's, by kD2rBodyParts: 0 light, 1 medium, 2 heavy.
        std::array<u8, 6> weights{};

        /// A weapon's: the stance it is held in with one hand and with both.
        std::string stance, stanceBoth;
        bool twoHanded = false;
        bool eitherHand = false; ///< A Barbarian holds it in one hand too
        bool bow = false;        ///< It hangs from the left hand
        bool melee = false;
        bool claw = false;
        bool grimoire = false; ///< A shield's
    };
    const std::vector<Item>& Items() const {
        return items_;
    }
    /// By its key, else by its name, case ignored; null for none.
    const Item* Find(std::string_view keyOrName) const;
    u32 IndexOf(const Item& item) const {
        return static_cast<u32>(&item - items_.data());
    }

    /// Whether @p cls may have @p item at @p place. A second weapon is for the
    /// Barbarian, and for the Assassin's claws.
    static bool CanGo(const Item& item, i32 cls, D2rPlace place);
    /// Whether both are drawn alike.
    static bool SameLook(const Item& a, const Item& b);

    struct Look {
        u32 item = 0;          ///< In @ref Items: the one that names it
        std::vector<u32> also; ///< The others that look the same
    };
    /// Plain, then unique, then of a set, each in its table's order.
    std::vector<Look> Looks(i32 cls, D2rPlace place) const;
    /// The one @p item is of in @p looks, -1 for none.
    i32 LookOf(const std::vector<Look>& looks, const Item& item) const;

    struct Set {
        std::string key;
        std::string name;
        i32 cls = -1;           ///< The class it was made for, -1 for any
        std::vector<u32> items; ///< Those that show, in the table's order
    };
    const std::vector<Set>& Sets() const {
        return sets_;
    }
    /// Whether it is a set of @p cls's with something to show on it.
    bool SetFor(const Set& set, i32 cls) const;

    const std::string& ClassName(i32 cls) const {
        return classes_[static_cast<usize>(cls)];
    }

    /// The colours' settings; null when the install has none.
    const models::d2r::ItemTransforms* Colours() const {
        return colours_.get();
    }

    /// The handle of @p item's icon, in its own colour or in @p colour.
    u32 IconOf(const Item& item, i32 colour = -1) const;
    struct Icon {
        const Item* item = nullptr; ///< Null for a handle of nothing here
        i32 colour = -1;
    };
    /// What an icon's handle was made for.
    Icon OfIcon(u32 handle) const;

private:
    std::vector<Item> items_;
    std::unordered_map<std::string, u32> byKey_; ///< In lower case
    std::vector<Set> sets_;
    std::array<std::string, kClasses> classes_;
    std::shared_ptr<const models::d2r::ItemTransforms> colours_;
};

} // namespace whiteout::flakes

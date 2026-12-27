#pragma once

// What the tables of items and of the shop say about a model: which of the many
// items that share it names it best, the set it is sold in, and where it is from.

#include "io/smart/d4/d4_part.h"

#include <iterator>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whiteout::flakes::io::d4::smart {

/// A piece of armor a player wears.
struct GearSlot {
    std::string_view code; ///< In the name of a model.
    std::string_view name;
    std::string_view type; ///< ItemType
    std::string_view worn; ///< In the words of an outfit.
};
inline constexpr GearSlot kGearSlots[] = {{"trs", "Chest armor", "ChestArmor", "chest"},
                                          {"hlm", "Helm", "Helm", "helm"},
                                          {"glv", "Gloves", "Gloves", "gloves"},
                                          {"leg", "Legs", "Legs", "legs"},
                                          {"bts", "Boots", "Boots", "boots"}};
inline constexpr usize kSlotCount = std::size(kGearSlots);
/// How many pieces of one number make an outfit; fewer are single pieces.
inline constexpr usize kOutfitPieces = 4;

class ItemShop {
public:
    explicit ItemShop(const Records& records);

    struct Entry {
        const Item* item = nullptr;
        const Product* product = nullptr; ///< What sells it; null for none.
        std::string_view type;            ///< The name of its ItemType.
        std::string title;                ///< Empty when it has none to show.
        std::string worn;                 ///< The name of its look, where that has one.
        std::string series;               ///< What it is sold as part of.
        std::string core;                 ///< CoreName.
        std::string_view onlyClass;       ///< The class that wears it; empty for all.
        usize slot = kSlotCount;          ///< Where it is worn by a number; kSlotCount for no gear.
        bool standIn = false;             ///< It must not name a model.

        bool Unique() const {
            return item->magic == 2 || item->magic == 4;
        }
        bool Names() const {
            return !title.empty() && !standIn;
        }
    };
    /// @brief One for each of Records::Items.
    const std::vector<Entry>& All() const {
        return all_;
    }
    const Entry& operator[](u32 item) const {
        return all_[item];
    }
    /// @brief The items that lie on the ground as the actor @p id, as indices.
    std::span<const u32> LyingAs(i32 id) const;

    /// @brief Put first what names the model called @p core best.
    void SortFor(std::vector<u32>& items, std::string_view core) const;
    /// @brief Every name of @p items, each once.
    std::vector<std::string> NamesOf(std::span<const u32> items) const;

    /// What the armor of one look is sold as.
    struct Bundle {
        int rank = 0; ///< How far it is from a set of armor alone.
        std::string title, series;
    };
    /// @brief By the code of a class and the number of the pieces; null for none.
    const Bundle* BundleOf(std::string_view classCode, u32 style) const;

    /// @brief `Season of Blood` for a name with `S02_`; empty for none.
    std::string_view SeasonOfName(std::string_view name) const;
    bool IsSeason(std::string_view title) const {
        return seasonTitles_.contains(title);
    }
    /// @brief The heading of gear, by where its look comes from. @p entry is null for
    ///        a model no item has.
    static std::string_view SourceOf(const Entry* entry, std::string_view model);

private:
    void FillEntry(const Records& records, Entry& entry) const;
    void FindSeasons(const Records& records);
    void FindBundles(const Records& records);

    std::vector<Entry> all_;
    std::unordered_map<i32, std::vector<u32>> lying_;
    std::map<u32, Tally<std::string>> seasons_; ///< What the products of one are sold as.
    std::set<std::string_view> seasonTitles_;
    std::map<std::pair<std::string_view, u32>, Bundle> bundles_;
};

} // namespace whiteout::flakes::io::d4::smart

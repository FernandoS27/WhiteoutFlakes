#pragma once

// What the views that sort a game's models by unit share (smart_sc2.h,
// smart_heroes.h): one path is one thing, whichever of the mods have it, and a row
// is a look with everything that is part of it.

#include "io/smart/smart_view_builder.h"
#include "io/smart/smart_words.h"
#include "io/storage_list.h"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {

/// Where a storage folder goes, and what its files' versions are called.
struct SmartPlace {
    std::string path;
    std::string source;
    u32 rank = 0; ///< The lowest is the version a row opens.
    u32 folder = 0;
};

class SmartRows {
protected:
    SmartRows(const StorageList& list, const SmartWords& words) : list_(list), out_(list, words) {}

    /// One path, with the file each mod has there. The first is what the game shows.
    struct Thing {
        std::string folder; ///< `units\protoss\adept_death`, as stored.
        std::string stem;   ///< `adept_death`, in small letters.
        std::vector<std::pair<u32, std::string_view>> files; ///< With the mod's name.
    };
    struct Piece {
        u32 thing = 0;
        std::string title; ///< Empty for the look's own model.
    };
    /// A row to be: the look first, then its parts by name.
    struct Row {
        std::string name;
        std::vector<Piece> pieces;
        u32 rank = SmartViewBuilder::kByName;
    };

    /// @brief The thing @p file is, and whether it is a new one.
    std::pair<u32, bool> Learn(const SmartPlace& place, u32 file);
    /// @brief A row for @p file where the storage has it, shared by all of its name.
    void PutPlain(const SmartPlace& place, u32 file);
    void Put(u32 folder, Row& row);
    /// @brief One row, or a folder of them with one for each number.
    void PutNumbered(u32 folder, Row& row);
    /// @brief A row for each name, its numbers in it.
    std::vector<Row> RowsByNumber(const std::vector<u32>& things) const;

    static std::string Lower(std::string_view s);
    /// @brief `units\protoss` of `units\protoss\adept`: a file's folder is its own.
    static std::string_view Above(std::string_view folder);
    static std::string_view Segment(std::string_view path, u32 at);
    /// @brief What @p stem has after @p look; all of it when it does not begin so.
    static std::string After(std::string_view stem, std::string_view look);

    const StorageList& list_;
    SmartViewBuilder out_;
    std::vector<Thing> things_;
    std::unordered_map<std::string, u32> thingAt_;
};

/// @brief @p take each file of @p list with its place, those of the lowest rank first.
/// @param places By folder of `list.raw`; those without files are not looked at.
template <typename F>
void EachByRank(const StorageList& list, std::span<const SmartPlace> places, F&& take) {
    std::vector<u32> order;
    for (u32 f = 0; f < list.raw.folders.size(); ++f)
        if (list.raw.folders[f].itemCount > 0)
            order.push_back(f);
    std::stable_sort(order.begin(), order.end(), [&](u32 a, u32 b) { return places[a].rank < places[b].rank; });
    for (const u32 f : order) {
        const StorageFolder& folder = list.raw.folders[f];
        for (u32 file = folder.firstItem; file < folder.firstItem + folder.itemCount; ++file)
            take(places[f], file);
    }
}

} // namespace whiteout::flakes::io

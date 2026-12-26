#pragma once

// Whose or where a world model is, by the codes its path has: `8hu_` and the
// folder `human` of the eighth game are the people of Kul Tiras.

#include "io/smart/wow/wow_part.h"

#include <array>
#include <deque>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace whiteout::flakes::io::wow::smart {

enum class PlaceSort : u8 {
    Zone,
    City, ///< A zone whose name says it in files of every game.
    People,
    Dungeon,
    Event,
    Arena,
    Housing,
    Nothing, ///< Worth a note, but no folder.
};

struct Place {
    std::string_view english;
    NameId name = 0;
    NameId finer = 0; ///< `Dark Iron Dwarf` among the dwarves; 0 where the name says it all.
    PlaceSort sort = PlaceSort::Nothing;
    u32 expansion = 0; ///< The one its folder is under, whatever game its files came with.

    NameId Note() const {
        return finer ? finer : name;
    }
};

class WorldPlaces {
public:
    WorldPlaces(const Journal& journal, Names& names);

    /// @brief What @p code means in files of @p expansion.
    const Place* Of(std::string_view code, u32 expansion) const {
        return Find(codes_, code, expansion);
    }
    /// @brief The same where the path says it is a dungeon: `suramar` is a raid there.
    const Place* DungeonOf(std::string_view code, u32 expansion) const {
        return Find(dungeonCodes_, code, expansion);
    }
    /// @brief The first expansion's that has @p code and @p accept takes.
    template <typename F>
    const Place* First(std::string_view code, F&& accept) const {
        return FirstOf(codes_, code, accept);
    }
    template <typename F>
    const Place* FirstDungeon(std::string_view code, F&& accept) const {
        return FirstOf(dungeonCodes_, code, accept);
    }
    /// @brief Whether @p word only says where a file is from, which a title need not.
    bool IsPlaceWord(std::string_view word) const {
        return placeWords_.contains(word);
    }
    /// @brief The same of a dungeon, which only its own files need not say.
    bool IsDungeonWord(std::string_view word) const {
        return dungeonCodes_.contains(word);
    }

private:
    using Codes = std::unordered_map<std::string_view, std::array<const Place*, kExpansions>>;

    static const Place* Find(const Codes& codes, std::string_view code, u32 expansion) {
        const auto it = codes.find(code);
        return it == codes.end() || expansion >= kExpansions ? nullptr : it->second[expansion];
    }
    template <typename F>
    static const Place* FirstOf(const Codes& codes, std::string_view code, F&& accept) {
        if (const auto it = codes.find(code); it != codes.end())
            for (const Place* place : it->second)
                if (place && accept(*place))
                    return place;
        return nullptr;
    }

    std::deque<Place> places_;
    Codes codes_, dungeonCodes_;
    std::unordered_set<std::string_view> placeWords_;
};

} // namespace whiteout::flakes::io::wow::smart

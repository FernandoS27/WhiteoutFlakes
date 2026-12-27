#pragma once

// What Overwatch says of its own files, for its Smart view (smart_ow.cpp): the
// models a hero's entities draw, what each skin puts in their place, where a map
// stands them, and what heroes, skins and maps are called.

#include "io/smart/smart_games.h"

#include "io/ow/ow_paths.h"

#include <whiteout/models/ow/entity.h>
#include <whiteout/storages/casc/ow_skins.h>

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io::overwatch {

using ow::Guid;

struct Facts {
    struct Entity {
        Guid model = 0;
        std::vector<Guid> children;
    };

    std::vector<Guid> guids;                               ///< Of each file of the list.
    std::unordered_map<Guid, u32> models, heroes, skins;   ///< Those files, by GUID.
    std::unordered_map<Guid, Entity> entities;
    std::map<Guid, ow::Hero> heroRows;
    std::map<Guid, ow::Skin> skinRows;
    std::vector<ow::Unlock> unlocks;                       ///< Those of a skin, a charm or a souvenir.
    std::vector<storages::casc::OwSkin> swaps;             ///< By skin.
    std::unordered_map<Guid, std::set<Guid>> standsIn;     ///< A model or entity: the names of its maps.
    std::unordered_map<Guid, std::string> texts;

    /// @brief Everything there is, or false when cancelled or when the storage
    ///        has no entities.
    bool Read(const SmartGame& game);

    /// @brief A text without the spaces around it; empty when it is not there.
    std::string_view TextOf(Guid guid) const;
    /// @brief The models @p entity draws, itself and with what it carries.
    std::vector<Guid> DrawnBy(Guid entity) const;
};

} // namespace whiteout::flakes::io::overwatch

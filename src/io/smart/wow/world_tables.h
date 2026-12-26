#pragma once

// What the client's tables say of the models of the world: the few it has names
// for, and its catalogue of what players put in their houses.

#include "io/smart/wow/wow_part.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io::wow::smart {

struct WorldTables {
    /// One thing to put in a house.
    struct Decor {
        struct Shelf {
            NameId category = 0, part = 0; ///< `Lighting`, `Wall Lights`.
        };
        std::string name;
        bool real = false; ///< Players read the name.
        std::vector<Shelf> shelves;
    };
    /// A piece of a house seen from outside.
    struct Exterior {
        NameId house = 0, part = 0; ///< `Orc House`, `Chimney`.
        std::string name;           ///< Empty where players do not read it.
    };

    // All by FileDataID.
    std::unordered_map<u32, Decor> decor;
    std::unordered_map<u32, Exterior> exteriors;
    std::unordered_map<u32, NameId> rooms;         ///< The theme of a piece of a room.
    std::unordered_map<u32, std::string> garrison; ///< `Lunarfall Inn`.
    /// What creatures that look like it are called: a boat to ride, a totem.
    std::unordered_map<u32, std::vector<std::string>> creatures;

    /// @brief @p worldIds are the models whose creatures are worth a name.
    void Load(Part& part, const std::unordered_set<u32>& worldIds);

private:
    void LoadDecor(Part& part);
    void LoadHouses(Part& part);
    void LoadGarrison(const ClientTables& tables);
    void LoadCreatures(const ClientTables& tables, const std::unordered_set<u32>& worldIds);
};

} // namespace whiteout::flakes::io::wow::smart

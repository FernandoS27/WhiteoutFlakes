#pragma once

// Where one world model goes: its row, the row's title, and the one or two places
// it stands in. The name decides; the game's texts, the kinds of the actors that
// draw the model and the places those stand in fill what it leaves open.

#include "io/smart/d4/d4_part.h"
#include "io/smart/d4/world_names.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::io::d4::smart::world {

/// A folder a row stands in, or the area it is given to.
struct Spot {
    Path path;
    std::string heading;
    Area give = Area::None;

    bool operator==(const Spot&) const = default;
};

struct Placed {
    enum class As : u8 {
        Thing,
        Ground, ///< The pieces of a scene of a dungeon.
        Square, ///< One of the squares the open world is cut into.
        Hidden, ///< Nothing to look at.
    };
    As as = As::Thing;
    std::string key; ///< Models with the same one are one row.
    std::vector<Spot> spots;
    std::string title;
    std::string note;
    u32 states = 0; ///< Words of its name that tell a state: the plainest model leads a row.
};

class ModelPlacer {
public:
    /// @param models Every model of the world.
    ModelPlacer(const Records& records, std::span<const i32> models);

    /// @param low @p name in small letters.
    Placed Place(i32 model, std::string_view name, std::string_view low) const;

private:
    /// What the actors that draw a model are.
    struct Drawn {
        std::vector<u8> gizmos; ///< `eActorGizmoType` of each gizmo.
        bool foliage = false;
    };

    Placed PlaceSquare(i32 model, std::string_view name, std::string_view low) const;
    Placed PlaceGround(std::string_view name) const;
    Placed PlaceThing(i32 model, std::string_view name, std::string_view low) const;
    Drawn DrawnBy(i32 model) const;
    /// @param byGame Set when @p inGame said it and not the name.
    Path KindOf(const Thing& thing, std::string_view name, std::string_view low, const Drawn& drawn,
                const std::optional<std::string>& inGame, bool& byGame) const;
    /// @brief What players read of the actors that draw @p model; none for nothing of use.
    std::optional<std::string> NameInGame(i32 model) const;
    /// @brief The set or region most copies of @p model stand in; empty for none.
    Path MostlyIn(i32 model) const;

    const Records& records_;
    std::unordered_set<i32> models_;
};

} // namespace whiteout::flakes::io::d4::smart::world

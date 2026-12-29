#pragma once

// ============================================================================
// UiMap / UiMapAssignment / UiMapGroupMember, and the names of Map, AreaTable
// and LiquidType → what a host calls the places a model can be lit at.
//
// The zone light asks for a map, a position and an area (light_tables.h), all
// numbers. The game's own map has the names players know them by, each over a
// box of a map: a zone, a dungeon, a floor of one. They are in the install's
// language.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::io::wow {

/// One page of the game's map: `Elwynn Forest`, or a floor,
/// `Antorus, the Burning Throne: Seat of the Pantheon`.
struct PlaceRow {
    u32 id = 0; ///< its `UiMap` row
    std::string name;
    u32 continent = 0; ///< the `UiMap` row of the continent it is on, 0 for none
    i32 mapId = 0;
    u32 areaId = 0;                     ///< the `AreaTable` row it is, or is in; 0 where none is known
    Vector3f lo = {0.0f, 0.0f, 0.0f}; ///< its box, in game yards
    Vector3f hi = {0.0f, 0.0f, 0.0f};
};

/// A row of `Map`, `AreaTable` or `LiquidType`.
struct NamedRow {
    u32 id = 0;
    std::string name;
    i32 mapId = 0; ///< an area's
};

class PlaceNames {
public:
    /// Read once: what @p provider could not answer is not asked of it again.
    bool Load(IContentProvider& provider);

    bool Loaded() const noexcept {
        return loaded_;
    }

    /// By continent, in the order the game got them and those on none last, then
    /// by name. A page that repeats another's name on the same map is left out,
    /// and one on another map has that map's name after its own.
    const std::vector<PlaceRow>& Places() const noexcept {
        return places_;
    }
    const PlaceRow* FindPlace(u32 id) const;
    /// The smallest place @p position is in on @p mapId, or null.
    const PlaceRow* PlaceAround(i32 mapId, const Vector3f& position) const;
    const std::string& ContinentName(u32 continent) const;

    /// By name.
    const std::vector<NamedRow>& Maps() const noexcept {
        return maps_;
    }
    const std::vector<NamedRow>& Areas() const noexcept {
        return areas_;
    }
    /// By name; those that share one have their id after it.
    const std::vector<NamedRow>& Liquids() const noexcept {
        return liquids_;
    }

    /// @p id's name in one of the lists above, or empty.
    static const std::string& NameOf(const std::vector<NamedRow>& rows, u32 id);

private:
    bool loaded_ = false;
    const IContentProvider* refused_ = nullptr;
    std::vector<PlaceRow> places_;
    std::vector<NamedRow> continents_;
    std::vector<NamedRow> maps_;
    std::vector<NamedRow> areas_;
    std::vector<NamedRow> liquids_;
};

} // namespace whiteout::flakes::io::wow

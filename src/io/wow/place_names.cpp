#include "io/wow/place_names.h"

#include "io/wow/client_table.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace whiteout::flakes::io::wow {

namespace db = ::whiteout::database;

namespace {

constexpr ClientTableRef kMap{"dbfilesclient/map.db2", 1349477, 1};
constexpr ClientTableRef kAreaTable{"dbfilesclient/areatable.db2", 1353545, 3};
constexpr ClientTableRef kLiquidType{"dbfilesclient/liquidtype.db2", 1371380, 0};
constexpr ClientTableRef kUiMap{"dbfilesclient/uimap.db2", 1957206, 5};
constexpr ClientTableRef kUiMapAssignment{"dbfilesclient/uimapassignment.db2", 1957219, 7};
constexpr ClientTableRef kUiMapGroupMember{"dbfilesclient/uimapgroupmember.db2", 1957204, 2};

/// `UiMap.Type`, 3 bits. Under a continent it is the world or the cosmos.
constexpr u32 kContinent = 2;

struct Page {
    std::string name;
    u32 parent = 0;
    u32 system = 0; ///< 0 the world map; else a flight or adventure map of the same zones
    u32 type = 0;
};

/// A page's box: the first by OrderIndex, the others being its buildings'.
struct Box {
    i32 order = 0;
    u32 row = 0;
    i32 mapId = 0;
    u32 areaId = 0;
    Vector3f lo;
    Vector3f hi;
};

std::vector<NamedRow> ReadNames(IContentProvider& provider, const ClientTableRef& ref, u32 nameField) {
    std::vector<NamedRow> out;
    const std::optional<db::Table> table = ReadClientTable(provider, ref);
    for (usize i = 0; table && i < table->rowCount(); ++i) {
        const db::Row row = table->row(i);
        if (!row.isEncrypted() && !row.getString(nameField).empty())
            out.push_back({row.id(), std::string(row.getString(nameField))});
    }
    return out;
}

void SortByName(std::vector<NamedRow>& rows) {
    std::sort(rows.begin(), rows.end(), [](const NamedRow& a, const NamedRow& b) {
        return std::tie(a.name, a.id) < std::tie(b.name, b.id);
    });
}

} // namespace

const std::string& PlaceNames::NameOf(const std::vector<NamedRow>& rows, u32 id) {
    static const std::string none;
    const auto it = std::find_if(rows.begin(), rows.end(), [id](const NamedRow& r) { return r.id == id; });
    return it != rows.end() ? it->name : none;
}

const std::string& PlaceNames::ContinentName(u32 continent) const {
    return NameOf(continents_, continent);
}

const PlaceRow* PlaceNames::FindPlace(u32 id) const {
    const auto it = std::find_if(places_.begin(), places_.end(), [id](const PlaceRow& p) { return p.id == id; });
    return it != places_.end() ? &*it : nullptr;
}

const PlaceRow* PlaceNames::PlaceAround(i32 mapId, const Vector3f& position) const {
    const PlaceRow* best = nullptr;
    f32 smallest = 0.0f;
    for (const PlaceRow& p : places_) {
        if (p.mapId != mapId || position.x < p.lo.x || position.x > p.hi.x || position.y < p.lo.y ||
            position.y > p.hi.y || position.z < p.lo.z || position.z > p.hi.z)
            continue;
        const f32 size = (p.hi.x - p.lo.x) * (p.hi.y - p.lo.y);
        if (!best || size < smallest) {
            best = &p;
            smallest = size;
        }
    }
    return best;
}

bool PlaceNames::Load(IContentProvider& provider) {
    if (loaded_)
        return true;
    if (refused_ == &provider)
        return false;
    refused_ = &provider;

    const std::optional<db::Table> pageTable = ReadClientTable(provider, kUiMap);
    const std::optional<db::Table> boxTable = ReadClientTable(provider, kUiMapAssignment);
    if (!pageTable || !boxTable)
        return false;

    // Both hold their own id in a field, which says whether the layout is the one read here.
    std::map<u32, Page> pages;
    for (usize i = 0; i < pageTable->rowCount(); ++i) {
        const db::Row row = pageTable->row(i);
        if (row.isEncrypted())
            continue;
        if (static_cast<u32>(row.getUInt(1)) != row.id()) {
            std::fprintf(stderr, "[wow] '%s' has an unexpected layout\n", kUiMap.path);
            return false;
        }
        // Fields narrower than 32 bits come out sign-extended.
        pages[row.id()] = {std::string(row.getString(0)), static_cast<u32>(row.getUInt(2)),
                           static_cast<u32>(row.getUInt(4) & 0x3u), static_cast<u32>(row.getUInt(5) & 0x7u)};
    }
    std::unordered_map<u32, Box> boxes;
    for (usize i = 0; i < boxTable->rowCount(); ++i) {
        const db::Row row = boxTable->row(i);
        if (row.isEncrypted())
            continue;
        if (static_cast<u32>(row.getUInt(3)) != row.id()) {
            std::fprintf(stderr, "[wow] '%s' has an unexpected layout\n", kUiMapAssignment.path);
            return false;
        }
        Box b;
        b.order = static_cast<i32>(row.getInt(5));
        b.row = row.id();
        b.mapId = static_cast<i32>(row.getInt(6));
        b.areaId = static_cast<u32>(row.getUInt(7));
        b.lo = {row.getFloat(2, 0), row.getFloat(2, 1), row.getFloat(2, 2)};
        b.hi = {row.getFloat(2, 3), row.getFloat(2, 4), row.getFloat(2, 5)};
        const auto [it, first] = boxes.emplace(static_cast<u32>(row.getUInt(4)), b);
        if (!first && std::tie(b.order, b.row) < std::tie(it->second.order, it->second.row))
            it->second = b;
    }
    std::unordered_map<u32, std::string> floors;
    if (const std::optional<db::Table> table = ReadClientTable(provider, kUiMapGroupMember)) {
        for (usize i = 0; i < table->rowCount(); ++i) {
            const db::Row row = table->row(i);
            if (!row.isEncrypted())
                floors.emplace(static_cast<u32>(row.getUInt(2)), std::string(row.getString(0)));
        }
    }

    maps_ = ReadNames(provider, kMap, 1);
    liquids_ = ReadNames(provider, kLiquidType, 0);
    areas_.clear();
    // The areas at the top of a map, for a dungeon whose floors name none.
    std::unordered_map<i32, std::vector<usize>> topAreas;
    if (const std::optional<db::Table> table = ReadClientTable(provider, kAreaTable)) {
        for (usize i = 0; i < table->rowCount(); ++i) {
            const db::Row row = table->row(i);
            if (row.isEncrypted())
                continue;
            const i32 mapId = static_cast<u16>(row.getUInt(2));
            areas_.push_back({row.id(), std::string(row.getString(1)), mapId});
            if (static_cast<u16>(row.getUInt(3)) == 0)
                topAreas[mapId].push_back(areas_.size() - 1);
        }
    }

    // The one there is, or the one named as the page or its map is; 0 for neither.
    const auto topAreaOf = [&](i32 mapId, const std::string& page) {
        const std::vector<usize>& rows = topAreas[mapId];
        const std::string& map = NameOf(maps_, static_cast<u32>(mapId));
        for (const std::string* name : {&page, &map})
            for (const usize i : rows)
                if (areas_[i].name == *name)
                    return areas_[i].id;
        return rows.size() == 1 ? areas_[rows.front()].id : 0u;
    };

    const auto parentOf = [&pages](u32 id) {
        const auto it = pages.find(id);
        return it != pages.end() ? it->second.parent : 0u;
    };
    // The parents of @p id, itself first, up to the one @p stop takes.
    constexpr u32 kDeepest = 16;
    const auto climb = [&](u32 id, auto&& stop) {
        for (u32 depth = 0; id != 0 && depth < kDeepest; ++depth, id = parentOf(id))
            if (stop(id))
                return id;
        return 0u;
    };

    places_.clear();
    continents_.clear();
    std::unordered_map<std::string, i32> taken;
    for (const auto& [id, page] : pages) {
        if (page.type == kContinent)
            continents_.push_back({id, page.name});
        const auto box = boxes.find(id);
        if (page.type <= kContinent || page.system != 0 || page.name.empty() || box == boxes.end())
            continue;
        const Box& b = box->second;
        PlaceRow p;
        p.id = id;
        p.name = page.name;
        if (const auto floor = floors.find(id); floor != floors.end() && !floor->second.empty() && floor->second != page.name)
            p.name += ": " + floor->second;
        if (const auto other = taken.find(p.name); other != taken.end() && other->second != b.mapId) {
            const std::string& map = NameOf(maps_, static_cast<u32>(b.mapId));
            if (map.empty() || map == page.name)
                continue;
            p.name += " (" + map + ")";
        }
        if (!taken.emplace(p.name, b.mapId).second)
            continue;
        p.mapId = b.mapId;
        p.lo = b.lo;
        p.hi = b.hi;
        p.continent = climb(id, [&](u32 at) {
            const auto it = pages.find(at);
            return it != pages.end() && it->second.type == kContinent;
        });
        const u32 areaOf = climb(id, [&](u32 at) {
            const auto it = boxes.find(at);
            return it != boxes.end() && it->second.areaId != 0 && it->second.mapId == b.mapId;
        });
        p.areaId = areaOf != 0 ? boxes[areaOf].areaId : topAreaOf(b.mapId, page.name);
        places_.push_back(std::move(p));
    }
    std::sort(places_.begin(), places_.end(), [](const PlaceRow& a, const PlaceRow& b) {
        const bool aNone = a.continent == 0;
        const bool bNone = b.continent == 0;
        return std::tie(aNone, a.continent, a.name) < std::tie(bNone, b.continent, b.name);
    });

    SortByName(maps_);
    SortByName(areas_);
    SortByName(liquids_);
    for (usize i = 0; i < liquids_.size();) {
        usize end = i + 1;
        while (end < liquids_.size() && liquids_[end].name == liquids_[i].name)
            ++end;
        for (usize k = i; end - i > 1 && k < end; ++k)
            liquids_[k].name += " (" + std::to_string(liquids_[k].id) + ")";
        i = end;
    }

    loaded_ = true;
    refused_ = nullptr;
    std::printf("[wow] places: %zu on %zu maps\n", places_.size(), maps_.size());
    return true;
}

} // namespace whiteout::flakes::io::wow

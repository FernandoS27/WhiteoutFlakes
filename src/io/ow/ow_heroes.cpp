#include "io/ow/ow_heroes.h"

#include "io/ow/ow_paths.h"

#include <whiteout/models/ow/parser.h>

#include <algorithm>
#include <cstdio>
#include <set>
#include <tuple>

namespace whiteout::flakes::io {

std::vector<OwHeroEntry> OwListHeroes(
    std::span<const ow::Guid> heroes, std::string_view locale,
    const std::function<std::vector<u8>(const std::string&)>& read) {
    std::vector<OwHeroEntry> out;
    ow::Parser parser;
    for (const ow::Guid guid : heroes) {
        const auto hero = parser.parseHero(read(OwAssetPath(guid)));
        if (!hero || hero->entity == 0)
            continue;
        const auto name = parser.parseText(read(OwTextPath(hero->name, locale)));
        out.push_back({guid, hero->entity, name ? *name : std::string(), hero->playable,
                       hero->emoteEntity});
    }
    // By name, a player's hero before the others of that name.
    std::sort(out.begin(), out.end(), [](const OwHeroEntry& a, const OwHeroEntry& b) {
        return std::tuple(a.name, !a.playable, a.guid) < std::tuple(b.name, !b.playable, b.guid);
    });
    std::set<std::string> taken;
    for (OwHeroEntry& entry : out) {
        // A name is an entry in a folder tree: "Soldier: 76" and a "/" are not.
        std::erase_if(entry.name, [](char c) { return c == ':' || c == '\\' || c == '/'; });
        if (entry.name.empty() || !taken.insert(entry.name).second) {
            char index[24];
            std::snprintf(index, sizeof(index), "%03llX",
                          static_cast<unsigned long long>(ow::assetIndex(entry.guid)));
            entry.name = entry.name.empty() ? index : entry.name + " (" + index + ")";
            taken.insert(entry.name);
        }
    }
    return out;
}

} // namespace whiteout::flakes::io

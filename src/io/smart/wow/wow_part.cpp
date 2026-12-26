#include "io/smart/wow/wow_part.h"

#include "io/name_filter.h" // LowerAscii
#include "io/wow/client_table.h"

#include <algorithm>
#include <iterator>

namespace whiteout::flakes::io::wow::smart {

namespace db = ::whiteout::database;

// ---- Model, Models ---------------------------------------------------------

std::string_view Model::Stem() const {
    const std::string_view name = path.substr(path.rfind('/') + 1);
    return name.substr(0, name.rfind('.'));
}

std::string_view Model::Folder() const {
    const usize end = path.rfind('/');
    if (end == std::string_view::npos)
        return {};
    const std::string_view folders = path.substr(0, end);
    return folders.substr(folders.rfind('/') + 1);
}

Models::Models(const StorageList& list) {
    std::vector<usize> at;
    const StorageView& raw = list.raw;
    for (u32 f = 0; f < raw.folders.size(); ++f) {
        const StorageFolder& in = raw.folders[f];
        if (in.itemCount == 0)
            continue;
        const std::string folder = raw.PathOf(f);
        for (u32 file = in.firstItem; file < in.firstItem + in.itemCount; ++file) {
            const BrowseType type = list.files[file].Type();
            if (type != BrowseType::M2 && type != BrowseType::Wmo)
                continue;
            Model model;
            model.id = static_cast<u32>(list.IdOf(file));
            model.file = file;
            model.building = type == BrowseType::Wmo;
            models_.push_back(model);
            at.push_back(paths_.size());
            for (const std::string_view part : {std::string_view(folder), std::string_view(folder.empty() ? "" : "/"),
                                                list.Name(file)})
                for (const char c : part)
                    paths_.push_back(c == '\\' ? '/' : static_cast<char>(LowerAscii(c)));
        }
    }
    at.push_back(paths_.size());
    for (usize i = 0; i < models_.size(); ++i)
        models_[i].path = std::string_view(paths_).substr(at[i], at[i + 1] - at[i]);
    std::stable_sort(models_.begin(), models_.end(), [](const Model& a, const Model& b) { return a.id < b.id; });
}

const Model* Models::Find(u32 id) const {
    const auto it = std::lower_bound(models_.begin(), models_.end(), id,
                                     [](const Model& model, u32 want) { return model.id < want; });
    return it != models_.end() && it->id == id ? &*it : nullptr;
}

// ---- ClientTables ----------------------------------------------------------

std::optional<db::Table> ClientTables::Open(const char* name, u32 fileId, u32 lastField) const {
    const std::string path = std::string("dbfilesclient/") + name + ".db2";
    return ParseClientTable(read_(path.c_str(), fileId), {path.c_str(), fileId, lastField});
}

// ---- Expansions ------------------------------------------------------------

std::string_view ExpansionName(u32 expansion) {
    static constexpr std::string_view kNames[] = {
        "Classic",         "The Burning Crusade", "Wrath of the Lich King", "Cataclysm",    "Mists of Pandaria",
        "Warlords of Draenor", "Legion",          "Battle for Azeroth",     "Shadowlands",  "Dragonflight",
        "The War Within",  "Midnight",
    };
    static_assert(std::size(kNames) == kExpansions);
    return expansion < kExpansions ? kNames[expansion] : std::string_view();
}

u32 ExpansionOfFile(u32 id) {
    // The first id of each from Cataclysm on. A new expansion needs a line.
    static constexpr u32 kFirst[] = {350600, 575900, 903000, 1114900, 1630100, 3053900, 4056200, 5175400, 6325500};
    return 2 + static_cast<u32>(std::upper_bound(std::begin(kFirst), std::end(kFirst), id) - std::begin(kFirst));
}

// ---- Journal ---------------------------------------------------------------

void Journal::Load(const ClientTables& tables) {
    struct Place {
        u32 kind = 0, expansion = 0;
    };
    std::unordered_map<u32, Place> maps;
    if (const auto table = tables.Open("map", 1349477, 9))
        EachRow(*table, [&](const db::Row& row) { maps[row.id()] = {U(row, 8), U(row, 9)}; });
    // The map says 0 for some raids, which is then no word on them. The journal's
    // tiers say it, but the last of them is the season's.
    std::unordered_map<u32, u32> tiers, expansions;
    if (const auto table = tables.Open("journaltier", 1349056, 1))
        EachRow(*table, [&](const db::Row& row) {
            if (const u32 value = U(row, 1); value >= 100 && value / 100 <= kExpansions)
                tiers[row.id()] = value / 100 - 1;
        });
    if (const auto table = tables.Open("journaltierxinstance", 1285009, 1))
        EachRow(*table, [&](const db::Row& row) {
            if (const auto tier = tiers.find(U(row, 0)); tier != tiers.end()) {
                const auto [it, fresh] = expansions.try_emplace(U(row, 1), tier->second);
                it->second = std::min(it->second, tier->second);
            }
        });
    if (const auto table = tables.Open("journalinstance", 1237438, 7))
        EachRow(*table, [&](const db::Row& row) {
            // The flag of a continent's world bosses is on one raid, and one of them has it not.
            constexpr u32 kWorldBosses = 2, kBaradinHold = 75, kDraenor = 557;
            Instance made;
            made.id = row.id();
            made.name = S(row, 0);
            made.map = U(row, 2);
            made.world = ((U(row, 7) & kWorldBosses) != 0 && made.id != kBaradinHold) || made.id == kDraenor;
            const auto map = maps.find(made.map);
            const auto expansion = expansions.find(made.id);
            if (map != maps.end())
                made.kind = static_cast<Kind>(map->second.kind);
            if (expansion != expansions.end())
                made.expansion = expansion->second;
            else if (map != maps.end() && map->second.expansion != 0 && map->second.expansion < kExpansions)
                made.expansion = map->second.expansion;
            instanceAt.emplace(made.id, static_cast<u32>(instances.size()));
            instances.push_back(std::move(made));
        });
    if (const auto table = tables.Open("journalencounter", 1240336, 4))
        EachRow(*table, [&](const db::Row& row) {
            encounterAt.emplace(row.id(), static_cast<u32>(encounters.size()));
            encounters.push_back({row.id(), std::string(S(row, 0)), U(row, 4)});
        });
}

const Journal::Instance* Journal::FindInstance(u32 id) const {
    const auto it = instanceAt.find(id);
    return it == instanceAt.end() ? nullptr : &instances[it->second];
}

const Journal::Encounter* Journal::FindEncounter(u32 id) const {
    const auto it = encounterAt.find(id);
    return it == encounterAt.end() ? nullptr : &encounters[it->second];
}

NameId Journal::Place(const Instance& instance, Names& names) {
    struct Joined {
        std::string_view place;
        std::initializer_list<u32> instances;
    };
    static const Joined kJoined[] = {
        {"The Deadmines", {63}},
        {"Dire Maul", {230, 1276, 1277}},
        {"Razorfen Downs and Kraul", {233, 234}},
        {"Stratholme and Naxxramas", {236, 1292}},
        {"Sunken Temple", {237}},
        {"Ahn'Qiraj", {743, 744}},
        {"Auchindoun", {247, 250, 252, 253}},
        {"Hellfire Citadel", {248, 256, 259, 747}},
        {"Caverns of Time", {251, 255, 750}},
        {"Tempest Keep", {254, 257, 258, 749}},
        {"Coilfang Reservoir", {260, 261, 262, 748}},
        {"Sunwell Plateau and Magisters' Terrace", {249, 752}},
        {"Azjol-Nerub and Ahn'kahet", {271, 272}},
        {"Ulduar", {275, 277}},
        {"Icecrown Citadel", {276, 278, 280}},
        {"The Nexus and the Oculus", {281, 282, 756}},
        {"Utgarde Keep and Pinnacle", {285, 286}},
        {"The Stonecore and Deepholm", {67}},
        {"The Vortex Pinnacle and Throne of the Four Winds", {68, 74}},
        {"Grim Batol", {72}},
        {"Dragon Soul and Hour of Twilight", {186, 187}},
        {"Hellfire Citadel (raid)", {669}},
        {"Helheim and Maw of Souls", {727}},
        {"Atal'Dazar and Kings' Rest", {968, 1041}},
    };
    for (const Joined& joined : kJoined)
        if (std::find(joined.instances.begin(), joined.instances.end(), instance.id) != joined.instances.end())
            return names.Own(joined.place);
    return names.Text(instance.name);
}

bool IsEffectOfWorld(const Model& model) {
    const std::string_view stem = model.Stem();
    const usize digits = std::min(stem.find_first_not_of("0123456789"), stem.size());
    if (model.building || !model.path.starts_with("world/") || digits == 0 || digits > 2 ||
        !stem.substr(digits).starts_with("fx_"))
        return false;
    static constexpr std::string_view kScenery[] = {
        "waterfall", "campfire",  "bonfire",   "brazier",  "torch",     "_fog",      "fog_",       "smokestack",
        "lavafall",  "basecloud", "leyline",   "skybox",   "chimney",   "cloud",     "sunbeam",    "godray",
        "lightray",  "moonbeam",  "firefl",    "candle",   "ember",     "_ambient",  "environment", "firewall",
        "mediumfire", "smallfire", "largefire", "logfire",  "fireplace", "steam",     "_dust",      "drip",
        "_mist",     "snow",      "rain",      "sandstorm", "blowing",
    };
    return std::none_of(std::begin(kScenery), std::end(kScenery),
                        [&](std::string_view word) { return stem.find(word) != std::string_view::npos; });
}

// ---- Rows ------------------------------------------------------------------

usize Row::Depth() const {
    return static_cast<usize>(std::find(levels.begin(), levels.end(), 0u) - levels.begin());
}

Row& Rows::Put(std::initializer_list<NameId> levels, NameId heading, std::string_view key, std::string_view title,
               std::string_view note, u32 file, std::string_view look) {
    return Put(std::span<const NameId>(levels.begin(), levels.size()), heading, key, title, note, file, look);
}

Row& Rows::Put(std::span<const NameId> levels, NameId heading, std::string_view key, std::string_view title,
               std::string_view note, u32 file, std::string_view look) {
    Row made;
    std::copy_n(levels.begin(), std::min(levels.size(), Row::kLevels), made.levels.begin());
    std::string whole(reinterpret_cast<const char*>(made.levels.data()), sizeof(made.levels));
    whole += key;
    const auto [it, fresh] = rowAt_.try_emplace(std::move(whole), static_cast<u32>(rows_.size()));
    if (fresh) {
        made.heading = heading;
        rows_.push_back(std::move(made));
    }
    Row& row = rows_[it->second];
    files_.insert(file);
    if (fresh || look.empty()) {
        row.title = title;
        row.note = note;
    }
    row.looks.insert(look.empty() ? row.looks.begin() : row.looks.end(), {file, std::string(look)});
    return row;
}

void AddWord(Row& row, std::string_view word) {
    if (word.empty() || word == row.title)
        return;
    for (std::string_view rest = row.words; !rest.empty();) {
        const usize cut = rest.find('\n');
        if (rest.substr(0, cut) == word)
            return;
        rest = cut == std::string_view::npos ? std::string_view() : rest.substr(cut + 1);
    }
    if (!row.words.empty())
        row.words += '\n';
    row.words += word;
}

} // namespace whiteout::flakes::io::wow::smart

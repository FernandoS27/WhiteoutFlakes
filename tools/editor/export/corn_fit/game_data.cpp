// What the game's own data says of a host: its attributes, its missile
// speeds, its weather.

#include "fit_common.h"

#include "io/slk.h"

#include <cctype>
#include <map>
#include <span>
#include <string_view>

namespace whiteout::flakes::corn_fit {

std::vector<AttributeWrite> GameAttributes(const WeatherPatch& weather) {
    // A weather area is 512 game units, 5.12 simulation units, on a side.
    constexpr f32 kWeatherArea = 5.12f;
    const f32 side = kWeatherArea * static_cast<f32>(weather.areas);
    const f32 rate = static_cast<f32>(weather.areas * weather.areas);
    return {
        {"Game.LifespanMultiplier", {1, 0, 0, 0}},
        {"Game.EmissionRateMultiplier", {1, 0, 0, 0}},
        {"Game.SpeedMultiplier", {1, 0, 0, 0}},
        {"Game.ColorMultiplier", {1, 1, 1, 1}},
        {"Game.TeamColor", {1.0f, 0.0118f, 0.0118f, 1.0f}},
        {"Game.TargetPosition", {0, 0, 0, 0}},
        {"Game.Scale", {1, 0, 0, 0}},
        {"Weather.TileCenter", {0, 0, weather.height, 0}},
        {"Weather.Size", {side, side, 0, 0}},
        {"Weather.EmissionRate", {rate, 0, 0, 0}},
    };
}

TrailSpeed TrailSpeedOf(const ReadFn& read, const std::string& name) {
    TrailSpeed out;
    const auto lower = [](std::string s) {
        for (char& c : s)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    const std::string want = lower(name);
    if (want.empty() || !read)
        return out;
    // Each section's missile keys over the profile files: a unit's weapons
    // name theirs in its race's UnitFunc; an ability's speed is in its
    // AbilityFunc, its art there too in Classic and in AbilitySkin since
    // Reforged. The first a section gives a key holds.
    std::map<std::string, std::map<std::string, std::string>> sections;
    for (const char* file :
         {"HumanUnitFunc", "OrcUnitFunc", "NightElfUnitFunc", "UndeadUnitFunc", "NeutralUnitFunc",
          "CampaignUnitFunc", "HumanAbilityFunc", "OrcAbilityFunc", "NightElfAbilityFunc",
          "UndeadAbilityFunc", "NeutralAbilityFunc", "CampaignAbilityFunc", "CommonAbilityFunc",
          "ItemAbilityFunc", "AbilitySkin"}) {
        const std::optional<std::vector<u8>> bytes = read(std::string("Units\\") + file + ".txt");
        if (!bytes)
            continue;
        std::map<std::string, std::string>* section = nullptr;
        std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
        while (!text.empty()) {
            const std::size_t end = text.find('\n');
            std::string_view line = text.substr(0, end);
            text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                line.remove_suffix(1);
            if (line.size() > 2 && line.front() == '[' && line.back() == ']') {
                section = &sections[std::string(line.substr(1, line.size() - 2))];
            } else if (const std::size_t eq = line.find('=');
                       section != nullptr && eq != std::string_view::npos) {
                const std::string key = lower(std::string(line.substr(0, eq)));
                if (key.rfind("missile", 0) == 0)
                    section->emplace(key, std::string(line.substr(eq + 1)));
            }
        }
    }
    // A comma list per weapon; a model names a missile by its file name.
    const auto items = [](const std::string& list) {
        std::vector<std::string> out;
        std::size_t from = 0;
        while (from <= list.size()) {
            const std::size_t comma = std::min(list.find(',', from), list.size());
            out.push_back(list.substr(from, comma - from));
            from = comma + 1;
        }
        return out;
    };
    std::vector<f64> speeds;
    std::vector<std::string> ids;
    for (const auto& [id, keys] : sections) {
        const auto speedIt = keys.find("missilespeed");
        if (speedIt == keys.end())
            continue;
        const std::vector<std::string> each = items(speedIt->second);
        bool named = false;
        for (const char* key : {"missileart", "missileart:hd"}) {
            const auto art = keys.find(key);
            if (art == keys.end())
                continue;
            const std::vector<std::string> arts = items(art->second);
            for (std::size_t weapon = 0; weapon < arts.size(); ++weapon) {
                std::string stem = lower(arts[weapon]);
                stem = stem.substr(stem.find_last_of("\\/") + 1);
                stem = stem.substr(0, stem.rfind('.'));
                const f64 speed = std::atof(each[std::min(weapon, each.size() - 1)].c_str());
                if (stem == want && speed > 0.0) {
                    speeds.push_back(speed);
                    named = true;
                }
            }
        }
        if (named)
            ids.push_back(id);
    }
    if (speeds.empty())
        return out;
    std::sort(speeds.begin(), speeds.end());
    out.slowest = speeds.front();
    out.fastest = speeds.back();
    out.nominal = speeds[speeds.size() / 2];
    // The most that are named; the rest are counted.
    constexpr std::size_t kMostNamed = 4;
    for (std::size_t i = 0; i < ids.size() && i < kMostNamed; ++i)
        out.named += (i > 0 ? ", " : "") + ids[i];
    if (ids.size() > kMostNamed)
        out.named += " and " + std::to_string(ids.size() - kMostNamed) + " more";
    return out;
}

WeatherPatch WeatherOf(const ReadFn& read, const std::string& name) {
    WeatherPatch out;
    const auto stem = [](std::string_view path) {
        std::string lowered(path.substr(path.find_last_of("\\/") + 1));
        for (char& c : lowered)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return lowered.substr(0, lowered.rfind('.'));
    };
    const std::string want = stem(name);
    if (want.empty() || !read)
        return out;
    const std::optional<std::vector<u8>> bytes = read("TerrainArt\\Weather.slk");
    if (!bytes)
        return out;
    const io::SlkTable table = io::ParseSlk(std::span<const u8>(*bytes));
    const i32 model = table.FindColumn("modelFile");
    const i32 height = table.FindColumn("height");
    const i32 id = table.FindColumn("effectID");
    if (model < 0 || height < 0)
        return out;
    for (usize row = 1; row < table.RowCount(); ++row)
        if (stem(table.Cell(row, model)) == want) {
            out.height = static_cast<f32>(std::atof(std::string(table.Cell(row, height)).c_str()) /
                                          kWc3Units);
            out.named = id >= 0 ? std::string(table.Cell(row, id)) : want;
            break;
        }
    return out;
}

} // namespace whiteout::flakes::corn_fit

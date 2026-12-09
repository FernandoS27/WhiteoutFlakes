#include "features/d4_outfit_presets.h"

#include "ini_file.h"

#include <set>

namespace whiteout::flakes {

namespace {

constexpr const char* kLookKeys[4] = {"Face", "Hair", "Beard", "Jewelry"};

// A preset name becomes an ini section, and the section separator is '.'.
std::string PresetSection(std::string_view name) {
    std::string s(name);
    for (char& c : s)
        if (c == '.' || c == '[' || c == ']' || c == '=')
            c = '_';
    return s;
}

} // namespace

bool D4OutfitPreset::Empty() const {
    for (const std::string& s : items)
        if (!s.empty())
            return false;
    for (const std::string& s : looks)
        if (!s.empty())
            return false;
    return true;
}

std::vector<std::string> ListD4OutfitPresets(const std::filesystem::path& file) {
    ini::IniMap map;
    map.Load(file);
    std::set<std::string> names;
    for (const auto& [key, value] : map.values) {
        const auto dot = key.rfind('.');
        if (dot != std::string::npos)
            names.insert(key.substr(0, dot));
    }
    return {names.begin(), names.end()};
}

D4OutfitPreset ReadD4OutfitPreset(const std::filesystem::path& file, std::string_view name) {
    ini::IniMap map;
    map.Load(file);
    const std::string section = PresetSection(name) + ".";
    D4OutfitPreset preset;
    const auto read = [&](const std::string& key, std::string& out) {
        if (const std::string* v = map.Get(section + key))
            out = *v;
    };
    for (usize r = 0; r < D4OutfitPreset::kRows; ++r) {
        read("Slot" + std::to_string(r), preset.items[r]);
        read("Dye" + std::to_string(r), preset.dyes[r]);
    }
    for (usize l = 0; l < 4; ++l)
        read(kLookKeys[l], preset.looks[l]);
    if (const std::string* sheathed = map.Get(section + "Sheathed"))
        preset.sheathed = *sheathed == "1";
    return preset;
}

void WriteD4OutfitPreset(const std::filesystem::path& file, std::string_view name, const D4OutfitPreset& preset) {
    ini::IniMap map;
    map.Load(file);
    const std::string section = PresetSection(name) + ".";
    map.RemovePrefix(section);
    const auto write = [&](const std::string& key, const std::string& value) {
        if (!value.empty())
            map.Set(section + key, value);
    };
    for (usize r = 0; r < D4OutfitPreset::kRows; ++r) {
        write("Slot" + std::to_string(r), preset.items[r]);
        write("Dye" + std::to_string(r), preset.dyes[r]);
    }
    for (usize l = 0; l < 4; ++l)
        write(kLookKeys[l], preset.looks[l]);
    map.Set(section + "Sheathed", preset.sheathed ? "1" : "0");
    map.Save(file);
}

} // namespace whiteout::flakes

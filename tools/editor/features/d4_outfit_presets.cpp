#include "features/d4_outfit_presets.h"

#include "ini_file.h"

#include <array>
#include <set>

namespace whiteout::flakes {

namespace {

// What a preset's name becomes: an ini section, whose separator is '.'.
std::string SectionOf(std::string_view name) {
    std::string s = ini::IniMap::Trim(name);
    for (char& c : s)
        if (c == '.' || c == '[' || c == ']' || c == '=')
            c = '_';
    return s;
}

// A section of before, as words. Its rows were the body's slots, then the two
// hands; a hand's item goes where its type does, which for a barbarian's or a
// rogue's is a slot of its own now.
std::string OldWords(const ini::IniMap& map, const std::string& prefix) {
    constexpr std::array<const char*, 6> kSlots = {"chest", "legs", "gloves", "boots", "helm", "barding"};
    constexpr std::array<std::pair<const char*, const char*>, 4> kLooks = {
        {{"Face", "face:"}, {"Hair", "hair:"}, {"Beard", "beard:"}, {"Jewelry", "jewelry:"}}};
    std::string words;
    const auto word = [&](std::string_view key, const std::string* value) {
        if (!value || value->empty())
            return;
        words.append(words.empty() ? "" : ",").append(key).append(*value);
    };
    for (const auto& [key, name] : kLooks)
        word(name, map.Get(prefix + key));
    for (usize s = 0; s < kSlots.size(); ++s) {
        word(std::string(kSlots[s]) + ":", map.Get(prefix + "Slot" + std::to_string(s)));
        word(std::string(kSlots[s]) + "_dye:", map.Get(prefix + "Dye" + std::to_string(s)));
    }
    for (const char* hand : {"Slot6", "Slot7"})
        word("", map.Get(prefix + hand));
    const std::string* sheathed = map.Get(prefix + "Sheathed");
    if (!words.empty() && sheathed && *sheathed == "1")
        words += ",sheathed";
    return words;
}

std::optional<D4OutfitPreset> PresetIn(const ini::IniMap& map, const std::string& section) {
    const std::string prefix = section + ".";
    D4OutfitPreset preset;
    preset.name = section;
    if (const std::string* words = map.Get(prefix + "Outfit"))
        preset.words = *words;
    else
        preset.words = OldWords(map, prefix);
    if (preset.words.empty())
        return std::nullopt;
    if (const std::string* cls = map.Get(prefix + "Class"))
        preset.playerClass = *cls;
    else if (map.Get(prefix + "Slot5"))
        preset.playerClass = D4OutfitPreset::kMount;
    if (const std::string* gender = map.Get(prefix + "Gender"))
        preset.female = *gender == "female";
    return preset;
}

} // namespace

std::vector<D4OutfitPreset> ListD4OutfitPresets(const std::filesystem::path& file) {
    ini::IniMap map;
    map.Load(file);
    std::set<std::string> sections;
    for (const auto& [key, value] : map.values)
        if (const auto dot = key.rfind('.'); dot != std::string::npos)
            sections.insert(key.substr(0, dot));
    std::vector<D4OutfitPreset> out;
    for (const std::string& section : sections)
        if (auto preset = PresetIn(map, section))
            out.push_back(std::move(*preset));
    return out;
}

std::optional<D4OutfitPreset> ReadD4OutfitPreset(const std::filesystem::path& file, std::string_view name) {
    ini::IniMap map;
    map.Load(file);
    return PresetIn(map, SectionOf(name));
}

bool WriteD4OutfitPreset(const std::filesystem::path& file, const D4OutfitPreset& preset) {
    const std::string section = SectionOf(preset.name);
    if (section.empty())
        return false;
    ini::IniMap map;
    map.Load(file);
    map.RemovePrefix(section + ".");
    if (!preset.playerClass.empty())
        map.Set(section + ".Class", preset.playerClass);
    if (preset.playerClass != D4OutfitPreset::kMount)
        map.Set(section + ".Gender", preset.female ? "female" : "male");
    map.Set(section + ".Outfit", preset.words);
    return map.Save(file);
}

bool RemoveD4OutfitPreset(const std::filesystem::path& file, std::string_view name) {
    ini::IniMap map;
    map.Load(file);
    const std::string section = SectionOf(name);
    if (!PresetIn(map, section))
        return false;
    map.RemovePrefix(section + ".");
    return map.Save(file);
}

bool RenameD4OutfitPreset(const std::filesystem::path& file, std::string_view from, std::string_view to) {
    auto preset = ReadD4OutfitPreset(file, from);
    const std::string name = SectionOf(to);
    if (!preset || name.empty() || ReadD4OutfitPreset(file, name))
        return false;
    preset->name = name;
    // The new one first: a write that fails loses neither.
    return WriteD4OutfitPreset(file, *preset) && RemoveD4OutfitPreset(file, from);
}

} // namespace whiteout::flakes

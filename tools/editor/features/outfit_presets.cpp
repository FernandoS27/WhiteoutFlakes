#include "features/outfit_presets.h"

#include "ini_file.h"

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

} // namespace

std::optional<OutfitPreset> OutfitFile::In(const ini::IniMap& map, const std::string& section) const {
    const std::string prefix = section + ".";
    const std::string* words = map.Get(prefix + "Outfit");
    std::optional<OutfitPreset> preset;
    if (words && !words->empty())
        preset = OutfitPreset{{}, {}, false, *words};
    else if (old_ && !words)
        preset = old_(map, prefix);
    if (!preset)
        return std::nullopt;
    preset->name = section;
    if (const std::string* cls = map.Get(prefix + "Class"))
        preset->playerClass = *cls;
    if (const std::string* gender = map.Get(prefix + "Gender"))
        preset->female = *gender == "female";
    return preset;
}

std::vector<OutfitPreset> OutfitFile::List() const {
    ini::IniMap map;
    map.Load(file_);
    std::set<std::string> sections;
    for (const auto& [key, value] : map.values)
        if (const auto dot = key.rfind('.'); dot != std::string::npos)
            sections.insert(key.substr(0, dot));
    std::vector<OutfitPreset> out;
    for (const std::string& section : sections)
        if (auto preset = In(map, section))
            out.push_back(std::move(*preset));
    return out;
}

std::optional<OutfitPreset> OutfitFile::Read(std::string_view name) const {
    ini::IniMap map;
    map.Load(file_);
    return In(map, SectionOf(name));
}

bool OutfitFile::Write(const OutfitPreset& preset) const {
    const std::string section = SectionOf(preset.name);
    if (section.empty())
        return false;
    ini::IniMap map;
    map.Load(file_);
    map.RemovePrefix(section + ".");
    if (!preset.playerClass.empty())
        map.Set(section + ".Class", preset.playerClass);
    if (genderless_ != "*" && (preset.playerClass.empty() || preset.playerClass != genderless_))
        map.Set(section + ".Gender", preset.female ? "female" : "male");
    map.Set(section + ".Outfit", preset.words);
    return map.Save(file_);
}

bool OutfitFile::Remove(std::string_view name) const {
    ini::IniMap map;
    map.Load(file_);
    const std::string section = SectionOf(name);
    if (!In(map, section))
        return false;
    map.RemovePrefix(section + ".");
    return map.Save(file_);
}

bool OutfitFile::Rename(std::string_view from, std::string_view to) const {
    auto preset = Read(from);
    const std::string name = SectionOf(to);
    if (!preset || name.empty() || Read(name))
        return false;
    preset->name = name;
    // The new one first: a write that fails loses neither.
    return Write(*preset) && Remove(from);
}

std::filesystem::file_time_type OutfitFile::Written() const {
    std::error_code ec;
    return std::filesystem::last_write_time(file_, ec);
}

} // namespace whiteout::flakes

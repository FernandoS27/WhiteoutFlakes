#include "features/d4_outfit_presets.h"

#include "ini_file.h"

#include <array>
#include <utility>

namespace whiteout::flakes {

namespace {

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

std::optional<OutfitPreset> OldPreset(const ini::IniMap& map, const std::string& prefix) {
    OutfitPreset preset;
    preset.words = OldWords(map, prefix);
    if (preset.words.empty())
        return std::nullopt;
    if (map.Get(prefix + "Slot5"))
        preset.playerClass = kD4MountOutfit;
    return preset;
}

} // namespace

OutfitFile D4Outfits(std::filesystem::path file) {
    return OutfitFile(std::move(file), OldPreset, kD4MountOutfit);
}

} // namespace whiteout::flakes

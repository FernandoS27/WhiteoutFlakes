#include "features/d3_outfit_presets.h"

#include "features/d3_visual_slots.h"
#include "ini_file.h"

#include <utility>

namespace whiteout::flakes {

namespace {

std::optional<OutfitPreset> OldPreset(const ini::IniMap& map, const std::string& prefix) {
    OutfitPreset preset;
    const auto word = [&](std::string_view key, std::string_view value) {
        preset.words.append(preset.words.empty() ? "" : ",").append(key).append(value);
    };
    bool any = false;
    for (const D3VisualSlot& slot : kD3VisualSlots) {
        const std::string n = std::to_string(slot.ordinal), key(slot.cliName);
        if (const std::string* item = map.Get(prefix + "Slot" + n))
            word(key + ":", *item), any = true;
        if (const std::string* dye = map.Get(prefix + "Dye" + n))
            word(key + "_dye:", *dye);
    }
    // One saved naked has this alone.
    const std::string* sheathed = map.Get(prefix + "Sheathed");
    if (sheathed && *sheathed == "1")
        word("sheathed", {});
    if (!any && !sheathed)
        return std::nullopt;
    return preset;
}

} // namespace

OutfitFile D3Outfits(std::filesystem::path file) {
    return OutfitFile(std::move(file), OldPreset);
}

} // namespace whiteout::flakes

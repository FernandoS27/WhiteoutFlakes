#include "features/d2r_names.h"

#include "localization.h"

#include <array>
#include <string_view>
#include <utility>

namespace whiteout::flakes {

namespace {

constexpr std::array<const char*, 21> kColourKeys = {
    "d2r_wardrobe.colour.white",         "d2r_wardrobe.colour.light_grey",   "d2r_wardrobe.colour.dark_grey",
    "d2r_wardrobe.colour.black",         "d2r_wardrobe.colour.light_blue",   "d2r_wardrobe.colour.dark_blue",
    "d2r_wardrobe.colour.crystal_blue",  "d2r_wardrobe.colour.light_red",    "d2r_wardrobe.colour.dark_red",
    "d2r_wardrobe.colour.crystal_red",   "d2r_wardrobe.colour.light_green",  "d2r_wardrobe.colour.dark_green",
    "d2r_wardrobe.colour.crystal_green", "d2r_wardrobe.colour.light_yellow", "d2r_wardrobe.colour.dark_yellow",
    "d2r_wardrobe.colour.light_gold",    "d2r_wardrobe.colour.dark_gold",    "d2r_wardrobe.colour.light_purple",
    "d2r_wardrobe.colour.dark_purple",   "d2r_wardrobe.colour.orange",       "d2r_wardrobe.colour.bright_white"};

} // namespace

const char* D2rStanceName(const std::string& code) {
    constexpr std::array<std::pair<std::string_view, const char*>, 14> kNames = {{
        {"hth", "wardrobe.stance.unarmed"},
        {"1hs", "wardrobe.stance.one_hand"},
        {"1ht", "wardrobe.stance.one_hand_thrust"},
        {"2hs", "wardrobe.stance.two_hand"},
        {"2ht", "wardrobe.stance.two_hand_thrust"},
        {"stf", "wardrobe.stance.staff"},
        {"bow", "wardrobe.stance.bow"},
        {"xbw", "wardrobe.stance.crossbow"},
        {"1ss", "wardrobe.stance.two_weapons"},
        {"1js", "d2r_wardrobe.stance.swing_thrust"},
        {"1st", "d2r_wardrobe.stance.thrust_swing"},
        {"1jt", "d2r_wardrobe.stance.two_thrusts"},
        {"ht1", "d2r_wardrobe.stance.claw"},
        {"ht2", "d2r_wardrobe.stance.two_claws"},
    }};
    for (const auto& [name, key] : kNames)
        if (code == name)
            return i18n::tr(key);
    return code.c_str();
}

const char* D2rColourName(i32 colour) {
    return i18n::tr(kColourKeys[static_cast<usize>(colour)]);
}

} // namespace whiteout::flakes

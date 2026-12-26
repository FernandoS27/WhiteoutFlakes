#include "io/d3/d3_plain_looks.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>

namespace whiteout::flakes::io {

namespace {

struct Family {
    std::string_view file; ///< As the Actors spell it, lowercase
    std::string_view type;
    std::string_view name; ///< As Items.stl spells it
    /// The number before the first an expansion's own Actors (`x1_`) have of
    /// the normal tier; 0 for a family that expansion brought.
    i32 later = 0;
    /// The last number of the normal tier that has a name.
    i32 named = 99;
};

constexpr Family kFamilies[] = {
    {"helm", "Helm", "Helm"},
    {"voodoomask", "VoodooMask", "VoodooMask", 204, 4},
    {"spiritstone", "SpiritStone_Monk", "SpiritStone", 204},
    {"wizardhat", "WizardHat", "WizardHat", 204},
    {"shoulderpads", "Shoulders", "Shoulders"},
    {"chestarmor", "ChestArmor", "ChestArmor"},
    {"cloak", "Cloak", "Cloak", 204},
    {"gloves", "Gloves", "Gloves"},
    {"pants", "Legs", "Pants"},
    {"boots", "Boots", "Boots"},
    {"axe", "Axe", "Axe_1H", 300},
    {"twohandedaxe", "Axe2H", "Axe_2H", 300},
    {"sword", "Sword", "Sword_1H", 300},
    {"twohandedsword", "Sword2H", "Sword_2H", 300},
    {"mace", "Mace", "Mace_1H", 300},
    {"twohandedmace", "Mace2H", "Mace_2H", 300},
    {"dagger", "Dagger", "Dagger", 300},
    {"ceremonialdagger", "CeremonialDagger", "CeremonialDagger_1H", 300},
    {"fistweapon", "FistWeapon", "FistWeapon_1H", 300},
    {"mightyweapon_1h", "MightyWeapon1H", "MightyWeapon1H", 300},
    {"mightyweapon_2h", "MightyWeapon2H", "MightyWeapon2H", 300},
    {"flail1h", "Flail1H", "Flail_1H"},
    {"flail2h", "Flail2H", "Flail_2H"},
    {"scythe", "Scythe1H", "Scythe_1H"},
    {"twohandedscythe", "Scythe2H", "Scythe_2H"},
    {"polearm", "Polearm", "Polearm", 300},
    {"spear", "Spear", "Spear", 300},
    {"staff", "Staff", "Staff", 300},
    {"combatstaff", "CombatStaff", "CombatStaff_2H", 300},
    {"wand", "Wand", "Wand", 300},
    {"bow", "Bow", "Bow", 300},
    {"xbow", "Crossbow", "Crossbow", 300, 7},
    {"handxbow", "HandXBow", "HandXbow", 300},
    {"shield", "Shield", "Shield", 207},
    {"crushield", "CrusaderShield", "CrusaderShield", 0, 7},
    {"quiver", "Quiver", "Quiver", 205},
    {"mojo", "Mojo", "Mojo", 204},
    {"orb", "Orb", "Orb", 204},
    {"talisman", "NecromancerOffhand", "NecromancerTalisman"},
};

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

/// Take @p end off @p s.
bool Chop(std::string_view& s, std::string_view end) {
    if (!s.ends_with(end))
        return false;
    s.remove_suffix(end.size());
    return true;
}

} // namespace

std::optional<D3PlainLook> D3PlainLookOf(std::string_view stem) {
    const std::string lower = Lower(stem);
    std::string_view s = lower;
    // `x1_`, `p6_`: what it came with. p6's Actors are families of their own.
    const bool expansion = s.starts_with("x1_");
    if (const usize bar = s.find('_');
        expansion || (s.starts_with('p') && bar > 1 && bar != s.npos &&
                      s.substr(1, bar - 1).find_first_not_of("0123456789") == s.npos))
        s.remove_prefix(bar + 1);

    if (s.size() < 3 || !std::isdigit(static_cast<unsigned char>(s[s.size() - 1])) ||
        !std::isdigit(static_cast<unsigned char>(s[s.size() - 2])))
        return std::nullopt;
    const i32 which = (s[s.size() - 2] - '0') * 10 + (s[s.size() - 1] - '0');
    s.remove_suffix(2);
    if (which == 0 || !Chop(s, "_base_"))
        return std::nullopt;
    constexpr std::array<std::string_view, 3> kTiers = {"_norm", "_nightmare", "_hell"};
    i32 tier = 0;
    while (tier < 3 && !Chop(s, kTiers[static_cast<usize>(tier)]))
        ++tier;
    if (tier == 3)
        return std::nullopt;

    for (const Family& f : kFamilies) {
        if (f.file != s)
            continue;
        D3PlainLook look;
        look.type = f.type;
        look.number = expansion && tier == 0 && f.later != 0 ? f.later + which : tier * 100 + which;
        if (look.number > 100 || look.number <= f.named) {
            char number[16];
            std::snprintf(number, sizeof(number), "_%03d", look.number);
            look.nameKey = std::string(f.name) + number;
        }
        return look;
    }
    return std::nullopt;
}

std::string_view D3TypeOfFamily(std::string_view family) {
    const auto at = std::find_if(std::begin(kFamilies), std::end(kFamilies),
                                 [&](const Family& f) { return f.file == family; });
    return at == std::end(kFamilies) ? std::string_view() : at->type;
}

} // namespace whiteout::flakes::io

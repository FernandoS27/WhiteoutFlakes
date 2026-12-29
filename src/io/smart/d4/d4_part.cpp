#if WDX_ENABLE_D4

#include "io/smart/d4/d4_part.h"

#include <array>

namespace whiteout::flakes::io::d4::smart {

std::string_view ClassOfCode(std::string_view code) {
    static constexpr std::array<std::array<std::string_view, 2>, 8> kClasses = {{{"bar", "Barbarian"},
                                                                                  {"dru", "Druid"},
                                                                                  {"nec", "Necromancer"},
                                                                                  {"rog", "Rogue"},
                                                                                  {"sor", "Sorcerer"},
                                                                                  {"spi", "Spiritborn"},
                                                                                  {"pal", "Paladin"},
                                                                                  {"war", "Warlock"}}};
    for (const auto& [known, name] : kClasses)
        if (code == known)
            return name;
    return {};
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4

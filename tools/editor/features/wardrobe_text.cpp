#include "features/wardrobe_text.h"

#include <algorithm>
#include <utility>

namespace whiteout::flakes {

char32_t NextChar(std::string_view s, usize& at) {
    const u8 lead = static_cast<u8>(s[at++]);
    usize more = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
    char32_t c = more == 3 ? lead & 0x07u : more == 2 ? lead & 0x0Fu : more == 1 ? lead & 0x1Fu : lead;
    for (; more > 0 && at < s.size(); --more)
        c = c << 6 | (static_cast<u8>(s[at++]) & 0x3Fu);
    return c;
}

namespace {

// Lower case in the alphabets the games write: Latin, Greek and Cyrillic.
char32_t Lower(char32_t c) {
    if ((c >= U'A' && c <= U'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9) ||
        (c >= 0x410 && c <= 0x42F))
        return c + 0x20;
    if (c >= 0x400 && c <= 0x40F)
        return c + 0x50;
    if (c >= 0x139 && c <= 0x148)
        return c % 2 ? c + 1 : c;
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177))
        return c | 1;
    if (c >= 0x179 && c <= 0x17E)
        return c % 2 ? c + 1 : c;
    return c;
}

} // namespace

std::u32string Folded(std::string_view s) {
    std::u32string out;
    for (usize at = 0; at < s.size();)
        out.push_back(Lower(NextChar(s, at)));
    return out;
}

bool MatchesSearch(std::initializer_list<std::string_view> texts, std::string_view search) {
    const std::u32string want = Folded(search);
    return std::any_of(texts.begin(), texts.end(),
                       [&](std::string_view text) { return Folded(text).find(want) != std::u32string::npos; });
}

std::string_view GameLocaleOf(std::string_view languageCode) {
    constexpr std::pair<std::string_view, std::string_view> kLocales[] = {
        {"en", "enUS"},    {"es", "esES"}, {"de", "deDE"}, {"fr", "frFR"},      {"it", "itIT"}, {"pt-br", "ptBR"},
        {"ru", "ruRU"},    {"zh", "zhCN"}, {"zh-hant", "zhTW"}, {"ja", "jaJP"}, {"ko", "koKR"}, {"pl", "plPL"},
        {"tr", "trTR"},
    };
    for (const auto& [code, locale] : kLocales)
        if (code == languageCode)
            return locale;
    return {};
}

} // namespace whiteout::flakes

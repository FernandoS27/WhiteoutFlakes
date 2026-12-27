#if WDX_ENABLE_D4

#include "io/smart/d4/d4_part.h"

#include "io/name_filter.h" // LowerAscii
#include "io/progress.h"
#include "io/smart/read_files.h"

#include <algorithm>
#include <array>

namespace whiteout::flakes::io::d4::smart {

std::vector<std::string_view> SplitAt(std::string_view s, std::string_view marks) {
    std::vector<std::string_view> out;
    while (!s.empty()) {
        const usize end = std::min(s.find_first_of(marks), s.size());
        if (end != 0)
            out.push_back(s.substr(0, end));
        s.remove_prefix(std::min(end + 1, s.size()));
    }
    return out;
}

namespace {

template <typename Words>
std::string JoinAll(const Words& words, std::string_view between) {
    std::string out;
    for (usize i = 0; i < words.size(); ++i) {
        if (i != 0)
            out += between;
        out += words[i];
    }
    return out;
}

} // namespace

std::string Join(std::span<const std::string> words, std::string_view between) {
    return JoinAll(words, between);
}
std::string Join(std::span<const std::string_view> words, std::string_view between) {
    return JoinAll(words, between);
}

std::string Capital(std::string_view s) {
    std::string out(s);
    if (!out.empty() && out[0] >= 'a' && out[0] <= 'z')
        out[0] = static_cast<char>(out[0] - ('a' - 'A'));
    return out;
}

std::string Fold(std::string_view s) {
    std::string out;
    for (const char each : s)
        if (const char c = static_cast<char>(LowerAscii(each)); (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            out += c;
    return out;
}

std::string Tidy(std::string_view s) {
    std::string out;
    for (const char c : s) {
        const bool blank = c == ' ' || c == '\t' || c == '\n' || c == '\r';
        if (!blank)
            out += c;
        else if (!out.empty() && out.back() != ' ')
            out += ' ';
    }
    if (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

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

void InParallel(usize count, const std::function<void(usize)>& each) {
    ProgressMonitor inert;
    ForEachFile(count, inert, each);
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4

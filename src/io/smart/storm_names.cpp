#include "io/smart/storm_names.h"

#include "io/smart/sc2_families.h" // Sc2NumberAt

#include <algorithm>
#include <array>
#include <utility>

namespace whiteout::flakes::io {

namespace {

/// What a file is of a look, where it is not the look itself. Whole words: Barbarian's
/// `deathknight` is a skin.
constexpr std::array<std::string_view, 25> kParts = {
    "death",   "deatha", "deathb",     "deathragdoll", "deathacid", "deathfire",  "deatheviscerate", "deathadd", "birth",
    "birthadd", "low",   "background", "bg",           "holo",      "home",       "hearth",          "shield",   "prtmdl",
    "impact",  "missile", "projectile", "timeout",     "placement", "defused",    "polymorph"};
constexpr std::array<std::string_view, 13> kBuildingParts = {
    "damage", "damaged", "damageheavy", "damagelight", "damheavy", "damlight", "dh",
    "dl",     "rubble",  "explosion",   "exp",         "dead",     "progress"};

/// Heroes of several models, under one name.
constexpr std::array<std::pair<std::string_view, std::string_view>, 4> kOneHero = {{
    {"dvamech", "dva"},
    {"lostbaleog", "lostvikings"},
    {"losterik", "lostvikings"},
    {"lostolaf", "lostvikings"},
}};
/// What else files call a hero, or something only that hero has. The game's data
/// says whose they are.
constexpr std::array<std::pair<std::string_view, std::string_view>, 20> kOtherNames = {{
    {"barbarian", "d3barbarianf"},
    {"d3barbarian", "d3barbarianf"},
    {"crusader", "d3crusaderf"},
    {"demonhunter", "d3demonhunterf"},
    {"d3demonhunter", "d3demonhunterf"},
    {"monk", "d3monkm"},
    {"witchdoctor", "d3witchdoctorm"},
    {"tinker", "gazlowe"},
    {"goblintinker", "gazlowe"},
    {"grunty", "murky"},
    {"alexdragon", "alexstrasza"},
    {"voidminion", "xalatath"},
    {"warfield", "sgthammer"},
    {"siegetank", "sgthammer"},
    {"misha", "rexxar"},
    {"lunara", "dryad"},
    {"arthanis", "artanis"},
    {"mei", "meiow"},
    {"gryphon", "falstad"},
    {"portraitfenix", "fenix"},
}};
/// A name this long is not the start of an unrelated one.
constexpr usize kLongHero = 4, kLongOther = 5;

bool Digit(char c) {
    return c >= '0' && c <= '9';
}

template <usize N>
bool OneOf(std::string_view word, const std::array<std::string_view, N>& words) {
    return std::find(words.begin(), words.end(), word) != words.end();
}

template <usize N>
std::string_view Find(std::string_view name, const std::array<std::pair<std::string_view, std::string_view>, N>& names) {
    const auto it = std::find_if(names.begin(), names.end(), [&](const auto& each) { return each.first == name; });
    return it == names.end() ? std::string_view() : it->second;
}

bool IsPart(std::string_view word, std::string_view next, std::string_view kind) {
    // `ghost_mat` is what a ghost is drawn in; `ghost` alone is a skin.
    return word == "mat" || next == "mat" || (word.size() > 3 && word.starts_with("var") && Digit(word[3])) ||
           OneOf(word, kParts) || (kind == "building" && OneOf(word, kBuildingParts));
}

} // namespace

StormName SplitStormName(std::string_view stem) {
    StormName out;
    if (const usize n = stem.size();
        n > 4 && stem[n - 4] == '_' && stem[n - 3] == 'v' && Digit(stem[n - 2]) && Digit(stem[n - 1]))
        stem.remove_suffix(4);
    out.whole = out.look = stem;
    const auto wordAt = [&](usize from) { return stem.substr(from, stem.find('_', from) - from); };
    const bool storm = stem.starts_with("storm_");
    // The part comes after the words that say what it is a part of.
    for (usize from = 0, at = 0; from < stem.size(); ++at) {
        const std::string_view word = wordAt(from);
        const usize next = from + word.size() + 1;
        if (storm && at == 1)
            out.kind = word;
        else if (storm && at == 2)
            out.subject = word;
        else if (at > 0 && IsPart(word, next < stem.size() ? wordAt(next) : std::string_view(), out.kind)) {
            out.look = stem.substr(0, from - 1);
            out.part = stem.substr(from);
            break;
        }
        from = next;
    }
    out.look = out.look.substr(0, Sc2NumberAt(out.look));
    return out;
}

void StormHeroes::Learn(std::string_view subject) {
    const std::string_view one = Find(subject, kOneHero);
    heroes_.emplace(one.empty() ? subject : one);
}

std::string StormHeroes::HeroOf(std::string_view subject) const {
    for (usize n = subject.size(); n > 0; --n) {
        const std::string_view name = subject.substr(0, n);
        const bool all = n == subject.size();
        if ((all || n >= kLongHero) && IsHero(name))
            return std::string(name);
        if (!all && n < kLongOther)
            continue;
        std::string_view other = Find(name, kOneHero);
        if (other.empty())
            other = Find(name, kOtherNames);
        if (!other.empty() && IsHero(other))
            return std::string(other);
    }
    return {};
}

} // namespace whiteout::flakes::io

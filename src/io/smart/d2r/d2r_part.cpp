#if WDX_ENABLE_D2R

#include "io/smart/d2r/d2r_part.h"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace whiteout::flakes::io::d2r::smart {

namespace {

/// How a word of a file's name is written in a title; an empty one is left out.
const std::unordered_map<std::string_view, std::string_view>& Spelled() {
    static const std::unordered_map<std::string_view, std::string_view> kSpelled = {
        {"lft", "left"}, {"rt", "right"}, {"l", "left"}, {"r", "right"}, {"lg", "large"}, {"lrg", "large"},
        {"sm", "small"}, {"med", "medium"}, {"int", "inside"}, {"ext", "outside"}, {"hvy", "heavy"},
        {"lit", "light"}, {"larm", "left arm"}, {"rarm", "right arm"}, {"lhand", "left hand"},
        {"rhand", "right hand"}, {"puddlestones", "puddle stones"}, {"bonepile", "bone pile"},
        {"rockwall", "rock wall"}, {"floortile", "floor tile"}, {"floortiles", "floor tiles"},
        {"treewall", "tree wall"}, {"rubblesmall", "rubble, small"}, {"blooddrips", "blood drips"},
        {"puddlewall", "puddle wall"}, {"riverbank", "river bank"}, {"cliffwall", "cliff wall"},
        {"dryrack", "drying rack"}, {"spikedcolumn", "spiked column"}, {"cabient", "cabinet"},
        {"fragmant", "fragment"}, {"pharoah", "pharaoh"}, {"outter", "outer"}, {"garg", "gargoyle"},
        {"bonebanner", "bone banner"}, {"skullpile", "skull pile"}, {"lumberpile", "lumber pile"},
        {"brickpile", "brick pile"}, {"sackpile", "sack pile"}, {"stonepatch", "stone patch"},
        {"baallair", "Worldstone Keep"}, {"rd", "round"}, {"sq", "square"}, {"bl", ""}, {"pf", ""}, {"rmo", ""},
        {"cstm", "custom"}, {"cnr", "corner"}, {"conc", "concave"}, {"seg", "segment"}, {"dmg", "damaged"},
        {"noskirt", "without skirt"}, {"nofloor", "without floor"}, {"nonfloor", "without floor"},
        {"inv", "inverted"}, {"smallcacti", "small cacti"},
    };
    return kSpelled;
}

constexpr std::array<std::string_view, 2> kBodyParts[] = {
    {"torso", "body"}, {"head", "head"}, {"larm", "left arm"}, {"rarm", "right arm"}, {"legs", "legs"},
    {"lhand", "left hand"}, {"rhand", "right hand"}, {"shield", "shield"}, {"special", "extra piece"}};
constexpr std::array<std::string_view, 2> kWeights[] = {
    {"lit", "light armor"}, {"med", "medium armor"}, {"hvy", "heavy armor"}, {"hev", "heavy armor"}};

/// Behind a name they tell one of several from the next.
constexpr std::string_view kSides[] = {"l", "r", "left", "right", "lft", "rt", "a", "b", "c", "d",
                                       "e", "f", "g",    "h",     "i",   "x",  "n"};

bool IsLetter(char c) {
    return c >= 'a' && c <= 'z';
}
bool IsDigit(char c) {
    return c >= '0' && c <= '9';
}

/// Without `_lod0` and the extension, of the kinds that rows open.
std::string_view Stem(std::string_view name, bool lodAlone) {
    for (const std::string_view end : {".model", ".particles", ".json"})
        if (name.ends_with(end))
            return Without(name.substr(0, name.size() - end.size()), "_lod0");
    return lodAlone ? Without(name, "_lod0") : name;
}

std::string NumberText(std::string_view digits) {
    const usize first = std::min(digits.find_first_not_of('0'), digits.size() - 1);
    return std::string(digits.substr(first));
}

} // namespace

std::string_view ActName(char digit) {
    static constexpr std::string_view kActs[] = {"Act I", "Act II", "Act III", "Act IV", "Act V"};
    return digit >= '1' && digit <= '5' ? kActs[digit - '1'] : std::string_view();
}

std::string_view ClassOfCode(std::string_view code) {
    static constexpr std::array<std::string_view, 2> kClasses[] = {
        {"ama", "Amazon"},    {"sor", "Sorceress"}, {"nec", "Necromancer"}, {"pal", "Paladin"},
        {"bar", "Barbarian"}, {"dru", "Druid"},     {"ass", "Assassin"},    {"war", "Warlock"}};
    for (const auto& [known, name] : kClasses)
        if (code == known)
            return name;
    return {};
}

std::string_view Without(std::string_view s, std::string_view end) {
    return s.ends_with(end) ? s.substr(0, s.size() - end.size()) : s;
}

Strings Runs(std::string_view s, bool numbers) {
    Strings out;
    for (usize at = 0; at < s.size();) {
        const bool letter = IsLetter(s[at]);
        if (!letter && !(numbers && IsDigit(s[at]))) {
            ++at;
            continue;
        }
        usize end = at;
        while (end < s.size() && (letter ? IsLetter(s[end]) : IsDigit(s[end])))
            ++end;
        out.emplace_back(s.substr(at, end - at));
        at = end;
    }
    return out;
}

Strings Numbers(std::string_view s) {
    Strings out = Runs(s, true);
    std::erase_if(out, [](const std::string& run) { return !IsDigit(run[0]); });
    return out;
}

std::string NoDigits(std::string_view s) {
    std::string out(s);
    std::erase_if(out, IsDigit);
    return out;
}

std::string NoDigitsBehind(std::string_view s) {
    while (!s.empty() && IsDigit(s.back()))
        s.remove_suffix(1);
    return std::string(s);
}

std::string Replaced(std::string_view s, std::string_view from, std::string_view to) {
    std::string out;
    for (;;) {
        const usize at = s.find(from);
        out += s.substr(0, at);
        if (at == std::string_view::npos)
            return out;
        out += to;
        s.remove_prefix(at + from.size());
    }
}

std::string InOneLine(std::initializer_list<std::string_view> parts) {
    std::string out;
    for (const std::string_view part : parts)
        if (!part.empty()) {
            out += out.empty() ? "" : ", ";
            out += part;
        }
    return out;
}

Strings WordsOf(std::string_view fileName) {
    return Runs(Stem(fileName, true));
}

std::string_view WrittenOut(std::string_view word) {
    const auto it = Spelled().find(word);
    return it == Spelled().end() ? word : it->second;
}

std::string Speak(std::span<const std::string> words) {
    std::vector<std::string_view> out;
    for (const std::string& word : words)
        if (const std::string_view shown = WrittenOut(word); !shown.empty() && (out.empty() || out.back() != shown))
            out.push_back(shown);
    return Capital(Join(out));
}

NameParts PartsOfName(std::string_view fileName) {
    NameParts out;
    Strings runs = Runs(Stem(fileName, false), true);
    for (const std::string& run : runs) {
        const bool side = std::find(std::begin(kSides), std::end(kSides), run) != std::end(kSides);
        if (IsDigit(run[0]) || (side && runs.size() > 1))
            out.which.emplace_back(run == "l" || run == "lft" ? "left" : run == "r" || run == "rt" ? "right" : run);
        else
            out.thing.push_back(run);
    }
    if (out.thing.empty())
        out.thing = std::move(runs);
    return out;
}

std::string Label(std::span<const std::string> which, std::string_view more) {
    std::string out;
    for (const std::string& each : which) {
        out += out.empty() ? "" : " ";
        out += IsDigits(each) ? NumberText(each) : each;
    }
    if (!more.empty()) {
        out += out.empty() ? "" : " ";
        out += more;
    }
    return Capital(Tidy(out));
}

std::string PartLabel(std::string_view fileName) {
    const Strings all = Runs(Stem(fileName, false), true);
    Strings words = all;
    std::erase_if(words, IsSilentInEffects);
    if (words.empty() || IsDigits(words[0]))
        words = all;
    for (std::string& word : words)
        for (const auto& [known, name] : kBodyParts)
            if (word == known) {
                word = name;
                break;
            }
    for (const auto& [known, name] : kWeights)
        if (words.size() > 1 && words.back() == known) {
            words.pop_back();
            return Speak(words) + ", " + std::string(name);
        }
    return Speak(words);
}

std::string PlainName(std::string_view fileName) {
    const Strings all = WordsOf(fileName);
    Strings words = all;
    std::erase_if(words, IsSilentInEffects);
    return Speak(words.empty() ? all : words);
}

std::string EffectLabel(std::string_view fileName) {
    Strings words = WordsOf(fileName);
    std::erase_if(words, IsSilentInEffects);
    return words.empty() ? "Effect" : "Effect: " + Lower(Speak(words));
}

} // namespace whiteout::flakes::io::d2r::smart

#endif // WDX_ENABLE_D2R

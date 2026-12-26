#include "io/smart/wow/creatures_titles.h"

#include "io/name_filter.h" // LowerAscii

#include <algorithm>

namespace whiteout::flakes::io::wow::smart {

namespace {

/// Words a file name has for the makers.
constexpr std::string_view kDropped =
    "igc hd sdr low megalow lowpoly lowres creature vehicle legacy nofx noeffect state doodad bp mdmount xp exp icg "
    "pa be";
/// Words that tell one creature of a kind from another of it, but do not name it.
constexpr std::string_view kCommon =
    "mount pet male female boss caster warrior baby child kid critter large small giant mini cub armored fel void "
    "fire frost ice water earth air wild mother epic elite m f riding priest mage hunter medium heavy light old "
    "young spiked elder khan lord king queen draenor outland northrend primal mutant celestial spectral ghost";
/// No name begins or ends with one, in the languages of the game.
constexpr std::string_view kSmallWords =
    "the of a an and to in for with le la les de du des der die das von el los las del il lo di da do dos und et y "
    "e";

struct Rewrite {
    std::string_view from, to;
};
/// Where the files spell it in a way of their own.
constexpr Rewrite kSpellings[] = {
    {"hozu", "Hozen"},
    {"verming", "Virmen"},
    {"etherial", "Ethereal"},
    {"valkier", "Val'kyr"},
    {"krakken", "Kraken"},
    {"felorc", "Fel Orc"},
    {"protodragon", "Proto-Dragon"},
    {"protodrake", "Proto-Drake"},
    {"direwolf", "Dire Wolf"},
    {"mountaingiant", "Mountain Giant"},
    {"facelessone", "Faceless One"},
    {"dragonwhelp", "Dragon Whelp"},
    {"fellord", "Fel Lord"},
    {"corehound", "Core Hound"},
    {"windserpent", "Wind Serpent"},
    {"carrionbird", "Carrion Bird"},
    {"warpstalker", "Warp Stalker"},
    {"ii", "II"},
};
/// The forms of a druid, `druidbearhmtauren`.
constexpr Rewrite kForms[] = {
    {"bear", "Bear Form"},     {"cat", "Cat Form"},         {"owlbear", "Moonkin Form"}, {"flight", "Flight Form"},
    {"travel", "Travel Form"}, {"aquatic", "Aquatic Form"}, {"tree", "Tree of Life"},
};
constexpr Rewrite kDruids[] = {
    {"hm", "Highmountain"},
    {"hmtauren", "Highmountain tauren"},
    {"kultiran", "Kul Tiran"},
    {"zandalari", "Zandalari"},
};
/// What tells the looks of a row apart.
constexpr Rewrite kLooks[] = {
    {"sdr", "Standard detail"}, {"low", "low detail"}, {"megalow", "low detail"}, {"lowres", "low detail"},
    {"lowpoly", "low detail"},  {"arml", "left arm"},  {"armr", "right arm"},     {"nofx", "no effects"},
};

std::string_view RewriteOf(std::string_view word, std::span<const Rewrite> list) {
    const auto it = std::find_if(list.begin(), list.end(), [&](const Rewrite& each) { return each.from == word; });
    return it == list.end() ? std::string_view() : it->to;
}

std::string Lower(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        c = static_cast<char>(LowerAscii(c));
    return out;
}

char Upper(char c) {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - ('a' - 'A')) : c;
}

void AddPart(std::string& text, std::string_view part, std::string_view between) {
    if (part.empty())
        return;
    if (!text.empty())
        text += between;
    text += part;
}

bool HasWholeWord(std::string_view text, std::string_view word) {
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    for (usize at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1))
        if ((at == 0 || !letter(text[at - 1])) && (at + word.size() == text.size() || !letter(text[at + word.size()])))
            return true;
    return false;
}

struct Common {
    std::string_view text;
    u32 names = 0;
};

/// The words most of the names share: `Bear` of Brown Bear, Bear Cub and Old Bear.
Common SharedBy(const NameCounts& names) {
    std::vector<Common> found;
    std::unordered_map<std::string_view, usize> at;
    std::vector<std::string_view> once;
    for (const auto& [name, times] : names.All()) {
        std::vector<std::pair<usize, usize>> words;
        for (usize i = 0; i < name.size();) {
            const usize from = std::min(name.find_first_not_of(' ', i), name.size());
            i = std::min(name.find(' ', from), name.size());
            if (i > from)
                words.emplace_back(from, i);
        }
        once.clear();
        constexpr usize kMostWords = 4;
        for (usize i = 0; i < words.size(); ++i)
            for (usize j = i; j < std::min(words.size(), i + kMostWords); ++j)
                if (const std::string_view text = name.substr(words[i].first, words[j].second - words[i].first);
                    std::find(once.begin(), once.end(), text) == once.end())
                    once.push_back(text);
        for (const std::string_view text : once) {
            const auto [it, fresh] = at.try_emplace(text, found.size());
            if (fresh)
                found.push_back({text, 0});
            ++found[it->second].names;
        }
    }
    Common best;
    double most = 0.0;
    for (const Common& each : found) {
        if (each.names < 2 || each.names * 2 < names.All().size() || BareName(each.text).size() < 3)
            continue;
        const std::string small = Lower(each.text);
        if (IsOneOf(std::string_view(small).substr(0, small.find(' ')), kSmallWords) ||
            IsOneOf(std::string_view(small).substr(small.rfind(' ') + 1), kSmallWords))
            continue;
        // One word more is worth nearly as much as being in twice the names.
        const auto spaces = static_cast<double>(std::count(each.text.begin(), each.text.end(), ' '));
        const double worth = each.names * (1.0 + 0.9 * spaces);
        if (worth > most || (worth == most && each.text.size() > best.text.size())) {
            most = worth;
            best = each;
        }
    }
    while (best.text.ends_with(','))
        best.text.remove_suffix(1);
    return best;
}

} // namespace

// ---- NameCounts ------------------------------------------------------------

void NameCounts::Add(std::string_view name, u32 times) {
    const auto it = std::find_if(names_.begin(), names_.end(), [&](const auto& each) { return each.first == name; });
    if (it == names_.end())
        names_.emplace_back(name, times);
    else
        it->second += times;
}

std::vector<std::string_view> NameCounts::Ranked() const {
    auto sorted = names_;
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::vector<std::string_view> out;
    for (const auto& [name, times] : sorted)
        out.push_back(name);
    return out;
}

u32 NameCounts::Times() const {
    u32 all = 0;
    for (const auto& [name, times] : names_)
        all += times;
    return all;
}

// ---- Names -----------------------------------------------------------------

std::string BareName(std::string_view text) {
    std::string out;
    for (const char each : text)
        if (const char c = static_cast<char>(LowerAscii(each));
            (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || static_cast<unsigned char>(c) >= 0x80)
            out.push_back(c);
    return out;
}

bool IsHelperName(std::string_view name) {
    static constexpr std::string_view kParts[] = {
        "_",        "[",           "- ",     "audience member", "pet pal",   "costume kid",
        "echoless", "controller",  "bunny",  "credit",          "trigger",   "generic",
        "cosmetic", "placeholder", "unused", "dummy unit",      "stalker (", "stalker control",
    };
    const std::string small = Lower(name);
    if (small.starts_with("zz"))
        return true;
    for (const std::string_view part : kParts)
        if (small.find(part) != std::string::npos)
            return true;
    for (const std::string_view word : {"dnt", "dnd", "test", "ph", "igc", "reuse"})
        if (HasWholeWord(small, word))
            return true;
    return false;
}

std::string_view PlainName(std::string_view name) {
    constexpr std::string_view kAround = " \"";
    const auto trimmed = [&](std::string_view text) {
        const usize from = text.find_first_not_of(kAround);
        return from == std::string_view::npos ? std::string_view()
                                              : text.substr(from, text.find_last_not_of(kAround) - from + 1);
    };
    name = trimmed(name);
    if (const usize open = name.rfind('('); name.ends_with(')') && open != std::string_view::npos)
        name = trimmed(name.substr(0, open));
    return name;
}

// ---- CreatureTitles --------------------------------------------------------

void CreatureTitles::Learn(std::string_view name) {
    constexpr std::string_view kMarks = "\",.!?()";
    whole_.try_emplace(BareName(name), name);
    EachWord(name, [&](std::string_view word) {
        const usize from = word.find_first_not_of(kMarks);
        if (from == std::string_view::npos)
            return;
        word = word.substr(from, word.find_last_not_of(kMarks) - from + 1);
        if (word.size() > 2 && word[0] >= 'A' && word[0] <= 'Z')
            spelled_[BareName(word)].Add(word);
    });
}

std::string CreatureTitles::Spelled(std::string_view word) const {
    if (const std::string_view fixed = RewriteOf(word, kSpellings); !fixed.empty())
        return std::string(fixed);
    if (const auto it = spelled_.find(std::string(word)); it != spelled_.end()) {
        const auto& all = it->second.All();
        return std::string(std::max_element(all.begin(), all.end(), [](const auto& a, const auto& b) {
                               return a.second < b.second;
                           })->first);
    }
    std::string out(word);
    if (!out.empty())
        out[0] = Upper(out[0]);
    return out;
}

CreatureTitle CreatureTitles::OfFile(std::string_view stem) const {
    // `6ih_`: the expansion and whose it is.
    std::string_view name = stem;
    for (const std::string_view before : {"creature_", "pa_", "be_", "dr_"})
        if (name.starts_with(before))
            name.remove_prefix(before.size());
    if (const usize cut = name.find('_');
        IsNumber(name) && cut != std::string_view::npos && cut <= 5 && !IsNumber(name.substr(cut - 1)))
        name.remove_prefix(cut + 1);
    const WordList all = words_.Of(name);

    WordList kept;
    std::string_view sex;
    CreatureTitle out;
    std::string version;
    for (usize i = 0; i < all.size(); ++i) {
        const std::string_view word = all[i];
        if (IsNumber(word)) {
            const std::string_view number = word.substr(std::min(word.find_first_not_of('0'), word.size()));
            if (i > 0 && version.empty() && number.size() == 1 && number != "1")
                version = std::string(Own("version")) + " " + std::string(number);
        } else if (word == "m" || word == "male" || word == "f" || word == "female") {
            if (sex.empty())
                sex = Own(word.front() == 'm' ? "male" : "female");
        } else if (word.size() > 1 && !IsOneOf(word, kDropped)) {
            if (!kept.empty() && IsOneOf(word, "mount pet boss"))
                AddPart(out.note, Own(word), ", ");
            else
                kept.push_back(word);
        }
    }

    const auto druid = std::find(kept.begin(), kept.end(), "druid");
    if (druid != kept.end() && druid + 1 != kept.end())
        if (const std::string_view form = RewriteOf(druid[1], kForms); !form.empty()) {
            std::string who;
            for (const std::string_view word : kept)
                if (!IsOneOf(word, "druid bear cat owlbear flight form travel aquatic tree")) {
                    const std::string_view called = RewriteOf(word, kDruids);
                    AddPart(who, called.empty() ? word : called, " ");
                }
            AddPart(who, sex, " ");
            out.text = form;
            AddPart(out.text, who, ", ");
            out.note = version;
            return out;
        }

    for (const std::string_view word : kept)
        AddPart(out.text, !out.text.empty() && IsOneOf(word, "of the and in") ? std::string(word) : Spelled(word), " ");
    if (out.text.empty()) {
        out.text = sex;
        if (!out.text.empty())
            out.text[0] = Upper(out.text[0]);
    } else {
        AddPart(out.text, sex, ", ");
    }
    AddPart(out.note, version, ", ");
    return out;
}

bool CreatureTitles::IsPlain(WordSpan words) const {
    std::string both;
    bool any = false;
    for (usize i = 0; i < words.size(); ++i) {
        if (IsNumber(words[i]) || IsOneOf(words[i], kDropped))
            continue;
        any = true;
        if (i + 1 < words.size() && kinds_.OfWord(both.assign(words[i]).append(words[i + 1])))
            ++i;
        else if (!kinds_.OfWord(words[i]) && !IsOneOf(words[i], kCommon))
            return false;
    }
    return any;
}

CreatureTitle CreatureTitles::Of(std::string_view stem, const NameCounts& names, bool naming) const {
    const CreatureTitle file = OfFile(stem);
    const WordList words = words_.Of(stem);
    const bool nameless = file.text.empty() || IsNameless(stem);
    const std::string bare = nameless ? std::string() : BareName(file.text);
    const std::vector<std::string_view> ranked = names.Ranked();

    const auto titled = [&](std::string_view text, std::string_view first = {}, std::string_view second = {}) {
        CreatureTitle out{std::string(text), nameless ? std::string() : file.note};
        usize room = first.empty() ? 2 : 1;
        AddPart(out.note, first, ", ");
        if (!second.empty()) {
            AddPart(out.note, second, ", ");
            --room;
        }
        for (const std::string_view name : ranked)
            if (room > 0 && name != text && name != second) {
                AddPart(out.note, name, ", ");
                --room;
            }
        return out;
    };

    if (!nameless)
        for (const std::string_view name : ranked)
            if (BareName(name) == bare)
                return titled(name);
    if (!ranked.empty() && kinds_.WhoIs(words)) {
        const auto& all = names.All();
        const u32 most = std::max_element(all.begin(), all.end(), [](const auto& a, const auto& b) {
                             return a.second < b.second;
                         })->second;
        if (most * 2 >= names.Times())
            return titled(ranked.front());
    }
    if (ranked.size() == 1) {
        const std::string_view name = ranked.front();
        if (naming || nameless || (!IsPlain(words) && bare.find(BareName(name)) == std::string::npos))
            return titled(name, nameless ? std::string_view() : file.text);
        return titled(file.text);
    }
    std::string_view shared;
    if (ranked.size() > 1) {
        const Common common = SharedBy(names);
        const bool inFile = !nameless && bare.find(BareName(common.text)) != std::string::npos;
        if (!common.text.empty()) {
            if (nameless || (naming && (!inFile || common.names * 10 >= ranked.size() * 7)))
                return titled(common.text, nameless || BareName(common.text) == bare ? std::string_view() : file.text);
            // What the people call it goes first in the note.
            if (common.names > 2 && !inFile)
                shared = common.text;
        }
        if (nameless)
            return titled(ranked.front());
    }
    if (nameless)
        return {};
    if (const auto it = whole_.find(bare); it != whole_.end() && bare.size() > 5)
        return titled(it->second, {}, shared);
    return titled(file.text, {}, shared);
}

std::string CreatureTitles::LookOf(std::string_view stem, std::string_view main) const {
    std::string out;
    // `igc_anduinshadowlands2`: the one of a cutscene.
    if (const WordList words = words_.Of(stem); !words.empty() && (words[0] == "igc" || words[0] == "icg")) {
        const WordList known = words_.Of(main);
        out = Own("Cutscene");
        for (usize i = 1; i < words.size(); ++i)
            if (std::find(known.begin(), known.end(), words[i]) == known.end())
                AddPart(out, words[i], " ");
        return out;
    }
    if (stem.starts_with(main))
        for (const std::string_view word : words_.Of(stem.substr(main.size()))) {
            const std::string_view look = RewriteOf(word, kLooks);
            AddPart(out, look.empty() ? word : Own(look), " ");
        }
    if (IsNumber(out))
        return std::string(Own("version")) + " " + out;
    if (out.empty())
        return std::string(stem);
    out[0] = Upper(out[0]);
    return out;
}

} // namespace whiteout::flakes::io::wow::smart

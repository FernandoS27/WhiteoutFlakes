#if WDX_ENABLE_D4

#include "io/smart/d4/effects_rules.h"

#include "io/smart/name_pattern.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace whiteout::flakes::io::d4::smart {

namespace {

constexpr std::string_view kEffects = "Effects", kSkills = "Skills", kWorld = "World";
constexpr EffectLevels kPlaceholders{"Placeholders", {}, {}};
constexpr std::string_view kElsewhere = "Other places";

using WordMap = std::unordered_map<std::string_view, std::string_view>;

/// Every word of @p rows with the name of its row; the first row that has it.
WordMap NamesByWord(std::span<const EffectWordRow> rows) {
    WordMap out;
    for (const EffectWordRow& row : rows)
        for (const std::string_view word : SplitAt(row.words, " "))
            out.emplace(word, row.name);
    return out;
}
std::string_view In(const WordMap& map, std::string_view word) {
    const auto it = map.find(word);
    return it == map.end() ? std::string_view() : it->second;
}
std::string_view RegionOfWord(std::string_view low) {
    static const WordMap kKnown = NamesByWord(kEffectRegions);
    return In(kKnown, low);
}
std::string_view KindOfWorld(std::string_view low) {
    static const WordMap kKnown = NamesByWord(kEffectKindsOfWorld);
    return In(kKnown, low);
}
std::string_view ElementOfWord(std::string_view low) {
    static const WordMap kKnown = NamesByWord(kEffectElements);
    return In(kKnown, low);
}
std::string_view ShapeOfWord(std::string_view low) {
    static const WordMap kKnown = NamesByWord(kEffectShapes);
    return In(kKnown, low);
}
std::string_view OtherSkill(std::string_view low) {
    static const WordMap kKnown = NamesByWord(kEffectOtherSkills);
    return In(kKnown, low);
}

template <typename... Words>
bool IsOne(std::string_view word, const Words&... of) {
    return ((word == of) || ...);
}
bool IsEveryClass(std::string_view low) {
    return IsOne(low, "classfxkit", "classfx", "classfxkits");
}
bool IsFourDigits(std::string_view s) {
    return s.size() == 4 && IsDigits(s);
}
bool HasPiece(const std::vector<std::string>& words) {
    return !words.empty() && (EffectWord::Is(words.back(), EffectWord::kPiece) ||
                              EffectWord::Is(words.front(), EffectWord::kPieceFirst));
}

/// How many letters have to change to make @p b of @p a.
u32 Distance(std::string_view a, std::string_view b) {
    std::vector<u32> row(b.size() + 1), next(b.size() + 1);
    for (u32 i = 0; i < row.size(); ++i)
        row[i] = i;
    for (usize i = 0; i < a.size(); ++i) {
        next[0] = static_cast<u32>(i + 1);
        for (usize j = 0; j < b.size(); ++j)
            next[j + 1] = std::min({row[j + 1] + 1, next[j] + 1, row[j] + (a[i] != b[j])});
        std::swap(row, next);
    }
    return row.back();
}

/// The words of a pattern as a name.
std::string NameOfPattern(std::string_view pattern) {
    std::vector<std::string> words;
    for (const std::string_view word : SplitAt(pattern, " "))
        words.push_back(Capital(word));
    return Join(words);
}

/// Names that say of themselves that they are tests.
bool IsJunk(std::string_view name) {
    static const std::vector<std::string> kBegins = [] {
        std::vector<std::string> out;
        for (const std::string_view each : SplitAt(kEffectJunk, "|"))
            out.push_back(Fold(each));
        return out;
    }();
    const std::string folded = Fold(name);
    if (std::any_of(kBegins.begin(), kBegins.end(), [&](const std::string& each) { return folded.starts_with(each); }))
        return true;
    for (const std::string_view mark : {"unapprovedasset", "donotuse", "deprecated"})
        if (folded.find(mark) != std::string::npos)
            return true;
    return std::none_of(folded.begin(), folded.end(), [](char c) { return c >= 'a' && c <= 'z'; });
}

std::vector<std::string> Without(std::vector<std::string> words, u32 flags) {
    std::erase_if(words, [&](const std::string& word) { return EffectWord::Is(word, flags); });
    return words;
}
/// @p words, or @p instead when there are none.
std::vector<std::string> OrElse(std::vector<std::string> words, std::vector<std::string> instead) {
    return words.empty() ? std::move(instead) : std::move(words);
}

} // namespace

/// Whose effects a pattern stands for.
struct EffectRules::Owner {
    enum class Kind : u8 { Boss, Family, Ally, Season, World, Kit, Other };
    Kind kind = Kind::Other;
    std::string_view name; ///< Its folder or heading.
    std::string thing;
    EffectLevels levels; ///< Of Other.
};

const EffectRules::Owner* EffectRules::OwnerOf(std::string_view joined) {
    using Kind = Owner::Kind;
    static const EffectMap<Owner> kKnown = [] {
        EffectMap<Owner> out;
        const auto each = [&](std::string_view patterns, const Owner& owner) {
            for (const std::string_view row : SplitAt(patterns, "|")) {
                const usize equal = row.find('=');
                const std::string_view pattern = row.substr(0, equal);
                Owner& kept = out.try_emplace(Fold(pattern), owner).first->second;
                if (kept.thing.empty())
                    kept.thing = equal == std::string_view::npos ? NameOfPattern(pattern)
                                                                 : std::string(row.substr(equal + 1));
            }
        };
        for (const EffectWordRow& row : kEffectSeasonPowers)
            each(row.words, {Kind::Season, row.name, Capital(row.name.substr(row.name.find(": ") + 2)), {}});
        for (const EffectWordRow& row : kEffectBosses)
            each(row.words, {Kind::Boss, row.name, std::string(row.name), {}});
        for (const EffectWordRow& row : kEffectFamilies)
            each(row.words, {Kind::Family, row.name, {}, {}});
        for (const EffectWordRow& row : kEffectAllies)
            each(row.words, {Kind::Ally, row.name, {}, {}});
        for (const EffectOther& row : kEffectOthers)
            each(row.patterns, {Kind::Other, row.heading, {}, row.levels});
        each(kEffectWorldFirst, {Kind::World, {}, {}, {}});
        each(kEffectKits, {Kind::Kit, {}, {}, {}});
        return out;
    }();
    const auto it = kKnown.find(joined);
    return it == kKnown.end() ? nullptr : &it->second;
}

int EffectClassOf(std::string_view low) {
    static const std::unordered_map<std::string_view, int> kKnown = [] {
        std::unordered_map<std::string_view, int> out;
        for (usize i = 0; i < kEffectClasses.size(); ++i)
            for (const std::string_view word : SplitAt(kEffectClasses[i].words, " "))
                out.emplace(word, static_cast<int>(i));
        return out;
    }();
    const auto it = kKnown.find(low);
    return it == kKnown.end() ? -1 : it->second;
}
bool IsEffectShot(std::string_view low) {
    return (low.size() == 6 || low.size() == 7) && IsDigits(low.substr(3)) &&
           std::all_of(low.begin(), low.begin() + 3, [](char c) { return c >= 'a' && c <= 'z'; });
}
int EffectSeasonOf(std::string_view low) {
    if ((low.size() != 2 && low.size() != 3) || low[0] != 's' || !IsDigits(low.substr(1)))
        return -1;
    return low.size() == 2 ? low[1] - '0' : (low[1] - '0') * 10 + low[2] - '0';
}

// --- What the names and texts of the game tell the rules.

EffectRules::EffectRules(const Records& records) : records_(records) {
    LearnScenes(records);
    LearnGroups(records);
    LearnSkills(records);
    words_.Learn(records.All(SnoGroup::Particle));
    LearnTypos(records);
}

std::string_view EffectRules::NameIn(std::string_view list) const {
    static const NamePattern standIn(R"(^(\(?\[?PH\b|S\d+ ))");
    const std::string_view text = records_.Text(list);
    return standIn.Starts(text) || text.find('_') != std::string_view::npos ? std::string_view() : text;
}

/// Quests say where the cinematic with a code plays: `QST_Scos_Astaroth_Cine_SLA`.
void EffectRules::LearnScenes(const Records& records) {
    static const NamePattern ofQuest(R"(^QST_(.+)_Cine(?:_Post)?_([A-Za-z]{3,4})(?:_|$))");
    static const NamePattern vowel("[aeiouy]", NamePattern::Letters::AnyCase);
    for (const sno::TocEntry& entry : records.All(SnoGroup::Conversation)) {
        const auto m = ofQuest.FindAtStart(entry.name);
        if (!m)
            continue;
        const std::string_view code = (*m)[2];
        if (const auto [it, fresh] = scenes_.try_emplace(Lower(code)); fresh) {
            const auto words = SplitAt((*m)[1], "_");
            std::vector<std::string_view> quest;
            for (const std::string_view word : words) {
                const std::string low = Lower(word);
                if (const std::string_view region = RegionOfWord(low); !region.empty()) {
                    if (it->second.region.empty())
                        it->second.region = region;
                } else if (!IsOne(low, "x1", "x2", "ex1", "conv", "pro", "main")) {
                    for (const std::string_view each : EffectHumps(word))
                        if (!IsDigits(each))
                            quest.push_back(each);
                }
            }
            if (it->second.region.empty())
                it->second.region = (*m)[1].starts_with("EX1_") || (*m)[1] == "EX1" ? "Nahantu" : kElsewhere;
            it->second.quest = words_.Title(quest);
        }
        const bool isBig = std::none_of(code.begin(), code.end(), [](char c) { return c >= 'a' && c <= 'z'; });
        if ((isBig && !vowel.In(code)) || code[0] == 'C')
            words_.AddCode(Lower(code));
    }
}

void EffectRules::LearnGroups(const Records& records) {
    const auto groups = records.All(SnoGroup::EffectGroup);
    std::vector<std::vector<std::string>> begins(groups.size());
    InParallel(groups.size(), [&](usize i) {
        const EffectTokens name(groups[i].name);
        for (usize k = 0; k < name.Size(); ++k)
            if (EffectWord::Is(name.low[k], EffectWord::kMixed))
                begins[i].push_back(name.Joined(0, k + 1, "_"));
    });
    for (auto& ofGroup : begins)
        for (std::string& begin : ofGroup)
            groups_.insert(std::move(begin));
}

void EffectRules::LearnSkills(const Records& records) {
    for (usize c = 0; c < kEffectClassCount; ++c) {
        const std::string power = Lower(kEffectClasses[c].name) + '_';
        for (const std::string_view expansion : {"power_", "power_x1_", "power_x2_"}) {
            const std::string prefix = EffectText(expansion, power);
            for (const std::string_view list : records.ListsOf(prefix)) {
                const std::string_view file = list.substr(prefix.size());
                std::string_view title = NameIn(list);
                if (title.empty() || file.starts_with("talent") || file.starts_with("passive_") ||
                    file.starts_with("weaponexpertise") || file.starts_with("enchantment"))
                    continue;
                title = title.substr(0, title.find(':'));
                skills_[c].try_emplace(Fold(file), title);
                skills_[c].try_emplace(Fold(title), title);
            }
        }
        for (const std::string_view alias : SplitAt(kEffectSkillAliases[c].words, " ")) {
            const usize equal = alias.find('=');
            if (const auto title = NameIn(EffectText("power_", power, alias.substr(equal + 1))); !title.empty())
                skills_[c].insert_or_assign(std::string(alias.substr(0, equal)), title);
        }
    }
}

/// Skills that are misspelt: rare words a letter or two away from one of the class.
void EffectRules::LearnTypos(const Records& records) {
    std::array<EffectMap<u32>, kEffectClassCount> seen;
    for (const sno::TocEntry& entry : records.All(SnoGroup::Particle)) {
        const auto tokens = SplitAt(entry.name, "_ -+");
        if (const int c = tokens.size() > 1 ? EffectClassOf(Lower(tokens[0])) : -1; c >= 0)
            if (const std::string skill = Lower(tokens[1]); !IsEffectStoreCode(skill))
                ++seen[static_cast<usize>(c)][skill];
    }
    InParallel(kEffectClassCount, [&](usize c) {
        std::vector<std::string_view> common;
        for (const auto& [word, count] : seen[c])
            if (count >= 8)
                common.push_back(word);
        for (const auto& entry : seen[c]) {
            const std::string_view word = entry.first;
            const u32 count = entry.second;
            if (skills_[c].contains(word))
                continue;
            std::pair<u32, std::string_view> sure{9, {}}, best{9, {}};
            const auto near = [&](std::string_view good) {
                return !good.empty() && good[0] == word[0] && good.size() < word.size() + 3 &&
                       word.size() < good.size() + 3;
            };
            for (const auto& [skill, title] : skills_[c])
                if (near(skill)) {
                    const std::pair<u32, std::string_view> one{Distance(word, skill), skill};
                    best = std::min(best, one);
                    if (word.size() > 7 && skill.size() > 6)
                        sure = std::min(sure, one);
                }
            if (sure.first < 3) {
                typos_[c].emplace(word, sure.second);
                continue;
            }
            if (count > 7 || word.size() < 6)
                continue;
            for (const std::string_view good : common)
                if (near(good))
                    best = std::min(best, {Distance(word, good), good});
            if (best.first <= (word.size() < 8 ? 1u : 2u))
                typos_[c].emplace(word, best.second);
        }
    });
}

std::string_view EffectRules::Mended(int ofClass, std::string_view skill) const {
    const auto& typos = typos_[static_cast<usize>(ofClass)];
    const auto it = typos.find(skill);
    return it == typos.end() ? skill : std::string_view(it->second);
}

// --- The parts of a name behind its owner.

EffectPieces EffectRules::PiecesFrom(const std::vector<std::string>& raw, usize at) const {
    EffectPieces out;
    for (; at < raw.size(); ++at) {
        const std::string low = Lower(raw[at]);
        std::vector<std::string> words = words_.CutLow(raw[at]);
        std::erase_if(words, [](const std::string& word) { return word.size() < 2 || IsDigits(word); });
        const u32 flags = EffectWord::Of(low);
        const bool isMark = (low.size() == 2 && ((low[0] == 'x' || low[0] == 'p') && IsDigits(low.substr(1)))) ||
                            IsOne(low, "t3", "dx1", "s");
        if (isMark || words.empty() || (flags & EffectWord::kVariant) != 0 || EffectSeasonOf(low) >= 0 ||
            (words.size() > 1 && std::all_of(words.begin(), words.end(), [](const std::string& word) {
                 return EffectWord::Is(word, EffectWord::kVariant);
             }))) {
            out.label.push_back(raw[at]);
            continue;
        }
        if ((flags & EffectWord::kMixed) != 0) { // It is the effect where a group is called so.
            std::string begin;
            for (usize i = 0; i <= at; ++i)
                begin += i == 0 ? Lower(raw[i]) : '_' + Lower(raw[i]);
            if (!groups_.contains(begin))
                break;
            out.stem.push_back(low);
            continue;
        }
        if ((flags & EffectWord::kPiece) != 0 || HasPiece(words))
            break;
        out.stem.push_back(Join(words));
    }
    out.label.insert(out.label.end(), raw.begin() + static_cast<std::ptrdiff_t>(std::min(at, raw.size())), raw.end());
    return out;
}

/// Of a name that begins with a piece: its first words, unless they say nothing.
std::vector<std::string> EffectRules::FirstWords(const EffectTokens& name, usize at) const {
    std::vector<std::string> out;
    for (usize i = at; i < std::min(at + 2, name.Size()); ++i)
        for (std::string& word : words_.CutLow(name.raw[i]))
            if (out.size() < 3 && word.size() > 1 && !IsDigits(word) && !EffectWord::Is(word, EffectWord::kSetting))
                out.push_back(std::move(word));
    constexpr u32 kDull = EffectWord::kPiece | EffectWord::kPieceFirst | EffectWord::kVariant;
    const bool says = std::any_of(out.begin(), out.end(), [](const std::string& word) {
        return !EffectWord::Is(word, kDull) && !IsOne(word, "fake", "full", "horizontal", "rnd", "tool", "testing",
                                                      "warm", "cool", "tb", "smp");
    });
    return says ? out : std::vector<std::string>();
}

EffectRules::Kit EffectRules::KitFrom(const EffectTokens& name, usize at) const {
    Kit out;
    std::string_view vague;
    for (usize i = at; i < name.Size(); ++i)
        for (const std::string& word : words_.CutLow(name.raw[i]))
            if (const std::string_view element = ElementOfWord(word); !element.empty()) {
                if (vague.empty())
                    vague = element;
                if (out.element.empty() && !IsOne(word, "dark", "light", "dust", "web", "wood", "sorc"))
                    out.element = element;
            }
    if (out.element.empty())
        out.element = vague.empty() ? "Other" : vague;
    for (usize i = at; i < name.Size() && out.shape.size() < 2; ++i) {
        const std::string& low = name.low[i];
        std::vector<std::string> words = words_.CutLow(name.raw[i]);
        std::erase_if(words, [](const std::string& word) { return IsDigits(word); });
        if (words.empty() || IsOne(low, "damaging", "harmless", "aoe", "fxkit", "template", "monster", "vfx"))
            continue;
        if (EffectWord::Is(low, EffectWord::kPiece | EffectWord::kVariant) || HasPiece(words) ||
            std::any_of(words.begin(), words.end(),
                        [](const std::string& word) { return !ElementOfWord(word).empty(); }))
            break;
        out.shape.push_back(Join(words));
    }
    return out;
}

EffectRules::WorldSpot EffectRules::SpotFrom(const EffectTokens& name, usize at) const {
    WorldSpot out;
    std::vector<std::string> all, words;
    for (usize i = 0; i < name.Size(); ++i)
        for (std::string& word : words_.CutLow(name.raw[i])) {
            if (i >= at)
                words.push_back(word);
            all.push_back(std::move(word));
        }
    const auto first = [](std::string_view& kept, const auto& from, usize begin, auto&& of) {
        for (usize i = begin; i < from.size() && kept.empty(); ++i)
            kept = of(from[i]);
    };
    first(out.kind, name.low, at, KindOfWorld);
    first(out.kind, words.empty() ? all : words, 0, KindOfWorld);
    first(out.region, name.low, 0, RegionOfWord);
    first(out.region, all, 0, RegionOfWord);
    return out;
}

// --- The rules, the surest first.

EffectPlace EffectRules::Of(std::string_view text) const {
    EffectTokens name(text);
    if (name.raw.empty())
        return {kPlaceholders, "Encrypted names", "Encrypted", {}, "encrypted"};
    static const NamePattern numbered(R"(^(sorc|barb|necr)\d{3}$)"); // `sorc017_twoHandStaff`
    if (numbered.Starts(name.low[0])) {
        name.raw[0].erase(3, 1);
        name.low[0].erase(3, 1);
    }
    const auto& low = name.low;
    if (IsJunk(text)) {
        std::string title = words_.Title(words_.Cut(name.raw[0]));
        return {kPlaceholders, "Tests", title.empty() ? std::string(text) : std::move(title), {{}, name.From(1)},
                "junk" + low[0]};
    }
    if (auto place = ItemPower(name))
        return *std::move(place);
    if (auto place = Cosmetic(name))
        return *std::move(place);
    if (EffectWord::Is(low[0], EffectWord::kScene) || IsOne(low[0], "igc", "icg", "ig", "cine") ||
        (low[0] == "t3" && low.size() > 1 && low[1] == "igc") || IsFourDigits(low[0]) ||
        (IsEffectShot(low[0]) && EffectWord::Is(std::string_view(low[0]).substr(0, 3), EffectWord::kScene)))
        return OfScene(name);

    for (usize i = 0; i < std::min<usize>(low.size(), 6); ++i) {
        if (IsEveryClass(low[i]) && i + 1 < low.size()) {
            const auto who = std::find_if(low.begin(), low.end(),
                                          [](const std::string& each) { return EffectClassOf(each) >= 0; });
            const Kit kit = KitFrom(name, i + 1);
            std::vector<std::string> stem;
            if (kit.element != "Other")
                stem.push_back(Lower(kit.element));
            for (const std::string& word : kit.shape)
                if (EffectClassOf(word) < 0 && word != "cs")
                    stem.push_back(word);
            return {{kSkills,
                     who == low.end() ? "All classes" : kEffectClasses[static_cast<usize>(EffectClassOf(*who))].name,
                     {}},
                    "Shared kits",
                    "Kit",
                    {OrElse(std::move(stem), {"effect"}), name.From(i + 1)},
                    "kit"};
        }
        for (const usize count : {4, 3, 2})
            if (i + count <= low.size())
                if (const Owner* owner = OwnerOf(name.Joined(i, count)))
                    return OfOwner(*owner, name, i, i + count);
        if (const int c = EffectClassOf(low[i]); c >= 0 && !(low[i] == "war" && low.size() == 1))
            return OfClass(std::move(name), i, c);
        if (const Owner* owner = OwnerOf(low[i]))
            return OfOwner(*owner, name, i, i + 1);

        // The owner and more in one token: `goatmanSwing`, `sorcFireball`.
        const auto isCreature = [](const Owner* owner) {
            return owner && (owner->kind == Owner::Kind::Family || owner->kind == Owner::Kind::Boss);
        };
        const std::vector<std::string> words = words_.CutLow(name.raw[i]);
        const std::span<const std::string> all(words);
        for (usize k = words.size(); k-- > 1;) {
            const std::string begin = Join(all.first(k), "");
            const auto split = [&](std::string rest) {
                std::vector<std::string> raw = name.raw;
                raw[i] = begin;
                raw.insert(raw.begin() + static_cast<std::ptrdiff_t>(i + 1), std::move(rest));
                return EffectTokens(std::move(raw));
            };
            if (const Owner* owner = OwnerOf(begin); isCreature(owner) || (owner && owner->kind == Owner::Kind::Ally)) {
                std::string rest;
                for (const std::string& word : all.subspan(k))
                    rest += Capital(word);
                return OfOwner(*owner, split(std::move(rest)), i, i + 1);
            }
            if (const int c = EffectClassOf(begin); c >= 0 && begin.size() > 2)
                return OfClass(split(name.raw[i].substr(begin.size())), i, c);
        }
        for (usize k = 1; k < words.size(); ++k) // `vfxQuest`, `tormentedCouncil`
            if (const Owner* owner = OwnerOf(Join(all.subspan(k), "")); isCreature(owner))
                return OfOwner(*owner, name, i, i + 1);
    }
    return OfRest(name, 0);
}

EffectPlace EffectRules::OfClass(EffectTokens name, usize at, int ofClass) const {
    static const NamePattern between(R"(^(s\d{1,2}|x\d|legion|cs|vfx)$)");
    const std::string_view title = kEffectClasses[static_cast<usize>(ofClass)].name;
    const auto& skills = skills_[static_cast<usize>(ofClass)];
    auto& [raw, low] = name;
    while (at + 1 < raw.size() && between.Starts(low[at + 1]) && !(low[at + 1] == "legion" && title == "Warlock")) {
        raw.erase(raw.begin() + static_cast<std::ptrdiff_t>(at + 1));
        low.erase(low.begin() + static_cast<std::ptrdiff_t>(at + 1));
    }
    const EffectLevels levels{kSkills, title, {}};
    if (at + 1 >= raw.size())
        return {levels, "Shared", std::string(title), {}, {}};
    const std::string& next = low[at + 1];
    if (next == "emote" || next == "emotes")
        return {{kEffects, "Cosmetics", "Emotes"}, std::string(title), EffectText(title, " emote"),
                PiecesFrom(raw, at + 2), EffectText("emote", title)};

    const auto ofSkill = [&](std::string_view skill, EffectPieces pieces) -> EffectPlace {
        return {levels, std::string(skill), std::string(skill), std::move(pieces), Fold(skill)};
    };
    for (const usize count : {3, 2, 1}) {
        const std::string joined = name.Joined(at + 1, count);
        const std::string_view word = Mended(ofClass, joined);
        if (const auto it = skills.find(word); it != skills.end() && at + count <= raw.size())
            return ofSkill(it->second, PiecesFrom(raw, at + 1 + count));
        if (const std::string_view other = count == 1 ? OtherSkill(word) : std::string_view(); !other.empty()) {
            EffectPieces pieces = PiecesFrom(raw, at + 2);
            if (other == "Shared")
                pieces.stem.insert(pieces.stem.begin(), std::string(word));
            return {levels, std::string(other), std::string(other == "Shared" ? title : other), std::move(pieces),
                    std::string(other)};
        }
    }
    const std::vector<std::string> words = words_.CutLow(raw[at + 1]);
    for (usize count = words.size(); count > 0; --count) { // `hydraHead`, `boneSpearCast`
        const std::string joined = Join(std::span<const std::string>(words).first(count), "");
        const std::string_view word = Mended(ofClass, joined);
        const auto it = skills.find(word);
        if (it == skills.end() || word.size() < 4)
            continue;
        EffectPieces pieces = PiecesFrom(raw, at + 2);
        const auto rest = words.begin() + static_cast<std::ptrdiff_t>(count);
        if (std::none_of(rest, words.end(),
                         [](const std::string& each) { return EffectWord::Is(each, EffectWord::kPiece); }))
            pieces.stem.insert(pieces.stem.begin(), rest, words.end());
        return ofSkill(it->second, std::move(pieces));
    }
    if (EffectWord::Is(next, EffectWord::kPiece | EffectWord::kVariant | EffectWord::kMixed) || HasPiece(words) ||
        IsOne(next, "attk", "attack", "damaging", "harmless", "physical", "portal"))
        return {levels, "Shared", std::string(title), PiecesFrom(raw, at + 1), "shared"};
    const std::string_view mended = Mended(ofClass, next);
    const std::string skill = mended == next ? words_.Title(words_.Cut(raw[at + 1])) : words_.Title(mended);
    return {levels, skill, skill, PiecesFrom(raw, at + 2), Fold(mended)};
}

/// `igc_hoc0120_smoke`: the shot of a cinematic.
EffectPlace EffectRules::OfScene(const EffectTokens& name) const {
    const auto& low = name.low;
    const usize first = low[0] == "t3" && low.size() > 1 && low[1] == "igc" ? 2
                        : IsOne(low[0], "igc", "icg", "ig", "t3", "cine")   ? 1
                                                                            : 0;
    std::string code, shot;
    usize at = first;
    for (; at < std::min(low.size(), first + 3); ++at) {
        if (IsEffectShot(low[at])) {
            code = low[at].substr(0, 3), shot = low[at].substr(3);
            ++at;
            break;
        }
        if (code.empty() && EffectWord::Is(low[at], EffectWord::kScene)) {
            code = low[at];
        } else if ((low[at].size() == 3 || low[at].size() == 4) && IsDigits(low[at])) {
            shot = low[at];
            ++at;
            break;
        } else if (!code.empty() || !IsOne(low[at], "t3", "x1", "x2", "dx1")) {
            break;
        }
    }
    if (code.empty() && shot.empty())
        return {{kEffects, "Cinematics", "Shared by cinematics"}, std::nullopt, "Cinematic",
                PiecesFrom(name.raw, first), "cine"};
    if (code.empty())
        code = "pop";
    const auto it = scenes_.find(code);
    const std::string_view region = it == scenes_.end() ? kElsewhere : it->second.region;
    std::string big = code;
    for (char& c : big)
        c = static_cast<char>(c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c);
    const std::string title =
        it != scenes_.end() && !it->second.quest.empty()
            ? EffectText(region, ": ", it->second.quest, " (", big, ")")
            : EffectText(region == kElsewhere ? std::string_view("Cinematic") : region, " (", big, ")");
    EffectPieces pieces{{}, name.From(at)};
    if (!shot.empty())
        pieces.stem.push_back("shot " + shot);
    return {{kEffects, "Cinematics", region}, title, title, std::move(pieces), "cine" + code};
}

EffectPlace EffectRules::OfOwner(const Owner& owner, const EffectTokens& name, usize at, usize end) const {
    switch (owner.kind) {
    case Owner::Kind::Boss: {
        EffectPieces pieces = PiecesFrom(name.raw, end);
        const auto begins = std::find_if(pieces.stem.begin(), pieces.stem.end(), [](const std::string& word) {
            return !IsOne(word, "boss", "egb", "phase");
        });
        pieces.stem.erase(pieces.stem.begin(), begins);
        std::optional<std::string> heading;
        if (!pieces.stem.empty())
            heading = words_.Title(pieces.stem[0]);
        return {{kEffects, "Bosses", owner.name}, std::move(heading), std::string(owner.name), std::move(pieces),
                "boss" + Fold(owner.name)};
    }
    case Owner::Kind::Family:
        return OfFamily(owner, name, end);
    case Owner::Kind::Ally:
        return OfAlly(owner, name, at, end);
    case Owner::Kind::Season:
        return {{kSkills, "Season powers", {}}, std::string(owner.name), owner.thing, PiecesFrom(name.raw, end),
                EffectText("season", owner.name.substr(0, owner.name.find(": ")))};
    case Owner::Kind::World:
        return OfRest(name, end);
    case Owner::Kind::Kit:
        return OfKit(name, end);
    default:
        return OfOther(owner, name, end);
    }
}

EffectPlace EffectRules::OfFamily(const Owner& owner, const EffectTokens& name, usize end) const {
    const auto& low = name.low;
    const EffectLevels levels{kEffects, "Monsters", owner.name};
    if (owner.name == "Monster affixes") {
        if (end < low.size() && IsOne(low[end], "visions", "affix", "monsteraffix"))
            ++end;
        std::string title = "Monster affix";
        constexpr u32 kNoAffix = EffectWord::kVariant | EffectWord::kPiece | EffectWord::kAffixPiece;
        if (end < low.size() && !EffectWord::Is(low[end], kNoAffix)) {
            const auto words = words_.Cut(name.raw[end]);
            if (words.empty() || !EffectWord::Is(Lower(words.back()), EffectWord::kPiece)) {
                title = words_.Title(words);
                ++end;
            }
        }
        return {levels, title, title, PiecesFrom(name.raw, end), "affix" + Fold(title)};
    }
    std::string title = owner.thing;
    for (const usize last = std::min(low.size(), end + 2); end < last; ++end) { // `goatman_shaman`
        if (!EffectWord::Is(low[end], EffectWord::kRank))
            break;
        title += ' ' + words_.Title(low[end]);
    }
    EffectPieces pieces = PiecesFrom(name.raw, end);
    if (!pieces.stem.empty() && pieces.stem[0] == "boss")
        pieces.stem.erase(pieces.stem.begin());
    return {levels, title, title, std::move(pieces), "fam" + Fold(title)};
}

EffectPlace EffectRules::OfAlly(const Owner& owner, const EffectTokens& name, usize at, usize end) const {
    const EffectLevels levels{kSkills, "Mercenaries and followers", {}};
    EffectPieces pieces = PiecesFrom(name.raw, end);
    if (owner.name == "Story characters")
        return {levels, std::string(owner.name), words_.Title(name.low[at]), std::move(pieces), "story" + name.low[at]};
    if (owner.name != "Followers" && owner.name != "Shared by mercenaries")
        return {levels, std::string(owner.name), std::string(owner.name), std::move(pieces),
                EffectText("merc", owner.name)};
    std::string who;
    for (usize i = at; i < end; ++i)
        if (!IsOne(name.low[i], "npc", "follower", "cne", "athulua"))
            who += (who.empty() ? "" : " ") + name.low[i];
    if (who.empty() && !pieces.stem.empty()) {
        who = pieces.stem[0];
        pieces.stem.erase(pieces.stem.begin());
    }
    return {levels, std::string(owner.name), who.empty() ? "Mercenary" : words_.Title(who), std::move(pieces),
            "merc" + who};
}

/// `fxKit_harmless_burstLarge_fire`
EffectPlace EffectRules::OfKit(const EffectTokens& name, usize end) const {
    const auto& low = name.low;
    Kit kit = KitFrom(name, end);
    // Some are made for one owner, who comes last: `fxKit_burstLine_ReaperBoss`.
    for (usize i = end + 1; i < low.size(); ++i)
        for (const usize count : {3, 2, 1}) {
            const std::string joined = name.Joined(i, count);
            const Owner* owner = joined.size() > 5 && !EffectWord::Is(joined, EffectWord::kLate) ? OwnerOf(joined)
                                                                                                 : nullptr;
            if (!owner || (owner->kind != Owner::Kind::Boss && owner->kind != Owner::Kind::Family))
                continue;
            std::vector<std::string> stem = {Lower(kit.element)};
            stem.insert(stem.end(), kit.shape.begin(), kit.shape.end());
            std::erase(stem, "other");
            const bool isBoss = owner->kind == Owner::Kind::Boss;
            std::optional<std::string> heading = owner->thing;
            if (isBoss)
                heading = stem.empty() ? std::nullopt : std::optional(words_.Title(stem.back()));
            return {{kEffects, isBoss ? "Bosses" : "Monsters", owner->name}, std::move(heading), owner->thing,
                    {std::move(stem), name.From(end)}, (isBoss ? "boss" : "fam") + Fold(owner->thing)};
        }
    std::vector<std::string> stem = OrElse(std::move(kit.shape), {"effect"});
    const auto words = SplitAt(stem[0], " ");
    const bool warns = std::any_of(words.begin(), words.end(),
                                   [](std::string_view word) { return word == "warning" || word == "tell"; });
    const std::string_view shape = warns ? "Warnings" : ShapeOfWord(words[0]);
    std::string heading(shape.empty() ? "Other shapes" : shape);
    if (kit.element != "Other")
        stem.insert(stem.begin(), Lower(kit.element));
    return {{kEffects, "Basic kits", kit.element}, std::move(heading), {}, {std::move(stem), name.From(end)},
            std::find(low.begin(), low.end(), "harmless") == low.end() ? "kit" : "kith"};
}

EffectPlace EffectRules::OfOther(const Owner& owner, const EffectTokens& name, usize end) const {
    const auto& low = name.low;
    const EffectLevels& levels = owner.levels;
    const std::string_view kind = levels.Narrowest();
    const std::string heading(owner.name);
    if (kind == "Cinematics")
        return OfScene(name);
    EffectPieces pieces = PiecesFrom(name.raw, end);
    if (levels.top == kSkills)
        return {levels, heading, heading, std::move(pieces), Fold(heading)};
    if (heading == "Lake of Mirrors" || heading == "Shared by monsters")
        return {levels, heading, heading[0] == 'L' ? heading : "Monster", std::move(pieces), heading};

    if (IsOne(kind, "Breaking things", "Ground decals", "Quest scenes")) {
        const WorldSpot spot = SpotFrom(name, end);
        const bool ofQuest = kind == "Quest scenes";
        const auto coded = std::find_if(low.begin(), low.end(),
                                        [&](const std::string& each) { return scenes_.contains(each); });
        if (ofQuest) {
            std::vector<std::string> own = Without(pieces.stem, EffectWord::kRegion);
            std::erase_if(own, [](const std::string& word) { return IsOne(word, "cine", "conv", "qst"); });
            pieces.stem = OrElse(std::move(own), std::move(pieces.stem));
        }
        if (pieces.stem.empty())
            pieces = {FirstWords(name, end), name.From(end + 1)};
        if (!ofQuest) {
            pieces.stem = OrElse(std::move(pieces.stem), {"other effects"});
            return {levels, std::string(spot.kind.empty() ? "Other" : spot.kind), {}, std::move(pieces),
                    std::string(kind.substr(0, 4))};
        }
        std::string region(!spot.region.empty() ? spot.region
                           : coded != low.end() ? scenes_.find(*coded)->second.region
                                                : kElsewhere);
        if (coded == low.end()) {
            pieces.stem = OrElse(std::move(pieces.stem), {"quest pieces"});
            return {levels, std::move(region), {}, std::move(pieces), "quest"};
        }
        std::erase(pieces.stem, *coded);
        std::string big = *coded;
        for (char& c : big)
            c = static_cast<char>(c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c);
        return {levels, std::move(region), "Quest scene " + big, std::move(pieces), "quest" + *coded};
    }

    static constexpr std::string_view kCosmetics[][2] = {{"Town portals", "Portal"},
                                                         {"Emotes", "Emote"},
                                                         {"Mounts", "Mount"},
                                                         {"Mount trophies", "Trophy"},
                                                         {"Headstones", "Headstone"}};
    for (const auto& [folder, thing] : kCosmetics)
        if (kind == folder)
            return {levels, heading, std::string(thing), std::move(pieces), std::string(kind.substr(0, 6))};
    if (kind == "Pets and wings") {
        const bool isPiece = end >= low.size() || EffectWord::Is(low[end], EffectWord::kPiece);
        if (!pieces.stem.empty())
            pieces.stem.erase(pieces.stem.begin());
        return {levels, std::nullopt, isPiece ? owner.thing : words_.Title(words_.Cut(name.raw[end])),
                std::move(pieces), "pet" + (end < low.size() ? low[end] : std::string())};
    }

    static constexpr std::string_view kThings[][2] = {{"Getting hit", "Getting Hit"},
                                                      {"Deaths", "Death"},
                                                      {"Dropped items", "Dropped Item"},
                                                      {"Levelling up", "Level Up"},
                                                      {"States and damage over time", "State"},
                                                      {"Fields of Hatred", "Fields of Hatred"},
                                                      {"Menus and signs", "Interface"},
                                                      {"Shrines", "Shrine"},
                                                      {"Local and dungeon events", ""},
                                                      {"Hellgates and Infernal Hordes", ""}};
    const std::string_view begin = owner.name.substr(0, 8);
    for (const auto& [of, thing] : kThings)
        if (heading == of) {
            std::string title(thing);
            if (title.empty()) {
                std::vector<std::string_view> words = SplitAt(owner.thing, " ");
                std::erase_if(words, [](std::string_view word) {
                    return IsOne(Lower(word), "le", "de", "lte", "x1", "x2", "vfx", "s04", "s05", "s06");
                });
                title = words_.Title(words);
                if (title.empty())
                    title = "Event";
            }
            const bool isAlone = heading == "Shrines" || heading == "Dropped items";
            std::string key = isAlone ? std::string(begin) : EffectText(begin, title);
            return {levels, heading, std::move(title), std::move(pieces), std::move(key)};
        }
    if (heading == "Character screens")
        for (std::string& word : pieces.stem)
            if (const int c = EffectClassOf(word); c >= 0)
                word = Lower(kEffectClasses[static_cast<usize>(c)].name);
    std::string thing;
    if (pieces.stem.empty())
        thing = owner.thing;
    else if (IsOne(heading, "Fishing", "Footsteps", "Resurrection"))
        thing = words_.Title(heading);
    return {levels, heading, std::move(thing), std::move(pieces), std::string(begin)};
}

EffectPlace EffectRules::OfRest(const EffectTokens& name, usize at) const {
    static const NamePattern scene(R"(^cc([A-Z]{3})$)"); // `vfx_ccCHW_glowingEyes`
    for (usize i = 0; i < name.Size(); ++i)
        if (const auto m = scene.FindAtStart(name.raw[i]))
            if (const auto it = scenes_.find(Lower((*m)[1])); it != scenes_.end())
                return {{kEffects, kWorld, "Quest scenes"}, std::string(it->second.region),
                        EffectText("Quest scene ", (*m)[1]), PiecesFrom(name.raw, i + 1), "quest" + it->first};
    int season = -1;
    for (usize i = 0; i < std::min<usize>(name.Size(), 2) && season < 0; ++i)
        season = EffectSeasonOf(name.low[i]);
    const WorldSpot spot = SpotFrom(name, at);
    EffectPieces pieces = PiecesFrom(name.raw, at);
    const auto begins = std::find_if(pieces.stem.begin(), pieces.stem.end(), [](const std::string& word) {
        return !EffectWord::Is(word, EffectWord::kSetting);
    });
    pieces.stem.erase(pieces.stem.begin(), begins);
    if (pieces.stem.empty())
        pieces.stem = FirstWords(name, at);
    std::vector<std::string> own = Without(pieces.stem, EffectWord::kRegion);
    pieces.stem = OrElse(std::move(own), std::move(pieces.stem));

    const std::string region(spot.region.empty() ? "Anywhere" : spot.region);
    if (spot.kind.empty() && season > 0) {
        const std::string number = std::to_string(season), title = "Season " + number;
        return {{kEffects, kWorld, "Other scenery"}, title, title, std::move(pieces), "season" + number};
    }
    pieces.stem = OrElse(std::move(pieces.stem), {"other effects"});
    if (!spot.kind.empty())
        return {{kEffects, kWorld, spot.kind}, region, {}, std::move(pieces), "world"};
    return {{kEffects, kWorld, "Other scenery"}, region, {}, std::move(pieces), "rest"};
}

// --- For the textures.

struct EffectNames::Rules {
    EffectRules rules;
};

EffectNames::EffectNames(const Records& records) : rules_(new Rules{EffectRules(records)}) {}
EffectNames::~EffectNames() = default;

EffectNames::Place EffectNames::Of(std::string_view name) const {
    EffectPlace place = rules_->rules.Of(name);
    Place out;
    for (const std::string_view level : {place.levels.top, place.levels.middle, place.levels.last})
        if (!level.empty())
            out.levels.emplace_back(level);
    out.heading = std::move(place.heading).value_or(std::string());
    out.guessed = place.Guessed();
    return out;
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4

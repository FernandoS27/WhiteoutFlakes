#include "io/smart/wow/effects_name.h"

#include "io/smart/wow/effects_words.h"

#include <algorithm>
#include <iterator>
#include <tuple>

namespace whiteout::flakes::io::wow::smart {

namespace {

struct RolePart {
    std::string_view word;
    EffectRole role;
};
/// The longest that fits is read first.
constexpr RolePart kRoles[] = {
    {"areatrigger", EffectRole::Area},   {"beamemitter", EffectRole::Beam},  {"grounddecal", EffectRole::Area},
    {"spellobject", EffectRole::Object}, {"areasplash", EffectRole::Impact}, {"projectile", EffectRole::Missile},
    {"hitbounce", EffectRole::Impact},   {"impactdd", EffectRole::Impact},   {"channel", EffectRole::Channel},
    {"missile", EffectRole::Missile},    {"precast", EffectRole::Precast},   {"travele", EffectRole::Missile},
    {"debuff", EffectRole::Aura},        {"ground", EffectRole::Area},       {"impact", EffectRole::Impact},
    {"missle", EffectRole::Missile},     {"ribbon", EffectRole::Missile},    {"travel", EffectRole::Missile},
    {"state", EffectRole::Aura},         {"trail", EffectRole::Missile},     {"area", EffectRole::Area},
    {"aura", EffectRole::Aura},          {"beam", EffectRole::Beam},         {"buff", EffectRole::Aura},
    {"cast", EffectRole::Cast},          {"proc", EffectRole::Impact},       {"hit", EffectRole::Impact},
};

struct PlacePart {
    std::string_view word, place;
};
/// Behind a role, `castchest`, or a word of its own after one. Those without a place
/// say nothing, and are only known behind a role.
constexpr PlacePart kPlaces[] = {
    {"persistent", ""},    {"shoulder", "shoulders"}, {"caster", "caster"}, {"bullet", "gun"}, {"weapon", "weapon"},
    {"breath", "mouth"},   {"target", "target"},      {"object", ""},       {"ribbon", ""},    {"ground", "ground"},
    {"chest", "chest"},    {"hands", "hands"},        {"right", "right"},   {"mouth", "mouth"}, {"world", "world"},
    {"start", ""},         {"trail", ""},             {"flash", ""},        {"base", "feet"},  {"hand", "hand"},
    {"head", "head"},      {"left", "left"},          {"back", "back"},     {"eyes", "eyes"},  {"feet", "feet"},
    {"foot", "feet"},      {"body", "body"},          {"dest", "target"},   {"loop", ""},      {"high", ""},
    {"omni", ""},          {"nova", ""},              {"area", "ground"},   {"cone", ""},      {"gun", "gun"},
    {"eye", "eyes"},       {"end", ""},               {"out", ""},          {"low", ""},       {"med", ""},
    {"kit", ""},           {"in", ""},                {"fx", ""},
};

struct RacePart {
    std::string_view word, race;
};
constexpr RacePart kRaces[] = {
    {"dwf", "Dwarf F"},     {"dwm", "Dwarf M"},     {"paf", "Pandaren F"},   {"pam", "Pandaren M"},
    {"huf", "Human F"},     {"hum", "Human M"},     {"nif", "Night Elf F"},  {"nim", "Night Elf M"},
    {"gnf", "Gnome F"},     {"gnm", "Gnome M"},     {"drf", "Draenei F"},    {"drm", "Draenei M"},
    {"wof", "Worgen F"},    {"wom", "Worgen M"},    {"orf", "Orc F"},        {"orm", "Orc M"},
    {"trf", "Troll F"},     {"trm", "Troll M"},     {"taf", "Tauren F"},     {"tam", "Tauren M"},
    {"scf", "Undead F"},    {"scm", "Undead M"},    {"bef", "Blood Elf F"},  {"bem", "Blood Elf M"},
    {"gof", "Goblin F"},    {"gom", "Goblin M"},    {"vuf", "Vulpera F"},    {"vum", "Vulpera M"},
    {"ktf", "Kul Tiran F"}, {"ktm", "Kul Tiran M"}, {"ztf", "Zandalari F"},  {"ztm", "Zandalari M"},
};

struct ClassPart {
    std::string_view word;
    u32 id;
};
constexpr ClassPart kClasses[] = {
    {"mage", 8},    {"warrior", 1}, {"warlock", 9},      {"priest", 5}, {"druid", 11}, {"rogue", 4},
    {"hunter", 3},  {"paladin", 2}, {"shaman", 7},       {"deathknight", 6}, {"dk", 6}, {"monk", 10},
    {"demonhunter", 12}, {"dh", 12}, {"evoker", 13},
};

struct CovenantPart {
    std::string_view word, name;
};
constexpr CovenantPart kCovenants[] = {
    {"nightfae", "Night Fae"},   {"kyrian", "Kyrian"},   {"venthyr", "Venthyr"},
    {"necrolord", "Necrolord"}, {"azerite", "Azerite"},
};

enum WordKind : u32 { kColour = 1, kQuality, kStateWord };
constexpr WordRow kPlainWords[] = {
    {kColour, "blue red green purple yellow orange white pink black cyan brown gold silver teal violet grey gray "
              "rainbow magenta turquoise recolor ltblue dark bright"},
    {kQuality, "low lo med medium high uber fallback lownoise noflash lowres raidlow lowviolence simple reduced "
               "nodecay withdecay reverse"},
    // The same, but with no number behind.
    {kStateWord, "omni projected centeronly rimonly hostile friendly mirrored inflight noribbon nosound "
                 "spellvisualkit clickable recursive dnt"},
};

constexpr std::string_view kTests[] = {"test",       "donotuse", "placeholder", "spellvisualplaceholder",
                                       "tobedeleted", "terrie",  "proto",       "debug"};

template <typename Row, usize N>
const Row* Find(const Row (&rows)[N], std::string_view word) {
    const auto it = std::find_if(std::begin(rows), std::end(rows), [&](const Row& row) { return row.word == word; });
    return it == std::end(rows) ? nullptr : &*it;
}

bool IsDigit(char c) {
    return c >= '0' && c <= '9';
}
usize DigitsIn(std::string_view text) {
    return std::min(text.find_first_not_of("0123456789"), text.size());
}
std::string_view WithoutNumber(std::string_view word) {
    return word.substr(0, word.find_last_not_of("0123456789") + 1);
}
bool IsLetters(std::string_view word) {
    return std::all_of(word.begin(), word.end(), [](char c) { return c >= 'a' && c <= 'z'; });
}

/// `castchest01a`: a role, where, and which one.
struct RoleWordParts {
    EffectRole role = EffectRole::None;
    std::string_view place, number;
};
RoleWordParts ReadRole(std::string_view word) {
    const auto numberOf = [](std::string_view rest, std::string_view& number) {
        const usize digits = DigitsIn(rest);
        number = rest.substr(0, digits);
        rest.remove_prefix(digits);
        return rest.empty() || (rest.size() == 1 && rest[0] >= 'a' && rest[0] <= 'd');
    };
    RoleWordParts out;
    for (const RolePart& role : kRoles) {
        if (!word.starts_with(role.word))
            continue;
        const std::string_view rest = word.substr(role.word.size());
        for (const PlacePart& place : kPlaces)
            if (rest.starts_with(place.word) && numberOf(rest.substr(place.word.size()), out.number)) {
                out.role = role.role;
                out.place = place.place;
                return out;
            }
        if (numberOf(rest, out.number)) {
            out.role = role.role;
            return out;
        }
    }
    return out;
}

/// `02`, `v3`, `2b`: what it is a number of is not said.
bool IsPlainNumber(std::string_view word) {
    if (word.starts_with('v'))
        word.remove_prefix(1);
    const usize digits = DigitsIn(word);
    return digits != 0 && (digits == word.size() || (digits + 1 == word.size() && IsLetters(word.substr(digits))));
}
bool IsLetterOfSeries(std::string_view word) {
    return (word.size() == 1 && word[0] >= 'a' && word[0] <= 'f') || word == "lvl" ||
           (word.starts_with("var") && word.size() <= 4) ||
           (word.starts_with("rank") && word.size() > 4 && DigitsIn(word.substr(4)) == word.size() - 4);
}

bool IsTestWord(std::string_view word) {
    const std::string_view rest = word.substr(DigitsIn(word));
    return word.starts_with("fxtest") || word.starts_with("deleteme") || rest.starts_with("yardradius") ||
           std::find(std::begin(kTests), std::end(kTests), WithoutNumber(word)) != std::end(kTests);
}

} // namespace

std::string_view RoleWord(EffectRole role) {
    static constexpr std::string_view kWords[] = {"",     "precast", "cast",    "missile", "impact",
                                                  "aura", "ground",  "channel", "beam",    "object"};
    static_assert(std::size(kWords) == static_cast<usize>(EffectRole::Count));
    return kWords[static_cast<usize>(role)];
}

std::string_view RoleFolder(EffectRole role) {
    switch (role) {
    case EffectRole::Precast:
    case EffectRole::Cast:
        return "Casts";
    case EffectRole::Missile:
        return "Missiles";
    case EffectRole::Impact:
        return "Impacts";
    case EffectRole::Aura:
        return "Auras";
    case EffectRole::Area:
    case EffectRole::Channel:
    case EffectRole::Beam:
        return "Ground, areas and beams";
    default:
        return "Other roles";
    }
}

u32 ClassOfWord(std::string_view word) {
    const ClassPart* part = Find(kClasses, word);
    return part ? part->id : 0;
}

std::string_view CovenantOfWord(std::string_view word) {
    const CovenantPart* part = Find(kCovenants, word);
    return part ? part->name : std::string_view();
}

EffectName ReadEffectName(std::string_view stem) {
    static const WordTable kWords(kPlainWords);
    EffectName out;
    out.stem = stem;
    std::vector<std::string_view> words = PartsOf(stem, "_- ");
    out.isTest = std::any_of(words.begin(), words.end(), IsTestWord);

    if (words.size() > 1) {
        const std::string_view front = words.front();
        const usize digits = DigitsIn(front);
        const std::string_view mark = front.substr(digits);
        const u32 number = digits == 1 ? front[0] - '0' : digits == 2 ? (front[0] - '0') * 10 + front[1] - '0' : 0;
        const bool isNew = number >= 6 && number <= 12;
        // `9fx`, and the mark of a zone, `9mw`.
        if ((digits != 0 && (mark == "fx" || mark == "gfx" || mark == "vfx")) ||
            (isNew && (mark.size() == 2 || mark.size() == 3) && IsLetters(mark))) {
            // Theirs count from one, ours from zero. A single 1 is an 11 with a key not hit.
            out.expansion = isNew ? number - 1 : number == 1 ? 10 : 0;
            words.erase(words.begin());
        } else if (front == "cfx" || front == "fx" || front == "ifx" || front == "pb" || front == "cfs" ||
                   front == "c") {
            out.ofHits = front == "ifx";
            words.erase(words.begin());
        }
    }
    out.plain = words.empty() ? stem : stem.substr(static_cast<usize>(words[0].data() - stem.data()));
    if (!words.empty())
        out.forClass = ClassOfWord(words[0]);
    if (out.forClass == 0 && words.size() > 1 && (!CovenantOfWord(words[0]).empty() || words[0] == "legendary"))
        out.forClass = ClassOfWord(words[1]);

    for (const std::string_view word : words) {
        if (const RoleWordParts read = ReadRole(word); read.role != EffectRole::None) {
            // The last role it names is what it is, but a missile's aura flies still.
            const bool flies = out.role == EffectRole::Missile || out.role == EffectRole::Beam;
            if (out.role == EffectRole::None ||
                (read.role != EffectRole::Object && !(flies && read.role == EffectRole::Aura)))
                out.role = read.role;
            if (!read.place.empty())
                out.place = read.place;
            if (!read.number.empty())
                out.number = read.number;
            continue;
        }
        if (IsPlainNumber(word)) {
            out.number = word;
            continue;
        }
        if (IsLetterOfSeries(word)) {
            out.number += word;
            continue;
        }
        if (const PlacePart* place = Find(kPlaces, word);
            place && !place->place.empty() && out.role != EffectRole::None) {
            out.place = place->place;
            continue;
        }
        if (const RacePart* race = Find(kRaces, word)) {
            out.race = race->race;
            continue;
        }
        const std::string_view plain = WithoutNumber(word), number = word.substr(plain.size());
        const u32* kind = kWords.Find(plain);
        if (kind && (*kind != kStateWord || number.empty())) {
            (*kind == kColour ? out.colours : out.qualities).push_back(plain);
            out.number += number;
        } else if (plain.size() >= 3 && !number.empty() && number.size() <= 2 && IsLetters(plain)) {
            out.core.push_back(plain);
            out.number = number;
        } else {
            out.core.push_back(word);
        }
    }
    return out;
}

std::string EffectName::Variant(bool withRole) const {
    std::string out;
    const auto add = [&](std::string_view word) {
        if (word.empty())
            return;
        if (!out.empty())
            out += ", ";
        out += word;
    };
    if (withRole)
        add(RoleWord(role));
    add(place);
    add(race);
    for (const std::string_view colour : colours)
        add(colour);
    for (const std::string_view quality : qualities)
        if (quality != "projected")
            add(quality);
    add(std::string_view(number).substr(std::min(number.find_first_not_of('0'), number.size())));
    return out;
}

bool EffectName::PlainerThan(const EffectName& other) const {
    const auto rank = [](const EffectName& name) {
        // What flies shows a spell best.
        static constexpr u32 kOrder[] = {8, 7, 6, 0, 5, 1, 2, 4, 3, 8};
        static_assert(std::size(kOrder) == static_cast<usize>(EffectRole::Count));
        return std::tuple(name.qualities.size() + name.colours.size() + (name.race.empty() ? 0 : 1),
                          !name.number.empty() && name.number != "01" && name.number != "1",
                          !name.place.empty() && name.place != "chest", kOrder[static_cast<usize>(name.role)],
                          name.stem.size());
    };
    return rank(*this) < rank(other);
}

} // namespace whiteout::flakes::io::wow::smart

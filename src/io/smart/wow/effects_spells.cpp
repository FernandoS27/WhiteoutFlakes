#include "io/smart/wow/effects_spells.h"

#include "io/name_filter.h" // LowerAscii
#include "io/progress.h"

#include <algorithm>
#include <array>
#include <bit>
#include <iterator>

namespace whiteout::flakes::io::wow::smart {

namespace db = ::whiteout::database;

namespace {

/// What a visual's event starts.
EffectRole RoleOfEvent(u32 event) {
    static constexpr EffectRole kRoles[] = {
        EffectRole::None,    EffectRole::Cast, EffectRole::Cast, EffectRole::Cast, EffectRole::Missile,
        EffectRole::Missile, EffectRole::Impact, EffectRole::Aura, EffectRole::Aura, EffectRole::Area,
        EffectRole::Area,    EffectRole::Channel, EffectRole::Channel,
    };
    return event < std::size(kRoles) ? kRoles[event] : EffectRole::None;
}

/// A class by its ids in ChrClasses and SkillLine.
struct ClassRow {
    u32 id, line;
};
constexpr ClassRow kClasses[] = {
    {1, 840}, {2, 800}, {3, 795},  {4, 921},  {5, 804},   {6, 796},  {7, 924},
    {8, 904}, {9, 849}, {10, 829}, {11, 798}, {12, 1848}, {13, 2810},
};

/// An effect and what it is started as, in one number.
constexpr u32 Shown(u32 effect, EffectRole role) {
    return effect << 4 | static_cast<u32>(role);
}

bool IsWordChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}
std::string Lower(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        c = static_cast<char>(LowerAscii(c));
    return out;
}

} // namespace

void ManyById::Close() {
    u32 last = 0;
    for (const u64 pair : pairs_)
        last = std::max(last, static_cast<u32>(pair >> 32));
    first_.assign(pairs_.empty() ? 0 : last + 2, 0);
    for (const u64 pair : pairs_)
        ++first_[(pair >> 32) + 1];
    for (usize i = 1; i < first_.size(); ++i)
        first_[i] += first_[i - 1];
    values_.resize(pairs_.size());
    std::vector<u32> next(first_);
    for (const u64 pair : pairs_)
        values_[next[pair >> 32]++] = static_cast<u32>(pair);
    pairs_ = {};
    u32 kept = 0;
    for (usize i = 0; i + 1 < first_.size(); ++i) {
        const auto from = values_.begin() + first_[i], to = values_.begin() + first_[i + 1];
        std::sort(from, to);
        const auto end = std::unique(from, to);
        first_[i] = kept;
        kept = static_cast<u32>(std::copy(from, end, values_.begin() + kept) - values_.begin());
    }
    if (!first_.empty())
        first_.back() = kept;
    values_.resize(kept);
}

// ---- SpellBook -------------------------------------------------------------

SpellBook::SpellBook(const ClientTables& tables, const std::unordered_map<u32, u32>& effects,
                     ProgressMonitor& progress) {
    ReadUses(tables, effects, progress);
    if (progress.Cancelled())
        return;
    ReadClasses(tables);
    ReadSchools(tables);
    ReadEncounters(tables);
    ReadItems(tables);
    if (!progress.Cancelled())
        ReadNames(tables);
}

void SpellBook::ReadUses(const ClientTables& tables, const std::unordered_map<u32, u32>& effects,
                         ProgressMonitor& progress) {
    firstUse_.assign(effects.size() + 1, 0);
    listed_.assign(effects.size(), 0);
    const auto effectOf = [&](u32 file) {
        const auto it = effects.find(file);
        return it == effects.end() ? 0 : it->second + 1;
    };
    ById<u32> named; // An effect's index plus one.
    if (const auto table = tables.Open("spellvisualeffectname", 897948, 0))
        EachRow(*table, [&](const db::Row& row) {
            if (const u32 effect = effectOf(U(row, 0))) {
                named.At(row.id()) = effect;
                listed_[effect - 1] = 1;
            }
        });

    ManyById kits, missiles;
    if (const auto table = tables.Open("spellvisualkitmodelattach", 897953, 2))
        EachRow(*table, [&](const db::Row& row) {
            const u32 effect = named.Of(U(row, 2));
            if (const auto kit = row.relationId(); effect != 0 && kit)
                kits.Add(*kit, effect - 1);
        });
    if (progress.Cancelled())
        return;
    kits.Close();
    if (const auto table = tables.Open("spellvisualmissile", 897954, 3))
        EachRow(*table, [&](const db::Row& row) {
            const u32 effect = named.Of(U(row, 3));
            if (const auto set = row.relationId(); effect != 0 && set)
                missiles.Add(*set, effect - 1);
        });
    missiles.Close();
    if (progress.Cancelled())
        return;

    ManyById shown;    // By visual.
    ManyById standsIn; // By visual: those it is shown instead of.
    if (const auto table = tables.Open("spellvisualevent", 1685317, 7))
        EachRow(*table, [&](const db::Row& row) {
            const std::span<const u32> effectsOfKit = kits.Of(U(row, 7));
            const auto visual = effectsOfKit.empty() ? std::nullopt : row.relationId();
            if (!visual)
                return;
            for (const u32 effect : effectsOfKit)
                shown.Add(*visual, Shown(effect, RoleOfEvent(U(row, 0))));
        });
    if (const auto table = tables.Open("spellvisual", 897952, 16))
        EachRow(*table, [&](const db::Row& row) {
            for (const u32 field : {12u, 15u})
                for (const u32 effect : missiles.Of(U(row, field)))
                    shown.Add(row.id(), Shown(effect, EffectRole::Missile));
            for (const u32 effect : kits.Of(U(row, 2)))
                shown.Add(row.id(), Shown(effect, EffectRole::Aura));
            // For an enemy, for the caster, with less blood, with the camera at rest.
            for (const u32 field : {10u, 11u, 14u, 16u})
                if (const u32 other = U(row, field); other != 0 && other != row.id())
                    standsIn.Add(other, row.id());
        });
    shown.Close();
    standsIn.Close();
    if (progress.Cancelled())
        return;

    ManyById spells; // By visual.
    if (const auto table = tables.Open("spellxspellvisual", 1101657, 2))
        EachRow(*table, [&](const db::Row& row) {
            if (const auto spell = row.relationId())
                spells.Add(U(row, 2), *spell);
        });
    spells.Close();
    std::vector<u64> found; // Effect, spell, role.
    const auto add = [&](u32 visual, std::span<const u32> effectsOfVisual) {
        for (const u32 spell : spells.Of(visual))
            for (const u32 effect : effectsOfVisual)
                found.push_back(static_cast<u64>(effect >> 4) << 32 | static_cast<u64>(spell) << 4 | (effect & 15));
    };
    for (u32 visual = 1; visual < shown.Ids(); ++visual)
        if (const std::span<const u32> here = shown.Of(visual); !here.empty()) {
            add(visual, here);
            for (const u32 other : standsIn.Of(visual))
                add(other, here);
        }
    std::sort(found.begin(), found.end());
    u64 last = ~u64{0};
    for (const u64 use : found) {
        const u32 effect = static_cast<u32>(use >> 32), spell = static_cast<u32>(use) >> 4;
        if (use >> 4 != last) {
            uses_.push_back({spell, 0});
            ++firstUse_[effect + 1];
            used_.At(spell) = 1;
            last = use >> 4;
        }
        uses_.back().roles |= 1u << (use & 15);
    }
    for (usize i = 1; i < firstUse_.size(); ++i)
        firstUse_[i] += firstUse_[i - 1];
}

void SpellBook::ReadClasses(const ClientTables& tables) {
    const auto add = [&](u32 spell, u32 forClass) {
        if (spell != 0 && forClass >= 1 && forClass <= 16)
            classes_.At(spell) |= static_cast<u16>(1u << (forClass - 1));
    };
    // Class skills: what a class's own skill line has, and what one class alone can learn of others.
    ById<u8> classOfLine;
    constexpr u8 kOfAnyClass = 0xFF;
    if (const auto table = tables.Open("skillline", 1240935, 6))
        EachRow(*table, [&](const db::Row& row) {
            constexpr u32 kClassCategory = 7;
            if (U(row, 6) == kClassCategory)
                classOfLine.At(row.id()) = kOfAnyClass;
        });
    for (const ClassRow& row : kClasses)
        classOfLine.At(row.line) = static_cast<u8>(row.id);
    if (const auto table = tables.Open("skilllineability", 1266278, 6))
        EachRow(*table, [&](const db::Row& row) {
            const u32 mask = U(row, 6), forClass = classOfLine.Of(U(row, 3));
            if (forClass != kOfAnyClass)
                add(U(row, 4), forClass);
            else if (mask != 0 && (mask & (mask - 1)) == 0)
                add(U(row, 4), static_cast<u32>(std::countr_zero(mask)) + 1);
        });
    ById<u8> classOfSpec;
    if (const auto table = tables.Open("chrspecialization", 1343390, 4))
        EachRow(*table, [&](const db::Row& row) { classOfSpec.At(row.id()) = static_cast<u8>(U(row, 4)); });
    if (const auto table = tables.Open("specializationspells", 1240335, 4))
        EachRow(*table, [&](const db::Row& row) {
            add(U(row, 3), classOfSpec.Of(U(row, 2)));
            add(U(row, 4), classOfSpec.Of(U(row, 2)));
        });
    if (const auto table = tables.Open("pvptalent", 1302853, 3))
        EachRow(*table, [&](const db::Row& row) { add(U(row, 3), classOfSpec.Of(U(row, 2))); });

    // Talents: a class's tree has nodes, a node entries, an entry a definition with spells.
    ById<u8> classOfTree, classOfNode, classOfDefinition;
    if (const auto table = tables.Open("traittreeloadout", 4669507, 2))
        EachRow(*table,
                [&](const db::Row& row) { classOfTree.At(U(row, 1)) = classOfSpec.Of(U(row, 2)); });
    if (const auto table = tables.Open("traitnode", 4420297, 1))
        EachRow(*table, [&](const db::Row& row) {
            if (const u8 forClass = classOfTree.Of(U(row, 1)))
                classOfNode.At(row.id()) = forClass;
        });
    ById<u32> definitionOf;
    if (const auto table = tables.Open("traitnodeentry", 4420298, 1))
        EachRow(*table, [&](const db::Row& row) { definitionOf.At(row.id()) = U(row, 1); });
    if (const auto table = tables.Open("traitnodextraitnodeentry", 4420304, 2))
        EachRow(*table, [&](const db::Row& row) {
            if (const u8 forClass = classOfNode.Of(U(row, 1)))
                classOfDefinition.At(definitionOf.Of(U(row, 2))) = forClass;
        });
    if (const auto table = tables.Open("traitdefinition", 4420327, 7))
        EachRow(*table, [&](const db::Row& row) {
            for (const u32 field : {4u, 6u, 7u})
                add(U(row, field), classOfDefinition.Of(row.id()));
        });
}

void SpellBook::ReadSchools(const ClientTables& tables) {
    const auto table = tables.Open("spellmisc", 1003144, 6);
    if (!table)
        return;
    EachRow(*table, [&](const db::Row& row) {
        const auto spell = row.relationId();
        // A difficulty may have another school; the plain spell's counts.
        if (spell && used_.Of(*spell) != 0 && (U(row, 1) == 0 || schools_.Of(*spell) == 0))
            schools_.At(*spell) = static_cast<u8>(U(row, 6));
    });
}

void SpellBook::ReadEncounters(const ClientTables& tables) {
    if (const auto table = tables.Open("journalencountersection", 1134413, 10))
        EachRow(*table, [&](const db::Row& row) {
            if (const u32 spell = U(row, 10); used_.Of(spell) != 0)
                encounters_.Add(spell, U(row, 2));
        });
    encounters_.Close();
}

void SpellBook::ReadItems(const ClientTables& tables) {
    ById<u32> spellOf;
    if (const auto table = tables.Open("itemeffect", 969941, 6))
        EachRow(*table, [&](const db::Row& row) {
            if (const u32 spell = U(row, 6); used_.Of(spell) != 0)
                spellOf.At(row.id()) = spell;
        });
    if (const auto table = tables.Open("itemxitemeffect", 3177687, 0))
        EachRow(*table, [&](const db::Row& row) {
            const u32 spell = spellOf.Of(U(row, 0));
            if (const auto item = row.relationId(); spell != 0 && item)
                items_.Add(spell, *item);
        });
    items_.Close();
}

void SpellBook::ReadNames(const ClientTables& tables) {
    names_ = tables.Open("spellname", 1990283, 0);
    if (!names_)
        return;
    const auto textOf = [&](u32 spelling) { return spellings_[spelling].text; };
    TextIndex spellingAt;
    spellingAt.Reserve(names_->rowCount());
    usize letters = 0;
    EachRow(*names_, [&](const db::Row& row) {
        const std::string_view text = S(row, 0);
        if (text.empty())
            return;
        const u32 fresh = static_cast<u32>(spellings_.size());
        const u32 at = spellingAt.FindOrAdd(text, fresh, textOf);
        if (at == fresh) {
            spellings_.push_back({text});
            letters += text.size();
        }
        ++spellings_[at].count;
        spelling_.At(row.id()) = at;
    });

    squeezed_.reserve(letters); // The keys look into it.
    keyAt_.Reserve(spellings_.size());
    for (u32 i = 1; i < spellings_.size(); ++i) {
        const usize from = squeezed_.size();
        for (const char each : spellings_[i].text)
            if (const char c = static_cast<char>(LowerAscii(each)); IsWordChar(c))
                squeezed_.push_back(c);
        const std::string_view text = std::string_view(squeezed_).substr(from);
        const u32 fresh = static_cast<u32>(keys_.size());
        const u32 at = keyAt_.FindOrAdd(text, fresh, [&](u32 key) { return keys_[key].text; });
        if (at == fresh)
            keys_.push_back({text});
        else
            squeezed_.resize(from);
        SpellKey& key = keys_[at];
        spellings_[i].key = at;
        spellings_[i].next = key.first;
        key.first = i;
        ++key.spellings;
    }
    for (u32 spell = 1; spell < classes_.Ids(); ++spell)
        if (const u32 classes = classes_.Of(spell), spelling = spelling_.Of(spell); classes != 0 && spelling != 0)
            keys_[spellings_[spelling].key].classes |= classes;
    CountNames();
}

void SpellBook::CountNames() {
    firstName_.assign(1, 0);
    std::vector<u32> spellings;
    for (u32 effect = 0; effect + 1 < firstUse_.size(); ++effect) {
        spellings.clear();
        for (const SpellUse& use : UsersOf(effect))
            if (const u32 spelling = SpellingOf(use.spell))
                spellings.push_back(spelling);
        std::sort(spellings.begin(), spellings.end());
        for (usize i = 0; i < spellings.size(); ++i) {
            if (i == 0 || spellings[i] != spellings[i - 1])
                nameCounts_.push_back({spellings[i], 0});
            ++nameCounts_.back().spells;
        }
        firstName_.push_back(static_cast<u32>(nameCounts_.size()));
    }
    for (const NameCount& name : nameCounts_)
        if (Spelling& spelling = spellings_[name.spelling]; !spelling.isShown) {
            spelling.isShown = true;
            spelling.isRough = IsRoughSpellName(spelling.text);
        }
}

const SpellKey* SpellBook::FindKey(std::string_view squeezed) const {
    const u32 key = keyAt_.Find(squeezed, [&](u32 number) { return keys_[number].text; });
    return key == 0 ? nullptr : &keys_[key];
}

u32 SpellBook::BestSpelling(const SpellKey& key) const {
    if (key.spellings == 1)
        return key.first;
    u32 best = 0;
    bool bestIsRough = true;
    for (u32 i = key.first; i != 0; i = spellings_[i].next) {
        const bool rough = IsRoughSpellName(spellings_[i].text);
        // The list has the newest first, and the oldest of two as usual is it.
        if (best == 0 || (rough == bestIsRough ? spellings_[i].count >= spellings_[best].count : bestIsRough)) {
            best = i;
            bestIsRough = rough;
        }
    }
    return best;
}

// ---- Names -----------------------------------------------------------------

bool IsRoughSpellName(std::string_view name) {
    static constexpr std::string_view kWords[] = {
        "dnt",  "dnd",     "nyi",    "ph",       "test",     "unused",  "deprecated",  "obsolete",
        "old",  "copy",    "debug",  "temp",     "tmp",      "vis",     "placeholder", "cosmetic",
        "dummy", "trigger", "bunny", "visual",   "igc",      "stalker", "controller",  "preraid",
    };
    if (name.empty() || (name[0] >= '0' && name[0] <= '9') || name.find_first_of("[]_") != std::string_view::npos ||
        name.find(" - ") != std::string_view::npos)
        return true;
    const usize open = name.find('(');
    if (open != std::string_view::npos && name.find(')', open) != std::string_view::npos)
        return true;
    std::array<char, 12> letters; // The longest of the words has eleven.
    usize count = 0;
    for (usize i = 0; i <= name.size(); ++i) {
        if (const char c = i == name.size() ? ' ' : static_cast<char>(LowerAscii(name[i])); IsWordChar(c)) {
            if (count < letters.size())
                letters[count] = c;
            ++count;
            continue;
        }
        const std::string_view word(letters.data(), std::min(count, letters.size()));
        const bool first = count == i;
        if (count != 0 && (word.starts_with("zz") || std::ranges::find(kWords, word) != std::end(kWords) ||
                           (first && count > 1 && word[0] == 'q' && word[1] >= '0' && word[1] <= '9')))
            return true;
        count = 0;
    }
    return false;
}

std::string CleanSpellName(std::string_view name) {
    static constexpr std::string_view kMarks[] = {"dnt", "dnd", "nyi", "ph", "vfx", "visual", "impact", "test"};
    static constexpr std::string_view kStarts[] = {"cosmetic", "fx test", "test", "vfx"};
    const std::string small = Lower(name);
    std::string out;
    const auto space = [&] {
        if (!out.empty() && out.back() != ' ')
            out += ' ';
    };
    usize at = 0;
    for (const std::string_view start : kStarts)
        if (const std::string_view rest = std::string_view(small).substr(std::min(start.size(), small.size()));
            small.starts_with(start) && (rest.starts_with(" - ") || rest.starts_with(" : ") ||
                                         rest.starts_with("- ") || rest.starts_with(": "))) {
            at = small.size() - rest.size() + (rest[0] == ' ' ? 3 : 2);
            break;
        }
    if (small.starts_with("zz"))
        at = small.starts_with("zzold") ? 5 : 2;
    while (at < small.size()) {
        const std::string_view rest = std::string_view(small).substr(at);
        // `[DNT]` and `(NYI)`, or a DNT that stands alone.
        const bool marked = rest[0] == '[' || rest[0] == '(';
        const auto mark = std::find_if(std::begin(kMarks), std::end(kMarks), [&](std::string_view word) {
            const std::string_view from = rest.substr(marked ? 1 : 0);
            if (!from.starts_with(word))
                return false;
            const char after = from.size() > word.size() ? from[word.size()] : ' ';
            return marked ? after == ']' || after == ')'
                          : (word == "dnt" || word == "dnd") && name[at] == 'D' && !IsWordChar(after) &&
                                (at == 0 || !IsWordChar(small[at - 1]));
        });
        if (mark != std::end(kMarks)) {
            space();
            at += mark->size() + (marked ? 2 : 0);
        } else if (rest[0] == ' ') {
            space();
            ++at;
        } else {
            out += name[at++];
        }
    }
    const usize from = out.find_first_not_of(" -"), to = out.find_last_not_of(" -");
    return from == std::string::npos ? std::string(name) : out.substr(from, to - from + 1);
}

} // namespace whiteout::flakes::io::wow::smart

#if WDX_ENABLE_D2R

#include "io/smart/d2r/effects_owners.h"

#include "io/smart/name_pattern.h"

#include <algorithm>
#include <array>
#include <set>

namespace whiteout::flakes::io::d2r::smart {

namespace {

/// The three tabs of each class, by the numbers of the texts that make their names.
struct Tabs {
    std::string_view code;
    std::array<std::array<u8, 2>, 3> texts;
};
constexpr Tabs kTabs[] = {
    {"ama", {{{10, 11}, {8, 9}, {6, 7}}}},     {"sor", {{{25, 0}, {24, 0}, {23, 0}}}},
    {"nec", {{{19, 0}, {17, 18}, {16, 0}}}},   {"pal", {{{21, 0}, {14, 13}, {12, 13}}}},
    {"bar", {{{21, 0}, {22, 0}, {20, 0}}}},    {"dru", {{{26, 0}, {27, 28}, {29, 0}}}},
    {"ass", {{{30, 0}, {31, 32}, {33, 34}}}},
};
std::string TabName(const Records& records, std::string_view code, std::string_view page) {
    const usize tab = page.size() == 1 && page[0] >= '1' && page[0] <= '3' ? static_cast<usize>(page[0] - '1') : 0;
    for (const Tabs& tabs : kTabs) {
        if (tabs.code != code)
            continue;
        std::string name, local;
        for (const u8 text : tabs.texts[tab])
            if (text != 0) {
                const std::string key = "StrSklTree" + std::to_string(text);
                name += (name.empty() ? "" : " ") + std::string(records.Name(key));
                local += (local.empty() ? "" : " ") + std::string(records.LocalOf(key));
            }
        records.Know(name, local);
        return name;
    }
    // Those of the Warlock came later, under other keys.
    return std::string(records.Name("SkillCategoryWa" + std::to_string(tab + 1)));
}

/// Names the makers give what belongs to a monster, a skill or a tab, beside its own.
struct Alias {
    std::string_view word;
    Owner::Kind kind;
    std::string_view name, tab, skill;
};
constexpr Owner::Kind kSkill = Owner::Kind::Skill, kClass = Owner::Kind::Class, kUnit = Owner::Kind::Unit;
constexpr Alias kAliases[] = {
    {"impmissile", kUnit, "imp1"},
    {"impfire", kUnit, "imp1"},
    {"baal", kUnit, "baalcrab"},
    {"pod", kUnit, "cycleoflife"},
    {"vinebeast", kUnit, "cycleoflife"},
    {"andy", kUnit, "andariel"},
    {"andarial", kUnit, "andariel"},
    {"fingermage", kUnit, "fingermage1"},
    {"korlic", kUnit, "ancientbarb3"},
    {"bladedance", kSkill, "Warlock", "Eldritch", "Mirrored Blades"},
    {"soaringstrike", kSkill, "Warlock", "Eldritch", "Echoing Strike"},
    {"chaos", kClass, "Warlock", "Chaos"},
    {"hex", kClass, "Warlock", "Eldritch"},
    {"eldritch", kClass, "Warlock", "Eldritch"},
    {"sigil", kClass, "Warlock", "Chaos"},
    {"miasma", kSkill, "Warlock", "Chaos", "Miasma Bolt"},
    {"curse", kClass, "Necromancer", "Curses"},
    {"holybolt", kSkill, "Paladin", "Combat", "Holy Bolt"},
    {"armageddon", kSkill, "Druid", "Elemental", "Armageddon"},
    {"volcano", kSkill, "Druid", "Elemental", "Volcano"},
    {"moltenboulder", kSkill, "Druid", "Elemental", "Molten Boulder"},
    {"mephisto", kUnit, "mephisto"},
    {"diablo", kUnit, "diablo"},
    {"duriel", kUnit, "duriel"},
    {"icefrozenorb", kSkill, "Sorceress", "Cold", "Frozen Orb"},
    {"meteor", kSkill, "Sorceress", "Fire", "Meteor"},
    {"hydra", kSkill, "Sorceress", "Fire", "Hydra"},
    {"worldstone", kUnit, "baalcrab"},
    {"wstone", kUnit, "baalcrab"},
    {"artic", kSkill, "Druid", "Elemental", "Arctic Blast"},
    {"nehl", kUnit, "nihlathakboss"},
    {"nihlathak", kUnit, "nihlathakboss"},
    {"catapult", kUnit, "catapult1"},
    {"spikefiend", kUnit, "quillrat1"},
    {"ancientdeath", kUnit, "ancientbarb1"},
    {"queendeath", kUnit, "maggotqueen1"},
    {"smithhole", kUnit, "smith"},
    {"firetower", kUnit, "firetower"},
    {"barricadetower", kUnit, "barricadetower"},
    {"icestorm", kSkill, "Sorceress", "Cold", "Blizzard"},
    {"fsexplode", kSkill, "Druid", "Elemental", "Firestorm"},
};

/// The tab of units no skill of the table calls by themselves.
constexpr std::array<std::string_view, 2> kSummonTabs[] = {
    {"flyingscimitar", "Eldritch"}, {"warbighead", "Demon"},       {"wargoatman", "Demon"},
    {"warputriddefiler", "Demon"},  {"necroskeleton", "Summoning"}, {"necromage", "Summoning"},
    {"colbarbfrenzy", "Warcries"},  {"druidhawk", "Summoning"},    {"hydra2", "Fire"},
    {"hydra3", "Fire"}};

/// The columns of a table whose names @p pattern finds.
std::vector<usize> ColumnsOf(const Table& table, const NamePattern& pattern) {
    std::vector<usize> out;
    for (usize i = 0; i < table.Columns().size(); ++i)
        if (pattern.In(table.Columns()[i]))
            out.push_back(i);
    return out;
}

/// What the tables say of who throws and shows what.
class TableReader {
public:
    using ByName = std::unordered_map<std::string, std::vector<Owner>>;

    TableReader(const Records& records, const std::unordered_map<std::string, std::string>& units, ByName& missiles,
                ByName& overlays)
        : units_(units), missilesOut_(missiles), overlaysOut_(overlays), skillTable_(records.Of("skills")),
          missileTable_(records.Of("missiles")), stateTable_(records.Of("states")) {
        for (const auto& [table, column, rows] :
             {std::tuple(&skillTable_, "skill", &skills_), std::tuple(&missileTable_, "Missile", &missiles_),
              std::tuple(&stateTable_, "state", &states_)})
            for (usize i = 0; i < table->Count(); ++i)
                rows->insert_or_assign(Lower(table->At(i)[column]), table->At(i));
        const auto columns = [](const Table& table, const char* pattern, NamePattern::Letters letters = {}) {
            return ColumnsOf(table, NamePattern(pattern, letters));
        };
        throws_ = columns(skillTable_, "^(srv|clt)missile[a-d]?$");
        shows_ = columns(skillTable_, "overlay[ab]?$", NamePattern::Letters::AnyCase);
        gives_ = columns(skillTable_, "state\\d?$", NamePattern::Letters::AnyCase);
        turnsTo_ = columns(missileTable_,
                           "^(?:(?:SubMissile|HitSubMissile|CltSubMissile|CltHitSubMissile)\\d|ExplosionMissile)");
    }

    bool HasSkill(const std::string& key) const {
        return skills_.contains(key);
    }
    const std::unordered_map<std::string, Table::Row>& Missiles() const {
        return missiles_;
    }
    const std::string& UnitOf(const std::string& missile) const {
        const auto it = units_.find(missile);
        return it == units_.end() ? missile : it->second;
    }

    static void Claim(ByName& all, const std::string& name, const Owner& owner) {
        std::vector<Owner>& owners = all[name];
        if (std::find(owners.begin(), owners.end(), owner) == owners.end())
            owners.push_back(owner);
    }

    void ClaimSkill(const std::string& key, const Owner& owner) {
        const Table::Row skill = skills_.at(key);
        for (const std::string& missile : ThrownBy(skill, throws_)) {
            Claim(missilesOut_, UnitOf(missile), owner);
            Claim(overlaysOut_, Lower(missiles_.at(missile)["ProgOverlay"]), owner);
        }
        for (const usize column : shows_)
            if (!skill[column].empty())
                Claim(overlaysOut_, Lower(skill[column]), owner);
        for (const usize column : gives_)
            if (const auto state = states_.find(Lower(skill[column])); !skill[column].empty() && state != states_.end())
                for (const std::string_view shown : {"overlay1", "overlay2", "overlay3", "overlay4", "pgsvoverlay",
                                                     "castoverlay", "removerlay"})
                    if (!state->second[shown].empty())
                        Claim(overlaysOut_, Lower(state->second[shown]), owner);
    }
    void ClaimMonster(const Table::Row& monster, const Owner& owner) {
        std::vector<std::string_view> named;
        for (const std::string_view column :
             {"MissA1", "MissA2", "MissS1", "MissS2", "MissS3", "MissS4", "MissC", "MissSQ"})
            named.push_back(monster[column]);
        for (const std::string& missile : ThrownBy(std::move(named)))
            Claim(missilesOut_, UnitOf(missile), owner);
    }

private:
    Strings ThrownBy(const Table::Row& row, const std::vector<usize>& columns) const {
        std::vector<std::string_view> named;
        for (const usize column : columns)
            named.push_back(row[column]);
        return ThrownBy(std::move(named));
    }
    /// Those and what they turn to.
    Strings ThrownBy(std::vector<std::string_view> named) const {
        Strings out;
        for (usize i = 0; i < named.size(); ++i) {
            std::string missile = Lower(named[i]);
            const auto it = missiles_.find(missile);
            if (missile.empty() || it == missiles_.end() || Contains(out, missile))
                continue;
            for (const usize column : turnsTo_)
                named.push_back(it->second[column]);
            out.push_back(std::move(missile));
        }
        return out;
    }

    const std::unordered_map<std::string, std::string>& units_;
    ByName& missilesOut_;
    ByName& overlaysOut_;
    const Table &skillTable_, &missileTable_, &stateTable_;
    std::unordered_map<std::string, Table::Row> skills_, missiles_, states_;
    std::vector<usize> throws_, shows_, gives_, turnsTo_;
};

Owner OwnerOf(const Skill& skill) {
    return {Owner::Kind::Skill, std::string(skill.cls), skill.tab, skill.name};
}

/// Names shorter than that are parts of too many words.
constexpr usize kShortestName = 5;

} // namespace

std::vector<Skill> SkillsOf(const Records& records, const Units& units) {
    const Table &skills = records.Of("skills"), &texts = records.Of("skilldesc");
    std::unordered_map<std::string_view, Table::Row> described;
    for (usize i = 0; i < texts.Count(); ++i)
        described.insert_or_assign(texts.At(i)["skilldesc"], texts.At(i));
    std::vector<Skill> out;
    for (usize i = 0; i < skills.Count(); ++i) {
        const Table::Row row = skills.At(i);
        Skill skill;
        skill.key = Lower(row["skill"]);
        skill.cls = ClassOfCode(row["charclass"]);
        if (skill.cls.empty())
            continue;
        const auto text = described.find(row["skilldesc"]);
        const bool known = text != described.end();
        skill.tab = TabName(records, row["charclass"], known ? text->second["SkillPage"] : std::string_view());
        const std::string_view name = known ? records.Name(text->second["str name"]) : std::string_view();
        skill.name = name.empty() ? row["skill"] : name;
        if (const auto unit = units.ofMonster.find(Lower(row["summon"])); unit != units.ofMonster.end())
            skill.summons = unit->second;
        out.push_back(std::move(skill));
    }
    return out;
}

Owners::Owners(const Records& records, const Units& units, std::span<const Skill> skills) : units_(units) {
    for (const Skill& skill : skills)
        if (!skill.summons.empty())
            tabs_[skill.summons] = skill.tab;
    for (const auto& [unit, tab] : kSummonTabs)
        tabs_[std::string(unit)] = tab;
    ReadTables(records, skills);
    ReadNames(skills);
}

void Owners::ReadTables(const Records& records, std::span<const Skill> skills) {
    std::unordered_map<std::string, std::string> unitOf;
    for (const NamedValues& missile : records.Index("missiles")) {
        const std::string name = Lower(missile.name), unit = Lower(missile.values.front());
        unitOf[name] = unit;
        AddNew(drawnAs_[unit], name);
    }
    TableReader tables(records, unitOf, missiles_, overlays_);
    std::unordered_map<std::string_view, const Skill*> byKey;
    for (const Skill& skill : skills)
        byKey[skill.key] = &skill;

    // First whose the missiles are by their own row, in the table's order.
    const Table& missiles = records.Of("missiles");
    for (usize i = 0; i < missiles.Count(); ++i)
        if (const auto skill = byKey.find(Lower(missiles.At(i)["Skill"])); skill != byKey.end())
            TableReader::Claim(missiles_, tables.UnitOf(Lower(missiles.At(i)["Missile"])), OwnerOf(*skill->second));
    for (const Skill& skill : skills)
        tables.ClaimSkill(skill.key, OwnerOf(skill));
    const Table& monsters = records.Of("monstats");
    for (usize i = 0; i < monsters.Count(); ++i) {
        const Table::Row monster = monsters.At(i);
        const auto unit = units_.ofMonster.find(Lower(monster["Id"]));
        if (unit == units_.ofMonster.end())
            continue;
        const Owner owner{Owner::Kind::Unit, unit->second, {}, {}};
        tables.ClaimMonster(monster, owner);
        for (char q = '1'; q <= '8'; ++q)
            if (const std::string key = Lower(monster["Skill" + std::string(1, q)]);
                tables.HasSkill(key) && !byKey.contains(key))
                tables.ClaimSkill(key, owner);
    }
}

void Owners::ReadNames(std::span<const Skill> skills) {
    for (const Skill& skill : skills)
        for (const std::string& name : {Fold(skill.key), Fold(skill.name)})
            if (name.size() >= kShortestName)
                names_.emplace_back(name, OwnerOf(skill));
    for (const UnitRow& each : units_.rows) {
        if (each.unit.empty())
            continue;
        const Strings kind = KindOfUnit(each.unit);
        const bool fights = !kind.empty() && (kind[0] == "Monsters" || kind[0] == "Bosses" || kind[0] == kAllies);
        if (!fights && !each.unit.starts_with("trap"))
            continue;
        if (std::string name = NoDigitsBehind(Fold(each.unit)); name.size() >= kShortestName)
            names_.emplace_back(std::move(name), Owner{Owner::Kind::Unit, each.unit, {}, {}});
    }
    for (const Alias& alias : kAliases)
        names_.emplace_back(alias.word, Owner{alias.kind, std::string(alias.name), std::string(alias.tab),
                                              std::string(alias.skill)});
}

std::optional<Owner> Owners::InName(std::string_view text, std::string_view cls) const {
    const std::string name = Fold(text);
    const std::pair<std::string, Owner>* best = nullptr;
    for (const auto& each : names_) {
        if ((best && each.first.size() <= best->first.size()) || name.find(each.first) == std::string::npos)
            continue;
        if (!cls.empty()) {
            const Owner& owner = each.second;
            const Strings kind = owner.kind == Owner::Kind::Unit ? KindOfUnit(owner.name) : Strings();
            if (owner.kind == Owner::Kind::Unit ? kind.size() < 2 || kind[0] != kAllies || kind[1] != cls
                                                : owner.name != cls)
                continue;
        }
        best = &each;
    }
    return best ? std::optional(best->second) : std::nullopt;
}

std::span<const std::string> Owners::MissilesOf(const std::string& unit) const {
    const auto it = drawnAs_.find(unit);
    return it == drawnAs_.end() ? std::span<const std::string>() : it->second;
}

Strings Owners::LevelsOf(const Owner& owner) const {
    if (owner.kind == Owner::Kind::Skill)
        return {std::string(kSkills), owner.name, owner.tab, owner.skill};
    if (owner.kind == Owner::Kind::Class)
        return {std::string(kSkills), owner.name, owner.tab};
    const std::string effects(kEffects);
    const Row* unit = units_.Find(owner.name);
    if (!unit)
        return {effects, "Monsters", {}, Speak(WordsOf(owner.name))};
    const Strings& levels = unit->levels;
    const std::string &top = levels[0], name = unit->title.substr(0, unit->title.find(','));
    if (top == "Bosses" && levels[1] == "Ancients")
        return {effects, top, levels[1], name};
    if (top == "Bosses" || top == "Characters")
        return {effects, top, name};
    if (top == "Monsters")
        return {effects, top, levels[1], name};
    if (top == kAllies) {
        if (levels[1] == "Mercenaries")
            return {effects, "Characters", name};
        const auto tab = tabs_.find(owner.name);
        return {std::string(kSkills), levels[1], tab == tabs_.end() ? std::string() : tab->second, name};
    }
    if (top == kSkills)
        return levels;
    if (top == kNature)
        return {effects, "Monsters", "Animals", name};
    if (top == kObjects || top == kBuildings)
        return {effects, std::string(kObjects), "Traps", name};
    return {effects, "Monsters", {}, name};
}

} // namespace whiteout::flakes::io::d2r::smart

#endif // WDX_ENABLE_D2R

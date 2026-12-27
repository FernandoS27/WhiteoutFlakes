#if WDX_ENABLE_D4

// One tree out of four areas: each names its own levels, some of them for things
// that stand in two lists, by what they are and by where they are.

#include "io/smart/d4/d4_part.h"
#include "io/smart/name_pattern.h"

#include <algorithm>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace whiteout::flakes::io::d4::smart {

namespace {

using Levels = std::vector<std::string>;

/// What the effects call a boss, and its row under Bosses.
constexpr std::string_view kBosses[][2] = {{"Dungeon Hollow", "Priestess of Hatred"},
                                           {"Skeleton Boss", "Tomb Lord"},
                                           {"Amazon Queen", "Adreona"},
                                           {"Opal", "Moophisto"},
                                           {"Sea Hag", "Drowned Seahag"},
                                           {"Butcher", "The Butcher"},
                                           {"Varshan", "Varshan the Consumed"},
                                           {"Ghost Boss", "Resurrected Malice"}};
/// The same for monsters.
constexpr std::string_view kFamilies[][2] = {{"Spiders and insects", "Insects and spiders"},
                                             {"Amazons", "Corrupted Amazons"},
                                             {"Merfolk", "Behemoth of Atanos"}};

template <usize N>
std::string_view Renamed(const std::string_view (&table)[N][2], std::string_view name) {
    for (const auto& [from, to] : table)
        if (name == from)
            return to;
    return name;
}


bool Says(const Row& row, std::string_view level) {
    return std::find(row.levels.begin(), row.levels.end(), level) != row.levels.end();
}
bool Under(const Levels& levels, std::string_view top, std::string_view second) {
    return levels.size() > 1 && levels[0] == top && levels[1] == second;
}

/// Where a row goes that its area handed on and the other did not take.
std::optional<std::pair<Levels, std::string>> PlaceOfHandedOn(const Row& row) {
    if (Says(row, "Player classes"))
        return {{{"Classes"}, row.heading}};
    if (Says(row, "Weapons and gear"))
        return {{{"Items", "Weapons", "Of monsters and people"}, row.heading}};
    if (Says(row, "People and animals of scenes"))
        return {{{"Characters", "Story characters"}, "Figures of cinematics"}};
    if (Says(row, "Mounts"))
        return {{{"Mounts"}, ""}};
    if (row.area == Area::World && row.give == Area::Creatures)
        return {{{"Characters", "Body parts"}, "Crowds"}};
    return {};
}

std::string_view KindOfPlaceholder(const std::string& said) {
    static const NamePattern locked("lock|ncrypt"), marks("ark|elper");
    return locked.In(said)                                                     ? "Locked names"
           : said.find("Shadow") != std::string::npos                          ? "Shadow and collision helpers"
           : marks.In(said) && said.find("Tests") == std::string::npos ? "Markers and helpers"
                                                                               : "Tests";
}

void NameAsAll(Row& row) {
    Levels& levels = row.levels;
    const std::string third = levels.size() > 2 ? levels[2] : std::string();
    NameLevelsAsAll(levels);
    if (Under(levels, "Effects", "Bosses") && !third.empty() && levels[2] != third) {
        if (const usize at = row.title.find(third); at != std::string::npos)
            row.title.replace(at, third.size(), levels[2]);
    } else if (Under(levels, "Characters", "Townspeople") && third == "Hell")
        row.heading = "Hell";
    if (levels.size() > 1 && levels[0] == "Placeholders") {
        row.heading = KindOfPlaceholder(levels[1].empty() ? row.heading : levels[1]);
        levels.resize(1);
    } else if (levels[0] == "Placeholders")
        row.heading = KindOfPlaceholder(row.heading);
}

/// `h * 33 + c`, as the game makes a number of a tag.
u32 HashOf(std::string_view tag) {
    u32 hash = 0;
    for (const char c : tag)
        hash = hash * 33 + static_cast<u8>(c);
    return hash;
}

constexpr std::string_view kClasses[] = {"Barbarian", "Druid",      "Necromancer", "Rogue",
                                         "Sorcerer",  "Spiritborn", "Paladin",     "Warlock"};

/// The kinds of skills (`Core`, `Defensive`) by a skill's name, for each class.
class SkillKinds {
public:
    explicit SkillKinds(const Records& records) {
        static constexpr std::string_view kKinds[] = {
            "basic",   "core",      "defensive", "agility",     "subterfuge", "imbuements", "ultimate", "brawling",
            "weapon_mastery", "macabre", "corpse", "curse",     "companion",  "wrath",      "conjuration", "mastery",
            "focus",   "potency",   "justice",   "valor",       "aura",       "archfiend",  "sigil"};
        const auto nameOf = [&](std::string_view kind) {
            const std::string_view text = records.Text("SkillTagNames", "PRIMARY_TAG_" + std::string(kind));
            if (!text.empty())
                return std::string(text);
            std::string words;
            for (const std::string_view word : SplitAt(kind, "_"))
                words += (words.empty() ? "" : " ") + Capital(word);
            return words;
        };
        std::unordered_map<u32, std::string> kinds;
        for (const std::string_view kind : kKinds)
            kinds.emplace(HashOf("skill_primary_" + std::string(kind)), nameOf(kind));
        for (const u32 hash : {1948798998u, 3285679627u}) // Two whose words are not known.
            kinds.emplace(hash, nameOf("summoning"));
        for (const sno::TocEntry& power : records.All(SnoGroup::Power)) {
            const auto kind = kinds.find(records.SkillTagOf(power.snoId));
            if (kind == kinds.end())
                continue;
            const std::string lower = Lower(power.name);
            for (const std::string_view name : kClasses) {
                const std::string word = Lower(name);
                if (!lower.starts_with(word) && lower.find('_' + word + '_') == std::string::npos)
                    continue;
                auto& of = ofClass_[std::string(name)];
                const std::string_view title = records.Title("Power_", power.name);
                if (!title.empty())
                    of.try_emplace(std::string(title), kind->second);
                // A heading is the skill's name, or the file's.
                if (const std::string file = Fold(lower.substr(lower.find(word) + word.size())); file.size() > 3)
                    of.try_emplace(file, kind->second);
                if (!title.empty())
                    of.try_emplace(Fold(title), kind->second);
                break;
            }
        }
    }

    /// Empty for none.
    std::string Of(const std::string& name, const std::string& skill) const {
        const auto of = ofClass_.find(name);
        if (of == ofClass_.end() || skill.empty())
            return {};
        auto it = of->second.find(skill);
        if (it == of->second.end() && !skill.starts_with("Shared"))
            it = of->second.find(Fold(skill));
        return it == of->second.end() ? std::string() : it->second;
    }

private:
    std::map<std::string, std::unordered_map<std::string, std::string>, std::less<>> ofClass_;
};

bool IsPlaceTop(std::string_view top) {
    return top == "Regions" || top == "Dungeons" || top == "Peoples and lairs" || top == "Seasons and events";
}
bool IsKindTop(std::string_view top) {
    return top == "World objects" || top == "Buildings" || top == "Nature";
}

/// Makes the whole of a row's place of its levels and its heading. A thing of the
/// world has two rows, by kind and by place, and each goes on with the other's.
class Speller {
public:
    Speller(const Records& records, const std::vector<Row>& rows) : records_(records), skills_(records) {
        for (const Row& row : rows)
            if (row.area == Area::World) {
                if (IsPlaceTop(row.levels[0]))
                    placeOf_[row.id] = row.levels;
                else if (IsKindTop(row.levels[0]))
                    kindOf_[row.id] = row.levels;
            }
        groups_ = {"Buildings", "Ground", "Other objects"};
        for (const auto& [id, kind] : kindOf_)
            if (kind[0] != "Buildings")
                groups_.insert(kind[1]);
    }

    Levels Of(const Row& row) const {
        const Levels& levels = row.levels;
        const std::string& top = levels[0];
        const std::string second = levels.size() > 1 ? levels[1] : std::string();
        Levels whole = levels;
        if (row.area == Area::World && WorldPlace(row, whole))
            return whole;
        if (row.area != Area::World && levels.size() == 3 && Under(levels, "Effects", "Cosmetics") &&
            levels[2] == "Mount trophies" && row.heading == "Store")
            return Then(levels, {"Shop"});
        if (row.area != Area::World && top == "Skills" &&
            std::find(std::begin(kClasses), std::end(kClasses), second) != std::end(kClasses)) {
            std::string kind = skills_.Of(second, row.heading);
            if (kind.empty() && (row.heading == "Legendary powers" || row.heading == "Unique items"))
                kind = row.heading;
            return Then(levels, {kind, row.heading});
        }
        if (row.area != Area::World && Under(levels, "Characters", "Townspeople")) {
            const std::string region = levels.size() > 2 ? levels[2] : std::string();
            if (region == "Seasons and events")
                return {top, region};
            if (region == "Hell")
                return {top, second, "", "Hell"};
            const bool nowhere = row.heading == "Elsewhere" || row.heading == "Anywhere";
            return {top, second, region == "Anywhere" || region == "Elsewhere" ? "" : region,
                    nowhere ? "" : row.heading};
        }
        if (!row.heading.empty())
            whole.push_back(row.heading);
        return whole;
    }

private:
    static Levels Then(Levels levels, std::initializer_list<std::string> more) {
        levels.insert(levels.end(), more);
        return levels;
    }

    bool WorldPlace(const Row& row, Levels& whole) const {
        const Levels& levels = row.levels;
        const std::string& top = levels[0];
        const auto place = placeOf_.find(row.id), kind = kindOf_.find(row.id);
        const Levels* at = place == placeOf_.end() ? nullptr : &place->second;
        const std::string broad = at && at->size() > 1 ? (*at)[1] : std::string();
        const std::string fine = at && at->size() > 2 && !groups_.contains((*at)[2]) && !(*at)[2].starts_with("Shared")
                                     ? (*at)[2]
                                     : std::string();
        if (at && (top == "World objects" || top == "Nature")) {
            whole.insert(whole.end(), {broad, fine});
            return true;
        }
        if (at && top == "Buildings") {
            whole = {top, levels[1], broad, fine};
            return true;
        }
        if (at && *at == levels) {
            std::string group, finer;
            if (kind != kindOf_.end()) {
                const Levels& is = kind->second;
                group = is[0] == "Buildings" ? is[0] : is[1];
                finer = is[0] == "Buildings" ? is[1] : is.size() > 2 ? is[2] : std::string();
            } else if (Says(row, "Ground") || row.heading == "Ground")
                group = "Ground";
            else
                group = groups_.contains(row.heading)                            ? row.heading
                        : levels.size() > 2 && groups_.contains(levels[2]) ? levels[2]
                                                                                 : row.heading;
            whole = {top, broad};
            if (!fine.empty())
                whole.push_back(fine);
            whole.insert(whole.end(), {group, finer});
            return true;
        }
        if (top == "Terrain" && levels.size() == 2 && row.heading.empty()) {
            // A square of the great map: the territory, then its area by the title.
            static const NamePattern numbers(R"( \([NS]\d.*)");
            std::string scene = Lower(records_.Name(row.id));
            if (scene.ends_with("_remesh"))
                scene.resize(scene.size() - 7);
            const i32 territory = records_.TerritoryOf(records_.Find(SnoGroup::Scene, scene));
            const std::string area = numbers.Replace(row.title, "");
            whole.insert(whole.end(), {std::string(records_.Title("Territory_", records_.Name(territory))),
                                       area.starts_with("Square") ? std::string() : area});
            return true;
        }
        return false;
    }

    const Records& records_;
    SkillKinds skills_;
    std::unordered_map<i32, Levels> placeOf_, kindOf_;
    std::unordered_set<std::string> groups_;
};

} // namespace

bool IsHeadingAlone(std::string_view name, usize level) {
    static const NamePattern soft(R"(^(Anywhere|Elsewhere|Other( .*)?|Shared( by .*)?|Default and shared)$)");
    static constexpr std::string_view kFolders[] = {"Other monsters", "Other objects", "Other scenery",
                                                    "Other textures", "Other"};
    return soft.In(name) &&
           (level >= 3 || std::find(std::begin(kFolders), std::end(kFolders), name) == std::end(kFolders));
}

void NameLevelsAsAll(Levels& levels) {
    std::replace(levels.begin(), levels.end(), std::string("Peoples and monsters"), std::string("Peoples and lairs"));
    if (levels.size() < 3)
        return;
    if (Under(levels, "Effects", "Bosses"))
        levels[2] = Renamed(kBosses, levels[2]);
    else if (Under(levels, "Effects", "Monsters"))
        levels[2] = Renamed(kFamilies, levels[2]);
}

std::vector<Row> MergeRows(const Records& records, std::vector<Row> rows) {
    std::unordered_set<i32> have, skies;
    for (const Row& row : rows)
        if (row.give == Area::None) {
            have.insert(row.id);
            for (const Row::Look& look : row.looks)
                have.insert(look.id);
        } else if (row.give == Area::World && Says(row, "Skies"))
            skies.insert(row.id);
    std::vector<Row> out;
    out.reserve(rows.size());
    for (Row& row : rows)
        if (row.give == Area::None && !row.levels.empty() && !(row.area == Area::World && skies.contains(row.id)))
            out.push_back(std::move(row));
    for (Row& row : rows) {
        if (row.give == Area::None)
            continue;
        if (skies.contains(row.id)) {
            row.levels = {"Skies"};
            row.heading.clear();
        } else if (have.contains(row.id))
            continue;
        else if (auto place = PlaceOfHandedOn(row)) {
            row.levels = std::move(place->first);
            row.heading = std::move(place->second);
        } else
            row.levels = {"Unnamed files"};
        have.insert(row.id);
        out.push_back(std::move(row));
    }
    for (Row& row : out)
        NameAsAll(row);
    const Speller speller(records, out);
    std::vector<Levels> whole(out.size());
    InParallel(out.size(), [&](usize i) { whole[i] = speller.Of(out[i]); });
    for (usize i = 0; i < out.size(); ++i)
        out[i].levels = std::move(whole[i]);
    return out;
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4

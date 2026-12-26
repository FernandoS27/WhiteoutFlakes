#include "io/smart/smart_sc2.h"

#include "io/smart/sc2_families.h"
#include "io/smart/smart_rows.h"

#include <algorithm>
#include <map>
#include <set>

namespace whiteout::flakes::io {

namespace {

constexpr u32 kNoLook = Sc2Families::kNoLook;
/// Rows of one unit, and rows that only begin alike, that make a folder among
/// others...
constexpr usize kFewOfUnit = 3, kFewAlike = 4;
/// ...in a folder longer than this.
constexpr usize kShortFolder = 60;

class Sc2View : SmartRows {
public:
    Sc2View(const StorageList& list, const SmartWords& words) : SmartRows(list, words) {}

    void Take(const SmartPlace& place, u32 file);
    StorageViewPtr Finish();

private:
    enum Top : u32 { kUnits, kBuildings, kPortraits, kEffects, kCoop, kElse };
    struct Race {
        explicit Race(const Sc2Words& words) : families(words) {}
        Sc2Families families;
        std::vector<Row> rows; ///< By look.
        /// What a family has beside its looks.
        std::map<u32, std::vector<Row>> more, effects;
        std::vector<u32> things[kElse];
    };

    static Top TopOf(std::string_view folder);
    void PutParted(u32 folder, std::vector<Row>& rows, const std::vector<std::string>& families, const Sc2Words& words,
                   const std::set<std::string>& worlds = {});
    u32 LookOfPart(const Sc2Families& families, const Sc2Name& name) const;
    void SortUnits(Race& race);
    void SortPortraits(Race& race);
    void SortEffects(Race& race);
    void SortCoop();
    void SortElse();
    void PutFamilies(Race& race);

    Sc2Words words_;
    std::map<std::string, Race> races_;
    std::map<std::string, std::vector<u32>> coop_, else_;
};

Sc2View::Top Sc2View::TopOf(std::string_view folder) {
    static constexpr std::string_view kNames[] = {"units", "buildings", "portraits", "effects", "coop"};
    const std::string_view top = Segment(folder, 0);
    for (u32 i = 0; i < std::size(kNames); ++i)
        if (CompareNames(top, kNames[i]) == 0 && !Segment(folder, i == kCoop ? 3 : 2).empty())
            return static_cast<Top>(i);
    return kElse;
}

void Sc2View::Take(const SmartPlace& place, u32 file) {
    if (list_.files[file].Type() != BrowseType::M3 || CompareNames(Segment(place.path, 0), "war3.mod") == 0) {
        PutPlain(place, file);
        return;
    }
    if (const auto [thing, fresh] = Learn(place, file); fresh) {
        const std::string& stem = things_[thing].stem;
        const Top top = TopOf(place.path);
        if (top != kElse)
            words_.Learn(stem);
        const std::string second = Lower(Segment(place.path, 1));
        if (top < kCoop)
            races_.try_emplace(second, words_).first->second.things[top].push_back(thing);
        else
            (top == kCoop ? coop_[second] : else_[Lower(place.path)]).push_back(thing);
    }
}

// `refinerydeath_blackops_coop` is how `refinery_blackops_coop` dies,
// `marinedeathex1` how `marineex1` does, and `siegetanksiegeddeath` a death of the
// `siegetank`: there is no look called `siegetanksieged`.
u32 Sc2View::LookOfPart(const Sc2Families& families, const Sc2Name& name) const {
    const std::string look(name.look);
    for (usize cut = name.part.find('_'); cut != std::string_view::npos; cut = name.part.find('_', cut + 1))
        if (const u32 found = families.Find(look + std::string(name.part.substr(cut))); found != kNoLook)
            return found;
    if (const usize ex = name.part.find("ex"); ex != std::string_view::npos)
        if (const u32 found = families.Find(look + std::string(name.part.substr(ex, name.part.find('_', ex) - ex)));
            found != kNoLook)
            return found;
    return families.LookOf(look);
}

void Sc2View::SortUnits(Race& race) {
    Sc2Families& families = race.families;
    // Parts of what has no model of its own make a look all the same.
    for (const bool parts : {false, true})
        for (const Top top : {kUnits, kBuildings})
            for (const u32 t : race.things[top]) {
                const Sc2Name name = SplitSc2Name(things_[t].stem);
                if (name.part.empty() == parts)
                    continue;
                if (!parts || LookOfPart(families, name) == kNoLook)
                    families.Add(name.look.substr(0, Sc2NumberAt(name.look)), top);
            }
    families.Make();
    race.rows.resize(families.Looks().size());
    for (u32 i = 0; i < race.rows.size(); ++i) {
        // The unit as itself, then its skins, then what is called otherwise first.
        const Sc2Families::Look& look = families.Looks()[i];
        race.rows[i].name = look.name;
        race.rows[i].rank = look.heads                                                 ? 0
                            : look.name.starts_with(families.Looks()[look.family].name) ? SmartViewBuilder::kByName
                                                                                        : SmartViewBuilder::kLast;
    }
    for (const Top top : {kUnits, kBuildings})
        for (const u32 t : race.things[top]) {
            const std::string& stem = things_[t].stem;
            const Sc2Name name = SplitSc2Name(stem);
            const u32 look = name.part.empty() ? families.Find(name.look.substr(0, Sc2NumberAt(name.look)))
                                               : LookOfPart(families, name);
            Row& row = race.rows[look];
            // `refinerydeath_blackops_coop` is not begun by its look's whole name.
            const bool begins = stem.starts_with(row.name);
            row.pieces.push_back({t, stem == row.name ? std::string()
                                     : begins         ? After(stem, row.name)
                                                      : std::string(name.part)});
        }
}

/// The rows of @p folder; those of one family, and those that begin alike, in a
/// folder of their own.
void Sc2View::PutParted(u32 folder, std::vector<Row>& rows, const std::vector<std::string>& families,
                        const Sc2Words& words, const std::set<std::string>& worlds) {
    // The best first: the world it is of, its first word, and what begins that and
    // is a word elsewhere, as in `hybridbeam`.
    const auto starts = [&](const std::string& name, auto&& each) {
        usize first = 0;
        while (first < name.size() && name[first] != '_' && (name[first] < '0' || name[first] > '9'))
            ++first;
        for (usize n = 4; n < first; ++n)
            if (worlds.count(name.substr(0, n)) != 0)
                each(name.substr(0, n));
        if (first > 2)
            each(name.substr(0, first));
        for (usize n = 4; n < first; ++n)
            if (const std::string start = name.substr(0, n);
                worlds.count(start) == 0 && words.Known(start) && words.Follows(name, start, true))
                each(start);
    };
    const bool cut = rows.size() > kShortFolder;
    std::map<std::string, usize> units, alike;
    for (usize i = 0; i < rows.size(); ++i)
        if (families[i].empty())
            starts(rows[i].name, [&](const std::string& start) { ++alike[start]; });
        else
            ++units[families[i]];
    // A row goes to one of its groups, which may leave too few in another: then
    // those there have to look on.
    std::vector<std::string> groups(rows.size());
    for (bool settled = !cut; !settled;) {
        std::map<std::string, usize> got;
        for (usize i = 0; i < rows.size(); ++i) {
            groups[i].clear();
            if (families[i].empty()) {
                starts(rows[i].name, [&](const std::string& start) {
                    if (groups[i].empty() && alike[start] >= kFewAlike)
                        groups[i] = start;
                });
                if (!groups[i].empty())
                    ++got[groups[i]];
            } else if (units[families[i]] >= kFewOfUnit) {
                groups[i] = families[i];
            }
        }
        settled = true;
        for (const auto& [group, count] : got)
            if (count < kFewAlike) {
                alike[group] = 0;
                settled = false;
            }
    }
    // Most effects show nothing while they stand still: their folders get no picture.
    const bool still = !rows.empty() && TopOf(things_[rows.front().pieces.front().thing].folder) != kEffects;
    for (usize i = 0; i < rows.size(); ++i) {
        u32 in = folder;
        if (!groups[i].empty()) {
            in = out_.Folder(folder, groups[i]);
            out_.Mark(in, StorageFolder::kMade | (still ? StorageFolder::kUnit : 0u));
        }
        PutNumbered(in, rows[i]);
    }
}

void Sc2View::SortPortraits(Race& race) {
    if (race.things[kPortraits].empty())
        return;
    const Sc2Families& families = race.families;
    std::map<std::string, Row> byLook;
    std::string_view folder;
    for (const u32 t : race.things[kPortraits]) {
        const Thing& thing = things_[t];
        folder = Above(thing.folder);
        const std::string look(SplitSc2Name(thing.stem).look);
        Row& row = byLook.try_emplace(look, Row{look, {}}).first->second;
        const std::string part = After(thing.stem, look);
        row.pieces.push_back({t, part == "portrait" ? std::string() : part});
    }
    std::vector<Row> rows;
    std::vector<std::string> names;
    for (auto& [look, row] : byLook) {
        const u32 family = families.FamilyOf(look);
        names.push_back(family == kNoLook ? std::string() : families.Looks()[family].name);
        rows.push_back(row);
        if (family == kNoLook)
            continue;
        // `taldarim_stalker` is the face of `stalker_taldarim`.
        u32 of = families.Find(look);
        if (std::string_view skin; of == kNoLook)
            if (const std::string_view rest = WithoutSc2Skin(look, &skin); !rest.empty())
                if (of = families.Find(std::string(rest) + "_" + std::string(skin)); of == kNoLook)
                    of = families.LookOf(rest);
        if (of == kNoLook)
            of = families.LookOf(look);
        if (of == kNoLook || families.Looks()[of].family != family) {
            race.more[family].push_back(row);
            continue;
        }
        for (const Piece& piece : row.pieces)
            race.rows[of].pieces.push_back({piece.thing, After(things_[piece.thing].stem, race.rows[of].name)});
    }
    PutParted(out_.Folders(0, folder), rows, names, words_);
}

void Sc2View::SortEffects(Race& race) {
    if (race.things[kEffects].empty())
        return;
    const Sc2Families& families = race.families;
    std::vector<Row> rows = RowsByNumber(race.things[kEffects]);
    std::vector<std::string> names;
    for (const Row& row : rows) {
        const u32 family = families.FamilyOf(row.name);
        names.push_back(family == kNoLook ? std::string() : families.Looks()[family].name);
        if (family != kNoLook)
            race.effects[family].push_back(row);
    }
    PutParted(out_.Folders(0, Above(things_[race.things[kEffects].front()].folder)), rows, names, words_);
}

// A commander's own versions of the units: all that goes on from the name of one
// is part of it, `artillery_mengsk_coop_dirtybomb_impact` too.
void Sc2View::SortCoop() {
    for (auto& [commander, things] : coop_) {
        std::vector<std::pair<std::string, u32>> names;
        for (const bool parts : {false, true})
            for (const u32 t : things)
                if (const Sc2Name name = SplitSc2Name(things_[t].stem); name.part.empty() != parts)
                    names.emplace_back(name.look, t);
        std::stable_sort(names.begin(), names.end(), [&](const auto& a, const auto& b) {
            const bool x = a.first == things_[a.second].stem, y = b.first == things_[b.second].stem;
            return x != y ? x : a.first.size() < b.first.size();
        });
        std::vector<Row> rows;
        for (const auto& [name, t] : names) {
            auto at = std::find_if(rows.begin(), rows.end(), [&](const Row& row) {
                return name.starts_with(row.name) && (name.size() == row.name.size() || name[row.name.size()] == '_');
            });
            if (at == rows.end())
                at = rows.insert(rows.end(), Row{name, {}});
            const std::string& stem = things_[t].stem;
            at->pieces.push_back({t, stem == at->name ? std::string() : After(stem, at->name)});
        }
        for (Row& row : rows) {
            Race* race = nullptr;
            u32 family = kNoLook;
            usize length = 0;
            for (auto& [_, each] : races_)
                if (const u32 found = each.families.FamilyOf(row.name); found != kNoLook)
                    if (const usize size = each.families.Looks()[found].name.size(); size > length) {
                        race = &each;
                        family = found;
                        length = size;
                    }
            if (race)
                race->more[family].push_back(row);
            Put(out_.Folders(0, Above(things_[row.pieces.front().thing].folder)), row);
        }
    }
}

void Sc2View::PutFamilies(Race& race) {
    const std::vector<Sc2Families::Look>& looks = race.families.Looks();
    std::map<u32, std::vector<u32>> families;
    for (u32 i = 0; i < looks.size(); ++i)
        if (!race.rows[i].pieces.empty())
            families[looks[i].family].push_back(i);
    // As the storage spells them.
    std::string homes[2];
    for (const Top top : {kUnits, kBuildings})
        for (const u32 t : race.things[top])
            if (homes[top].empty())
                homes[top] = std::string(Above(things_[t].folder));
    for (const auto& [family, members] : families) {
        const std::string& at = homes[looks[family].place];
        u32 folder = out_.Folders(0, at);
        const std::vector<Row>& more = race.more[family];
        std::vector<Row>& effects = race.effects[family];
        if (members.size() + more.size() > 1 || effects.size() >= kFewOfUnit) {
            folder = out_.Folder(folder, looks[family].name);
            const bool stored = thingAt_.count(Lower(at) + '\\' + looks[family].name + '\\' + looks[family].name) != 0;
            out_.Mark(folder, StorageFolder::kUnit | (stored ? 0u : StorageFolder::kMade));
            const u32 in = effects.size() < kFewOfUnit ? folder : out_.Folder(folder, "effects");
            for (Row& row : effects) {
                row.rank = in == folder ? SmartViewBuilder::kLast : SmartViewBuilder::kByName;
                Put(in, row);
            }
        }
        for (const u32 look : members)
            Put(folder, race.rows[look]);
        for (Row row : more)
            Put(folder, row);
    }
}

// Doodads, cliffs and the rest: `plants_00` to `plants_12`, and how they break.
void Sc2View::SortElse() {
    struct Group {
        std::string folder; ///< Where its row goes.
        std::vector<u32> things;
    };
    const auto lookOf = [](std::string_view stem) {
        stem = stem.substr(0, Sc2NumberAt(stem));
        for (const std::string_view word : {"physicsdeath", "death", "ragdoll"})
            if (const usize at = stem.find(word, 2); at != std::string_view::npos)
                stem = stem.substr(0, at);
        while (stem.size() > 1 && stem.back() == '_')
            stem.remove_suffix(1);
        return stem;
    };
    std::map<std::string, Group> groups;
    for (const auto& [path, things] : else_) {
        // A folder is its model's own when it is called the same and has no other
        // in it: `mainmenuswarm_low` stays beside `mainmenuswarm`.
        const std::string_view above = Above(path);
        const std::string_view leaf = lookOf(std::string_view(path).substr(above.empty() ? 0 : above.size() + 1));
        const bool own = !above.empty() && std::all_of(things.begin(), things.end(), [&](u32 t) {
            return lookOf(things_[t].stem) == leaf;
        });
        for (const u32 t : things) {
            const Thing& thing = things_[t];
            Group& group = groups[std::string(own ? above : std::string_view(path)) + '\\' + std::string(lookOf(thing.stem))];
            group.folder = own ? Above(thing.folder) : std::string_view(thing.folder);
            group.things.push_back(t);
        }
    }
    // Many a doodad begins with the world it is of, and a world has cliffs:
    // `marsaracliff0_material`.
    Sc2Words words;
    std::set<std::string> worlds;
    for (const Thing& thing : things_)
        if (TopOf(thing.folder) == kElse) {
            words.Learn(thing.stem);
            if (const usize cliff = thing.stem.find("cliff0_material"); cliff != std::string::npos && cliff > 3)
                worlds.insert(thing.stem.substr(0, cliff));
        }
    std::map<std::string, std::vector<Row>> doodads;
    for (auto& [key, group] : groups) {
        Row row{key.substr(key.rfind('\\') + 1), {}};
        // Nothing but `wall_death_00` and `wall_death_01` is no wall.
        const auto unnumbered = [&](u32 t) { return things_[t].stem.substr(0, Sc2NumberAt(things_[t].stem)); };
        if (const std::string first = unnumbered(group.things.front());
            std::all_of(group.things.begin(), group.things.end(), [&](u32 t) { return unnumbered(t) == first; }))
            row.name = first;
        for (const u32 t : group.things)
            row.pieces.push_back({t, things_[t].stem == row.name || group.things.size() == 1
                                         ? std::string()
                                         : After(things_[t].stem, row.name)});
        if (CompareNames(group.folder, "doodads") == 0)
            doodads[group.folder].push_back(std::move(row));
        else
            PutNumbered(out_.Folders(0, group.folder), row);
    }
    for (auto& [folder, rows] : doodads)
        PutParted(out_.Folders(0, folder), rows, std::vector<std::string>(rows.size()), words, worlds);
}

StorageViewPtr Sc2View::Finish() {
    out_.NoteVariants(); // Of the plain rows: the others say theirs as they are made.
    for (auto& [name, race] : races_)
        SortUnits(race);
    for (auto& [name, race] : races_) {
        SortPortraits(race);
        SortEffects(race);
    }
    SortCoop();
    for (auto& [name, race] : races_)
        PutFamilies(race);
    SortElse();
    return out_.Finish(/*lift=*/true);
}

} // namespace

StorageViewPtr SmartViewOfSc2(const StorageList& list, const SmartWords& words, std::span<const SmartPlace> places) {
    Sc2View view(list, words);
    EachByRank(list, places, [&](const SmartPlace& place, u32 file) { view.Take(place, file); });
    return view.Finish();
}

} // namespace whiteout::flakes::io

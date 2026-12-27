#if WDX_ENABLE_OVERWATCH

// What stands in the maps: by place, and all of it once more by what it is. And the
// things a player collects.

#include "io/smart/ow/ow_kinds.h"
#include "io/smart/ow/ow_part.h"

#include <algorithm>
#include <set>
#include <span>
#include <tuple>

namespace whiteout::flakes::io::overwatch {

namespace {

/// The menus are maps as well, each with a model or two in it.
constexpr usize kFewModels = 10;

class Sorter {
public:
    Sorter(const Sources& from, const std::unordered_set<Guid>& shown, std::vector<Row>& rows)
        : from_(from), f_(from.facts), shown_(shown), rows_(rows) {}

    PlaceNames Run() {
        FindModels();
        FindPlaces();
        PutPlaces();
        PutKinds();
        return std::move(out_);
    }

private:
    struct Model {
        Guid guid = 0;
        std::set<std::string_view> maps; ///< The game's names of them.
        std::set<usize> places;
    };
    struct Place {
        std::string name;
        usize size = 0;
    };

    void FindModels() {
        std::map<Guid, std::set<std::string_view>> maps;
        for (const auto& [guid, headers] : f_.standsIn) {
            std::set<std::string_view> names;
            for (const Guid header : headers)
                if (const std::string_view name = f_.TextOf(header); !name.empty())
                    names.insert(name);
            const std::vector<Guid> drawn = f_.models.contains(guid) ? std::vector<Guid>{guid} : f_.DrawnBy(guid);
            for (const Guid model : drawn)
                maps[model].insert(names.begin(), names.end());
        }
        for (const auto& [guid, file] : f_.models)
            if (from_.names.Of(file).of == Listed::Of::World)
                maps[guid];
        for (auto& [guid, names] : maps)
            if (!shown_.contains(guid))
                models_.push_back({guid, std::move(names), {}});
    }

    // The game has a map for each way a place is played: "Busan", "Busan Stadium". The
    // listfile has one folder for the place; that most of their models are in it says
    // they are one.
    void FindPlaces() {
        struct Map {
            usize models = 0;
            std::unordered_map<std::string_view, usize> folders;
        };
        std::map<std::string_view, Map> maps;
        for (const Model& model : models_)
            for (const std::string_view name : model.maps) {
                Map& map = maps[name];
                ++map.models;
                if (const Listed& listed = from_.names.Of(f_.models.at(model.guid)); !listed.place.empty())
                    ++map.folders[listed.place];
            }
        std::map<std::string, std::vector<std::string_view>> together;
        for (const auto& [name, map] : maps) {
            if (map.models < kFewModels)
                continue;
            std::string_view folder;
            usize most = 0, all = 0;
            for (const auto& [each, count] : map.folders) {
                all += count;
                if (std::tuple(count, folder) > std::tuple(most, each))
                    std::tie(folder, most) = std::tuple(each, count);
            }
            const bool one = !folder.empty() && most * 2 > all;
            together[one ? std::string(folder) : "\n" + std::string(name)].push_back(name);
            if (one)
                folderOf_.emplace(name, folder);
        }
        for (const auto& [folder, names] : together) {
            // The place is called like the map that is called like the folder, else like
            // the largest.
            std::string_view name = names.front();
            for (const std::string_view each : names)
                if (std::tuple(IsCalled(each, folder), maps[each].models) >
                    std::tuple(IsCalled(name, folder), maps[name].models))
                    name = each;
            for (const std::string_view each : names)
                placeOf_.emplace(each, places_.size());
            if (folder[0] != '\n')
                out_.places.emplace(folderOf_.at(names.front()), Spelled(name));
            places_.push_back({Spelled(name), 0});
        }
        for (Model& model : models_)
            for (const std::string_view map : model.maps)
                if (const auto place = placeOf_.find(map); place != placeOf_.end())
                    model.places.insert(place->second);
    }
    static bool IsCalled(std::string_view name, std::string_view folder) {
        std::string plain;
        for (const char c : name)
            plain += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c == ' ' || c == '-' || c == '\'' ? '_' : c;
        return plain == folder;
    }
    /// `NEON JUNCTION` as the other maps are written.
    static std::string Spelled(std::string_view name) {
        std::string out(name);
        const auto small = [](char c) { return c >= 'a' && c <= 'z'; };
        if (std::any_of(out.begin(), out.end(), [&](char c) { return small(c) || (c & 0x80) != 0; }))
            return out;
        for (usize i = 1; i < out.size(); ++i)
            if (out[i] >= 'A' && out[i] <= 'Z' && out[i - 1] != ' ' && out[i - 1] != '-')
                out[i] = static_cast<char>(out[i] - 'A' + 'a');
        return out;
    }

    /// The places it is in but for @p but.
    std::string Note(const std::set<usize>& places, usize but) const {
        std::string note;
        usize told = 0;
        for (const usize place : places) {
            if (place == but)
                continue;
            if (told == 3)
                return note + ", ...";
            note += (told++ == 0 ? "" : ", ") + places_[place].name;
        }
        return note;
    }

    /// Models that are numbered copies of one name are a row.
    struct Thing {
        Row row;
        std::set<usize> places;
    };
    /// @p model's thing in @p things, made with @p levels when new.
    template <typename Key, typename F>
    static Thing& ThingOf(std::map<Key, Thing>& things, Key key, F&& make) {
        const auto [it, fresh] = things.try_emplace(std::move(key));
        if (fresh)
            it->second.row = make();
        return it->second;
    }
    std::string TitleFor(Guid model, const Listed& listed) const {
        if (listed.of == Listed::Of::World)
            return listed.name.empty() ? Unnamed(model) : TitleOf(listed.name);
        return GivenTitle(from_, f_.models.at(model));
    }

    void PutPlaces() {
        // Place, category, name, and the model where that is not enough.
        using Key = std::tuple<usize, std::string_view, std::string_view, Guid>;
        std::map<Key, Thing> things;
        for (const Model& model : models_) {
            const u32 file = f_.models.at(model.guid);
            const Listed& listed = from_.names.Of(file);
            if (listed.category == "empty")
                continue;
            const Kind kind = KindOf(listed.category, listed.name);
            const auto put = [&](usize place, const std::string& name) {
                Thing& thing = ThingOf(things, Key(place, listed.category, listed.name, listed.name.empty() ? model.guid : 0), [&] {
                    Row row;
                    row.levels = {Ours("Maps"), name};
                    if (!kind.group.empty())
                        for (const std::string_view level : {kind.group, kind.kind, kind.material})
                            row.levels.push_back(level.empty() ? std::string() : Ours(level));
                    row.title = TitleFor(model.guid, listed);
                    return row;
                });
                thing.places.insert(model.places.begin(), model.places.end());
                thing.row.looks.push_back({file, {}});
            };
            for (const usize place : model.places)
                put(place, places_[place].name);
            // Without a kind there is nowhere else for one of the menus.
            if (model.places.empty() && kind.group.empty())
                put(places_.size(), Ours("Other places"));
        }
        for (auto& [key, thing] : things) {
            thing.row.note = Note(thing.places, std::get<0>(key));
            rows_.push_back(std::move(thing.row));
        }
    }

    void PutKinds() {
        using Key = std::tuple<std::string_view, std::string_view, std::string_view, Guid>;
        std::map<Key, Thing> things;
        for (const Model& model : models_) {
            const u32 file = f_.models.at(model.guid);
            const Listed& listed = from_.names.Of(file);
            if (listed.of != Listed::Of::World)
                continue;
            const Kind kind = KindOf(listed.category, listed.name);
            Thing& thing = ThingOf(things, Key(listed.category, listed.name, listed.place, listed.name.empty() ? model.guid : 0), [&] {
                Row row;
                if (kind.group.empty()) {
                    // Models of the category `empty` have nothing in them.
                    row.settled = true;
                    row.levels = {Ours(kHidden), listed.category == "empty" ? Ours("World objects") : TitleOf(listed.category)};
                } else {
                    row.levels = {Ours(kind.group)};
                    if (kind.group != "Buildings")
                        row.levels.insert(row.levels.begin(), Ours("World objects"));
                    for (const std::string_view level : {kind.kind, kind.material})
                        row.levels.push_back(level.empty() ? std::string() : Ours(level));
                }
                row.title = TitleFor(model.guid, listed);
                return row;
            });
            thing.places.insert(model.places.begin(), model.places.end());
            thing.row.looks.push_back({file, {}});
        }
        for (auto& [key, thing] : things) {
            thing.row.note = Note(thing.places, kNoPlace);
            for (const usize place : thing.places)
                thing.row.words += (thing.row.words.empty() ? "" : "\n") + places_[place].name;
            rows_.push_back(std::move(thing.row));
        }
    }
    static constexpr usize kNoPlace = ~usize{0};

    const Sources& from_;
    const Facts& f_;
    const std::unordered_set<Guid>& shown_;
    std::vector<Row>& rows_;
    PlaceNames out_;
    std::vector<Model> models_;
    std::vector<Place> places_;
    std::unordered_map<std::string_view, std::string_view> folderOf_; ///< Of a map, the listfile's.
    std::unordered_map<std::string_view, usize> placeOf_;
};

} // namespace

void SortKeepsakes(const Sources& from, std::unordered_set<Guid>& shown, std::vector<Row>& rows) {
    const Facts& f = from.facts;
    using Key = std::pair<bool, std::string>; // Whether a charm, and its name.
    std::map<Key, std::vector<Guid>> things;
    for (const ow::Unlock& unlock : f.unlocks)
        for (const auto& [entity, charm] : {std::pair{unlock.souvenir, false}, std::pair{unlock.charm, true}})
            if (entity != 0 && !f.TextOf(unlock.name).empty())
                for (const Guid model : f.DrawnBy(entity))
                    if (std::vector<Guid>& models = things[{charm, std::string(f.TextOf(unlock.name))}];
                        std::find(models.begin(), models.end(), model) == models.end())
                        models.push_back(model);
    // What many of them hang on is none of theirs.
    std::unordered_map<Guid, usize> uses;
    for (const auto& [thing, models] : things)
        for (const Guid model : models)
            ++uses[model];
    std::map<std::pair<bool, Guid>, std::string> shared;
    for (auto& [thing, models] : things)
        std::erase_if(models, [&](Guid model) {
            if (uses[model] > 3)
                shared.try_emplace({thing.first, model}, GivenTitle(from, f.models.at(model)));
            return uses[model] > 3;
        });
    const auto put = [&](bool charm, std::string title, const std::vector<Guid>& models) {
        if (models.empty())
            return;
        Row row;
        row.settled = true;
        row.levels = {Ours(charm ? "Weapon charms" : "Souvenirs")};
        row.title = std::move(title);
        for (const Guid model : models) {
            shown.insert(model);
            row.looks.push_back({f.models.at(model), {}});
        }
        rows.push_back(std::move(row));
    };
    for (const auto& [thing, models] : things)
        put(thing.first, thing.second, models);
    for (const auto& [thing, title] : shared)
        put(thing.first, title.empty() ? Unnamed(thing.second) : title, {thing.second});
    // Those of the listfile the game gives nobody yet.
    std::map<Key, std::vector<Guid>> left;
    for (const auto& [guid, file] : f.models)
        if (const Listed::Of of = from.names.Of(file).of; (of == Listed::Of::Charm || of == Listed::Of::Souvenir) && !shown.contains(guid))
            left[{of == Listed::Of::Charm, GivenTitle(from, file)}].push_back(guid);
    for (auto& [thing, models] : left) {
        std::sort(models.begin(), models.end());
        put(thing.first, thing.second.empty() ? Unnamed(models.front()) : thing.second, models);
    }
}

PlaceNames SortWorld(const Sources& from, const std::unordered_set<Guid>& shown, std::vector<Row>& rows) {
    return Sorter(from, shown, rows).Run();
}

} // namespace whiteout::flakes::io::overwatch

#endif // WDX_ENABLE_OVERWATCH

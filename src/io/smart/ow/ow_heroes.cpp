#if WDX_ENABLE_OVERWATCH

// Heroes ▸ a hero: what they have in a match, then a row for each skin, which opens
// the hero dressed in it and has the skin's own models as variants. Those nobody
// plays share a folder, a row each.

#include "io/smart/ow/ow_part.h"

#include <algorithm>
#include <functional>
#include <numeric>
#include <set>
#include <span>
#include <tuple>

namespace whiteout::flakes::io::overwatch {

namespace {

/// The headings of a hero's folder, in their order.
enum Part : u32 { kMatch, kSkins, kTeamSkins, kUnnamed };
constexpr std::string_view kParts[] = {"As in the match", "Skins", "Team skins", "Unnamed skins"};

/// A second body of the same number, beside the one the game's tables name.
constexpr u32 kSecondBody = 2;
u32 CopyOf(Guid guid) {
    return static_cast<u32>(guid >> 32) & 0xFFFFu;
}
Guid FirstOf(Guid guid) {
    return guid & ~(0xFFFFull << 32);
}

class Sorter {
public:
    Sorter(const Sources& from, std::vector<Row>& rows) : from_(from), f_(from.facts), rows_(rows) {}

    HeroNames Run() {
        for (const auto& [guid, file] : f_.models)
            if (CopyOf(guid) == kSecondBody && f_.models.contains(FirstOf(guid)))
                second_.emplace(FirstOf(guid), guid);
        for (const ow::Unlock& unlock : f_.unlocks)
            if (unlock.theme != 0 && !f_.TextOf(unlock.name).empty())
                nameOf_.emplace(unlock.theme, f_.TextOf(unlock.name));
        FindHeroes();
        FindSkins();
        FindTeams();
        for (Hero& hero : heroes_)
            if (hero.playable)
                PutHero(hero);
        for (Hero& hero : heroes_)
            if (!hero.playable)
                PutOther(hero);
        PutLeft();
        return std::move(out_);
    }

private:
    struct Hero {
        std::string name;
        std::string_view folder; ///< In the listfile.
        bool playable = false;
        std::vector<u32> files;
        std::vector<Guid> drawn;
        std::vector<Guid> skins;
    };
    /// Skins that are one row.
    struct Skin {
        std::string name;
        std::vector<Guid> files;
        std::vector<Guid> combinations; ///< Of a skin that is put together of choices.
        std::vector<Guid> models;
    };

    std::string HeroName(Guid guid, const ow::Hero& hero) const {
        const std::string_view name = f_.TextOf(hero.name);
        return name.empty() ? Unnamed(guid) : std::string(name);
    }

    void FindHeroes() {
        std::map<std::pair<bool, std::string>, usize> at; // Those with a name in common are one.
        for (const auto& [guid, hero] : f_.heroRows) {
            const auto [it, fresh] = at.try_emplace({hero.playable, HeroName(guid, hero)}, heroes_.size());
            if (fresh)
                heroes_.push_back({it->first.second, {}, hero.playable, {}, {}, {}});
            Hero& to = heroes_[it->second];
            heroAt_.emplace(guid, it->second);
            if (const auto file = f_.heroes.find(guid); file != f_.heroes.end()) {
                to.files.push_back(file->second);
                if (const Listed& listed = from_.names.Of(file->second); to.folder.empty())
                    to.folder = listed.place;
            }
            std::vector<Guid> entities{hero.entity};
            entities.insert(entities.end(), hero.otherEntities.begin(), hero.otherEntities.end());
            for (const Guid entity : entities)
                for (const Guid model : f_.DrawnBy(entity))
                    if (std::find(to.drawn.begin(), to.drawn.end(), model) == to.drawn.end())
                        to.drawn.push_back(model);
        }
        for (const Hero& hero : heroes_) {
            if (hero.playable)
                for (const Guid model : hero.drawn)
                    ofPlayable_.insert(model);
            if (!hero.folder.empty() && (hero.playable || !out_.heroes.contains(hero.folder)))
                out_.heroes.insert_or_assign(hero.folder, hero.name);
        }
    }

    void FindSkins() {
        for (const auto& [skin, row] : f_.skinRows)
            if (f_.skins.contains(skin)) {
                if (const auto hero = heroAt_.find(row.hero); hero != heroAt_.end())
                    heroes_[hero->second].skins.push_back(skin);
            }
        for (const storages::casc::OwSkin& skin : f_.swaps)
            for (const storages::casc::OwSkinSwap& swap : skin.swaps)
                if (f_.models.contains(swap.target))
                    swapsOf_[skin.theme].push_back(swap.target);
        for (auto& [skin, models] : swapsOf_) {
            std::sort(models.begin(), models.end());
            models.erase(std::unique(models.begin(), models.end()), models.end());
        }
    }

    // Every hero has the skins of the teams, the same names each.
    void FindTeams() {
        std::map<std::string_view, std::set<const Hero*>> worn;
        usize playable = 0;
        for (const Hero& hero : heroes_) {
            playable += hero.playable ? 1 : 0;
            for (const Guid skin : hero.skins)
                if (const auto name = nameOf_.find(skin); hero.playable && name != nameOf_.end())
                    worn[name->second].insert(&hero);
        }
        std::string_view most; // The one each hero wears from the start.
        for (const auto& [name, heroes] : worn)
            if (most.empty() || heroes.size() > worn.at(most).size())
                most = name;
        for (const auto& [name, heroes] : worn)
            if (heroes.size() * 2 >= playable && playable > 1 && name != most && name != std::string(most) + " Classic") {
                teams_.insert(name);
                if (const std::string_view two = TwoWords(name); two != name)
                    teams_.insert(two);
            }
    }
    static std::string_view TwoWords(std::string_view name) {
        const usize first = name.find(' ');
        return first == std::string_view::npos ? name : name.substr(0, name.find(' ', first + 1));
    }
    bool IsTeam(std::string_view name) const {
        // The leagues since have teams of their own for a few heroes each.
        return teams_.contains(name) || teams_.contains(TwoWords(name)) || name.starts_with("OWCS ");
    }

    // ---- Rows

    Row In(const Hero& hero, Part part, std::string title) const {
        Row row;
        row.settled = true;
        row.levels = {Ours("Heroes"), hero.name};
        row.heading = Ours(kParts[part]);
        row.rank = part;
        row.title = std::move(title);
        return row;
    }

    /// What @p model is called in its row.
    std::string PartName(Guid model) const {
        return GivenTitle(from_, f_.models.at(model));
    }
    /// @p models as variants, the body before what goes with it.
    void PutModels(Row& row, std::vector<Guid> models) {
        std::vector<std::tuple<bool, std::string, Guid>> order;
        for (const Guid model : models)
            if (CopyOf(model) != kSecondBody || std::find(models.begin(), models.end(), FirstOf(model)) == models.end()) {
                std::string name = PartName(model);
                const bool body = name == "Body";
                order.emplace_back(!body, std::move(name), model);
            }
        std::sort(order.begin(), order.end());
        for (const auto& [rest, name, model] : order) {
            Put(row, model, name);
            if (const auto second = second_.find(model); second != second_.end())
                Put(row, second->second, name.empty() ? name : name + " alt");
        }
    }
    void Put(Row& row, Guid model, std::string title) {
        out_.models.insert(model);
        row.looks.push_back({f_.models.at(model), std::move(title)});
    }

    void PutHero(const Hero& hero) {
        if (!hero.files.empty()) {
            Row row = In(hero, kMatch, hero.name);
            for (const u32 file : hero.files)
                row.looks.push_back({file, {}});
            rows_.push_back(std::move(row));
        }
        for (usize i = 0; i < hero.drawn.size(); ++i) {
            const Guid model = hero.drawn[i];
            std::string name = PartName(model);
            if (name.empty())
                name = hero.name + (hero.drawn.size() == 1 ? "" : ' ' + std::to_string(i + 1));
            Row& row = PartRow(hero, std::move(name));
            Put(row, model, {});
            if (const auto second = second_.find(model); second != second_.end())
                Put(row, second->second, {});
        }
        PutSkins(hero);
    }

    /// The row of @p hero's parts called @p name: those called alike are one.
    Row& PartRow(const Hero& hero, std::string name) {
        const auto [it, fresh] = partRow_.try_emplace({&hero, name}, rows_.size());
        if (fresh)
            rows_.push_back(In(hero, kMatch, std::move(name)));
        return rows_[it->second];
    }

    /// The models a skin puts in the place of the hero's.
    std::vector<Guid> ModelsOf(Guid skin) const {
        const auto it = swapsOf_.find(skin);
        std::vector<Guid> out = it == swapsOf_.end() ? std::vector<Guid>() : it->second;
        std::erase_if(out, [&](Guid model) { return ofPlayable_.contains(model); });
        return out;
    }

    void PutSkins(const Hero& hero) {
        std::map<std::string, Skin> named;
        std::vector<Guid> unnamed, colors;
        std::set<Guid> painted; // The skins there are in each team's colours.
        for (const Guid skin : hero.skins)
            if (const Guid base = f_.skinRows.at(skin).base; base != 0 && !nameOf_.contains(base))
                painted.insert(base);
        for (const Guid skin : hero.skins) {
            if (const auto name = nameOf_.find(skin); name != nameOf_.end())
                named[std::string(name->second)].files.push_back(skin);
            else if (painted.contains(skin) || painted.contains(f_.skinRows.at(skin).base))
                colors.push_back(skin);
            else
                unnamed.push_back(skin);
        }
        // Skins may share a model. It is shown with the one whose folder the listfile
        // has it in, or with the first.
        std::unordered_map<Guid, Skin*> owner;
        for (const bool byFolder : {true, false})
            for (auto& [name, skin] : named) {
                skin.name = name;
                for (const Guid file : skin.files) {
                    const std::string_view folder = from_.names.Of(f_.skins.at(file)).skin;
                    if (!folder.empty())
                        out_.skins.try_emplace({hero.folder, folder}, name);
                    for (const Guid model : ModelsOf(file))
                        if (!byFolder || (!folder.empty() && from_.names.Of(f_.models.at(model)).skin == folder))
                            if (owner.try_emplace(model, &skin).second)
                                skin.models.push_back(model);
                }
            }
        std::vector<Skin> made;
        for (const std::vector<Guid>& alike : Alike(unnamed)) {
            Skin* of = nullptr;
            for (const Guid file : alike)
                for (const Guid model : ModelsOf(file))
                    if (const auto it = owner.find(model); it != owner.end() && !of && IsPutTogether(file))
                        of = it->second;
            Skin* to = of ? of : &made.emplace_back();
            for (const Guid file : alike)
                for (const Guid model : ModelsOf(file))
                    if (!owner.contains(model) &&
                        std::find(to->models.begin(), to->models.end(), model) == to->models.end())
                        to->models.push_back(model);
            std::vector<Guid>& files = of || alike.size() > 1 ? to->combinations : to->files;
            files.insert(files.end(), alike.begin(), alike.end());
        }
        for (const auto& [name, skin] : named)
            PutSkin(hero, IsTeam(name) ? kTeamSkins : kSkins, name, skin);
        std::map<std::string_view, std::vector<const Skin*>> mythic; // By what they are called.
        for (const Skin& skin : made)
            if (skin.combinations.empty())
                PutUnnamed(hero, skin);
            else
                mythic[HasBody(skin) ? "Mythic skin" : "Mythic weapon"].push_back(&skin);
        for (const auto& [name, skins] : mythic)
            for (usize i = 0; i < skins.size(); ++i)
                PutSkin(hero, kSkins, Ours(name) + (skins.size() == 1 ? "" : ' ' + std::to_string(i + 1)), *skins[i]);
        if (!colors.empty()) {
            Row row = In(hero, kTeamSkins, Ours("Team colours"));
            for (usize i = 0; i < colors.size(); ++i)
                row.looks.push_back({f_.skins.at(colors[i]), Ours("Team colours") + ' ' + std::to_string(i + 1)});
            rows_.push_back(std::move(row));
        }
    }

    /// Whether @p skin is one of the ways a skin can be put together: those have long
    /// numbers, made of what was chosen.
    static bool IsPutTogether(Guid skin) {
        return CopyOf(skin) != 0;
    }

    /// Those put together that share a model are ways of one skin; any other is one of
    /// its own.
    std::vector<std::vector<Guid>> Alike(const std::vector<Guid>& skins) const {
        std::vector<usize> parent(skins.size());
        std::iota(parent.begin(), parent.end(), usize{0});
        const auto root = [&](usize i) {
            while (parent[i] != i)
                i = parent[i] = parent[parent[i]];
            return i;
        };
        std::unordered_map<Guid, usize> first;
        for (usize i = 0; i < skins.size(); ++i)
            if (IsPutTogether(skins[i]))
                for (const Guid model : ModelsOf(skins[i]))
                    if (const auto [it, fresh] = first.try_emplace(model, i); !fresh)
                        parent[root(i)] = root(it->second);
        std::map<usize, std::vector<Guid>> groups;
        for (usize i = 0; i < skins.size(); ++i)
            groups[root(i)].push_back(skins[i]);
        std::vector<std::vector<Guid>> out;
        for (auto& [at, group] : groups)
            out.push_back(std::move(group));
        return out;
    }

    void PutFiles(Row& row, const Skin& skin) {
        for (usize i = 0; i < skin.files.size(); ++i)
            row.looks.push_back({f_.skins.at(skin.files[i]),
                                 Ours("Dressed") + (skin.files.size() == 1 ? "" : ' ' + std::to_string(i + 1))});
        for (usize i = 0; i < skin.combinations.size(); ++i)
            row.looks.push_back({f_.skins.at(skin.combinations[i]),
                                 Ours("Combination") + ' ' + std::to_string(i + 1)});
        PutModels(row, skin.models);
    }
    void PutSkin(const Hero& hero, Part part, const std::string& name, const Skin& skin) {
        Row row = In(hero, part, name);
        PutFiles(row, skin);
        rows_.push_back(std::move(row));
    }

    bool HasBody(const Skin& skin) const {
        return std::any_of(skin.models.begin(), skin.models.end(), [&](Guid model) {
            return ow::assetType(model) == ow::AssetType::HeroModel || PartName(model) == "Body";
        });
    }
    void PutUnnamed(const Hero& hero, const Skin& skin) {
        const Guid file = skin.files.front();
        if (const auto swaps = swapsOf_.find(file); swaps != swapsOf_.end() && !swaps->second.empty()) {
            PutSkin(hero, kUnnamed, Unnamed(file), skin);
            return;
        }
        // One that changes nothing is there for the game's own use.
        Row row;
        row.settled = true;
        row.levels = {Ours(kHidden), Ours("Heroes")};
        row.title = hero.name + ", " + Unnamed(file);
        row.looks.push_back({f_.skins.at(file), {}});
        rows_.push_back(std::move(row));
    }

    /// One nobody plays: all there is of them in a row.
    void PutOther(const Hero& hero) {
        Row row;
        row.settled = true;
        row.levels = {Ours("Heroes"), Ours("Other heroes")};
        row.title = hero.name;
        for (const u32 file : hero.files)
            row.looks.push_back({file, {}});
        std::vector<Guid> models;
        for (const Guid model : hero.drawn)
            if (!ofPlayable_.contains(model) && !out_.models.contains(model))
                models.push_back(model);
        for (const Guid skin : hero.skins) {
            const auto name = nameOf_.find(skin);
            row.looks.push_back({f_.skins.at(skin), name == nameOf_.end() ? Unnamed(skin) : std::string(name->second)});
            if (name != nameOf_.end())
                if (const std::string_view folder = from_.names.Of(f_.skins.at(skin)).skin; !folder.empty())
                    out_.skins.try_emplace({hero.folder, folder}, name->second);
            for (const Guid model : ModelsOf(skin))
                if (!out_.models.contains(model) && std::find(models.begin(), models.end(), model) == models.end())
                    models.push_back(model);
        }
        PutModels(row, std::move(models));
        if (!row.looks.empty())
            rows_.push_back(std::move(row));
    }

    /// Models the listfile knows to be a hero's, which none of the tables name: more of
    /// what they carry, and skins the game does not say whose they are.
    void PutLeft() {
        using Key = std::tuple<std::string_view, std::string_view, std::string>; // Hero, skin, part.
        std::map<Key, std::vector<Guid>> left;
        for (const auto& [guid, file] : f_.models)
            if (const Listed& listed = from_.names.Of(file);
                (listed.of == Listed::Of::Hero || listed.of == Listed::Of::Npc) && !out_.models.contains(guid))
                left[{listed.place, listed.skin, listed.skin.empty() ? PartName(guid) : std::string()}].push_back(guid);
        for (auto& [key, models] : left) {
            const auto& [folder, skin, part] = key;
            const auto hero = std::find_if(heroes_.begin(), heroes_.end(),
                                           [&](const Hero& one) { return one.playable && one.folder == folder; });
            std::sort(models.begin(), models.end());
            if (hero != heroes_.end() && skin.empty()) {
                Row& row = PartRow(*hero, part.empty() ? Unnamed(models.front()) : part);
                for (const Guid model : models)
                    Put(row, model, {});
                continue;
            }
            std::string title = part;
            if (const auto name = out_.skins.find({folder, skin}); name != out_.skins.end())
                title = name->second;
            else if (!skin.empty())
                title = SkinTitle(skin);
            Row row;
            if (hero != heroes_.end()) {
                row = In(*hero, skin.starts_with("unk_") ? kUnnamed : kSkins, std::move(title));
            } else {
                row.settled = true;
                row.levels = {Ours("Heroes"), Ours("Other heroes")};
                const auto name = out_.heroes.find(folder);
                row.title = name == out_.heroes.end() ? TitleOf(folder) : name->second;
                row.note = std::move(title);
            }
            PutModels(row, std::move(models));
            rows_.push_back(std::move(row));
        }
    }

    const Sources& from_;
    const Facts& f_;
    std::vector<Row>& rows_;
    HeroNames out_;
    std::vector<Hero> heroes_;
    std::map<std::pair<const Hero*, std::string>, usize> partRow_; ///< Into rows_.
    std::unordered_map<Guid, usize> heroAt_;
    std::unordered_map<Guid, std::string_view> nameOf_;    ///< Of a skin.
    std::unordered_map<Guid, std::vector<Guid>> swapsOf_;  ///< The models of a skin.
    std::unordered_map<Guid, Guid> second_;
    std::unordered_set<Guid> ofPlayable_;                  ///< What a player's hero has as they are.
    std::set<std::string_view> teams_;
};

} // namespace

HeroNames SortHeroes(const Sources& from, std::vector<Row>& rows) {
    return Sorter(from, rows).Run();
}

} // namespace whiteout::flakes::io::overwatch

#endif // WDX_ENABLE_OVERWATCH

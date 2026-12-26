#include "io/smart/smart_heroes.h"

#include "io/smart/name_folders.h"
#include "io/smart/storm_names.h"

#include <algorithm>
#include <array>
#include <map>
#include <set>

namespace whiteout::flakes::io {

namespace {

/// Rows that make a folder in a hero's own...
constexpr usize kFewOfHero = 3;
/// ...and effects of one thing that make one among others.
constexpr usize kFewEffects = 4;

constexpr std::string_view kPets = "units\\pets", kMounts = "units\\mounts", kBuildings = "buildings",
                           kPortraits = "portraits";
/// Where a kind of file goes, wherever it is stored.
constexpr std::array<std::pair<std::string_view, std::string_view>, 7> kHomes = {{
    {"pet", kPets},
    {"merc", "units\\mercs"},
    {"minion", "units\\minions"},
    {"mount", kMounts},
    {"critter", "units\\critters"},
    {"building", kBuildings},
    {"portrait", kPortraits},
}};
/// What the effects' folder has beside a folder for each effect.
constexpr std::array<std::string_view, 3> kEffectFolders = {"glaze", "lensflares", "physics"};

class HeroesView : SmartRows {
public:
    HeroesView(const StorageList& list, const SmartWords& words) : SmartRows(list, words) {}

    void Take(const SmartPlace& place, u32 file);
    StorageViewPtr Finish();

private:
    struct Hero {
        std::vector<Row> looks, pets, more, effects;
    };

    std::vector<Row> RowsByLook(const std::vector<u32>& things) const;
    void SortImages();
    void SortHomes();
    void SortPortrait(const Row& row, Hero& hero);
    void SortEffects();
    void PutHeroes();

    StormHeroes names_;
    std::vector<u32> models_, effects_;
    std::vector<u32> worn_; ///< Glazes and overlays: they have a place, and a hero they are for.
    std::map<std::string, std::vector<u32>> homes_;
    std::vector<std::pair<u32, std::string>> images_; ///< Rows, with their names.
    std::map<std::string, Hero> heroes_;
};

void HeroesView::Take(const SmartPlace& place, u32 file) {
    const std::string stem = Lower(NameStem(list_.Name(file)));
    const StormName name = SplitStormName(stem);
    const std::string_view top = Segment(place.path, 0), second = Segment(place.path, 1);
    if (list_.files[file].Type() != BrowseType::M3) {
        if (name.kind == "hero" || name.kind == "fx") {
            const u32 row = out_.RowNamed(out_.Folders(0, place.path), list_.Name(file));
            out_.Put(row, file, place.source);
            images_.emplace_back(row, stem);
            return;
        }
    } else {
        std::vector<u32>* to = nullptr;
        if (name.kind == "hero" || name.kind == "morph" || name.kind == "store") {
            to = &models_;
        } else if (const auto home = std::find_if(kHomes.begin(), kHomes.end(),
                                                  [&](const auto& each) { return each.first == name.kind; });
                   home != kHomes.end()) {
            to = &homes_[std::string(home->second)];
        } else if (CompareNames(top, "units") == 0) {
            // `units\mercs\storm_luxcrypt_siegegiant_alt`
            const std::string stored = "units\\" + Lower(second);
            if (std::any_of(kHomes.begin(), kHomes.end(), [&](const auto& each) { return each.second == stored; }))
                to = &homes_[stored];
        } else if (CompareNames(top, "effects") == 0
                       ? std::none_of(kEffectFolders.begin(), kEffectFolders.end(),
                                      [&](std::string_view stored) { return CompareNames(second, stored) == 0; })
                       : place.path.empty() && name.kind == "fx") {
            to = &effects_;
        } else if (name.kind == "glaze" || name.kind == "overlay") {
            worn_.push_back(Learn(place, file).first);
        }
        if (to) {
            if (const auto [thing, fresh] = Learn(place, file); fresh)
                to->push_back(thing);
            return;
        }
        if (name.kind == "doodad" && CompareNames(top, kBuildings) == 0) {
            SmartPlace doodad = place;
            doodad.path.replace(0, top.size(), "doodads");
            PutPlain(doodad, file);
            return;
        }
    }
    if (place.path.empty())
        out_.Put(out_.RowNamed(out_.Folder(0, SmartWord::Other, SmartViewBuilder::kLast), list_.Name(file)), file,
                 place.source);
    else
        PutPlain(place, file);
}

/// A row for each look, with its parts and its numbers.
std::vector<SmartRows::Row> HeroesView::RowsByLook(const std::vector<u32>& things) const {
    std::map<std::string, Row> rows;
    std::set<std::string> own; ///< Those with a model of their own.
    // `gazloweturret_base_onebarrel_death` is of `gazloweturret_base` when there is
    // none of one barrel, and `gravegolem_death` of `gravegolem_base`.
    const auto lookOf = [&](std::string look) {
        for (std::string at = look;; at.resize(at.rfind('_'))) {
            if (own.count(at) != 0)
                return at;
            if (at.find('_') == std::string::npos)
                break;
        }
        return own.count(look + "_base") != 0 ? look + "_base" : look;
    };
    for (const bool parts : {false, true})
        for (const u32 t : things) {
            const StormName name = SplitStormName(things_[t].stem);
            // `storm_store_yrel_mecha19` is how the shop shows that skin.
            const bool store = name.kind == "store";
            if ((store || !name.part.empty()) != parts)
                continue;
            std::string look(name.look);
            if (store)
                look.replace(0, look.find('_', 6), "storm_hero");
            if (parts)
                look = lookOf(look);
            else
                own.insert(look);
            Row& row = rows.try_emplace(look, Row{look, {}}).first->second;
            row.pieces.push_back({t, store                           ? std::string("store")
                                     : name.whole.size() == look.size() ? std::string()
                                     : name.whole.starts_with(look)     ? After(name.whole, look)
                                                                        : std::string(name.part)});
        }
    std::vector<Row> out;
    for (auto& [look, row] : rows)
        out.push_back(std::move(row));
    return out;
}

// All of the game's images are in one folder, which is cut up by their first words:
// `storm_hero_aurielwings_base` goes with the rest of Auriel's.
void HeroesView::SortImages() {
    for (const auto& [row, stem] : images_) {
        const usize kind = stem.find('_') + 1;
        usize at = stem.find('_', kind) + 1;
        // `storm_hero_fx_deathwing_base`
        if (stem.compare(at, 3, "fx_") == 0)
            at += 3;
        const usize end = std::min(stem.find('_', at), stem.size());
        if (const std::string hero = names_.HeroOf(std::string_view(stem).substr(at, end - at)); !hero.empty())
            out_.SortAs(row, stem.substr(0, stem.find('_', kind) + 1) + hero + stem.substr(end));
    }
}

/// A portrait is the skin's, or a pet's, as far as there is one called so.
void HeroesView::SortPortrait(const Row& row, Hero& hero) {
    constexpr std::string_view kDragon = "alexdragon";
    const auto name = [](std::string_view look) { // `d3barbarianfdeathknightnohelm`
        std::string out(look.substr(std::min(look.size(), look.find('_', 6))));
        std::erase(out, '_');
        return out;
    };
    std::string look = row.name;
    if (const usize at = look.find(kDragon); at != std::string::npos)
        look.replace(at, kDragon.size(), "alexstraszadragon");
    for (; std::count(look.begin(), look.end(), '_') >= 2; look.resize(look.rfind('_')))
        for (std::vector<Row>* const rows : {&hero.looks, &hero.pets})
            for (Row& of : *rows)
                if (name(of.name) == name(look)) {
                    for (const Piece& piece : row.pieces)
                        of.pieces.push_back({piece.thing, piece.title.empty() ? "portrait" : "portrait_" + piece.title});
                    return;
                }
    hero.more.push_back(row);
}

void HeroesView::SortHomes() {
    for (Row& row : RowsByLook(models_)) {
        if (row.name.starts_with("storm_hero_") && row.name.ends_with("_base"))
            row.rank = 0;
        Hero& hero = heroes_[names_.HeroOf(SplitStormName(row.name).subject)];
        hero.looks.push_back(std::move(row));
    }
    // The portraits last: they look for the pets.
    std::vector<std::string_view> order;
    for (const auto& [home, things] : homes_)
        if (home != kPortraits)
            order.push_back(home);
    order.push_back(kPortraits);
    for (const std::string_view home : order)
        for (Row& row : RowsByLook(homes_[std::string(home)])) {
            const std::string_view subject = SplitStormName(row.name).subject;
            // Anyone may ride Tracer's bike.
            if (home == kPets || home == kPortraits || names_.IsHero(subject))
                if (const std::string of = names_.HeroOf(subject); !of.empty()) {
                    if (home == kPets)
                        heroes_[of].pets.push_back(row);
                    else if (home == kPortraits)
                        SortPortrait(row, heroes_[of]);
                    else
                        heroes_[of].more.push_back(row);
                }
            PutNumbered(out_.Folders(0, home), row);
        }
}

void HeroesView::SortEffects() {
    const auto subjectOf = [&](const std::string& name) {
        const StormName said = SplitStormName(name);
        std::string hero = names_.HeroOf(said.subject);
        // `storm_effect_talent_nova_base_snipe`, `storm_sgthammer_base_spidermine`
        if (hero.empty() && said.subject == "talent")
            if (const usize at = name.find("talent_") + 7; at < name.size())
                hero = names_.HeroOf(std::string_view(name).substr(at, name.find('_', at) - at));
        if (hero.empty() && names_.IsHero(said.kind))
            hero = said.kind;
        return hero.empty() ? std::string(said.subject) : hero;
    };
    std::vector<Row> rows = RowsByNumber(effects_);
    std::map<std::string, usize> counts;
    for (const Row& row : rows)
        ++counts[subjectOf(row.name)];
    for (Row& row : rows) {
        const std::string of = subjectOf(row.name);
        if (names_.IsHero(of))
            heroes_[of].effects.push_back(row);
        u32 in = out_.Folders(0, "effects");
        if (names_.IsHero(of) || (!of.empty() && counts[of] >= kFewEffects)) {
            in = out_.Folder(in, of);
            out_.Mark(in, StorageFolder::kMade);
        } else {
            in = out_.Folder(in, SmartWord::Other, SmartViewBuilder::kLast);
        }
        PutNumbered(in, row);
    }
    std::sort(worn_.begin(), worn_.end());
    worn_.erase(std::unique(worn_.begin(), worn_.end()), worn_.end());
    for (Row& row : RowsByNumber(worn_))
        if (const std::string of = subjectOf(row.name); names_.IsHero(of))
            heroes_[of].effects.push_back(std::move(row));
}

void HeroesView::PutHeroes() {
    if (heroes_.empty())
        return;
    const u32 all = out_.Folders(0, "units\\heroes");
    for (auto& [name, hero] : heroes_) {
        const u32 folder = out_.Folder(all, name);
        out_.Mark(folder, StorageFolder::kUnit | StorageFolder::kMade);
        out_.Keep(folder);
        for (Row& row : hero.looks)
            Put(folder, row);
        for (Row& row : hero.more) {
            row.rank = SmartViewBuilder::kLast;
            Put(folder, row);
        }
        for (const auto& [word, rows] : {std::pair("pets", &hero.pets), std::pair("effects", &hero.effects)}) {
            const bool apart = rows->size() >= kFewOfHero;
            const u32 in = apart ? out_.Folder(folder, word) : folder;
            if (apart)
                out_.Mark(in, StorageFolder::kMade);
            for (Row& row : *rows) {
                row.rank = apart ? SmartViewBuilder::kByName : SmartViewBuilder::kLast;
                PutNumbered(in, row);
            }
        }
    }
}

StorageViewPtr HeroesView::Finish() {
    for (const u32 t : models_)
        if (const StormName name = SplitStormName(things_[t].stem); name.kind == "hero")
            names_.Learn(name.subject);
    SortImages();
    out_.NoteVariants(); // Of the plain rows: the others say theirs as they are made.
    SortHomes();
    SortEffects();
    PutHeroes();
    return out_.Finish(/*lift=*/true);
}

} // namespace

StorageViewPtr SmartViewOfHeroes(const StorageList& list, const SmartWords& words, std::span<const SmartPlace> places) {
    HeroesView view(list, words);
    EachByRank(list, places, [&](const SmartPlace& place, u32 file) { view.Take(place, file); });
    return view.Finish();
}

} // namespace whiteout::flakes::io

// What a character wears and holds. A model belongs to items through its display
// and appearance; they say what kind of thing it is and when it came. A look is one
// row under its kind, whatever items share it, and one of each set it is part of.

#include "io/name_filter.h" // LowerAscii
#include "io/progress.h"
#include "io/smart/wow/wow_part.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <utility>

namespace whiteout::flakes::io::wow::smart {

namespace db = ::whiteout::database;

namespace {

constexpr std::string_view kWeapons = "Weapons", kHelmets = "Helmets", kShoulders = "Shoulders", kBelts = "Belts",
                           kBacks = "Capes and backs", kBody = "Body armour", kOther = "Costumes and other",
                           kInHand = "Other things in hand", kOffHand = "Held in off hand", kShields = "Shields";

/// An item somebody can own.
struct Item {
    u32 id = 0;
    u32 kind = 0, subkind = 0, slot = 0; ///< As the Item table has them.
    u32 quality = 1;
    u32 expansion = 0;
    std::string_view name;
};
enum ItemKind : u32 { kWeaponItem = 2, kArmorItem = 4 };

/// Files that show the same thing: a helmet has one for each race and sex.
struct Look {
    u32 resource = 0;
    std::vector<const Model*> files; ///< The one a human man wears first.
    std::vector<u32> items;
    std::string_view group; ///< `Helmets`.
    std::string_view part;  ///< `Plate`, `Staves`; empty for a cape.
    std::optional<u32> expansion;
    std::string_view title;
};

struct Wearer {
    u32 sex = 0, race = 0, side = 0;
};

struct Set {
    NameId forClass = 0;
    std::string_view name;
    std::vector<u32> looks;
    std::vector<std::string_view> more; ///< Names of sets that show nothing else.
};

std::string Lower(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        c = static_cast<char>(LowerAscii(c));
    return out;
}

bool HasAny(std::string_view text, std::span<const std::string_view> words) {
    return std::any_of(words.begin(), words.end(),
                       [&](std::string_view word) { return text.find(word) != std::string_view::npos; });
}

/// Never meant to be seen. The game writes these in English in every language.
bool IsTestName(std::string_view name) {
    static constexpr std::string_view kStarts[] = {"monster ", "test", "zz", "[", "(", "deprecated", "qa", "unused",
                                                   "ph "};
    static constexpr std::string_view kWords[] = {" test", "deprecated", "nyi", "dnt", "placeholder", "[ph]",
                                                  "recolor"};
    const std::string small = Lower(name);
    return HasAny(small, kWords) || std::any_of(std::begin(kStarts), std::end(kStarts),
                                                [&](std::string_view start) { return small.starts_with(start); });
}

/// A season's copy of a look that has a name of its own elsewhere.
bool IsSeasonName(std::string_view name) {
    static constexpr std::string_view kRanks[] = {"gladiator", "combatant", "aspirant",     "sergeant", "marshal",
                                                  "elite",     "centurion", "high warlord", "legionnaire"};
    const std::string small = Lower(name);
    return small.starts_with("warlord's") || HasAny(small, kRanks);
}

/// The expansion of an item that does not say: ids grow over time.
u32 ExpansionOfItem(const Item& item) {
    static constexpr u32 kFirst[] = {22000,  35000,  56000,  72000,  106000, 128000,
                                     153000, 175000, 192000, 213000, 244000};
    if (item.expansion > 0 && item.expansion < kExpansions)
        return item.expansion;
    return static_cast<u32>(std::upper_bound(std::begin(kFirst), std::end(kFirst), item.id) - std::begin(kFirst));
}

/// The value most of the items have.
template <typename F>
std::optional<u32> Most(const Look& look, std::span<const Item> items, F&& valueOf) {
    std::map<u32, u32> counts;
    for (const u32 i : look.items)
        if (const std::optional<u32> value = valueOf(items[i]))
            ++counts[*value];
    const auto most = std::max_element(counts.begin(), counts.end(),
                                       [](const auto& a, const auto& b) { return a.second < b.second; });
    return most == counts.end() ? std::nullopt : std::optional<u32>(most->first);
}

// ---- What kind of thing it is ----------------------------------------------

std::string_view WeaponOf(u32 subkind) {
    static constexpr std::string_view kNames[] = {
        "One-Handed Axes",
        "Two-Handed Axes",
        "Bows",
        "Guns",
        "One-Handed Maces",
        "Two-Handed Maces",
        "Polearms",
        "One-Handed Swords",
        "Two-Handed Swords",
        "Warglaives",
        "Staves",
        "Fist Weapons", // Bear claws
        "Fist Weapons", // Cat claws
        "Fist Weapons",
        {}, // Miscellaneous
        "Daggers",
        "Thrown weapons",
        "Polearms", // Spears
        "Crossbows",
        "Wands",
        kInHand, // Fishing poles
    };
    return subkind < std::size(kNames) ? kNames[subkind] : std::string_view();
}

std::string_view WeaponByFile(std::string_view stem) {
    static constexpr std::pair<std::string_view, std::string_view> kStarts[] = {
        {"axe_1h", "One-Handed Axes"},
        {"axe_2h", "Two-Handed Axes"},
        {"bow_2h_crossbow", "Crossbows"},
        {"bow_", "Bows"},
        {"firearm", "Guns"},
        {"mace_1h", "One-Handed Maces"},
        {"hammer_1h", "One-Handed Maces"},
        {"mace_2h", "Two-Handed Maces"},
        {"hammer_2h", "Two-Handed Maces"},
        {"polearm", "Polearms"},
        {"sword_1h", "One-Handed Swords"},
        {"sword_2h", "Two-Handed Swords"},
        {"glaive", "Warglaives"},
        {"staff", "Staves"},
        {"stave", "Staves"},
        {"hand_", "Fist Weapons"},
        {"knife", "Daggers"},
        {"thrown", "Thrown weapons"},
        {"wand", "Wands"},
        {"shield", kShields},
        {"buckler", kShields},
        {"offhand", kOffHand},
        {"book", kOffHand},
    };
    for (const auto& [start, name] : kStarts)
        if (stem.starts_with(start))
            return name;
    return {};
}

std::string_view ArmourGroup(const Look& look, std::string_view folder, std::string_view stem,
                             std::span<const Item> items) {
    static constexpr std::pair<std::string_view, std::string_view> kFolders[] = {
        {"head", kHelmets}, {"shoulder", kShoulders}, {"waist", kBelts}, {"cape", kBacks}, {"backpack", kBacks},
    };
    static constexpr std::pair<std::string_view, std::string_view> kWords[] = {
        {"helm", kHelmets},   {"hood", kHelmets}, {"crown", kHelmets}, {"shoulder", kShoulders}, {"buckle", kBelts},
        {"belt", kBelts},     {"waist", kBelts},  {"cape", kBacks},    {"backpack", kBacks},
    };
    for (const auto& [name, group] : kFolders)
        if (folder == name)
            return group;
    for (const auto& [word, group] : kWords)
        if (stem.find(word) != std::string_view::npos)
            return group;
    // A left and a right one.
    if (stem.ends_with("_l") || stem.ends_with("_r"))
        return kShoulders;
    // The model of a whole suit is each of its items'.
    if (folder.starts_with("collection") && look.files.size() > 2)
        return kBody;
    enum Slot : u32 { Head = 1, Shoulder = 3, Waist = 6, Back = 16 };
    switch (Most(look, items, [](const Item& item) { return std::optional<u32>(item.slot); }).value_or(0)) {
    case Head:
        return kHelmets;
    case Shoulder:
        return kShoulders;
    case Waist:
        return kBelts;
    case Back:
        return kBacks;
    default:
        return kBody;
    }
}

std::string_view MaterialOf(const Look& look, std::string_view stem, std::span<const Item> items) {
    // By an armour item's subclass. 0 is one without a material.
    static constexpr std::string_view kNames[] = {kOther, "Cloth", "Leather", "Mail", "Plate"};
    static constexpr std::pair<std::string_view, u32> kWords[] = {
        {"cloth", 1}, {"robe", 1}, {"leather", 2}, {"mail", 3}, {"plate", 4},
    };
    const auto word = std::find_if(std::begin(kWords), std::end(kWords), [&](const auto& each) {
        return stem.find(each.first) != std::string_view::npos;
    });
    const u32 named = word == std::end(kWords) ? 0 : word->second;
    std::array<u32, std::size(kNames)> counts{};
    for (const u32 i : look.items)
        if (items[i].kind == kArmorItem)
            ++counts[items[i].subkind < counts.size() ? items[i].subkind : 0];
    const u32 most = static_cast<u32>(std::max_element(counts.begin() + 1, counts.end()) - counts.begin());
    // Items of several share some looks: the file says which it was made for.
    const bool byFile = counts[most] == 0 || counts[most] < counts[0] || (named && counts[named] == counts[most]);
    return kNames[byFile ? named : most];
}

void Classify(Look& look, std::span<const Item> items) {
    // item/objectcomponents/<folder>/, and the oldest ones are under models/.
    std::string_view path = look.files.front()->path;
    if (path.starts_with("models/"))
        path.remove_prefix(7);
    std::string_view folder;
    if (constexpr std::string_view kParts = "item/objectcomponents/"; path.starts_with(kParts)) {
        folder = path.substr(kParts.size());
        folder = folder.substr(0, folder.find('/'));
    }
    const std::string_view stem = look.files.front()->Stem();
    if (folder != "weapon" && folder != "shield" && folder != "ammo" && folder != "quiver") {
        look.group = ArmourGroup(look, folder, stem, items);
        look.part = look.group == kBacks ? std::string_view() : MaterialOf(look, stem, items);
        return;
    }
    look.group = kWeapons;
    if (folder == "ammo" || folder == "quiver") {
        look.part = "Arrows and bullets";
        return;
    }
    const std::optional<u32> most =
        Most(look, items, [](const Item& item) { return std::optional<u32>(item.kind << 8 | item.subkind); });
    const u32 kind = most.value_or(0) >> 8, subkind = most.value_or(0) & 0xFF;
    constexpr u32 kShieldItem = 6;
    if (kind == kWeaponItem)
        look.part = WeaponOf(subkind);
    else if (kind == kArmorItem && subkind == kShieldItem)
        look.part = kShields;
    if (look.part.empty())
        look.part = WeaponByFile(stem);
    if (look.part.empty())
        look.part = kind == kArmorItem ? kOffHand : kInHand;
}

// ---- When it came, and what it is called ------------------------------------

std::optional<u32> ExpansionOf(const Look& look, std::span<const Item> items) {
    u32 file = kExpansions, item = kExpansions;
    for (const Model* model : look.files)
        file = std::min(file, ExpansionOfFile(model->id));
    for (const u32 i : look.items)
        item = std::min(item, ExpansionOfItem(items[i]));
    const bool early = file <= 2; // Which of the first three only the items can tell.
    if (look.items.empty())
        return early ? std::nullopt : std::optional<u32>(file);
    // An item of an old number may have been given a new look.
    return early || (item + 1 >= file && item <= file + 1) ? item : file;
}

std::string_view TitleOf(const Look& look, std::span<const Item> items) {
    std::vector<u32> left = look.items;
    // Keeps those that pass, if any do.
    const auto narrow = [&](auto&& passes) {
        std::vector<u32> kept;
        std::copy_if(left.begin(), left.end(), std::back_inserter(kept), [&](u32 i) { return passes(items[i]); });
        if (!kept.empty())
            left = std::move(kept);
    };
    narrow([](const Item& item) { return !IsTestName(item.name); });
    // The items it was made for, not a later one that uses it again.
    narrow([&](const Item& item) { return ExpansionOfItem(item) == look.expansion; });
    narrow([](const Item& item) { return !IsSeasonName(item.name); });
    constexpr u32 kLegendary = 5;
    u32 best = 0;
    for (const u32 i : left)
        best = std::max(best, std::min(items[i].quality, kLegendary));
    narrow([&](const Item& item) { return std::min(item.quality, kLegendary) == best; });
    std::map<std::string_view, std::pair<u32, u32>> names; // How often, and the first item of it.
    for (const u32 i : left) {
        const auto it = names.try_emplace(items[i].name, 0u, items[i].id).first;
        ++it->second.first;
        it->second.second = std::min(it->second.second, items[i].id);
    }
    return std::min_element(names.begin(), names.end(), [](const auto& a, const auto& b) {
               return a.second.first != b.second.first ? a.second.first > b.second.first
                                                       : a.second.second < b.second.second;
           })->first;
}

// ---- The tables --------------------------------------------------------------

class Wardrobe {
public:
    explicit Wardrobe(Part& part) : part_(part) {}

    void Load();
    void PutLooks();
    void PutSets();

private:
    void LoadLooks();
    void LoadItems();
    void LoadWearers();
    std::string WearerOf(const Model& model) const;
    std::vector<Set> ReadSets() const;
    static std::vector<Set> WithoutParts(std::vector<Set> sets);

    Part& part_;
    std::vector<Look> looks_;
    std::vector<Item> items_;
    std::optional<db::Table> names_; ///< Item::name points into it.
    std::unordered_map<u32, std::vector<u32>> looksOf_; ///< By display.
    std::unordered_map<u32, u32> displayOf_;            ///< By appearance.
    std::unordered_map<u32, u32> appearanceOf_;         ///< By an item's appearance, as a set names it.
    std::unordered_map<u32, Wearer> wearers_;           ///< By file.
    std::unordered_map<u32, std::string> races_;
};

void Wardrobe::Load() {
    LoadLooks();
    LoadItems();
    LoadWearers();
    for (Look& look : looks_) {
        const auto rank = [&](const Model* model) {
            const auto it = wearers_.find(model->id);
            const Wearer wearer = it == wearers_.end() ? Wearer{} : it->second;
            constexpr u32 kHuman = 1, kMale = 0;
            return std::tuple(wearer.race != kHuman, wearer.sex != kMale, model->path);
        };
        std::sort(look.files.begin(), look.files.end(),
                  [&](const Model* a, const Model* b) { return rank(a) < rank(b); });
        Classify(look, items_);
        look.expansion = ExpansionOf(look, items_);
        look.title = look.items.empty() ? look.files.front()->Stem() : TitleOf(look, items_);
    }
}

void Wardrobe::LoadLooks() {
    std::vector<const Model*> models;
    for (const Model& model : part_.models.All())
        if (model.path.starts_with("item/") || model.path.starts_with("models/item/"))
            models.push_back(&model);
    std::unordered_map<u32, u32> resourceOf;
    if (const auto table = part_.tables.Open("modelfiledata", 1337833, 4))
        EachRow(*table, [&](const db::Row& row) {
            const u32 file = U(row, 1);
            const auto it = std::lower_bound(models.begin(), models.end(), file,
                                             [](const Model* model, u32 id) { return model->id < id; });
            if (it != models.end() && (*it)->id == file)
                resourceOf[file] = U(row, 4);
        });
    std::unordered_map<u32, u32> lookAt;
    for (const Model* model : models) {
        const auto resource = resourceOf.find(model->id);
        // One the table has not is a look of its own.
        constexpr u32 kAlone = 0x80000000u;
        const u32 key = resource == resourceOf.end() ? kAlone | model->id : resource->second;
        const auto [it, fresh] = lookAt.try_emplace(key, static_cast<u32>(looks_.size()));
        if (fresh)
            looks_.emplace_back().resource = key;
        looks_[it->second].files.push_back(model);
    }
    if (const auto table = part_.tables.Open("itemdisplayinfo", 1266429, 10))
        EachRow(*table, [&](const db::Row& row) {
            for (const u32 side : {0u, 1u})
                if (const auto look = lookAt.find(U(row, 10, side)); look != lookAt.end())
                    looksOf_[row.id()].push_back(look->second);
        });
}

void Wardrobe::LoadItems() {
    if (const auto table = part_.tables.Open("itemappearance", 982462, 1))
        EachRow(*table, [&](const db::Row& row) {
            if (const u32 display = U(row, 1); looksOf_.contains(display))
                displayOf_[row.id()] = display;
        });
    std::vector<std::pair<u32, u32>> shows; // Item, look
    if (const auto table = part_.tables.Open("itemmodifiedappearance", 982457, 3))
        EachRow(*table, [&](const db::Row& row) {
            const auto display = displayOf_.find(U(row, 3));
            if (display == displayOf_.end())
                return;
            appearanceOf_[row.id()] = display->first;
            for (const u32 look : looksOf_[display->second])
                shows.emplace_back(U(row, 1), look);
        });
    std::sort(shows.begin(), shows.end());
    shows.erase(std::unique(shows.begin(), shows.end()), shows.end());

    std::unordered_map<u32, u32> itemAt;
    names_ = part_.tables.Open("itemsearchname", 1273408, 2);
    if (names_)
        EachRow(*names_, [&](const db::Row& row) {
            const auto it = std::lower_bound(shows.begin(), shows.end(), std::pair(row.id(), 0u));
            const std::string_view name = S(row, 0);
            if (it == shows.end() || it->first != row.id() || name.empty())
                return;
            itemAt[row.id()] = static_cast<u32>(items_.size());
            Item& item = items_.emplace_back();
            item.id = row.id();
            item.name = name;
            item.quality = U(row, 1);
            item.expansion = U(row, 2);
        });
    if (const auto table = part_.tables.Open("item", 841626, 3))
        EachRow(*table, [&](const db::Row& row) {
            const auto it = itemAt.find(row.id());
            if (it == itemAt.end())
                return;
            Item& item = items_[it->second];
            item.kind = U(row, 0);
            item.subkind = U(row, 1);
            item.slot = U(row, 3);
        });
    for (const auto& [item, look] : shows)
        if (const auto it = itemAt.find(item); it != itemAt.end())
            looks_[look].items.push_back(it->second);
}

void Wardrobe::LoadWearers() {
    if (const auto table = part_.tables.Open("componentmodelfiledata", 1349053, 3))
        EachRow(*table, [&](const db::Row& row) { wearers_[row.id()] = {U(row, 0), U(row, 2), U(row, 3)}; });
    if (const auto table = part_.tables.Open("chrraces", 1305311, 2))
        EachRow(*table, [&](const db::Row& row) { races_.emplace(row.id(), S(row, 2)); });
}

/// `Human female`, `left`.
std::string Wardrobe::WearerOf(const Model& model) const {
    const auto it = wearers_.find(model.id);
    if (it == wearers_.end())
        return {};
    std::string out;
    const auto add = [&](std::string_view word) {
        if (!out.empty() && !word.empty())
            out += ' ';
        out += word;
    };
    if (const auto race = races_.find(it->second.race); race != races_.end())
        add(race->second);
    if (it->second.sex <= 1)
        add(part_.names.View(part_.names.Own(it->second.sex == 0 ? "male" : "female")));
    if (it->second.side <= 1)
        add(part_.names.View(part_.names.Own(it->second.side == 0 ? "left" : "right")));
    return out;
}

// ---- Rows ---------------------------------------------------------------------

void Wardrobe::PutLooks() {
    Names& names = part_.names;
    const NameId top = names.Own("Items");
    std::vector<std::string_view> all;
    for (const Look& look : looks_) {
        const NameId expansion = look.expansion ? names.Own(ExpansionName(*look.expansion)) : 0;
        const NameId levels[] = {top, names.Own(look.group), look.part.empty() ? 0 : names.Own(look.part)};
        Row* row = nullptr;
        for (const Model* model : look.files) {
            std::string wearer = look.files.size() > 1 ? WearerOf(*model) : std::string();
            if (row && wearer.empty())
                wearer = model->Stem();
            row = &part_.rows.Put(levels, expansion, std::to_string(look.resource), look.title, names.View(expansion),
                                  model->file, wearer);
        }
        all.clear();
        for (const u32 i : look.items)
            if (const std::string_view name = items_[i].name; name != look.title && !IsTestName(name))
                all.push_back(name);
        std::sort(all.begin(), all.end());
        all.erase(std::unique(all.begin(), all.end()), all.end());
        for (const std::string_view name : all) {
            if (!row->words.empty())
                row->words += '\n';
            row->words += name;
        }
    }
}

/// The sets by name: those of one name are the colours of one set.
std::vector<Set> Wardrobe::ReadSets() const {
    std::unordered_map<u32, std::vector<u32>> looksOfSet;
    if (const auto table = part_.tables.Open("transmogsetitem", 1376212, 1))
        EachRow(*table, [&](const db::Row& row) {
            const auto appearance = appearanceOf_.find(U(row, 1));
            if (appearance == appearanceOf_.end())
                return;
            const std::vector<u32>& looks = looksOf_.at(displayOf_.at(appearance->second));
            std::vector<u32>& in = looksOfSet[U(row, 0)];
            in.insert(in.end(), looks.begin(), looks.end());
        });
    std::unordered_map<u32, NameId> classes;
    if (const auto table = part_.tables.Open("chrclasses", 1361031, 0))
        EachRow(*table, [&](const db::Row& row) { classes[1u << (row.id() - 1)] = part_.names.Text(S(row, 0)); });

    std::vector<Set> sets;
    std::map<std::pair<NameId, NameId>, usize> setAt;
    if (const auto table = part_.tables.Open("transmogset", 1376213, 2))
        EachRow(*table, [&](const db::Row& row) {
            const auto looks = looksOfSet.find(row.id());
            const std::string_view name = S(row, 0);
            // `9.1 ...`: a list of a patch's odds and ends.
            if (looks == looksOfSet.end() || name.empty() || IsTestName(name) || (name[0] >= '0' && name[0] <= '9'))
                return;
            const auto forClass = classes.find(U(row, 2));
            const NameId id = part_.names.Text(name), only = forClass == classes.end() ? 0 : forClass->second;
            const auto [it, fresh] = setAt.try_emplace({only, id}, sets.size());
            if (fresh)
                sets.push_back({only, part_.names.View(id), {}, {}});
            std::vector<u32>& in = sets[it->second].looks;
            in.insert(in.end(), looks->second.begin(), looks->second.end());
        });
    for (Set& set : sets) {
        std::sort(set.looks.begin(), set.looks.end());
        set.looks.erase(std::unique(set.looks.begin(), set.looks.end()), set.looks.end());
    }
    return sets;
}

/// Leaves out a set another of its class has all of, and gives that one its name.
std::vector<Set> Wardrobe::WithoutParts(std::vector<Set> sets) {
    // The largest first. Of the same looks the one that is no season's names it.
    std::stable_sort(sets.begin(), sets.end(), [](const Set& a, const Set& b) {
        return a.looks.size() != b.looks.size() ? a.looks.size() > b.looks.size()
                                                : IsSeasonName(a.name) < IsSeasonName(b.name);
    });
    std::vector<Set> out;
    std::unordered_map<u32, std::vector<u32>> setsOf;
    for (Set& set : sets) {
        const std::vector<u32>& with = setsOf[set.looks.front()];
        const auto whole = std::find_if(with.begin(), with.end(), [&](u32 other) {
            return out[other].forClass == set.forClass &&
                   std::includes(out[other].looks.begin(), out[other].looks.end(), set.looks.begin(), set.looks.end());
        });
        if (whole != with.end()) {
            out[*whole].more.push_back(set.name);
            continue;
        }
        for (const u32 look : set.looks)
            setsOf[look].push_back(static_cast<u32>(out.size()));
        out.push_back(std::move(set));
    }
    return out;
}

void Wardrobe::PutSets() {
    static constexpr std::pair<std::string_view, std::string_view> kPieces[] = {
        {kHelmets, "Helmet"}, {kShoulders, "Shoulders"}, {kBody, "Body"},
        {kBelts, "Belt"},     {kBacks, "Back"},          {kWeapons, {}},
    };
    Names& names = part_.names;
    const NameId top = names.Own("Items"), ofClass = names.Own("Class sets"), ofWeapons = names.Own("Weapon sets"),
                 others = names.Own("Other sets");
    for (Set& set : WithoutParts(ReadSets())) {
        // One look for everybody has its row under its kind already.
        if (!set.forClass && set.looks.size() == 1)
            continue;
        const auto pieceOf = [&](u32 look) {
            const auto it = std::find_if(std::begin(kPieces), std::end(kPieces),
                                         [&](const auto& piece) { return piece.first == looks_[look].group; });
            return static_cast<usize>(it - std::begin(kPieces));
        };
        std::sort(set.looks.begin(), set.looks.end(), [&](u32 a, u32 b) {
            return std::tuple(pieceOf(a), looks_[a].part, looks_[a].files.front()->Stem()) <
                   std::tuple(pieceOf(b), looks_[b].part, looks_[b].files.front()->Stem());
        });
        std::map<u32, u32> expansions;
        std::map<std::string_view, u32> materials, pieces;
        const auto nameOf = [&](u32 look) {
            const std::string_view piece = kPieces[pieceOf(look)].second;
            return piece.empty() ? looks_[look].part : piece;
        };
        for (const u32 look : set.looks) {
            if (looks_[look].expansion)
                ++expansions[*looks_[look].expansion];
            if (looks_[look].group != kWeapons && !looks_[look].part.empty())
                ++materials[looks_[look].part];
            ++pieces[nameOf(look)];
        }
        const auto most = [](const auto& counts) {
            return std::max_element(counts.begin(), counts.end(),
                                    [](const auto& a, const auto& b) { return a.second < b.second; })
                ->first;
        };
        NameId levels[] = {top, others, 0};
        if (set.forClass) {
            levels[1] = ofClass;
            levels[2] = set.forClass;
        } else if (std::all_of(set.looks.begin(), set.looks.end(),
                               [&](u32 look) { return looks_[look].group == kWeapons; })) {
            levels[1] = ofWeapons;
        } else {
            levels[2] = names.Own(materials.empty() ? kOther : most(materials));
        }
        const NameId expansion = expansions.empty() ? 0 : names.Own(ExpansionName(most(expansions)));
        const std::string key = "set:" + std::string(set.name);
        std::map<std::string_view, u32> numbers;
        Row* row = nullptr;
        for (const u32 look : set.looks) {
            const std::string_view piece = nameOf(look);
            std::string label(names.View(names.Own(piece)));
            if (const u32 number = ++numbers[piece]; pieces[piece] > 1)
                label += ' ' + std::to_string(number);
            for (const Model* model : looks_[look].files) {
                const std::string wearer = WearerOf(*model);
                row = &part_.rows.Put(levels, expansion, key, set.name, names.View(expansion), model->file,
                                      wearer.empty() ? label : label + ", " + wearer);
            }
        }
        for (const std::string_view name : set.more)
            AddWord(*row, name);
    }
}

} // namespace

void SortItems(Part& part) {
    Wardrobe wardrobe(part);
    wardrobe.Load();
    if (part.progress.Cancelled())
        return;
    wardrobe.PutLooks();
    wardrobe.PutSets();
}

} // namespace whiteout::flakes::io::wow::smart

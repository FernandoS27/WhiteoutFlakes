#if WDX_ENABLE_D2R

// The items: a row is a model, titled with the item it was made for. What else the
// game draws with it, better versions and unique ones, is its note.

#include "io/smart/d2r/d2r_part.h"

#include <algorithm>
#include <array>
#include <map>
#include <unordered_set>

namespace whiteout::flakes::io::d2r::smart {

namespace {

constexpr std::string_view kItemFolder = "data/hd/items/", kItems = "Items", kOther = "Other items";

constexpr std::array<std::string_view, 2> kGearKinds[] = {
    {"sword", "Swords"},       {"axe", "Axes"},           {"mace", "Maces"},         {"hammer", "Hammers"},
    {"club", "Clubs"},         {"scepter", "Scepters"},   {"staff", "Staves"},       {"wand", "Wands"},
    {"orb", "Orbs"},           {"polearm", "Polearms"},   {"spear", "Spears"},       {"javelin", "Javelins"},
    {"bow", "Bows and crossbows"}, {"knife", "Daggers"},  {"h2h", "Claws"},          {"potion", "Throwing potions"},
    {"helmet", "Helms"},       {"circlet", "Circlets"},   {"pelt", "Druid pelts"},   {"voodoo_head", "Necromancer heads"},
    {"armor", "Chest armor"},  {"shield", "Shields"},     {"glove", "Gloves"},       {"boot", "Boots"},
    {"belt", "Belts"},         {"grimoires", "Grimoires"}};
constexpr std::array<std::string_view, 2> kMiscKinds[] = {
    {"gem", "Gems"},
    {"rune", "Runes"},
    {"potion", "Potions and herbs"},
    {"herb", "Potions and herbs"},
    {"body_part", "Body parts and essences"},
    {"quest", "Quest items"},
    {"shard", "Shards"},
    {"gold", "Gold"},
    {"book", "Books and scrolls"},
    {"scroll", "Books and scrolls"},
    {"charm", "Rings, amulets and charms"},
    {"amulet", "Rings, amulets and charms"},
    {"ring", "Rings, amulets and charms"},
    {"key", "Keys and tools"},
    {"torch", "Keys and tools"},
    {"whetstone", "Keys and tools"},
    {"quiver", "Quivers"}};

template <usize N>
std::string KindOf(std::string_view folder, const std::array<std::string_view, 2> (&kinds)[N]) {
    for (const auto& [known, name] : kinds)
        if (folder == known)
            return std::string(name);
    return std::string(folder);
}

/// How many letters @p a and @p b have in common, in one order: the longest run of
/// both, and the same again before and behind it.
usize Common(std::string_view a, std::string_view b) {
    usize best = 0, inA = 0, inB = 0;
    std::vector<usize> run(b.size() + 1), next(b.size() + 1);
    for (usize i = 0; i < a.size(); ++i) {
        for (usize j = 0; j < b.size(); ++j) {
            next[j + 1] = a[i] == b[j] ? run[j] + 1 : 0;
            if (next[j + 1] > best) {
                best = next[j + 1];
                inA = i + 1 - best;
                inB = j + 1 - best;
            }
        }
        std::swap(run, next);
    }
    return best == 0 ? 0
                     : best + Common(a.substr(0, inA), b.substr(0, inB)) +
                           Common(a.substr(inA + best), b.substr(inB + best));
}

/// The words that tell a name from others, without an `s` behind.
std::map<std::string, bool> Telling(std::string_view name) {
    std::map<std::string, bool> out;
    for (const std::string& word : Runs(name)) {
        const usize end = word.find_last_not_of('s') + 1;
        const std::string plain = word.substr(0, end);
        if (plain != "the" && plain != "of" && plain != "a" && word != "s")
            out[plain] = true;
    }
    return out;
}

/// The name of a file that is spelled a little differently: `the_minataur`. Empty
/// when none of @p names comes near.
std::string_view Closest(std::string_view file, std::span<const std::string_view> names) {
    constexpr double kNear = 0.78;
    double best = 0;
    std::string_view out;
    const auto words = Telling(file);
    const std::string plain = Fold(file);
    for (const std::string_view name : names) {
        const std::string other = Fold(name);
        const double like = words == Telling(Lower(Replaced(name, "'", "")))
                                ? 1.0
                                : 2.0 * static_cast<double>(Common(plain, other)) /
                                      static_cast<double>(plain.size() + other.size());
        if (like > best) {
            best = like;
            out = name;
        }
    }
    return best >= kNear ? out : std::string_view();
}

class Sorter {
public:
    explicit Sorter(const Records& records) : records_(records) {}

    std::vector<Row> Run() {
        ReadNames();
        const auto [first, last] = records_.In(kItemFolder);
        std::vector<u32> units;
        for (u32 file = first; file < last; ++file) {
            const std::vector<std::string_view> path = records_.Folders(file);
            if (path.back().ends_with(".json"))
                units.push_back(file);
            else if (path.back().ends_with(".model") && path.size() > 4)
                loose_[std::string(path[3] == "dropped_items" ? Without(path[4], "_lod0.model")
                                   : path.size() > 5          ? path[5]
                                                              : std::string_view())]
                    .push_back(file);
        }
        for (const u32 file : units)
            AddUnit(file);
        for (u32 file = first; file < last; ++file)
            if (records_.Path(file).ends_with(".model") && !taken_.contains(file))
                AddLoose(file);
        return std::move(out_);
    }

private:
    /// The names that are drawn as each model: `axe/hand_axe`.
    void ReadNames() {
        std::unordered_map<std::string, std::string_view> items, uniques;
        for (const std::string_view table : {"armor", "weapons", "misc"}) {
            const Table& rows = records_.Of(table);
            for (usize i = 0; i < rows.Count(); ++i) {
                const Table::Row row = rows.At(i);
                if (row["code"].empty())
                    continue;
                const std::string_view name = records_.Name(row["namestr"].empty() ? row["code"] : row["namestr"]);
                items[Lower(row["code"])] = name.empty() ? row["name"] : name;
            }
        }
        for (const std::string_view table : {"uniqueitems", "setitems"}) {
            const Table& rows = records_.Of(table);
            for (usize i = 0; i < rows.Count(); ++i) {
                const std::string_view index = rows.At(i)["index"], name = records_.Name(index);
                uniques[Fold(index)] = name.empty() ? index : name;
            }
        }
        for (const NamedValues& item : records_.Index("items"))
            if (const auto it = items.find(Lower(item.name)); it != items.end())
                AddNew(plain_[Lower(item.values.front())], it->second);
        for (const std::string_view index : {"uniques", "sets"})
            for (const NamedValues& item : records_.Index(index)) {
                const auto it = uniques.find(Fold(item.name));
                const std::string name = it != uniques.end() ? std::string(it->second) : Speak(WordsOf(item.name));
                for (const std::string& asset : item.values)
                    AddNew(unique_[Lower(asset)], name);
            }
    }

    std::string PartName(u32 file) const {
        return records_.Path(file).find("/dropped_items/") != std::string_view::npos
                   ? "Dropped"
                   : Speak(Runs(Without(records_.FileName(file), "_lod0.model"), true));
    }

    void AddUnit(u32 file) {
        const std::string_view path = Without(records_.Path(file), ".json").substr(kItemFolder.size());
        const std::vector<std::string_view> folders = SplitAt(path, "/");
        const std::string_view name = folders.back(), top = folders[0];
        std::vector<u32> models;
        for (const u32 part : records_.PartsOf(file))
            if (records_.Path(part).ends_with(".model"))
                models.push_back(part);
        if (const auto it = loose_.find(std::string(name)); it != loose_.end())
            for (const u32 model : it->second)
                if (std::find(models.begin(), models.end(), model) == models.end())
                    models.push_back(model);

        const std::string asset(path.substr(top.size() + 1));
        std::vector<std::string_view> names;
        usize plain = 0;
        if (const auto it = plain_.find(asset); it != plain_.end()) {
            names.assign(it->second.begin(), it->second.end());
            plain = names.size();
        }
        if (const auto it = unique_.find(asset); it != unique_.end())
            names.insert(names.end(), it->second.begin(), it->second.end());

        Row& row = out_.emplace_back();
        row.area = Row::Area::Items;
        row.file = file;
        const std::string spoken = Speak(WordsOf(name));
        if (std::find(folders.begin(), folders.end(), "_monsters") != folders.end()) {
            std::string kind = KindOf(folders[1], kGearKinds);
            row.levels = {std::string(kItems), "Weapons of monsters", kind == folders[1] ? Speak({kind}) : kind};
            row.title = spoken;
        } else {
            row.levels = {std::string(kItems), std::string(top == "misc" ? kOther : top == "weapon" ? "Weapons" : "Armor"),
                          top == "misc" ? KindOf(folders[1], kMiscKinds) : KindOf(folders[1], kGearKinds)};
            const auto same = std::find_if(names.begin(), names.end(),
                                           [&](std::string_view each) { return Fold(each) == Fold(name); });
            std::string_view title = same != names.end() ? *same : Closest(name, names);
            if (title.empty())
                title = plain != 0 || names.size() == 1 ? names.front() : std::string_view(spoken);
            row.title = title;
            constexpr usize kMost = 6;
            std::vector<std::string_view> others;
            for (const std::string_view each : names)
                if (each != title && others.size() < kMost)
                    others.push_back(each);
            row.note = Join(others, ", ");
        }
        row.title = Capital(row.title);
        if (models.empty())
            row.levels = {std::string(kHidden), std::string(kNoModel)};
        for (const u32 model : models) {
            row.looks.push_back({model, PartName(model)});
            taken_.insert(model);
        }
        row.words.assign(names.begin(), names.end());
        row.words.push_back(Replaced(name, "_", " "));
        row.words.insert(row.words.end(), row.levels.begin() + 1, row.levels.end());
    }

    void AddLoose(u32 file) {
        const std::vector<std::string_view> path = records_.Folders(file);
        Row& row = out_.emplace_back();
        row.area = Row::Area::Items;
        row.file = file;
        row.levels = {std::string(kItems)};
        if (path[3] == "dropped_items") {
            row.levels.emplace_back("On the ground");
        } else {
            const bool misc = path[3] == "misc";
            row.levels.emplace_back(path[3] == "weapon" ? "Weapons" : path[3] == "armor" ? "Armor" : kOther);
            row.levels.push_back(misc ? KindOf(path[4], kMiscKinds) : KindOf(path[4], kGearKinds));
        }
        row.title = Speak(WordsOf(path.back()));
        row.words = {std::string(path.back())};
    }

    const Records& records_;
    std::vector<Row> out_;
    std::unordered_map<std::string, std::vector<u32>> loose_; ///< Models by the item's name.
    std::unordered_map<std::string, Strings> plain_, unique_; ///< By model.
    std::unordered_set<u32> taken_;
};

} // namespace

std::vector<Row> SortItems(const Records& records) {
    return Sorter(records).Run();
}

} // namespace whiteout::flakes::io::d2r::smart

#endif // WDX_ENABLE_D2R

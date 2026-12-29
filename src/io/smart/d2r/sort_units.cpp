#if WDX_ENABLE_D2R

// The characters: a row is a unit as the game draws it, titled with the first of the
// monsters that look so. The others, and the unique ones, are its note.

#include "io/smart/d2r/d2r_part.h"
#include "io/smart/d2r/units_names.h"

#include <algorithm>
#include <array>
#include <map>

namespace whiteout::flakes::io::d2r::smart {

namespace {

constexpr std::string_view kCharacterFolder = "data/hd/character/";

/// What the families are searched by too.
constexpr std::array<std::string_view, 2> kFamilyWords[] = {
    {"Goatmen", "Goatman"}, {"Fetishes", "Fetish"}, {"Knights", "Undead knight"}};

constexpr std::array<std::string_view, 2> kClassParts[] = {
    {"torso", "Torso"}, {"head", "Head"}, {"larm", "Left arm"}, {"rarm", "Right arm"}, {"legs", "Legs"},
    {"special1", "Shoulder, right"}, {"special2", "Shoulder, left"}};

template <usize N>
std::string_view Known(std::string_view word, const std::array<std::string_view, 2> (&rows)[N]) {
    for (const auto& [known, name] : rows)
        if (word == known)
            return name;
    return {};
}

class Sorter {
public:
    explicit Sorter(const Records& records) : records_(records) {}

    Units Run() {
        ReadMonsters();
        const auto [first, last] = records_.In(kCharacterFolder);
        std::vector<u32> units;
        for (u32 file = first; file < last; ++file) {
            const std::vector<std::string_view> path = records_.Folders(file);
            if (path.back().ends_with(".json"))
                units.push_back(file);
            else if (path.back().ends_with(".model") && path.size() > 5)
                models_[std::string(path[4])].push_back(file);
        }
        for (const u32 file : units)
            if (records_.Folders(file)[3] != "player")
                AddUnit(file);
        for (const u32 file : units)
            if (records_.Folders(file)[3] == "player")
                AddClass(file);
        for (const auto& [unit, models] : models_) {
            const Strings words = WordsOf(unit);
            Row& row = Add({}, models.front(), {std::string(kHidden), std::string(kNoUnit)}, Speak(words));
            AddModels(row, models);
            row.words = {unit};
        }
        return std::move(out_);
    }

private:
    Row& Add(std::string unit, u32 file, Strings levels, std::string title) {
        UnitRow& made = out_.rows.emplace_back();
        made.unit = std::move(unit);
        made.row.file = file;
        made.row.levels = std::move(levels);
        made.row.title = Capital(title);
        return made.row;
    }

    /// The first level it is found on, by monster.
    void ReadMonsters() {
        for (const NamedValues& row : records_.Index("monsters")) {
            const std::string id = Lower(row.name), unit = Lower(row.values.front());
            out_.monstersOf[unit].push_back(id);
            out_.ofMonster[id] = unit;
        }
        const Table& monsters = records_.Of("monstats");
        for (usize i = 0; i < monsters.Count(); ++i)
            names_[Lower(monsters.At(i)["Id"])] = records_.Name(monsters.At(i)["NameStr"]);
        const Table& uniques = records_.Of("superuniques");
        for (usize i = 0; i < uniques.Count(); ++i)
            uniques_[Lower(uniques.At(i)["Class"])].push_back(records_.Name(uniques.At(i)["Name"]));
        const auto metIn = [&](std::string_view monster, char act) {
            std::string& acts = acts_[Lower(monster)];
            if (!ActName(act).empty() && acts.find(act) == std::string::npos)
                acts += act;
        };
        const Table& levels = records_.Of("levels");
        std::vector<usize> spawns;
        for (usize c = 0; c < levels.Columns().size(); ++c)
            if (const std::string_view name = levels.Columns()[c];
                NoDigitsBehind(name) != name &&
                (NoDigitsBehind(name) == "mon" || NoDigitsBehind(name) == "nmon" || NoDigitsBehind(name) == "umon"))
                spawns.push_back(c);
        for (usize i = 0; i < levels.Count(); ++i) {
            const std::string_view act = levels.At(i)["Act"]; // From 0 here.
            for (const usize column : spawns)
                if (const std::string_view monster = levels.At(i)[column]; !monster.empty())
                    metIn(monster, act.empty() ? '1' : static_cast<char>(act[0] + 1));
        }
        const Table& presets = records_.Of("monpreset");
        for (usize i = 0; i < presets.Count(); ++i)
            if (const std::string_view act = presets.At(i)["Act"]; !act.empty())
                metIn(presets.At(i)["Place"], act[0]);
    }

    /// `head_lit_lod0.model` as `Head light`.
    void AddModels(Row& row, std::span<const u32> models) const {
        for (const u32 model : models)
            row.looks.push_back({model, PartLabel(records_.FileName(model))});
    }
    std::vector<u32> TakeModels(const std::string& unit) {
        const auto it = models_.find(unit);
        if (it == models_.end())
            return {};
        std::vector<u32> out = std::move(it->second);
        models_.erase(it);
        return out;
    }

    void AddUnit(u32 file) {
        const std::string unit(Without(records_.FileName(file), ".json"));
        const Strings& monsters = out_.monstersOf[unit];
        std::vector<std::string_view> names, uniques;
        std::string acts;
        const auto addNew = [](std::vector<std::string_view>& to, std::string_view name) {
            if (!name.empty() && std::find(to.begin(), to.end(), name) == to.end())
                to.push_back(name);
        };
        for (const std::string& monster : monsters) {
            if (const auto it = names_.find(monster); it != names_.end())
                addNew(names, it->second);
            if (const auto it = uniques_.find(monster); it != uniques_.end())
                for (const std::string_view unique : it->second)
                    if (std::find(names.begin(), names.end(), unique) == names.end())
                        addNew(uniques, unique);
            if (const auto it = acts_.find(monster); it != acts_.end())
                for (const char act : it->second)
                    if (acts.find(act) == std::string::npos)
                        acts += act;
        }
        std::sort(acts.begin(), acts.end());

        Strings levels = KindOfUnit(unit);
        if (levels.empty())
            levels = {"Monsters", "Other monsters"};
        const std::string_view own = OwnUnitName(unit);
        const std::string title = !own.empty()     ? std::string(own)
                                  : names.empty() ? Speak(WordsOf(unit))
                                                  : std::string(names.front());
        std::vector<u32> models = TakeModels(unit), effects;
        for (const u32 part : records_.PartsOf(file)) {
            const std::string_view path = records_.Path(part);
            if (path.ends_with(".particles"))
                effects.push_back(part);
            else if (path.find("/weapon/") == std::string_view::npos && path.find("/armor/") == std::string_view::npos &&
                     std::find(models.begin(), models.end(), part) == models.end())
                models.push_back(part);
        }
        if (models.empty() && effects.empty())
            levels = {std::string(kHidden), std::string(kNoModel)};

        const bool monster = levels[0] == "Monsters", boss = levels[0] == "Bosses";
        std::vector<std::string_view> others;
        for (const std::string_view name : names)
            if (monster && name != title && others.size() < 12)
                others.push_back(name);
        Row& row = Add(unit, file, levels, title);
        row.note = Join(others, ", ");
        if ((monster || boss) && !uniques.empty()) {
            constexpr usize kMost = 6;
            row.note += row.note.empty() ? "" : " \xC2\xB7 ";
            row.note += Join(std::span(uniques).first(std::min(uniques.size(), kMost)), ", ");
        }
        AddModels(row, models);
        for (const u32 effect : effects)
            row.looks.push_back({effect, EffectLabel(records_.FileName(effect))});
        row.words.assign(names.begin(), names.end());
        row.words.insert(row.words.end(), uniques.begin(), uniques.end());
        row.words.push_back(unit);
        for (const char act : acts)
            row.words.emplace_back(ActName(act));
        row.words.insert(row.words.end(), levels.begin() + 1, levels.end());
        row.words.insert(row.words.end(), monsters.begin(), monsters.end());
        row.words.emplace_back(Known(levels.back(), kFamilyWords));
    }

    /// The whole, then its pieces by their weight.
    void AddClass(u32 file) {
        const std::string unit(Without(records_.FileName(file), ".json")), name = Capital(unit);
        records_.Name(name); // For Local: the texts have the classes by their names.
        Add(unit, file, {"Classes", name}, name).words = {unit};
        const std::vector<u32> models = TakeModels(unit);
        static constexpr std::array<std::string_view, 2> kWeights[] = {
            {"_lit", "Light armor"}, {"_med", "Medium armor"}, {"_hvy", "Heavy armor"}, {"", "Every armor"}};
        for (const auto& [end, weight] : kWeights)
            for (const u32 model : models) {
                const std::string_view stem = Without(records_.FileName(model), "_lod0.model");
                const std::string_view its = stem.ends_with("_lit") || stem.ends_with("_med") || stem.ends_with("_hvy")
                                                 ? stem.substr(stem.size() - 4)
                                                 : std::string_view();
                if (its != end)
                    continue;
                const std::string_view piece = Without(stem, end), known = Known(piece, kClassParts);
                Add({}, model, {"Classes", name, std::string(weight)},
                    known.empty() ? Speak(WordsOf(piece)) : std::string(known))
                    .words = {name, std::string(weight), unit};
            }
    }

    const Records& records_;
    Units out_;
    std::map<std::string, std::vector<u32>> models_; ///< By the folder of the unit.
    std::unordered_map<std::string, std::string_view> names_;
    std::unordered_map<std::string, std::vector<std::string_view>> uniques_;
    std::unordered_map<std::string, std::string> acts_; ///< `13` for the first and the third.
};

} // namespace

const Row* Units::Find(std::string_view unit) const {
    for (const UnitRow& each : rows)
        if (!unit.empty() && each.unit == unit)
            return &each.row;
    return nullptr;
}

Units SortUnits(const Records& records) {
    return Sorter(records).Run();
}

} // namespace whiteout::flakes::io::d2r::smart

#endif // WDX_ENABLE_D2R

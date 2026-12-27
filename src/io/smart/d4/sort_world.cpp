#if WDX_ENABLE_D4

// The world: props, buildings, nature and ground. Every model is placed by itself
// (world_model.h); here those that are one thing become one row, rows that read
// alike are told apart or joined, and the files of a row get their labels.

#include "io/smart/d4/d4_part.h"

#include "io/smart/d4/world_model.h"
#include "io/smart/name_pattern.h"

#include <algorithm>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::io::d4::smart {

namespace {

using world::PartsOf;
using world::Placed;
using world::Spot;

struct Model {
    i32 id = -1;
    std::string_view name;
    std::string low; ///< The name in small letters.
};

/// What becomes one row.
struct Group {
    Placed* row = nullptr;  ///< Of its first model by name.
    std::vector<u32> files; ///< Models, the plainest first.
};

/// @p s on one line and fit for a list of labels: a run of `|`, `~` and breaks is one blank.
std::string Clean(std::string_view s) {
    constexpr std::string_view kMarks = "\t\r\n|~", kBlanks = " \t\r\n";
    std::string out;
    bool marked = false;
    for (const char c : s) {
        const bool mark = kMarks.find(c) != std::string_view::npos;
        if (!mark || !marked)
            out += mark ? ' ' : c;
        marked = mark;
    }
    out.erase(out.find_last_not_of(kBlanks) + 1);
    out.erase(0, out.find_first_not_of(kBlanks));
    return out;
}

bool HasPart(const std::vector<std::string_view>& parts, std::string_view part) {
    return std::find(parts.begin(), parts.end(), part) != parts.end();
}

/// What stands in @p low, the name in small letters, where @p part is in @p name.
std::string_view SamePart(std::string_view low, std::string_view name, std::string_view part) {
    return low.substr(static_cast<usize>(part.data() - name.data()), part.size());
}

/// The parts of @p model's name in small letters, without the numbers, each once.
std::vector<std::string_view> WordsOf(const Model& model) {
    std::vector<std::string_view> out;
    for (const std::string_view part : PartsOf(model.name)) {
        const std::string_view low = SamePart(model.low, model.name, part);
        if (!IsDigits(low) && !HasPart(out, low))
            out.push_back(low);
    }
    return out;
}

/// What all of @p lists have.
std::vector<std::string_view> InAll(std::span<const std::vector<std::string_view>> lists) {
    std::vector<std::string_view> out = lists.front();
    for (const auto& list : lists.subspan(1))
        std::erase_if(out, [&](std::string_view word) { return !HasPart(list, word); });
    return out;
}

/// How @p word is written where a row or a file is told from its like.
std::string_view ShownWord(std::string_view word) {
    const std::string_view shown = world::Words::Get().Shown(word);
    return shown.empty() ? word : shown;
}

// ---- Labels --------------------------------------------------------------------

/// How @p word of a file's name is written in its label; empty where it is left out.
std::string_view LabelWord(std::string_view word) {
    static constexpr std::string_view kLeftOut[] = {"dyn",    "static", "fused", "ap",    "pf",    "sp",  "prefab",
                                                    "actor", "prop",   "props", "gizmo", "env",   "envi"};
    if (std::find(std::begin(kLeftOut), std::end(kLeftOut), word) != std::end(kLeftOut))
        return {};
    if (word == "dmg" || word == "dmged")
        return "damaged";
    if (word == "arrangement" || word == "arrangment")
        return "group";
    return ShownWord(word);
}

/// What the words of @p name say that are not in @p known.
std::vector<std::string_view> LabelWords(std::string_view name, std::string_view low,
                                         const std::vector<std::string_view>& known) {
    std::vector<std::string_view> out;
    for (const std::string_view part : PartsOf(name)) {
        const std::string_view word = SamePart(low, name, part);
        if (HasPart(known, word))
            continue;
        std::string_view shown = LabelWord(word);
        if (shown == word && word.size() == 1)
            shown = part; // `Wall_B`
        if (!shown.empty() && !HasPart(out, shown))
            out.push_back(shown);
    }
    return out;
}

class Labeller {
public:
    Labeller(const Records& records, std::span<const Model> models) : records_(records), models_(models) {}

    std::vector<Row::Look> LooksOf(const Group& group) const {
        std::vector<Row::Look> looks;
        std::vector<std::vector<std::string_view>> words;
        for (const u32 file : group.files)
            words.push_back(WordsOf(models_[file]));
        const std::vector<std::string_view> common = InAll(words);
        for (const u32 file : group.files) {
            const Model& model = models_[file];
            const auto drawers = records_.Drawers(model.id);
            if (group.files.size() > 1) {
                const std::string label = Join(LabelWords(model.name, model.low, common));
                looks.push_back({model.id, label.empty() ? "Plain" : Clean(Capital(label))});
            } else if (!drawers.empty()) {
                looks.push_back({model.id, "Model"});
            }
            if (drawers.empty())
                continue;
            std::vector<std::string_view> known = common;
            for (const std::string_view part : PartsOf(model.name))
                known.push_back(SamePart(model.low, model.name, part));
            for (const u32 drawer : drawers)
                looks.push_back(LookOf(records_.Actors()[drawer], known, group.row->title));
        }
        return looks;
    }

private:
    /// An actor by what it says beyond the words @p known of its model.
    Row::Look LookOf(const Actor& actor, const std::vector<std::string_view>& known, std::string_view title) const {
        const std::string_view name = records_.Name(actor.id);
        const std::string low = Lower(name);
        std::vector<std::string_view> words = LabelWords(name, low, known);
        // The last number tells it from its like, unless another does already.
        std::string_view number;
        bool counted = false;
        for (const std::string_view part : PartsOf(name))
            if (IsDigits(part)) {
                number = part;
                counted |= HasPart(words, part);
            }
        if (!counted && !number.empty())
            words.push_back(number);

        std::string label = Join(words);
        if (const std::string text = InGame(actor.id); !text.empty() && Lower(text) != Lower(title))
            label = label.empty() ? text : text + " (" + label + ")";
        if (const std::string_view use = UseOf(actor); !use.empty() && label.find(use) == std::string::npos)
            label += (label.empty() ? "" : ", ") + std::string(use);
        return {actor.id, label.empty() ? "Placed" : Clean(Capital(label))};
    }

    /// What players read of it; empty for a text with places to fill in.
    std::string InGame(i32 actor) const {
        const std::string_view text = records_.ActorTitle(actor);
        const bool open = text.find('{') != std::string_view::npos || text.find("??") != std::string_view::npos;
        return open ? std::string() : Clean(text);
    }

    static std::string_view UseOf(const Actor& actor) {
        constexpr u8 kBreakable = 48, kSpawner = 28;
        if (actor.fact.type != ActorKind::Gizmo)
            return {};
        return actor.fact.gizmo == kBreakable ? "breakable" : actor.fact.gizmo == kSpawner ? "spawner" : "";
    }

    const Records& records_;
    std::span<const Model> models_;
};

// ---- Rows ----------------------------------------------------------------------

constexpr usize kEverySpot = 2;

/// Where a row stands, in the first @p spots of its folders, and what it is called.
/// Two with the same read alike.
std::string ReadsAs(const Placed& row, usize spots) {
    std::string out;
    for (usize i = 0; i < std::min(spots, row.spots.size()); ++i) {
        const Spot& spot = row.spots[i];
        out += static_cast<char>('0' + static_cast<int>(spot.give));
        for (const std::string_view part : {spot.path.top, spot.path.folder, spot.path.sub,
                                            std::string_view(spot.heading)}) {
            out += part;
            out += '\x1f';
        }
    }
    return out += row.title;
}

class Sorter {
public:
    explicit Sorter(const Records& records) : records_(records) {
        for (const sno::TocEntry& entry : records.All(SnoGroup::Appearance))
            if (records.OwnerOf(entry.snoId) == Area::World)
                Take(entry.snoId);
    }

    /// @brief Add the models of the rows that are for the world.
    void TakeGiven(std::span<const Row> given) {
        for (const Row& row : given) {
            if (row.give != Area::World)
                continue;
            Take(row.id);
            for (const Row::Look& look : row.looks)
                Take(look.id);
        }
    }

    /// @brief Make the rows; with @p only another area, no more than what it is given.
    void Sort(Area only, std::vector<Row>& out) {
        PlaceAll();
        Collect();
        if (only != Area::None)
            std::erase_if(groups_, [&](const Group& group) { return group.row->spots[0].give != only; });
        TellApart();
        JoinAlike();
        Write(out);
    }

private:
    void Take(i32 id) {
        if (records_.GroupOf(id) == SnoGroup::Appearance && taken_.insert(id).second)
            models_.push_back({id, records_.Name(id), {}});
    }

    /// Every model by itself, after they are put in the order of their names.
    void PlaceAll() {
        InParallel(models_.size(), [&](usize i) { models_[i].low = Lower(models_[i].name); });
        std::stable_sort(models_.begin(), models_.end(), [](const Model& a, const Model& b) { return a.low < b.low; });
        std::vector<i32> ids(models_.size());
        std::transform(models_.begin(), models_.end(), ids.begin(), [](const Model& model) { return model.id; });
        const world::ModelPlacer placer(records_, ids);
        placed_.resize(models_.size());
        InParallel(models_.size(), [&](usize i) {
            placed_[i] = placer.Place(models_[i].id, models_[i].name, models_[i].low);
        });
    }

    /// The first model of a row says where it stands, the plainest leads it.
    void Collect() {
        std::unordered_map<std::string_view, usize> groupOf;
        groupOf.reserve(placed_.size());
        for (usize i = 0; i < placed_.size(); ++i) {
            const auto [it, fresh] = groupOf.try_emplace(placed_[i].key, groups_.size());
            if (fresh)
                groups_.push_back({&placed_[i], {}});
            groups_[it->second].files.push_back(static_cast<u32>(i));
        }
        InParallel(groups_.size(), [&](usize i) {
            std::sort(groups_[i].files.begin(), groups_[i].files.end(), [&](u32 a, u32 b) {
                const std::string_view left = models_[a].name, right = models_[b].name;
                return std::tuple(placed_[a].states, left.size(), left) <
                       std::tuple(placed_[b].states, right.size(), right);
            });
        });
    }

    /// ReadsAs of every row, by its first @p spots.
    std::vector<std::string> AllRead(usize spots) const {
        std::vector<std::string> out(groups_.size());
        InParallel(groups_.size(), [&](usize i) { out[i] = ReadsAs(*groups_[i].row, spots); });
        return out;
    }

    /// Two rows of one place with one title: the word they differ in goes behind it.
    void TellApart() {
        const std::vector<std::string> read = AllRead(1);
        std::unordered_map<std::string_view, std::vector<usize>> alike;
        alike.reserve(read.size());
        for (usize i = 0; i < read.size(); ++i)
            alike[read[i]].push_back(i);
        for (const auto& [key, rows] : alike) {
            if (rows.size() < 2)
                continue;
            AddWords(rows);
            if (groups_[rows[0]].row->as == Placed::As::Square)
                AddSquares(rows);
        }
    }

    void AddWords(const std::vector<usize>& rows) {
        constexpr usize kMost = 3;
        std::vector<std::vector<std::string_view>> words;
        for (const usize row : rows) {
            words.push_back(WordsOf(models_[groups_[row].files[0]]));
            std::erase_if(words.back(), [](std::string_view word) { return word.size() < 2; });
        }
        const std::vector<std::string_view> common = InAll(words);
        for (usize i = 0; i < rows.size(); ++i) {
            std::string& title = groups_[rows[i]].row->title;
            const std::string low = Lower(title);
            std::vector<std::string_view> own;
            for (const std::string_view word : words[i])
                if (const std::string_view shown = ShownWord(word);
                    !HasPart(common, word) && !HasPart(own, shown) && low.find(shown) == std::string::npos)
                    own.push_back(shown);
            own.resize(std::min(own.size(), kMost));
            if (!own.empty())
                title += " (" + Join(own) + ")";
        }
    }

    /// Squares of one area: the grid tells them apart. It is the first in their notes.
    void AddSquares(const std::vector<usize>& rows) {
        static const NamePattern kSquare(R"([NS]\d+ [EW]\d+)");
        for (const usize row : rows) {
            Placed& square = *groups_[row].row;
            if (const auto match = kSquare.FindAtStart(square.note))
                square.title += " (" + std::string((*match)[0]) + ")";
        }
    }

    /// Any other two rows that still read the same in the same places are one.
    void JoinAlike() {
        const std::vector<std::string> read = AllRead(kEverySpot);
        std::unordered_map<std::string_view, usize> last;
        last.reserve(read.size());
        std::vector<Group> kept;
        kept.reserve(groups_.size());
        for (usize i = 0; i < groups_.size(); ++i) {
            Group& group = groups_[i];
            const bool joins = group.row->as == Placed::As::Thing || group.row->as == Placed::As::Ground;
            const auto [it, fresh] = last.try_emplace(read[i], kept.size());
            if (!fresh && joins) {
                std::vector<u32>& files = kept[it->second].files;
                files.insert(files.end(), group.files.begin(), group.files.end());
                continue;
            }
            it->second = kept.size();
            kept.push_back(std::move(group));
        }
        groups_ = std::move(kept);
    }

    void Write(std::vector<Row>& out) const {
        const Labeller labeller(records_, models_);
        std::vector<std::vector<Row>> rows(groups_.size());
        InParallel(groups_.size(), [&](usize i) { rows[i] = RowsOf(groups_[i], labeller); });
        for (std::vector<Row>& each : rows)
            std::move(each.begin(), each.end(), std::back_inserter(out));
    }

    /// One row for each folder it stands in.
    std::vector<Row> RowsOf(const Group& group, const Labeller& labeller) const {
        Row row;
        row.area = Area::World;
        row.id = models_[group.files[0]].id;
        row.title = Clean(group.row->title);
        row.note = Clean(group.row->note);
        row.looks = labeller.LooksOf(group);
        std::vector<Row> out;
        for (const Spot& spot : group.row->spots) {
            Row at = row;
            at.give = spot.give;
            for (const std::string_view level : {spot.path.top, spot.path.folder, spot.path.sub})
                if (!level.empty())
                    at.levels.emplace_back(level);
            if (at.levels.empty() || spot.heading != at.levels.back())
                at.heading = Clean(spot.heading);
            if (out.empty() || out[0].levels != at.levels)
                out.push_back(std::move(at));
        }
        return out;
    }

    const Records& records_;
    std::vector<Model> models_;
    std::unordered_set<i32> taken_;
    std::vector<Placed> placed_; ///< By model.
    std::vector<Group> groups_;
};

} // namespace

std::vector<Row> EffectsOfWorld(const Records& records) {
    std::vector<Row> out;
    Sorter(records).Sort(Area::Effects, out);
    return out;
}

void SortWorld(const Records& records, std::span<const Row> given, std::vector<Row>& out) {
    Sorter sorter(records);
    sorter.TakeGiven(given);
    sorter.Sort(Area::None, out);
    // Signs that draw nothing.
    for (const Actor& actor : records.Actors())
        if (records.OwnerOf(actor.id) == Area::World) {
            Row row;
            row.area = Area::World;
            row.id = actor.id;
            row.levels = {"Placeholders"};
            row.heading = "Things without a model";
            row.title = "Sign";
            out.push_back(std::move(row));
        }
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4

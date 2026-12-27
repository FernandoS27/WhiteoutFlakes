#if WDX_ENABLE_OVERWATCH

// Overwatch: its tables name heroes, skins, maps and what a player collects, and a
// listfile (io/ow/ow_names.h) the models and textures themselves. The parts
// (smart/ow/) say what each file is, and this makes one tree of it.

#include "io/smart/folder_levels.h"
#include "io/smart/ow/ow_part.h"
#include "io/smart/smart_games.h"
#include "io/smart/smart_view_builder.h"

#include "io/progress.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {

namespace {

using namespace overwatch;

/// The top folders, in the order the user meets them.
constexpr std::string_view kTops[] = {
    "Heroes", "Maps", "Buildings", "World objects", "Souvenirs", "Weapon charms", kTextures, "Not named",
};

LevelRules RulesOf(bool textures) {
    LevelRules rules;
    rules.deepest = 4;
    rules.whole = 100;
    // Most of a top folder may be one part.
    rules.mostFrom = textures ? 3 : 2;
    rules.loose = 0.6;
    rules.looser = 0.7;
    rules.alike = 40;
    rules.longHeading = 40;
    rules.deeperHeadings = true;
    return rules;
}

class Reader {
public:
    explicit Reader(const SmartGame& game) : game_(game), out_(game.list, game.words) {}

    StorageViewPtr Run() {
        ProgressMonitor& m = game_.progress;
        m.Begin("Sorting models", 10);
        Facts facts;
        if (!facts.Read(game_))
            return nullptr;
        const Names names(game_.list, facts);
        const Sources from{game_.list, facts, names};
        HeroNames heroes = SortHeroes(from, rows_);
        SortKeepsakes(from, heroes.models, rows_);
        const PlaceNames places = SortWorld(from, heroes.models, rows_);
        SortTextures(from, heroes, places, rows_);
        PutRest(from);
        if (m.Cancelled())
            return nullptr;
        MakeLines();
        WriteLines();
        return out_.Finish(/*lift=*/false);
    }

private:
    struct Line {
        const Row* row = nullptr;
        std::vector<u32> folders; ///< Numbers of names, the top one first.
        u32 heading = 0;
        u32 lost = 0; ///< The heading of too few rows it would have been under, where nothing else says it.
    };

    /// Models nothing says a thing of, or only a listfile of another scheme.
    void PutRest(const Sources& from) {
        std::vector<u8> put(game_.list.files.size(), 0);
        for (const Row& row : rows_)
            for (const Row::Look& look : row.looks)
                put[look.file] = 1;
        std::vector<u32> rest;
        for (u32 file = 0; file < put.size(); ++file) {
            if (put[file] != 0)
                continue;
            if (from.names.Given(file))
                rows_.push_back(AsGiven(from, file));
            else
                rest.push_back(file);
        }
        AddRuns(from, std::move(rest), {Ours("Not named")}, 1000, rows_);
    }

    u32 NumberOf(const std::string& name) {
        if (name.empty())
            return 0;
        const auto [it, fresh] = numbers_.try_emplace(name, static_cast<u32>(names_.size()));
        if (fresh)
            names_.push_back(&it->first);
        return it->second;
    }
    const std::string& NameOf(u32 number) const {
        static const std::string none;
        return number == 0 ? none : *names_[number];
    }

    void MakeLines() {
        std::vector<LevelsIn> in[2]; // The textures are apart.
        std::vector<u32> at[2];
        lines_.resize(rows_.size());
        for (u32 i = 0; i < rows_.size(); ++i) {
            const Row& row = rows_[i];
            Line& line = lines_[i];
            line.row = &row;
            if (row.settled) {
                for (const std::string& level : row.levels)
                    line.folders.push_back(NumberOf(level));
                line.heading = NumberOf(row.heading);
                continue;
            }
            const usize textures = row.levels.front() == Ours(kTextures) ? 1 : 0;
            at[textures].push_back(i);
            LevelsIn& levels = in[textures].emplace_back();
            for (usize l = 0; l < std::min(row.levels.size(), LevelsIn::kMost); ++l)
                levels.levels[l] = NumberOf(row.levels[l]);
            levels.noFolder = row.alone;
        }
        const u32 other = NumberOf(Ours("Other"));
        for (const usize textures : {0, 1}) {
            const std::vector<LevelsOut> made = FoldersOfLevels(in[textures], other, RulesOf(textures == 1));
            for (usize i = 0; i < made.size(); ++i) {
                Line& line = lines_[at[textures][i]];
                for (const u32 folder : made[i].folders)
                    if (folder != 0)
                        line.folders.push_back(folder);
                line.heading = made[i].heading;
                line.lost = line.row->alone != 0 ? made[i].lost : 0;
            }
        }
    }

    // ---- Writing it down

    /// @p text in the viewer's language, where it is ours.
    std::string Shown(std::string_view text) const {
        std::string out;
        for (usize at = 0; at < text.size();) {
            const usize from = std::min(text.find(kOurs, at), text.size());
            out += text.substr(at, from - at);
            if (from == text.size())
                break;
            const usize to = text.find(kOursEnd, from);
            out += game_.words.Name(text.substr(from + 1, to - from - 1));
            at = to + 1;
        }
        return out;
    }
    static bool IsRest(std::string_view name) {
        return name.starts_with(Ours("Other").substr(0, 6));
    }

    u32 FolderOf(const std::vector<u32>& path) {
        const auto [it, fresh] = folders_.try_emplace(path, 0);
        if (!fresh)
            return it->second;
        const std::string& name = NameOf(path.back());
        if (path.size() == 1) {
            const bool hidden = name == Ours(kHidden);
            const auto top = std::find_if(std::begin(kTops), std::end(kTops), [&](std::string_view each) { return name == Ours(each); });
            it->second = out_.Folder(0, Shown(name), hidden ? SmartViewBuilder::kLast + 1
                                                            : static_cast<u32>(top - std::begin(kTops)));
            if (hidden)
                out_.Mark(it->second, StorageFolder::kPlaceholders);
            return it->second;
        }
        const u32 parent = FolderOf({path.begin(), path.end() - 1});
        return folders_[path] = out_.Folder(parent, Shown(name), IsRest(name) ? SmartViewBuilder::kLast : SmartViewBuilder::kByName);
    }

    void WriteLines() {
        // The headings of a folder: in the order their rows ask for, then by name.
        std::map<std::vector<u32>, std::map<u32, u32>> headings;
        for (const Line& line : lines_)
            headings[line.folders].emplace(line.heading, line.row->rank);
        std::unordered_map<u32, std::string> shown;
        for (auto& [folder, in] : headings) {
            std::vector<std::pair<u32, u32>> order;
            for (const auto& [heading, rank] : in) {
                order.emplace_back(rank, heading);
                if (!shown.contains(heading))
                    shown.emplace(heading, Shown(NameOf(heading)));
            }
            std::sort(order.begin(), order.end(), [&](const auto& a, const auto& b) {
                const bool x = IsRest(NameOf(a.second)), y = IsRest(NameOf(b.second));
                if (a.first != b.first || x != y)
                    return a.first != b.first ? a.first < b.first : y;
                return CompareNames(shown.at(a.second), shown.at(b.second)) < 0;
            });
            for (u32 i = 0; i < order.size(); ++i)
                in[order[i].second] = i;
        }
        for (const Line& line : lines_) {
            const Row& row = *line.row;
            const std::string between = line.lost != 0 && !row.note.empty() ? ", " : "";
            const u32 at = out_.Row(FolderOf(line.folders), Shown(row.title),
                                    Shown(NameOf(line.lost) + between + row.note),
                                    headings.at(line.folders).at(line.heading));
            out_.SetHeading(at, shown.at(line.heading));
            out_.SetWords(at, Shown(row.words));
            for (const Row::Look& look : row.looks)
                out_.Put(at, look.file, Shown(look.title));
        }
    }

    const SmartGame& game_;
    SmartViewBuilder out_;
    std::vector<Row> rows_;
    std::vector<Line> lines_;
    std::unordered_map<std::string, u32> numbers_;
    std::vector<const std::string*> names_{nullptr}; ///< By number; 0 is none.
    std::map<std::vector<u32>, u32> folders_;        ///< In out_.
};

} // namespace

StorageViewPtr SmartViewOfOverwatch(const SmartGame& game) {
    return Reader(game).Run();
}

} // namespace whiteout::flakes::io

#endif // WDX_ENABLE_OVERWATCH

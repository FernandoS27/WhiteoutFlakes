#if WDX_ENABLE_D4

// Diablo IV: its parts (smart/d4/) say what each file is, and this makes one tree
// of it. The rules of the folders are folder_levels.h's. All names are English up
// to where they are written down; there they are put into the viewer's language.

#include "io/smart/d4/d4_part.h"
#include "io/smart/folder_levels.h"
#include "io/smart/smart_games.h"
#include "io/smart/smart_view_builder.h"

#include "io/name_filter.h" // LowerAscii
#include "io/progress.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iterator>
#include <map>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::io {

namespace {

using namespace d4::smart;

constexpr std::string_view kTextures = "Textures", kUnnamed = "Unnamed files", kHidden = "Placeholders";
/// The top folders, in the order the user meets them.
constexpr std::string_view kTops[] = {
    "Monsters",
    "Bosses",
    "Characters",
    "Classes",
    "Allies and summons",
    "Mounts",
    "Pets",
    "Items",
    "World objects",
    "Buildings",
    "Nature",
    "Regions",
    "Dungeons",
    "Peoples and lairs",
    "Seasons and events",
    "Skills",
    "Effects",
    "Skies",
    "Terrain",
    kTextures,
    kUnnamed,
};

LevelRules RulesOf(bool textures) {
    LevelRules rules;
    rules.deepest = 4;
    rules.whole = 100;
    // Nearly all of a top folder may be one part: `Items` is mostly armor and weapons.
    rules.mostFrom = textures ? 3 : 2;
    rules.loose = 0.5;
    rules.looser = 0.6;
    rules.alike = 40;
    rules.longHeading = 40;
    rules.deeperHeadings = true;
    return rules;
}

bool IsRest(std::string_view name) {
    return name.starts_with("Other");
}

/// The words of a file's name: `HalfBurnt_03` is three.
std::vector<std::string_view> WordsOf(std::string_view name) {
    const auto small = [](char c) { return c >= 'a' && c <= 'z'; };
    const auto large = [](char c) { return c >= 'A' && c <= 'Z'; };
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    std::vector<std::string_view> out;
    for (usize at = 0; at < name.size();) {
        usize end = at;
        const auto run = [&](auto&& is) {
            while (end < name.size() && is(name[end]))
                ++end;
        };
        if (digit(name[at]))
            run(digit);
        else if (large(name[at])) {
            run(large);
            // The last of several begins the next word: `NPCGuard`.
            if (end < name.size() && small(name[end])) {
                if (end - at > 1)
                    --end;
                else
                    run(small);
            }
        } else
            run(small);
        if (end == at)
            ++end;
        else
            out.push_back(name.substr(at, end - at));
        at = end;
    }
    return out;
}

class Reader {
public:
    explicit Reader(const SmartGame& game) : game_(game), out_(game.list, game.words) {}

    StorageViewPtr Run() {
        ProgressMonitor& m = game_.progress;
        m.Begin("Sorting models", 10);
        {
            ProgressMonitor step = m.Split(7);
            records_ = Records::Read({game_.list, game_.casc, game_.words, game_.facts, step});
        }
        if (!records_ || !Sort(m.Split(3)))
            return nullptr;
        for (const sno::TocEntry& group : records_->All(SnoGroup::EffectGroup))
            for (const i32 system : records_->SystemsOf(group.snoId))
                groupsOf_[system].push_back(group.snoId);
        MakeLines();
        TellApart();
        WriteLines();
        return out_.Finish(/*lift=*/false);
    }

private:
    /// A row in its folder.
    struct Line {
        const Row* row = nullptr;
        LevelsOut in;
        std::string note;
    };

    bool Sort(ProgressMonitor progress) {
        const Records& records = *records_;
        progress.Begin("Sorting models", 6);
        const auto next = [&] {
            progress.Worked();
            return !progress.Cancelled();
        };
        std::vector<Row> rows, effects;
        SortCreatures(records, rows);
        SortItems(records, rows);
        if (!next())
            return false;
        std::vector<Row> given = rows;
        for (Row& row : EffectsOfWorld(records))
            given.push_back(std::move(row));
        SortEffects(records, given, effects);
        if (!next())
            return false;
        given.insert(given.end(), effects.begin(), effects.end());
        SortWorld(records, given, rows);
        rows.insert(rows.end(), std::make_move_iterator(effects.begin()), std::make_move_iterator(effects.end()));
        if (!next())
            return false;
        rows_ = MergeRows(records, std::move(rows));
        if (!next())
            return false;
        const EffectNames names(records);
        std::vector<Row> textures;
        SortTextures(records, names, rows_, textures);
        rows_.insert(rows_.end(), std::make_move_iterator(textures.begin()), std::make_move_iterator(textures.end()));
        for (Row& row : rows_) {
            for (std::string& level : row.levels)
                level = WithSeason(level);
            row.heading = WithSeason(row.heading);
            row.title = WithSeason(row.title);
            row.note = WithSeason(row.note);
        }
        LeaveOutMissing();
        return next();
    }

    /// The game names files an install may lack.
    void LeaveOutMissing() {
        const auto missing = [&](i32 id) { return records_->FileOf(id) == kNoIndex; };
        for (Row& row : rows_)
            std::erase_if(row.looks, [&](const Row::Look& look) { return missing(look.id); });
        std::erase_if(rows_, [&](Row& row) {
            if (missing(row.id) && !row.looks.empty())
                row.id = row.looks.front().id;
            return missing(row.id);
        });
    }

    /// `Season 7 crypts` with the name the game has for that season.
    std::string WithSeason(std::string_view name) const {
        constexpr std::string_view kSeason = "Season ";
        const usize end = std::min(name.find_first_not_of("0123456789", kSeason.size()), name.size());
        if (!name.starts_with(kSeason) || end == kSeason.size() || (end < name.size() && name[end] != ' '))
            return std::string(name);
        const std::string_view season =
            records_->SeasonName(static_cast<u32>(std::atoi(std::string(name.substr(kSeason.size(), end)).c_str())));
        return season.empty() ? std::string(name) : std::string(season) + std::string(name.substr(end));
    }

    u32 NumberOf(std::string_view name) {
        if (name.empty())
            return 0;
        const auto [it, fresh] = numbers_.try_emplace(std::string(name), static_cast<u32>(names_.size()));
        if (fresh)
            names_.push_back(&it->first);
        return it->second;
    }
    const std::string& NameOf(u32 number) const {
        static const std::string none;
        return number == 0 ? none : *names_[number];
    }

    void MakeLines() {
        std::array<std::vector<LevelsIn>, 2> in; // The textures are apart.
        std::vector<std::pair<bool, usize>> at;
        at.reserve(rows_.size());
        for (const Row& row : rows_) {
            const bool texture = row.levels[0] == kTextures;
            LevelsIn& levels = (at.emplace_back(texture, in[texture].size()), in[texture].emplace_back());
            for (usize i = 0; i < std::min(row.levels.size(), LevelsIn::kMost); ++i) {
                levels.levels[i] = NumberOf(row.levels[i]);
                if (levels.levels[i] != 0 && IsHeadingAlone(row.levels[i], i))
                    levels.noFolder |= 1u << i;
            }
            if (row.levels[0] == kHidden)
                levels.levels[1] = NumberOf(row.heading);
        }
        const u32 other = NumberOf("Other");
        const std::array<std::vector<LevelsOut>, 2> made = {FoldersOfLevels(in[0], other, RulesOf(false)),
                                                            FoldersOfLevels(in[1], other, RulesOf(true))};
        lines_.reserve(rows_.size());
        for (usize i = 0; i < rows_.size(); ++i) {
            const auto [texture, place] = at[i];
            Line line{&rows_[i], made[texture][place], {}};
            line.note = NoteOf(line);
            lines_.push_back(std::move(line));
        }
    }

    /// What the title, the heading and the folders have not said yet.
    std::string NoteOf(const Line& line) const {
        const Row& row = *line.row;
        std::vector<std::string> said{Fold(row.title), Fold(NameOf(line.in.heading))};
        for (const u32 folder : line.in.folders)
            if (folder != 0)
                said.push_back(Fold(NameOf(folder)));
        std::string note;
        const auto add = [&](std::string_view part) {
            std::string plain = Fold(part);
            if (plain.empty() || std::find(said.begin(), said.end(), plain) != said.end())
                return;
            note += (note.empty() ? "" : ", ") + std::string(part);
            said.push_back(std::move(plain));
        };
        const std::string_view whole = row.note;
        for (usize at = 0; at < whole.size();) {
            const usize end = std::min(whole.find(", ", at), whole.size());
            add(whole.substr(at, end - at));
            at = end + 2;
        }
        if (row.area != Area::None)
            add(row.heading);
        return note;
    }

    /// Rows of one folder that read the same get the part their files' names differ in.
    void TellApart() {
        std::map<std::tuple<std::array<u32, LevelsIn::kMost>, u32, std::string_view, std::string_view>,
                 std::vector<Line*>>
            alike;
        for (Line& line : lines_)
            if (NameOf(line.in.folders[0]) != kHidden)
                alike[{line.in.folders, line.in.heading, line.row->title, line.note}].push_back(&line);
        for (const auto& [key, lines] : alike) {
            if (lines.size() < 2)
                continue;
            std::vector<i32> ids;
            for (const Line* line : lines)
                ids.push_back(line->row->id);
            const std::vector<std::string> parts = PartsOf(ids);
            for (usize i = 0; i < lines.size(); ++i)
                if (!parts[i].empty() && Fold(parts[i]) != Fold(lines[i]->row->title))
                    lines[i]->note += (lines[i]->note.empty() ? "" : ", ") + parts[i];
        }
    }

    /// The words the names of those files differ in; empty where they are too long.
    std::vector<std::string> PartsOf(std::span<const i32> ids) const {
        constexpr usize kLongest = 32;
        std::vector<std::vector<std::string_view>> names;
        for (const i32 id : ids)
            names.push_back(WordsOf(records_->Name(id)));
        const auto differ = [&](auto&& wordOf) {
            return std::any_of(names.begin(), names.end(), [&](const auto& name) {
                return Lower(wordOf(name)) != Lower(wordOf(names.front()));
            });
        };
        usize shortest = names.front().size();
        for (const auto& name : names)
            shortest = std::min(shortest, name.size());
        usize before = 0, after = 0;
        while (before < shortest && !differ([&](const auto& name) { return name[before]; }))
            ++before;
        while (before + after < shortest && !differ([&](const auto& name) { return name[name.size() - 1 - after]; }))
            ++after;
        std::vector<std::string> out, words;
        for (const auto& name : names) {
            words.clear();
            for (usize w = before; w + after < name.size(); ++w) {
                const bool code = name[w].size() < 4 && name[w].back() >= 'A' && name[w].back() <= 'Z';
                words.push_back(code ? std::string(name[w]) : Lower(name[w]));
            }
            std::string part = Join(words);
            out.push_back(part.size() <= kLongest ? std::move(part) : std::string());
        }
        return out;
    }

    // ---- Writing it down

    /// @p english in the viewer's language: one of our names, or a text of the game's.
    std::string_view Known(std::string_view english) const {
        const std::string_view own = game_.words.Name(english);
        return own.data() != english.data() ? own : records_->Local(english);
    }
    /// The same for what is put together of several, `Paladin, male`, by its parts.
    std::string Shown(std::string_view english) const {
        for (const std::string_view between : {std::string_view(), std::string_view(": "), std::string_view(", ")}) {
            if (between.empty()) {
                if (const std::string_view known = Known(english); known.data() != english.data())
                    return std::string(known);
                continue;
            }
            const usize at = english.find(between);
            if (at != std::string_view::npos && at != 0)
                return Shown(english.substr(0, at)) + std::string(between) + Shown(english.substr(at + between.size()));
        }
        return std::string(english);
    }

    u32 FolderOf(const LevelsOut& in) {
        const auto [it, fresh] = folders_.try_emplace(in.folders, 0);
        if (!fresh)
            return it->second;
        u32 folder = 0;
        if (const std::string& top = NameOf(in.folders[0]); top == kHidden) {
            folder = out_.Folder(0, SmartWord::Placeholders, SmartViewBuilder::kLast + 1);
            out_.Mark(folder, StorageFolder::kPlaceholders);
        } else {
            const auto rank = std::find(std::begin(kTops), std::end(kTops), top) - std::begin(kTops);
            folder = out_.Folder(0, Shown(top), static_cast<u32>(rank));
        }
        for (usize i = 1; i < in.folders.size() && in.folders[i] != 0; ++i) {
            const std::string& name = NameOf(in.folders[i]);
            folder = out_.Folder(folder, Shown(name), IsRest(name) ? SmartViewBuilder::kLast : SmartViewBuilder::kByName);
        }
        return it->second = folder;
    }

    void WriteLines() {
        std::map<std::array<u32, LevelsIn::kMost>, std::map<u32, u32>> headings;
        for (const Line& line : lines_)
            headings[line.in.folders].emplace(line.in.heading, 0);
        std::unordered_map<u32, std::string> shown;
        for (auto& [folder, in] : headings) {
            std::vector<u32> order;
            for (const auto& [heading, rank] : in) {
                order.push_back(heading);
                if (!shown.contains(heading))
                    shown.emplace(heading, Shown(NameOf(heading)));
            }
            std::sort(order.begin(), order.end(), [&](u32 a, u32 b) {
                const bool x = IsRest(NameOf(a)), y = IsRest(NameOf(b));
                return x != y ? y : CompareNames(shown.at(a), shown.at(b)) < 0;
            });
            for (u32 i = 0; i < order.size(); ++i)
                in[order[i]] = i;
        }
        std::unordered_set<i32> put;
        for (const Row& row : rows_)
            for (const Row::Look& look : row.looks)
                put.insert(look.id);
        for (const Line& line : lines_) {
            const Row& row = *line.row;
            const std::string title = Shown(row.title);
            std::string words = Join(row.words, "\n");
            const auto add = [&](std::string_view word) {
                words += words.empty() ? "" : "\n";
                words += word;
            };
            if (title != row.title)
                add(row.title);
            // Actors that only repeat the model are no variants, but may be looked for.
            for (const u32 actor : records_->Drawers(row.id))
                if (const i32 id = records_->Actors()[actor].id; !put.contains(id))
                    add(records_->Name(id));
            const u32 at = out_.Row(FolderOf(line.in), title, Shown(line.note),
                                    headings.at(line.in.folders).at(line.in.heading));
            out_.SetHeading(at, shown.at(line.in.heading));
            out_.SetWords(at, words);
            PutFiles(at, row);
        }
    }

    /// The groups of an effect are what the game plays of it: those that are mostly its
    /// own, the one with the most of its systems first. Trails come last, as they only
    /// draw while something moves.
    std::vector<Row::Look> GroupsOf(const Row& row) const {
        std::unordered_set<i32> systems;
        const auto add = [&](i32 id) {
            if (records_->GroupOf(id) == SnoGroup::Particle)
                systems.insert(id);
        };
        add(row.id);
        for (const Row::Look& look : row.looks)
            add(look.id);
        std::map<i32, usize> counts;
        for (const i32 system : systems)
            if (const auto it = groupsOf_.find(system); it != groupsOf_.end())
                for (const i32 group : it->second)
                    ++counts[group];
        std::vector<i32> own;
        for (const auto& [group, count] : counts)
            if (count * 2 >= records_->SystemsOf(group).size())
                own.push_back(group);
        const auto isTrail = [](std::string_view name) { return Lower(name).find("trail") != std::string::npos; };
        std::sort(own.begin(), own.end(), [&](i32 a, i32 b) {
            const std::string_view x = records_->Name(a), y = records_->Name(b);
            return std::tuple(isTrail(x), counts[b], x.size(), x) < std::tuple(isTrail(y), counts[a], y.size(), y);
        });
        std::vector<Row::Look> out;
        if (own.empty())
            return out;
        const std::vector<std::string> parts = PartsOf(own);
        for (usize i = 0; i < own.size(); ++i)
            out.push_back({own[i], own.size() == 1 || parts[i].empty() ? "Whole effect" : "Whole effect: " + parts[i]});
        return out;
    }

    void PutDressed(u32 at, const Row::Dressed& dressed) {
        const u32 actor = records_->FileOf(dressed.actor), piece = records_->FileOf(dressed.piece);
        if (actor != kNoIndex && piece != kNoIndex)
            out_.Put(at, piece, Shown(dressed.label), game_.list.ArchivePath(actor) + '\n' + dressed.outfit);
    }

    void PutFiles(u32 at, const Row& row) {
        for (const Row::Dressed& dressed : row.dressed)
            PutDressed(at, dressed);
        std::vector<Row::Look> looks = row.looks;
        const auto own = std::find_if(looks.begin(), looks.end(), [&](const Row::Look& look) { return look.id == row.id; });
        // A creature is dressed and moves as its actor; the bare model comes last.
        const bool lives = (row.area == Area::Creatures || row.levels[0] == "Classes") && own == looks.end() &&
                           !looks.empty() && records_->GroupOf(looks.front().id) == SnoGroup::Actor;
        if (lives)
            looks.push_back({row.id, "Model"});
        else if (own == looks.end())
            looks.insert(looks.begin(), {row.id, {}});
        else
            std::rotate(looks.begin(), own, own + 1);
        if (row.area == Area::Effects) {
            const std::vector<Row::Look> groups = GroupsOf(row);
            looks.insert(looks.begin(), groups.begin(), groups.end());
        }
        for (const Row::Look& look : looks) {
            const std::string label = Shown(look.label);
            out_.Put(at, records_->FileOf(look.id), label);
            for (const Records::Copy& copy : records_->CopiesOf(look.id))
                out_.Put(at, copy.file,
                         (label.empty() ? "" : label + ", ") + std::string(copy.region.data(), copy.region.size()));
        }
    }

    const SmartGame& game_;
    std::unique_ptr<const Records> records_;
    SmartViewBuilder out_;
    std::unordered_map<i32, std::vector<i32>> groupsOf_; ///< The effect groups that play a system.
    std::vector<Row> rows_;
    std::vector<Line> lines_;
    std::unordered_map<std::string, u32> numbers_;
    std::vector<const std::string*> names_{nullptr}; ///< By number; 0 is none.
    std::map<std::array<u32, LevelsIn::kMost>, u32> folders_; ///< In out_.
};

} // namespace

StorageViewPtr SmartViewOfDiablo4(const SmartGame& game) {
    return Reader(game).Run();
}

} // namespace whiteout::flakes::io

#endif // WDX_ENABLE_D4

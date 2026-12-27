#if WDX_ENABLE_M2

// World of Warcraft: its parts (smart/wow/) say what each model is, and this makes
// one tree of it. The rules of the folders are folder_levels.h's.

#include "io/smart/folder_levels.h"
#include "io/smart/smart_games.h"
#include "io/smart/smart_view_builder.h"
#include "io/smart/wow/word_cutter.h"
#include "io/smart/wow/wow_part.h"

#include "io/name_filter.h" // LowerAscii
#include "io/progress.h"
#include "io/storage/casc_registry.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::io {

namespace {

using namespace wow::smart;

constexpr std::string_view kUnnamed = "Unnamed files", kHidden = "Placeholders";
/// The top folders, in the order the user meets them.
constexpr std::string_view kTops[] = {
    "Creatures",
    "Characters",
    "Mounts",
    "Battle pets",
    "Bosses",
    "Items",
    "Player housing",
    "World objects",
    "Buildings",
    "Zones and cities",
    "Dungeons and raids",
    "Arenas and battlegrounds",
    "Peoples and factions",
    "Holidays and activities",
    "Class spells",
    "Spell effects",
    "Skies",
    "Interface",
    kUnnamed,
};

/// @p text without what two spellings of one name differ in.
std::string Plain(std::string_view text) {
    std::string out;
    for (const char each : text)
        if (const char c = static_cast<char>(LowerAscii(each));
            (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || static_cast<u8>(c) >= 0x80)
            out.push_back(c);
    return out;
}

bool IsRest(std::string_view english) {
    return english == "Other" || english.starts_with("Other ") || english == "Costumes and other";
}

class Reader {
public:
    explicit Reader(const SmartGame& game)
        : game_(game), models_(game.list), tables_([&](const char* path, u32 id) { return Read(path, id); }),
          names_(game.words, tables_), out_(game.list, game.words) {
        for (u32 e = 0; e < wow::smart::kExpansions; ++e)
            expansions_.emplace(names_.Own(ExpansionName(e)), e);
    }

    StorageViewPtr Run() {
        if (models_.All().empty())
            return nullptr;
        struct Step {
            void (*sort)(Part&);
            const char* title;
            u64 cost;
        };
        static constexpr Step kSteps[] = {
            {SortItems, "Sorting items", 2},
            {SortCreatures, "Sorting creatures", 2},
            {SortWorld, "Sorting world objects", 4},
            {SortEffects, "Sorting effects", 4},
        };
        constexpr u64 kWriting = 2;
        u64 all = kWriting;
        for (const Step& step : kSteps)
            all += step.cost;
        game_.progress.Begin("Sorting models", all);
        journal_.Load(tables_);
        for (const Step& step : kSteps) {
            ProgressMonitor progress = game_.progress.Split(step.cost);
            progress.Begin(step.title, 1);
            Part part{models_, tables_, journal_, names_, rows_, progress};
            step.sort(part);
            if (progress.Cancelled())
                return nullptr;
        }
        AddLeft();
        LeaveOutHidden();
        MakeLines();
        TellApart();
        WriteLines();
        AddTextures();
        return out_.Finish(/*lift=*/false);
    }

private:
    /// A row in its folder.
    struct Line {
        const Row* row = nullptr;
        LevelsOut in;
        std::string title, note;
    };

    std::optional<std::vector<u8>> Read(const char* path, u32 id) const {
        const auto& storage = game_.casc.Storage();
        auto bytes = storage.readFile(std::string(path));
        return bytes && !bytes->empty() ? std::move(bytes) : storage.readFile(static_cast<i32>(id));
    }

    /// Nothing the storage lists may be missing.
    void AddLeft() {
        const NameId unnamed = names_.Own(kUnnamed);
        for (const Model& model : models_.All())
            if (!rows_.Has(model.file))
                rows_.Put({unnamed}, 0, model.path, model.Stem(), {}, model.file);
    }

    /// A model one part hides is not shown by another.
    void LeaveOutHidden() {
        const NameId hidden = names_.Own(kHidden);
        std::unordered_set<u32> files;
        for (const Row& row : rows_.All())
            if (row.levels[0] == hidden)
                files.insert(row.looks.front().file);
        std::erase_if(rows_.All(), [&](const Row& row) {
            return row.levels[0] != hidden && files.contains(row.looks.front().file);
        });
    }

    void MakeLines() {
        std::vector<LevelsIn> in;
        in.reserve(rows_.All().size());
        static_assert(LevelsIn::kMost >= Row::kLevels);
        for (const Row& row : rows_.All()) {
            LevelsIn& levels = in.emplace_back();
            std::copy(row.levels.begin(), row.levels.end(), levels.levels.begin());
            levels.soft = row.heading;
        }
        // The models of the races are heavy, so the folders of people hold fewer rows
        // than others and go a level deeper.
        LevelRules people;
        people.deepest = 4;
        people.smallest = 8;
        people.whole = 40;
        const NameId characters = names_.Own("Characters");
        const auto isPerson = [&](const LevelsIn& row) { return row.levels[0] == characters; };
        std::vector<LevelsOut> made = FoldersOfLevels(in, names_.Own("Other"));
        std::vector<LevelsIn> persons;
        std::copy_if(in.begin(), in.end(), std::back_inserter(persons), isPerson);
        const std::vector<LevelsOut> madePersons = FoldersOfLevels(persons, names_.Own("Other"), people);
        for (usize i = 0, person = 0; i < in.size(); ++i)
            if (isPerson(in[i]))
                made[i] = madePersons[person++];
        lines_.reserve(made.size());
        for (usize i = 0; i < made.size(); ++i) {
            const Row& row = rows_.All()[i];
            Line line{&row, made[i], row.title, {}};
            line.note = NoteOf(line);
            lines_.push_back(std::move(line));
        }
    }

    /// What the title, the heading and the folders have not said yet.
    std::string NoteOf(const Line& line) {
        std::vector<std::string_view> said;
        for (const u32 folder : line.in.folders)
            if (folder != 0)
                said.push_back(PlainName(folder));
        if (line.in.heading != 0)
            said.push_back(PlainName(line.in.heading));
        const std::string title = Plain(line.title);
        said.push_back(title);
        std::vector<std::string> parts;
        std::string note;
        const auto add = [&](std::string_view part) {
            std::string plain = Plain(part);
            if (plain.empty() || std::find(said.begin(), said.end(), plain) != said.end() ||
                std::find(parts.begin(), parts.end(), plain) != parts.end())
                return;
            if (!note.empty())
                note += ", ";
            note += part;
            parts.push_back(std::move(plain));
        };
        const std::string_view whole = line.row->note;
        // `Ara-Kara, City of Echoes` is one name.
        if (std::find(said.begin(), said.end(), Plain(whole)) == said.end())
            for (usize at = 0; at < whole.size();) {
                const usize end = std::min(whole.find(", ", at), whole.size());
                add(whole.substr(at, end - at));
                at = end + 2;
            }
        // An expansion is only worth it where the others of the folder have theirs above them.
        if (line.in.lost != 0 && (line.in.heading != 0 || !expansions_.contains(line.in.lost)))
            add(names_.View(line.in.lost));
        return note;
    }

    const std::string& PlainName(NameId id) {
        const auto [it, fresh] = plain_.try_emplace(id);
        if (fresh)
            it->second = Plain(names_.View(id));
        return it->second;
    }

    /// Rows of one folder that read the same get the part their files' names differ in.
    void TellApart() {
        std::map<std::tuple<std::array<u32, LevelsIn::kMost>, u32, std::string_view, std::string_view>,
                 std::vector<u32>>
            alike;
        for (u32 i = 0; i < lines_.size(); ++i)
            alike[{lines_[i].in.folders, lines_[i].in.heading, lines_[i].row->title, lines_[i].note}].push_back(i);
        std::unordered_map<u32, const Model*> modelOf;
        for (const Model& model : models_.All())
            modelOf.emplace(model.file, &model);
        for (const auto& [key, rows] : alike) {
            if (rows.size() < 2)
                continue;
            std::vector<std::vector<std::string_view>> stems;
            for (const u32 i : rows)
                stems.push_back(RunsOf(modelOf.at(lines_[i].row->looks.front().file)->Stem()));
            const auto same = [&](auto&& wordOf) {
                usize count = 0;
                const auto differs = [&](const std::vector<std::string_view>& stem) {
                    return count >= stem.size() || wordOf(stem, count) != wordOf(stems.front(), count);
                };
                while (count < stems.front().size() && std::none_of(stems.begin(), stems.end(), differs))
                    ++count;
                return count;
            };
            const usize before = same([](const auto& stem, usize i) { return stem[i]; });
            const usize after = same([](const auto& stem, usize i) { return stem[stem.size() - 1 - i]; });
            for (usize r = 0; r < rows.size(); ++r) {
                std::string part;
                for (usize i = before; i + after < stems[r].size(); ++i) {
                    if (!part.empty())
                        part += ' ';
                    part += stems[r][i];
                }
                constexpr usize kLongest = 28;
                std::string& title = lines_[rows[r]].title;
                if (!part.empty() && part.size() <= kLongest && Plain(part) != Plain(title))
                    title += ", " + part;
            }
        }
    }

    // ---- Writing it down

    u32 RankOfFolder(NameId name) const {
        if (const auto expansion = expansions_.find(name); expansion != expansions_.end())
            return SmartViewBuilder::kByName - wow::smart::kExpansions + expansion->second;
        return IsRest(names_.English(name)) ? SmartViewBuilder::kLast : SmartViewBuilder::kByName;
    }

    u32 FolderOf(const LevelsOut& in) {
        const auto [it, fresh] = folders_.try_emplace(in.folders, 0);
        if (!fresh)
            return it->second;
        u32 folder = 0;
        if (in.folders[0] == names_.Own(kHidden)) {
            folder = out_.Folder(0, SmartWord::Placeholders, SmartViewBuilder::kLast + 1);
            out_.Mark(folder, StorageFolder::kPlaceholders);
        } else {
            const auto top = std::find(std::begin(kTops), std::end(kTops), names_.English(in.folders[0]));
            folder = out_.Folder(0, names_.View(in.folders[0]), static_cast<u32>(top - std::begin(kTops)));
        }
        for (usize i = 1; i < in.folders.size() && in.folders[i] != 0; ++i)
            folder = out_.Folder(folder, names_.View(in.folders[i]), RankOfFolder(in.folders[i]));
        return it->second = folder;
    }

    /// Where a heading comes in its folder, before its name.
    std::pair<u32, u32> RankOfHeading(NameId heading) const {
        const std::string_view english = names_.English(heading);
        if (const auto expansion = expansions_.find(heading); expansion != expansions_.end())
            return {1, expansion->second};
        return {english == "Bosses"              ? 0u
                : english == "Other"             ? 5u
                : english == "Spell effects"     ? 4u
                : english.starts_with("Other ")  ? 3u
                                                 : 2u,
                0};
    }

    void WriteLines() {
        std::map<std::array<u32, LevelsIn::kMost>, std::vector<NameId>> headings;
        for (const Line& line : lines_)
            if (std::vector<NameId>& in = headings[line.in.folders];
                line.in.heading != 0 && std::find(in.begin(), in.end(), line.in.heading) == in.end())
                in.push_back(line.in.heading);
        for (auto& [folder, in] : headings)
            std::sort(in.begin(), in.end(), [&](NameId a, NameId b) {
                const auto x = RankOfHeading(a), y = RankOfHeading(b);
                return x != y ? x < y : CompareNames(names_.View(a), names_.View(b)) < 0;
            });
        for (const Line& line : lines_) {
            const std::vector<NameId>& in = headings.at(line.in.folders);
            const u32 rank = static_cast<u32>(std::find(in.begin(), in.end(), line.in.heading) - in.begin());
            const u32 row = out_.Row(FolderOf(line.in), line.title, line.note, rank);
            out_.SetHeading(row, names_.View(line.in.heading));
            out_.SetWords(row, line.row->words);
            for (const Row::Look& look : line.row->looks)
                out_.Put(row, look.file, look.name);
        }
    }

    /// In the storage's own folders: they are only seen when asked for.
    void AddTextures() {
        const StorageList& list = game_.list;
        const u32 top = out_.Folder(0, SmartWord::Textures, SmartViewBuilder::kLast);
        std::vector<u32> made(list.raw.folders.size(), top);
        for (u32 f = 0; f < list.raw.folders.size(); ++f) {
            const StorageFolder& in = list.raw.folders[f];
            if (f != 0)
                made[f] = out_.Folder(made[in.parent], list.raw.FolderName(f));
            for (u32 file = in.firstItem; file < in.firstItem + in.itemCount; ++file)
                if (const BrowseType type = list.files[file].Type(); type != BrowseType::M2 && type != BrowseType::Wmo)
                    out_.Add(made[f], file);
        }
    }

    const SmartGame& game_;
    Models models_;
    ClientTables tables_;
    Names names_;
    Journal journal_;
    Rows rows_;
    SmartViewBuilder out_;
    std::vector<Line> lines_;
    std::unordered_map<NameId, u32> expansions_;
    std::unordered_map<NameId, std::string> plain_;
    std::map<std::array<u32, LevelsIn::kMost>, u32> folders_; ///< In out_.
};

} // namespace

StorageViewPtr SmartViewOfWow(const SmartGame& game) {
    return Reader(game).Run();
}

} // namespace whiteout::flakes::io

#endif // WDX_ENABLE_M2

#if WDX_ENABLE_D2R

// Diablo II Resurrected: its parts (smart/d2r/) say what each file is, and this makes
// one tree of it. The rules of the folders are folder_levels.h's. All names are English
// up to where they are written down; there they are put into the user's language.

#include "io/smart/d2r/d2r_part.h"
#include "io/smart/folder_levels.h"
#include "io/smart/smart_games.h"
#include "io/smart/smart_view_builder.h"

#include "io/progress.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::io {

namespace {

using namespace d2r::smart;

/// The top folders, in the order the user meets them.
constexpr std::string_view kTops[] = {
    "Monsters", "Bosses",  "Characters", "Classes", kAllies,  "Items",   kObjects, kBuildings,
    kNature,    "Acts",    kSkills,      kEffects,  "Menus and character screens", "Terrain", kTextures,
};
/// Names with an order of their own, whatever they are called in the user's language.
constexpr std::string_view kOrdered[] = {"Act I",       "Act II",       "Act III",     "Act IV",     "Act V",
                                         "Light armor", "Medium armor", "Heavy armor", "Every armor"};
constexpr std::string_view kNoteBreak = " \xC2\xB7 ";

bool IsRest(std::string_view name) {
    return name == "Other" || name.starts_with("Other ");
}
u32 RankOf(std::string_view name) {
    const auto at = std::find(std::begin(kOrdered), std::end(kOrdered), name);
    return IsRest(name)               ? SmartViewBuilder::kLast
           : at != std::end(kOrdered) ? static_cast<u32>(at - std::begin(kOrdered))
                                      : SmartViewBuilder::kByName;
}

/// What is left over is good for a heading alone; but the great folders have a part for
/// their rest as for any other.
bool IsHeadingAlone(std::string_view name, usize level) {
    if (level < 3 && (name == "Other items" || name == "Other objects" || name == "Other monsters"))
        return false;
    return IsRest(name) || name == "Shared" || name.starts_with("Shared ") || name == "Anywhere" || name == "Every armor";
}

class Reader {
public:
    explicit Reader(const SmartGame& game) : game_(game), out_(game.list, game.words) {}

    StorageViewPtr Run() {
        ProgressMonitor& m = game_.progress;
        m.Begin("Sorting models", 10);
        {
            ProgressMonitor step = m.Split(7);
            records_ = Records::Read(game_, step);
        }
        if (!records_ || !Sort(m.Split(3)))
            return nullptr;
        MakeLines();
        for (Line& line : lines_)
            line.note = NoteOf(line);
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
        progress.Begin("Sorting models", 4);
        const auto next = [&] {
            progress.Worked();
            return !progress.Cancelled();
        };
        Units units = SortUnits(records);
        const std::vector<Skill> skills = SkillsOf(records, units);
        std::vector<Row> objects = SortObjects(records), items = SortItems(records);
        if (!next())
            return false;
        std::vector<Row> effects = SortEffects(records, units, skills, objects);
        NameSummons(units, skills);
        if (!next())
            return false;
        std::vector<Row> world = SortWorld(records), ground = SortGround(records);
        if (!next())
            return false;
        const UnitPlaces places = PlacesOf(units, objects, items);
        std::vector<Row> textures = SortTextures(records, places);
        for (std::vector<Row>* rows : {&effects, &textures})
            for (Row& row : *rows)
                row.title = WithoutMakers(row.title);

        for (UnitRow& unit : units.rows)
            rows_.push_back(std::move(unit.row));
        for (std::vector<Row>* rows : {&objects, &items, &effects, &world, &ground})
            rows_.insert(rows_.end(), std::make_move_iterator(rows->begin()), std::make_move_iterator(rows->end()));
        JoinAlike();
        rows_.insert(rows_.end(), std::make_move_iterator(textures.begin()), std::make_move_iterator(textures.end()));
        for (Row& row : rows_)
            OpenWhatDraws(row);
        return next();
    }

    /// What a skill calls is named as the skill.
    static void NameSummons(Units& units, std::span<const Skill> skills) {
        constexpr std::string_view kSummon = "Summon ";
        for (const Skill& skill : skills)
            for (UnitRow& unit : units.rows) {
                // Those two stand for several skills each.
                if (skill.summons.empty() || unit.unit != skill.summons || unit.row.levels[0] != kAllies ||
                    unit.unit.find("golem") != std::string::npos || unit.unit == "spiritofbarbs" || unit.unit == "hydra1")
                    continue;
                AddNew(unit.row.words, unit.row.title);
                AddNew(unit.row.words, skill.name);
                unit.row.title = skill.name.starts_with(kSummon) ? skill.name.substr(kSummon.size()) : skill.name;
            }
    }

    UnitPlaces PlacesOf(const Units& units, std::span<const Row> objects, std::span<const Row> items) const {
        UnitPlaces out;
        const auto add = [&](std::string_view kind, u32 file, const Row& row) {
            if (records_->Path(file).ends_with(".json"))
                out.at.insert_or_assign(
                    std::string(kind) + '/' + std::string(Without(records_->FileName(file), ".json")),
                    UnitPlaces::Place{row.levels, row.title});
        };
        for (const UnitRow& unit : units.rows)
            add("character", unit.row.file, unit.row);
        for (const Row& row : objects) {
            add("objects", row.file, row);
            for (const Row::Look& look : row.looks)
                add("objects", look.file, row);
        }
        for (const Row& row : items) {
            add("items", row.file, row);
            if (const auto path = records_->Folders(row.file); path.back().ends_with(".json"))
                out.at.try_emplace("items/" + std::string(path[3]) + '/' + std::string(path[4]),
                                   UnitPlaces::Place{row.levels, {}});
        }
        return out;
    }

    std::string WithoutMakers(std::string_view title) const {
        std::vector<std::string_view> words = SplitAt(title, " ");
        std::erase_if(words, [&](std::string_view word) { return records_->IsMaker(Lower(word)); });
        return words.empty() ? "Test" : Capital(Join(words));
    }

    /// Rows of one title in one place are one, the others its variants.
    void JoinAlike() {
        std::map<std::pair<Strings, std::string>, usize> at;
        std::vector<std::vector<Row*>> groups;
        for (Row& row : rows_) {
            const auto [it, fresh] = at.try_emplace({row.levels, Lower(row.title)}, groups.size());
            if (fresh)
                groups.emplace_back();
            groups[it->second].push_back(&row);
        }
        std::vector<Row> out;
        out.reserve(groups.size());
        for (std::vector<Row*>& group : groups) {
            // Of effects the plainest opens: `axe` before `axe_hex_bane`.
            if (group.front()->area == Row::Area::Effects)
                std::stable_sort(group.begin(), group.end(), [&](const Row* a, const Row* b) {
                    const auto order = [&](const Row* row) {
                        const std::string_view path = records_->Path(row->file);
                        return std::tuple(!path.ends_with(".json"), path.size(), path);
                    };
                    return order(a) < order(b);
                });
            Row& row = out.emplace_back(std::move(*group.front()));
            for (usize i = 1; i < group.size(); ++i) {
                const Row& other = *group[i];
                row.looks.push_back({other.file, other.tag.empty() ? PlainName(records_->FileName(other.file)) : other.tag});
                row.looks.insert(row.looks.end(), other.looks.begin(), other.looks.end());
                for (const std::string& word : other.words)
                    AddNew(row.words, word);
            }
        }
        rows_ = std::move(out);
    }

    bool IsUnit(u32 file) const {
        return records_->Path(file).ends_with(".json");
    }

    /// What to open for @p file: a unit of one effect is no more than the effect, which
    /// plays again and again when opened by itself. kNoIndex for a unit that draws nothing.
    u32 Shows(u32 file) const {
        if (!IsUnit(file))
            return file;
        const std::span<const u32> drawn = records_->DrawnBy(file);
        if (drawn.empty())
            return kNoIndex;
        return drawn.size() == 1 && records_->Path(drawn[0]).ends_with(".particles") ? drawn[0] : file;
    }

    /// Let @p row open something to look at. A unit file that is not opened for its own
    /// sake stays its last variant.
    void OpenWhatDraws(Row& row) const {
        row.label = FirstLabel(row);
        std::vector<Row::Look> units;
        if (Shows(row.file) == kNoIndex) {
            const auto seen = std::find_if(row.looks.begin(), row.looks.end(),
                                           [&](const Row::Look& look) { return Shows(look.file) != kNoIndex; });
            if (seen == row.looks.end())
                return;
            units.push_back({row.file, "Unit file"});
            row.file = seen->file;
            row.label = seen->label;
        }
        const auto open = [&](u32& file, const std::string& label) {
            const u32 shown = Shows(file);
            if (shown == file || shown == kNoIndex)
                return;
            units.push_back({file, label.empty() ? "Unit file" : label + ", unit file"});
            file = shown;
        };
        open(row.file, units.empty() ? std::string() : row.label);
        for (Row::Look& look : row.looks)
            open(look.file, look.label);
        row.looks.insert(row.looks.end(), std::make_move_iterator(units.begin()), std::make_move_iterator(units.end()));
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
        for (const Row& row : rows_) {
            const bool hidden = row.levels[0] == kHidden;
            LevelsIn& levels = in[row.levels[0] == kTextures].emplace_back();
            for (usize i = 0; i < std::min(row.levels.size(), LevelsIn::kMost); ++i) {
                levels.levels[i] = NumberOf(row.levels[i]);
                if (levels.levels[i] != 0 && i != 0 && (hidden || IsHeadingAlone(row.levels[i], i)))
                    levels.noFolder |= 1u << i;
            }
        }
        const u32 other = NumberOf("Other");
        const std::array<std::vector<LevelsOut>, 2> made = {FoldersOfLevels(in[0], other, FourLevelRules(false)),
                                                            FoldersOfLevels(in[1], other, FourLevelRules(true))};
        std::array<usize, 2> at{};
        lines_.reserve(rows_.size());
        for (const Row& row : rows_) {
            const bool texture = row.levels[0] == kTextures;
            lines_.push_back({&row, made[texture][at[texture]++], {}});
        }
    }

    /// The names @p line stands under.
    std::vector<std::string_view> Above(const Line& line) const {
        std::vector<std::string_view> out;
        for (const u32 folder : line.in.folders)
            if (folder != 0)
                out.push_back(NameOf(folder));
        if (line.in.heading != 0)
            out.push_back(NameOf(line.in.heading));
        return out;
    }

    /// What the title, the heading and the folders have not said yet.
    std::string NoteOf(const Line& line) const {
        const Row& row = *line.row;
        if (row.area == Row::Area::Units)
            return row.note;
        const std::vector<std::string_view> above = Above(line);
        std::string whole = row.note;
        if (row.area == Row::Area::Effects && (row.levels[0] == kSkills || row.levels[0] == kEffects))
            // Whose it is, when no folder and no heading says it.
            if (const auto owner = std::find_if(row.levels.rbegin(), row.levels.rend(),
                                                [](const std::string& level) { return !level.empty(); });
                std::find(above.begin(), above.end(), *owner) == above.end() && !owner->starts_with("Other") &&
                Fold(row.title).find(Fold(*owner)) == std::string::npos)
                whole = *owner + (whole.empty() ? "" : ", ") + Lower(whole);

        std::vector<std::string> said{Fold(row.title)};
        for (const std::string_view name : above)
            said.push_back(Fold(name));
        std::string note;
        for (usize at = 0; at < whole.size();) {
            const usize end = std::min(whole.find(", ", at), whole.size());
            const std::string part = whole.substr(at, end - at);
            at = end + 2;
            if (std::string plain = Fold(part); !plain.empty() && std::find(said.begin(), said.end(), plain) == said.end()) {
                note += (note.empty() ? "" : ", ") + part;
                said.push_back(std::move(plain));
            }
        }
        return note;
    }

    /// Rows of one list that read the same get in their note what they differ in: the
    /// heading that was too small, the place, then what is left of their files' names.
    void TellApart() {
        const auto lost = [&](const Line& line) { return NameOf(line.in.lost); };
        const auto place = [&](const Line& line) {
            const std::vector<std::string_view> above = Above(line);
            const auto unsaid = [&](std::string_view name) {
                return std::find(above.begin(), above.end(), name) == above.end() ? name : std::string_view();
            };
            return InOneLine({unsaid(line.row->place), unsaid(line.row->act)});
        };
        const auto unsaidWords = [&](const Line& line, Strings all) {
            std::string said = Fold(line.row->title);
            for (const std::string_view name : Above(line))
                said += ' ' + Fold(name);
            std::erase_if(all, [&](const std::string& word) {
                return IsSilentInEffects(word) || word == "act" || word == "exp" ||
                       (word.size() > 1 && said.find(word) != std::string::npos);
            });
            return Speak(all);
        };
        const auto words = [&](const Line& line) {
            return line.row->area == Row::Area::Textures
                       ? std::string()
                       : unsaidWords(line, WordsOf(records_->FileName(line.row->file)));
        };
        // The textures of a thing are numbered, and all their names begin with its own.
        const auto textureWords = [&](const Line& line) {
            return line.row->area == Row::Area::Textures ? unsaidWords(line, Runs(line.row->words.front()))
                                                         : std::string();
        };
        const auto numbers = [&](const Line& line) {
            return Label(Numbers(Replaced(records_->FileName(line.row->file), "_lod0", "")));
        };
        const auto folder = [&](const Line& line) {
            const std::vector<std::string_view> path = records_->Folders(line.row->file);
            const std::string_view last = path[path.size() - 2];
            return Speak(Runs(last.starts_with("texture") ? path[path.size() - 3] : last, true));
        };
        const auto file = [&](const Line& line) {
            const std::string_view name = records_->FileName(line.row->file);
            return std::string(name.substr(0, name.rfind('.')));
        };
        TellApartBy(lost);
        TellApartBy(place);
        TellApartBy(words);
        TellApartBy(numbers);
        TellApartBy(textureWords);
        TellApartBy(folder);
        TellApartBy(file);
    }

    template <typename Part>
    void TellApartBy(const Part& partOf) {
        std::map<std::tuple<std::array<u32, LevelsIn::kMost>, u32, std::string, std::string>, std::vector<Line*>> alike;
        for (Line& line : lines_)
            alike[{line.in.folders, line.in.heading, Lower(line.row->title), line.note}].push_back(&line);
        for (const auto& [key, lines] : alike) {
            if (lines.size() < 2)
                continue;
            Strings parts;
            for (const Line* line : lines)
                parts.push_back(partOf(*line));
            if (std::all_of(parts.begin(), parts.end(), [&](const std::string& part) { return part == parts[0]; }))
                continue;
            for (usize i = 0; i < lines.size(); ++i) {
                std::string& note = lines[i]->note;
                if (!parts[i].empty() && Lower(note).find(Lower(parts[i])) == std::string::npos &&
                    Fold(parts[i]) != Fold(lines[i]->row->title))
                    note += (note.empty() ? "" : std::string(kNoteBreak)) + parts[i];
            }
        }
    }

    // ---- Writing it down

    /// @p english in the user's language: one of our names, or a text of the game's.
    std::string_view Known(std::string_view english) const {
        const std::string_view own = game_.words.Name(english);
        return own.data() != english.data() ? own : records_->Local(english);
    }
    /// The same for several names in one, `Kurast, Act III`.
    /// @param whole Only if all of them are known: half a title in English reads badly.
    std::string Shown(std::string_view english, bool whole = false) const {
        return InParts(english, whole, [&](std::string_view part) { return std::string(Known(part)); });
    }
    template <typename Say>
    std::string InParts(std::string_view english, bool whole, const Say& say) const {
        const std::string_view known = Known(english);
        if (known.data() != english.data())
            return std::string(known);
        std::string out;
        bool all = true;
        for (std::string_view rest = english; !rest.empty();) {
            usize end = rest.size();
            std::string_view between;
            for (const std::string_view each : {kNoteBreak, std::string_view(": "), std::string_view(", ")})
                if (const usize at = rest.find(each); at < end) {
                    end = at;
                    between = each;
                }
            const std::string_view part = rest.substr(0, end);
            const std::string its = say(part);
            all = all && its != part;
            out += its;
            out += between;
            rest.remove_prefix(end + between.size());
        }
        return whole && !all ? std::string(english) : out;
    }

    /// A variant's label. Its parts are made of words, so `2 left` is put over word by
    /// word where all of them are known.
    std::string ShownLabel(std::string_view english) const {
        return InParts(english, false, [&](std::string_view part) { return InWords(part); });
    }
    std::string InWords(std::string_view english) const {
        const std::vector<std::string_view> words = SplitAt(english, " ");
        std::string out;
        for (usize i = 0; i < words.size();) {
            std::string its;
            // The longest name that begins here, large or small.
            for (usize end = words.size(); end > i && its.empty(); --end) {
                const std::string name = Join(std::span(words).subspan(i, end - i), " ");
                if (IsDigits(name) || name.size() == 1)
                    its = name;
                for (const std::string& each : {name, Lower(name), Capital(name)})
                    if (const std::string_view own = game_.words.Name(each); its.empty() && own != each)
                        its = own;
                if (!its.empty()) {
                    out += (out.empty() ? "" : " ") + its;
                    i = end;
                }
            }
            if (its.empty())
                return std::string(english);
        }
        return english.starts_with(Capital(english)) ? Capital(out) : out;
    }

    u32 FolderOf(const LevelsOut& in) {
        const auto [it, fresh] = folders_.try_emplace(in.folders, 0);
        if (!fresh)
            return it->second;
        const std::string& top = NameOf(in.folders[0]);
        if (top == kHidden) {
            it->second = out_.Folder(0, SmartWord::Placeholders, SmartViewBuilder::kLast + 1);
            out_.Mark(it->second, StorageFolder::kPlaceholders);
            return it->second;
        }
        const auto rank = std::find(std::begin(kTops), std::end(kTops), top) - std::begin(kTops);
        u32 folder = out_.Folder(0, Shown(top), static_cast<u32>(rank));
        for (usize i = 1; i < in.folders.size() && in.folders[i] != 0; ++i)
            folder = out_.Folder(folder, Shown(NameOf(in.folders[i])), RankOf(NameOf(in.folders[i])));
        return it->second = folder;
    }

    void WriteLines() {
        std::map<std::array<u32, LevelsIn::kMost>, std::map<u32, u32>> headings;
        std::unordered_map<u32, std::string> shown;
        for (const Line& line : lines_) {
            headings[line.in.folders].emplace(line.in.heading, 0);
            if (!shown.contains(line.in.heading))
                shown.emplace(line.in.heading, Shown(NameOf(line.in.heading)));
        }
        for (auto& [folder, in] : headings) {
            std::vector<u32> order;
            for (const auto& [heading, rank] : in)
                order.push_back(heading);
            std::sort(order.begin(), order.end(), [&](u32 a, u32 b) {
                const u32 x = RankOf(NameOf(a)), y = RankOf(NameOf(b));
                return x != y ? x < y : CompareNames(shown.at(a), shown.at(b)) < 0;
            });
            for (u32 i = 0; i < order.size(); ++i)
                in[order[i]] = i;
        }
        for (const Line& line : lines_) {
            const Row& row = *line.row;
            const std::string title = Shown(row.title, /*whole=*/true);
            const u32 at = out_.Row(FolderOf(line.in), title, Shown(line.note),
                                    headings.at(line.in.folders).at(line.in.heading));
            out_.SetHeading(at, shown.at(line.in.heading));
            Strings words;
            for (const std::string& word : row.words)
                if (word != title && !records_->IsMaker(Lower(word)))
                    AddNew(words, word);
            if (title != row.title)
                AddNew(words, row.title);
            out_.SetWords(at, Join(words, "\n"));
            PutFiles(at, row);
        }
    }

    /// What the file a row opens is among the others.
    std::string FirstLabel(const Row& row) const {
        if (!IsUnit(row.file))
            return row.tag.empty() && !row.looks.empty() ? "First" : row.tag;
        const bool several =
            std::any_of(row.looks.begin(), row.looks.end(), [&](const Row::Look& look) { return IsUnit(look.file); });
        if (several && !row.tag.empty())
            return row.tag;
        return row.area == Row::Area::Effects ? "Whole effect" : "Whole";
    }

    void PutFiles(u32 at, const Row& row) {
        std::unordered_set<u32> put{row.file};
        out_.Put(at, records_->ListFile(row.file), ShownLabel(row.label));
        for (const Row::Look& look : row.looks)
            if (put.insert(look.file).second)
                out_.Put(at, records_->ListFile(look.file), ShownLabel(look.label));
    }

    const SmartGame& game_;
    std::unique_ptr<const Records> records_;
    SmartViewBuilder out_;
    std::vector<Row> rows_;
    std::vector<Line> lines_;
    std::unordered_map<std::string, u32> numbers_;
    std::vector<const std::string*> names_{nullptr}; ///< By number; 0 is none.
    std::map<std::array<u32, LevelsIn::kMost>, u32> folders_; ///< In out_.
};

} // namespace

StorageViewPtr SmartViewOfDiablo2(const SmartGame& game) {
    return Reader(game).Run();
}

} // namespace whiteout::flakes::io

#endif // WDX_ENABLE_D2R

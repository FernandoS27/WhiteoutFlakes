#if WDX_ENABLE_D4

// Particle systems and the models they draw. A row is one effect: the systems whose
// names say the same thing and do the same, `lilith_p2_swipe_glow` and
// `lilith_p2_swipe_core`. A model goes where the systems that draw it are; one that
// is a piece of the world, a weapon or a person is handed on to its own area.

#include "io/smart/d4/d4_part.h"
#include "io/smart/d4/effects_models.h"
#include "io/smart/d4/effects_rules.h"
#include "io/smart/name_pattern.h"

#include <algorithm>
#include <iterator>
#include <optional>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace whiteout::flakes::io::d4::smart {

namespace {

constexpr u32 kNone = 0xFFFFFFFFu;
constexpr char kSeparator = '\x1F';

/// An effect of fewer files joins the one that says a word less.
constexpr usize kFewest = 3;
/// Of a row with more that differ, those that begin alike get their own.
constexpr usize kTooMany = 30;

struct PieceRank {
    std::string_view word;
    f32 rank;
};
/// Which piece shows most of an effect: the row opens the first.
constexpr PieceRank kPieceRanks[] = {
    {"parent", 0}, {"core", 1}, {"main", 1}, {"mesh", 2}, {"flame", 2}, {"fire", 2}, {"beam", 2}, {"burst", 3},
    {"energy", 3}, {"volume", 4}, {"smoke", 4}, {"glow", 5}, {"embers", 5}, {"motes", 6}, {"sparks", 6}, {"dust", 6},
    {"debris", 6}, {"flash", 7}, {"flare", 7}, {"light", 7}, {"decal", 8}, {"blur", 9}, {"distortion", 9},
    {"distort", 9}, {"clutter", 10},
};

/// A file and what its name says of the effect it is part of.
struct Entry {
    i32 id = -1;
    std::string_view name;
    bool isModel = false;
    EffectPlace place;
    std::string path;      ///< The words of the stem, each behind a separator.
    std::vector<u32> ends; ///< Where the first so many words end in it.
    std::string group;     ///< Files of one group can share a row.

    std::string_view Begin(usize words) const {
        return std::string_view(path).substr(0, ends[words]);
    }
    usize Depth() const {
        return ends.size() - 1;
    }
    /// @brief Word @p at of the stem; it can be several.
    std::string_view Word(usize at) const {
        return std::string_view(path).substr(ends[at] + 1, ends[at + 1] - ends[at] - 1);
    }
};

struct Member {
    u32 item = kNone;
    u32 depth = 0;      ///< How many words of its stem are the row's.
    bool added = false; ///< A model that came with its system: its own words say little.
};

struct EffectRow {
    u32 like = kNone; ///< An item whose first words are its stem.
    u32 depth = 0;
    std::optional<std::string> heading;
    std::string title;
    bool isOneOfMany = false; ///< Its thing has other rows, too.
    std::vector<Member> members;
};

std::string LevelsKey(const EffectLevels& levels) {
    std::string out;
    for (const std::string_view level : {levels.top, levels.middle, levels.last}) {
        out += level;
        out += kSeparator;
    }
    return out;
}
std::string HeadingKey(const std::optional<std::string>& heading) {
    return heading ? '+' + *heading + kSeparator : std::string(1, kSeparator);
}

/// The files of one group, put together by the words of their stems.
class Bundles {
public:
    struct Bundle {
        u32 like = kNone;
        u32 depth = 0;
        std::vector<Member> members;
    };

    Bundles(const std::vector<Entry>& items, const std::vector<u32>& group) : items_(items) {
        for (const u32 item : group) {
            const u32 depth = static_cast<u32>(items[item].Depth());
            At(item, depth).members.push_back({item, depth, false});
        }
    }

    /// @param least How many words a stem keeps.
    std::vector<Bundle> Collapse(usize least) {
        usize deepest = 0;
        for (const Bundle& bundle : all_)
            deepest = std::max<usize>(deepest, bundle.depth);
        for (usize depth = deepest; depth > least; --depth)
            for (usize i = 0, count = all_.size(); i < count; ++i)
                if (all_[i].depth == depth && all_[i].members.size() < kFewest)
                    Shorten(i);
        for (usize i = 0, count = all_.size(); i < count; ++i)
            if (all_[i].members.size() > kTooMany)
                Divide(i);
        std::erase_if(all_, [](const Bundle& bundle) { return bundle.members.empty(); });
        return std::move(all_);
    }

private:
    Bundle& At(u32 item, u32 depth) {
        const auto [it, fresh] = at_.try_emplace(items_[item].Begin(depth), all_.size());
        if (fresh)
            all_.push_back({item, depth, {}});
        return all_[it->second];
    }

    void Shorten(usize i) {
        const u32 like = all_[i].like, depth = all_[i].depth - 1;
        at_.erase(items_[like].Begin(depth + 1));
        std::vector<Member> members = std::move(all_[i].members);
        all_[i].members.clear();
        std::vector<Member>& into = At(like, depth).members;
        for (Member& member : members) {
            member.depth = depth;
            into.push_back(member);
        }
    }

    void Divide(usize i) {
        const u32 depth = all_[i].depth;
        std::vector<std::pair<std::string_view, std::vector<Member>>> byWord; // As they come.
        std::unordered_map<std::string_view, usize> places;
        for (const Member& member : all_[i].members) {
            const Entry& item = items_[member.item];
            if (item.Depth() == depth)
                continue;
            const std::string_view begin = item.Begin(depth + 1);
            const auto [it, fresh] = places.try_emplace(begin, byWord.size());
            if (fresh)
                byWord.emplace_back(begin, std::vector<Member>());
            byWord[it->second].second.push_back(member);
        }
        std::unordered_set<std::string_view> gone;
        for (auto& [begin, members] : byWord) {
            if (members.size() < 2 || at_.contains(begin))
                continue;
            gone.insert(begin);
            for (Member& member : members)
                member.depth = depth + 1;
            At(members[0].item, depth + 1).members = std::move(members);
        }
        std::erase_if(all_[i].members, [&](const Member& member) {
            const Entry& item = items_[member.item];
            return item.Depth() > depth && gone.contains(item.Begin(depth + 1));
        });
    }

    const std::vector<Entry>& items_;
    std::vector<Bundle> all_; ///< In the order they came; those without members are gone.
    std::unordered_map<std::string_view, usize> at_;
};

class EffectSorter {
public:
    EffectSorter(const Records& records, std::span<const Row> given) : records_(records), rules_(records) {
        for (const Row& row : given)
            if (row.give == Area::Effects)
                given_.push_back(&row);
    }

    void Run(std::vector<Row>& out) {
        for (const sno::TocEntry& entry : records_.All(SnoGroup::Particle))
            Add(entry.snoId, entry.name, false);
        const usize systems = items_.size();
        ReadPlaces(0);
        AddModels();
        AddGiven();
        ReadPlaces(systems);
        MakeRows();
        AttachModels();
        NameRows();

        std::vector<Row> rows = Finished();
        HandOn(rows);
        std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
            return std::tie(a.give, a.levels, a.heading, a.title) < std::tie(b.give, b.levels, b.heading, b.title);
        });
        std::move(rows.begin(), rows.end(), std::back_inserter(out));
    }

private:
    const EffectVocabulary& Words() const {
        return rules_.Words();
    }

    void Add(i32 id, std::string_view name, bool isModel) {
        Entry& item = items_.emplace_back();
        item.id = id;
        item.name = name;
        item.isModel = isModel;
    }

    void ReadPlaces(usize from) {
        InParallel(items_.size() - from, [&](usize i) {
            Entry& item = items_[from + i];
            item.place = rules_.Of(item.name);
            item.ends.push_back(0);
            for (const std::string& word : item.place.pieces.stem) {
                item.path += kSeparator;
                item.path += word.find(' ') == std::string::npos ? Join(Words().CutLow(word)) : word;
                item.ends.push_back(static_cast<u32>(item.path.size()));
            }
            item.group = EffectText(LevelsKey(item.place.levels), item.place.key, std::string(1, kSeparator),
                                    item.place.thing);
        });
    }

    // --- Models.

    /// Every particle system that draws @p model, itself or as an actor.
    std::vector<i32> SystemsThatDraw(i32 model) const {
        std::vector<i32> out;
        const auto add = [&](i32 id) {
            const auto by = records_.EmittersOf(id);
            out.insert(out.end(), by.begin(), by.end());
        };
        add(model);
        for (const u32 actor : records_.Drawers(model))
            add(records_.Actors()[actor].id);
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }

    /// A mesh that a system draws is a piece of that effect, whatever it is called;
    /// one that many share goes by its own name.
    void AddModels() {
        std::vector<const sno::TocEntry*> models;
        for (const sno::TocEntry& entry : records_.All(SnoGroup::Appearance))
            if (records_.OwnerOf(entry.snoId) == Area::Effects)
                models.push_back(&entry);
        std::unordered_map<i32, u32> itemOf;
        for (u32 i = 0; i < items_.size(); ++i)
            itemOf.emplace(items_[i].id, i);

        struct Verdict {
            EffectModel kind = EffectModel::Effect;
            std::vector<u32> by; ///< Items: the systems it goes with.
            bool isOurs = false;
        };
        std::vector<Verdict> verdicts(models.size());
        InParallel(models.size(), [&](usize i) {
            Verdict& verdict = verdicts[i];
            verdict.kind = EffectModelOf(models[i]->name);
            const EffectLevels own = rules_.Of(models[i]->name).levels;
            Tally<EffectLevels> levels;
            std::vector<u32> systems;
            for (const i32 id : SystemsThatDraw(models[i]->snoId))
                if (const auto it = itemOf.find(id); it != itemOf.end()) {
                    systems.push_back(it->second);
                    levels.Add(items_[it->second].place.levels);
                }
            if (systems.empty() || verdict.kind == EffectModel::Form) {
                verdict.isOurs = verdict.kind == EffectModel::Effect || own.top == "Placeholders";
                return;
            }
            const bool isAtHome = levels.Of(own) != 0;
            verdict.isOurs = true;
            if (levels.All().size() > 3 && !isAtHome)
                return;
            const EffectLevels& best = isAtHome ? own : levels.Most();
            for (const u32 item : systems)
                if (items_[item].place.levels == best)
                    verdict.by.push_back(item);
        });
        for (usize i = 0; i < models.size(); ++i) {
            Verdict& verdict = verdicts[i];
            if (!verdict.by.empty())
                attached_.push_back({models[i], std::move(verdict.by)});
            else if (verdict.isOurs)
                Add(models[i]->snoId, models[i]->name, true);
            else
                others_.push_back({models[i], verdict.kind});
        }
    }

    void AddGiven() {
        for (const Row* row : given_)
            if (records_.OwnerOf(row->id) != Area::Effects && looks_.try_emplace(row->id, row).second)
                Add(row->id, records_.Name(row->id), true);
    }

    // --- Rows.

    void MakeRows() {
        std::vector<std::vector<u32>> groups;
        std::unordered_map<std::string_view, usize> groupAt;
        for (u32 i = 0; i < items_.size(); ++i) {
            const auto [it, fresh] = groupAt.try_emplace(items_[i].group, groups.size());
            if (fresh)
                groups.emplace_back();
            groups[it->second].push_back(i);
        }
        std::vector<std::vector<std::pair<EffectRow, std::string>>> made(groups.size()); // Each with its key.
        InParallel(groups.size(), [&](usize g) {
            const EffectPlace& place = items_[groups[g][0]].place;
            for (auto& bundle : Bundles(items_, groups[g]).Collapse(place.thing.empty() ? 1 : 0)) {
                EffectRow row{bundle.like, bundle.depth, {}, {}, false, std::move(bundle.members)};
                Lengthen(row);
                Tally<std::optional<std::string>> headings;
                for (const Member& member : row.members)
                    headings.Add(items_[member.item].place.heading);
                row.heading = headings.Most();
                std::string key = EffectText(LevelsKey(place.levels), HeadingKey(row.heading),
                                             Fold(place.thing + StemTitle(row)));
                made[g].emplace_back(std::move(row), std::move(key));
            }
        });
        std::unordered_map<std::string, usize> rowAt;
        for (auto& ofGroup : made)
            for (auto& [row, key] : ofGroup)
                PutRow(rowAt, std::move(key), std::move(row));
        std::unordered_map<std::string, u32> things;
        const auto thing = [&](const EffectRow& row) {
            const EffectPlace& place = items_[row.like].place;
            return LevelsKey(place.levels) + place.thing;
        };
        for (const EffectRow& row : rows_)
            ++things[thing(row)];
        for (EffectRow& row : rows_)
            row.isOneOfMany = things[thing(row)] > 1;
    }

    /// Rows with the same @p key are one.
    void PutRow(std::unordered_map<std::string, usize>& rowAt, std::string key, EffectRow row) {
        const auto [it, fresh] = rowAt.try_emplace(std::move(key), rows_.size());
        if (fresh) {
            rows_.push_back(std::move(row));
            return;
        }
        auto& into = rows_[it->second].members;
        into.insert(into.end(), row.members.begin(), row.members.end());
    }

    /// Take into its stem what the stems of all its members go on with.
    void Lengthen(EffectRow& row) const {
        const Entry& first = items_[row.members[0].item];
        while (first.Depth() > row.members[0].depth) {
            const std::string_view word = first.Word(row.members[0].depth);
            if (!std::all_of(row.members.begin(), row.members.end(), [&](const Member& member) {
                    const Entry& item = items_[member.item];
                    return item.Depth() > member.depth && item.Word(member.depth) == word;
                }))
                return;
            row.like = row.members[0].item;
            ++row.depth;
            for (Member& member : row.members)
                ++member.depth;
        }
    }

    std::vector<std::string_view> StemOf(const EffectRow& row) const {
        std::vector<std::string_view> out;
        for (usize i = 0; i < row.depth; ++i)
            out.push_back(items_[row.like].Word(i));
        return out;
    }
    std::string StemTitle(const EffectRow& row) const {
        return Words().Title(StemOf(row));
    }

    void AttachModels() {
        std::vector<u32> rowOf(items_.size(), kNone);
        for (u32 r = 0; r < rows_.size(); ++r)
            for (const Member& member : rows_[r].members)
                rowOf[member.item] = r;
        const u32 first = static_cast<u32>(items_.size());
        for (const auto& [model, by] : attached_) {
            Tally<u32> rows;
            for (const u32 item : by)
                rows.Add(rowOf[item]);
            rows_[rows.Most()].members.push_back({static_cast<u32>(items_.size()), 0, true});
            Add(model->snoId, model->name, true);
        }
        InParallel(items_.size() - first, [&](usize i) {
            Entry& item = items_[first + i];
            item.place = rules_.Of(item.name);
        });
    }

    /// The words of @p tokens; one without any is a word itself.
    std::vector<std::string_view> WordsOfAll(const std::vector<std::string>& tokens) const {
        std::vector<std::string_view> out;
        for (const std::string& token : tokens) {
            const auto words = Words().Cut(token);
            out.insert(out.end(), words.begin(), words.end());
            if (words.empty())
                out.push_back(token);
        }
        return out;
    }
    /// The words that tell @p member from the others of its row.
    std::vector<std::string_view> OwnWords(const Member& member) const {
        const Entry& item = items_[member.item];
        std::vector<std::string_view> out;
        for (usize i = member.depth; i < item.Depth(); ++i)
            for (const std::string_view word : SplitAt(item.Word(i), " "))
                out.push_back(word);
        for (const std::string_view word : WordsOfAll(item.place.pieces.label))
            out.push_back(word);
        return out;
    }

    std::string TitleOf(const EffectRow& row) const {
        const EffectPlace& place = items_[row.like].place;
        std::string stem = StemTitle(row);
        if (place.thing.empty() && EffectWord::Is(Lower(stem), EffectWord::kWeak)) {
            // `Dead` alone says nothing: with the word most members go on with, `Dead Leaves`.
            Tally<std::string> next;
            for (const Member& member : row.members)
                if (!member.added) {
                    const auto words = OwnWords(member);
                    next.Add(words.empty() ? std::string() : std::string(words[0]));
                }
            if (const std::string& word = next.Most();
                word.size() > 1 && !IsDigits(word) && Lower(word) != Lower(stem))
                stem += ' ' + Words().Title(word);
        }
        if (!place.thing.empty()) {
            if (!stem.empty())
                return EffectText(place.thing, ": ", stem);
            // What is left when the bigger effects of a thing have rows.
            return row.depth == 0 && row.isOneOfMany && row.members.size() > 9 ? place.thing + ": other effects"
                                                                               : place.thing;
        }
        if (!stem.empty())
            return stem;
        return row.heading && !row.heading->empty() ? *row.heading : std::string(place.levels.Narrowest());
    }

    void NameRows() {
        InParallel(rows_.size(), [&](usize i) { rows_[i].title = TitleOf(rows_[i]); });
        std::vector<EffectRow> all = std::exchange(rows_, {});
        std::unordered_map<std::string, usize> rowAt;
        for (EffectRow& row : all) {
            std::string key = EffectText(LevelsKey(items_[row.like].place.levels), HeadingKey(row.heading), row.title);
            PutRow(rowAt, std::move(key), std::move(row));
        }
    }

    // --- What a row shows.

    std::string LabelOf(const EffectRow& row, const Member& member) const {
        const Entry& item = items_[member.item];
        std::vector<std::string_view> words;
        if (member.added) {
            std::vector<std::string_view> known;
            for (const std::string_view word : StemOf(row))
                for (const std::string_view each : SplitAt(word, " "))
                    known.push_back(each);
            const std::string thing = Lower(items_[row.like].place.thing);
            for (const std::string_view word : SplitAt(thing, " "))
                known.push_back(word);
            const auto isNew = [&](std::string_view word) {
                return std::find(known.begin(), known.end(), word) == known.end();
            };
            for (const std::string& word : item.place.pieces.stem)
                for (const std::string_view each : SplitAt(word, " "))
                    if (isNew(each))
                        words.push_back(each);
            for (const std::string_view word : WordsOfAll(item.place.pieces.label))
                words.push_back(word);
            if (words.empty()) {
                const EffectTokens tokens(item.name);
                for (const std::string_view word : WordsOfAll(tokens.raw))
                    if (isNew(Lower(word)))
                        words.push_back(word);
                return Label(std::move(words));
            }
        } else {
            words = OwnWords(member);
        }
        return Label(std::move(words));
    }
    std::string Label(std::vector<std::string_view> words) const {
        std::erase_if(words, [](std::string_view word) {
            const std::string low = Lower(word);
            return low == "stor" || low == "vfx" || low == "fx";
        });
        return Words().Title(words);
    }

    /// The lower, the sooner a row opens it. Marks on the ground and in the air come
    /// last whatever else they are, and models behind the systems like them.
    static f32 RankOf(std::string_view label, bool isModel) {
        const std::string low = Lower(label);
        std::optional<f32> least, most;
        for (const PieceRank& each : kPieceRanks)
            if (low.find(each.word) != std::string::npos) {
                least = std::min(least.value_or(each.rank), each.rank);
                most = std::max(most.value_or(each.rank), each.rank);
            }
        const f32 rank = most.value_or(0.0f) < 8.0f ? least.value_or(5.0f) : *most;
        return rank + (isModel ? 3.5f : 0.0f);
    }

    /// `Season 7` when all its files say so.
    std::string NoteOf(const EffectRow& row) const {
        static const NamePattern ofSeason(R"((^|_)s(\d\d?)_)", NamePattern::Letters::AnyCase);
        int season = 0;
        for (const Member& member : row.members) {
            const auto m = ofSeason.Find(items_[member.item].name);
            const int one = m ? EffectSeasonOf(EffectText("s", (*m)[2])) : 0;
            if (one <= 0 || one >= 30 || (season != 0 && one != season))
                return {};
            season = one;
        }
        return "Season " + std::to_string(season);
    }

    /// Give those that are called the same a number.
    static std::string Numbered(std::unordered_map<std::string, u32>& seen, std::string label) {
        const u32 count = ++seen[label];
        return count == 1 ? label : label + ", " + std::to_string(count);
    }

    std::vector<Row> Finished() const {
        std::vector<Row> out(rows_.size());
        InParallel(rows_.size(), [&](usize r) {
            const EffectRow& from = rows_[r];
            struct Choice {
                f32 rank;
                std::string label;
                const Entry* item;
            };
            std::vector<Choice> choices;
            for (const Member& member : from.members) {
                const Entry& item = items_[member.item];
                std::string label = LabelOf(from, member);
                const f32 rank = RankOf(label, item.isModel);
                choices.push_back({rank, std::move(label), &item});
            }
            std::stable_sort(choices.begin(), choices.end(), [](const Choice& a, const Choice& b) {
                const auto shown = [](const Choice& c) { return c.label.empty() ? std::string_view("Main") : c.label; };
                return std::make_tuple(a.rank, a.label.size(), shown(a)) <
                       std::make_tuple(b.rank, b.label.size(), shown(b));
            });

            Row& row = out[r];
            row.area = Area::Effects;
            const EffectLevels& levels = items_[from.like].place.levels;
            for (const std::string_view level : {levels.top, levels.middle, levels.last})
                if (!level.empty())
                    row.levels.emplace_back(level);
            row.heading = from.heading.value_or(std::string());
            row.title = from.title;
            row.note = NoteOf(from);
            row.id = choices[0].item->id;
            std::unordered_map<std::string, u32> seen;
            for (Choice& choice : choices) {
                std::string label = choice.label.empty() ? "Main" : std::move(choice.label);
                if (choice.item->isModel)
                    label += " (model)";
                row.looks.push_back({choice.item->id, Numbered(seen, std::move(label))});
                if (const auto it = looks_.find(choice.item->id); it != looks_.end())
                    for (const Row::Look& look : it->second->looks)
                        if (look.id != choice.item->id) {
                            const EffectTokens tokens(records_.Name(look.id));
                            std::string title = Words().Title(WordsOfAll(tokens.raw));
                            row.looks.push_back({look.id, title.empty() ? "Model" : std::move(title)});
                        }
            }
        });
        return out;
    }

    // --- What is no effect.

    struct Other {
        const sno::TocEntry* model = nullptr;
        EffectModel kind = EffectModel::Effect;
    };

    static std::pair<Area, std::string_view> FolderOf(EffectModel kind) {
        switch (kind) {
        case EffectModel::Sky:
            return {Area::World, "Skies"};
        case EffectModel::Gear:
            return {Area::Creatures, "Weapons and gear"};
        case EffectModel::Corpse:
            return {Area::World, "Bodies"};
        case EffectModel::Form:
        case EffectModel::Person:
            return {Area::Creatures, "People and animals of scenes"};
        case EffectModel::Prop:
            return {Area::World, "Props of cinematics"};
        case EffectModel::Piece:
            return {Area::World, "Moving and breaking parts"};
        default:
            return {Area::None, "Placeholders"};
        }
    }

    void HandOn(std::vector<Row>& out) const {
        const EffectWholes wholes(records_);
        struct Thing {
            i32 whole = -1;
            std::string name; ///< What all its files begin with.
            std::vector<Other> parts;
        };
        std::vector<Thing> named(others_.size());
        InParallel(others_.size(), [&](usize i) {
            const std::string_view name = others_[i].model->name;
            Thing& thing = named[i];
            if (others_[i].kind == EffectModel::Piece)
                thing.whole = wholes.Of(name);
            if (thing.whole >= 0) {
                thing.name = Join(EffectBareName(records_.Name(thing.whole)), "_");
            } else if (others_[i].kind == EffectModel::Helper) {
                thing.name = Lower(EffectPropTitle(Words(), name));
                std::replace(thing.name.begin(), thing.name.end(), ' ', '_');
            } else {
                thing.name = WithoutNumbers(name);
            }
        });
        std::vector<Thing> things;
        std::unordered_map<std::string, usize> at;
        for (usize i = 0; i < others_.size(); ++i) {
            const std::string who = named[i].whole >= 0 ? '#' + std::to_string(named[i].whole) : named[i].name;
            const auto [it, fresh] =
                at.try_emplace(std::to_string(static_cast<u32>(others_[i].kind)) + ' ' + who, things.size());
            if (fresh)
                things.push_back(std::move(named[i]));
            things[it->second].parts.push_back(others_[i]);
        }
        const usize first = out.size();
        out.resize(first + things.size());
        InParallel(things.size(), [&](usize i) {
            Thing& thing = things[i];
            std::sort(thing.parts.begin(), thing.parts.end(), [](const Other& a, const Other& b) {
                return std::make_pair(a.model->name.size(), std::string_view(a.model->name)) <
                       std::make_pair(b.model->name.size(), std::string_view(b.model->name));
            });
            FillGiven(out[first + i], thing.parts, thing.whole, thing.name);
        });
    }

    /// `amazon_crate` for `Amazon_Crate_02_a`.
    static std::string WithoutNumbers(std::string_view name) {
        static const NamePattern number(R"(^(\d+\w?|[a-z])$)");
        if (Lower(name).starts_with(kArmorOfPenitents))
            return std::string(kArmorOfPenitents);
        std::vector<std::string> bare = EffectBareName(name);
        while (bare.size() > 2 && number.Starts(bare.back()))
            bare.pop_back();
        return Join(bare, "_");
    }

    void FillGiven(Row& row, const std::vector<Other>& parts, i32 whole, std::string_view begin) const {
        const std::string_view name = parts[0].model->name;
        const EffectModel kind = parts[0].kind;
        const std::string low = Lower(name);
        const auto [area, folder] = FolderOf(kind);
        row.area = Area::Effects;
        row.give = area;
        row.levels.emplace_back(folder);
        if (kind == EffectModel::Helper) {
            row.heading = "Helpers";
        } else if (kind == EffectModel::Gear) {
            row.heading = low.starts_with("npc") || low.starts_with("routine") ? "People" : "Monsters";
        } else if ((kind == EffectModel::Prop || kind == EffectModel::Person) &&
                   (low.starts_with("igc") || low.starts_with("icg") || low.starts_with("conv") ||
                    low.starts_with("cine") || IsEffectShot(std::string_view(low).substr(0, low.find('_'))))) {
            row.heading = rules_.Of(name).heading.value_or(std::string());
        }
        const std::string_view titled = whole >= 0 ? records_.Name(whole) : name;
        row.title = kind == EffectModel::Form ? "Druid " + EffectPropTitle(Words(), titled.substr(4))
                                              : EffectPropTitle(Words(), titled);
        if (whole >= 0)
            row.note = "of=Appearance:" + std::to_string(whole);
        std::unordered_map<std::string, u32> seen;
        for (const Other& part : parts) {
            std::string_view rest = part.model->name;
            if (begin != kArmorOfPenitents && Lower(rest).starts_with(begin))
                rest.remove_prefix(begin.size());
            std::vector<std::string_view> words;
            const EffectTokens tokens(rest);
            for (const std::string& token : tokens.raw)
                for (const std::string_view word : Words().Cut(token))
                    words.push_back(word);
            std::string label = Words().Title(words);
            row.looks.push_back({part.model->snoId, Numbered(seen, label.empty() ? "Model" : std::move(label))});
        }
        row.id = row.looks[0].id;
    }

    static constexpr std::string_view kArmorOfPenitents = "penitent_armor"; ///< One set, in many pieces.

    const Records& records_;
    EffectRules rules_;
    std::vector<const Row*> given_;
    std::unordered_map<i32, const Row*> looks_; ///< Given rows by their file.
    std::vector<Entry> items_;
    struct Attached {
        const sno::TocEntry* model = nullptr;
        std::vector<u32> by; ///< Items: the systems that draw it.
    };
    std::vector<Attached> attached_;
    std::vector<Other> others_;
    std::vector<EffectRow> rows_;
};

} // namespace

void SortEffects(const Records& records, std::span<const Row> given, std::vector<Row>& out) {
    EffectSorter(records, given).Run(out);
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4

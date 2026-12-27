// Creatures and characters. What one is comes from its file name; the databases say
// how it is called, and which are mounts, pets and bosses. Those have a second row in
// a folder of their own.

#include "io/name_filter.h" // LowerAscii
#include "io/progress.h"
#include "io/smart/wow/creatures_kinds.h"
#include "io/smart/wow/creatures_titles.h"
#include "io/smart/wow/creatures_words.h"
#include "io/smart/wow/wow_part.h"

#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <numeric>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::io::wow::smart {

namespace db = ::whiteout::database;

namespace {

constexpr std::string_view kCreatures = "Creatures", kCharacters = "Characters", kMounts = "Mounts",
                           kPets = "Battle pets", kBosses = "Bosses", kPlaceholders = "Placeholders";
/// A kind with fewer mounts is with the others of its type.
constexpr usize kFewMounts = 8;
/// A model of more names than this is of nobody: a trigger, a common soldier.
constexpr usize kManyNames = 20;

/// The game's pet families, by number.
constexpr std::string_view kFamilies[] = {"Humanoid", "Dragonkin", "Flying", "Undead",  "Critter",
                                          "Magic",    "Elemental", "Beast",  "Aquatic", "Mechanical"};

/// What the databases say of a model.
struct Known {
    struct Pet {
        u32 family = 0;
        std::string_view name;
    };
    NameCounts creatures, mounts, bosses;
    std::vector<Pet> pets;
    std::array<u32, static_cast<usize>(CreatureType::Count)> types{};
    std::vector<u32> sounds;
    bool mount = false;
};

struct File {
    const Model* model = nullptr;
    std::string_view stem, folder;
    CreatureType type = CreatureType::Thing;
    std::string_view kind; ///< Empty where nothing says it.
    u32 main = 0;          ///< The one its row is named after.
};

bool IsCreature(const Model& model) {
    return !model.building && (model.path.starts_with("creature/") || model.path.starts_with("models/creature/"));
}
bool IsCharacter(const Model& model) {
    return !model.building && model.path.starts_with("character/");
}
/// Made for a film.
bool IsOfFilm(std::string_view stem) {
    return stem.starts_with("igc_") || stem.starts_with("icg_");
}

/// `Prophet Velen` is, `Spirit of Vol'jin` is not: a small word goes before him there.
bool IsOwnName(std::string_view name, std::string_view who) {
    if (BareName(name).find(who) == std::string::npos)
        return false;
    for (usize space = name.find(' '); space != std::string_view::npos; space = name.find(' ', space + 1)) {
        const usize before = name.rfind(' ', space - 1) + 1; // 0 for the first word.
        if (name[before] >= 'a' && name[before] <= 'z' && BareName(name.substr(space)).starts_with(who))
            return false;
    }
    return true;
}

class Sorter {
public:
    explicit Sorter(Part& part) : part_(part), kinds_(words_), titles_(words_, kinds_, part.names) {}

    void Run() {
        for (void (Sorter::* const step)() :
             {&Sorter::ReadDisplays, &Sorter::ReadCreatures, &Sorter::ReadMounts, &Sorter::ReadBosses,
              &Sorter::FindKinds, &Sorter::JoinLooks, &Sorter::PutCreatures, &Sorter::PutStory, &Sorter::PutCharacters,
              &Sorter::PutMounts, &Sorter::PutPets, &Sorter::PutBosses}) {
            if (part_.progress.Cancelled())
                return;
            (this->*step)();
        }
    }

private:
    struct Shown {
        u32 id = 0; ///< Of the display.
        const Model* model = nullptr;
    };
    struct Creature {
        u32 id = 0;
        std::string_view name;
        u32 type = 0;
        bool helper = false;
    };
    struct Boss {
        u32 instance = 0; ///< Its place in the journal.
        const Model* model = nullptr;
        u32 encounter = 0, order = 0; ///< Where they come in the journal.
        std::string_view name;
    };
    /// What one row shows, the first one naming it.
    struct Shows {
        const Model* model = nullptr;
        std::string look;
    };

    std::string_view Keep(std::string_view text) {
        return text.empty() ? text : std::string_view(texts_.emplace_back(text));
    }
    NameId Own(std::string_view english) const {
        return part_.names.Own(english);
    }
    std::string_view Word(std::string_view english) const {
        return part_.names.View(Own(english));
    }
    const Model* ModelOf(u32 display) const {
        const auto it = std::lower_bound(displays_.begin(), displays_.end(), display,
                                         [](const Shown& each, u32 want) { return each.id < want; });
        return it != displays_.end() && it->id == display ? it->model : nullptr;
    }
    /// The place in creatures_, or its size.
    usize CreatureAt(u32 id) const {
        const auto it = std::lower_bound(creatures_.begin(), creatures_.end(), id,
                                         [](const Creature& each, u32 want) { return each.id < want; });
        return it != creatures_.end() && it->id == id ? static_cast<usize>(it - creatures_.begin()) : creatures_.size();
    }
    const Known& Of(const Model* model) const {
        static const Known kNothing;
        const auto it = known_.find(model);
        return it == known_.end() ? kNothing : it->second;
    }
    void Learn(std::string_view name) {
        words_.Learn(name);
        titles_.Learn(name);
    }

    void ReadDisplays();
    void ReadCreatures();
    void ReadMounts();
    void ReadBosses();
    void FindKinds();
    void JoinLooks();
    void PutCreatures();
    void PutStory();
    void PutCharacters();
    void PutMounts();
    void PutPets();
    void PutBosses();

    u32 MainOf(u32 file) const {
        while (files_[file].main != file)
            file = files_[file].main;
        return file;
    }
    void Join(u32 file, u32 to) {
        files_[MainOf(file)].main = MainOf(to);
    }
    void GuessKind(File& file, const std::unordered_map<u32, std::map<std::string_view, u32>>& kindsOfSound) const;
    void JoinFolder(std::span<const u32> files);
    template <typename F>
    bool TryShorterNames(std::string_view stem, F&& joined) const;
    std::vector<std::vector<u32>> RowsOfFiles() const;
    CreatureTitle TitleOf(const File& file) const;
    void Put(std::initializer_list<NameId> levels, std::string_view key, std::string_view title, std::string_view note,
             std::span<const Shows> shows);

    Part& part_;
    CreatureWords words_;
    CreatureKinds kinds_;
    CreatureTitles titles_;
    std::deque<std::string> texts_;
    std::vector<Shown> displays_;
    std::vector<Creature> creatures_;
    std::vector<std::pair<u32, const Model*>> looksOf_; ///< Of a creature, by its place in creatures_.
    std::vector<Boss> bosses_;
    std::unordered_map<const Model*, Known> known_;
    std::vector<File> files_;
    std::unordered_map<std::string_view, std::vector<u32>> byStem_;
    std::unordered_set<const Model*> hidden_;
};

// ---- Reading ---------------------------------------------------------------

void Sorter::ReadDisplays() {
    std::unordered_map<u32, const Model*> modelOf;
    const auto sounds = [&](const Model* model, u32 sound) {
        if (sound != 0 && IsCreature(*model))
            known_[model].sounds.push_back(sound);
    };
    if (const auto table = part_.tables.Open("creaturemodeldata", 1365368, 13))
        EachRow(*table, [&](const db::Row& row) {
            if (const Model* model = part_.models.Find(U(row, 2)); model && !model->building) {
                modelOf.emplace(row.id(), model);
                sounds(model, U(row, 13));
            }
        });
    if (const auto table = part_.tables.Open("creaturedisplayinfo", 1108759, 2))
        EachRow(*table, [&](const db::Row& row) {
            if (const auto model = modelOf.find(U(row, 1)); model != modelOf.end()) {
                displays_.push_back({row.id(), model->second});
                sounds(model->second, U(row, 2));
            }
        });
    std::sort(displays_.begin(), displays_.end(), [](const Shown& a, const Shown& b) { return a.id < b.id; });
}

void Sorter::ReadCreatures() {
    constexpr u32 kDisplays = 4;
    std::vector<std::pair<u32, u32>> displaysOf;
    if (const auto table = part_.tables.Open("creature", 841631, 8))
        EachRow(*table, [&](const db::Row& row) {
            const std::string_view name = S(row, 0);
            creatures_.push_back({row.id(), Keep(PlainName(name)), U(row, 5), IsHelperName(name)});
            for (u32 i = 0; i < kDisplays; ++i)
                if (const u32 display = U(row, 8, i))
                    displaysOf.emplace_back(row.id(), display);
        });
    if (const auto table = part_.tables.Open("creaturexdisplayinfo", 1864302, 0))
        EachRow(*table, [&](const db::Row& row) {
            if (const auto creature = row.relationId())
                displaysOf.emplace_back(*creature, U(row, 0));
        });
    std::sort(creatures_.begin(), creatures_.end(), [](const Creature& a, const Creature& b) { return a.id < b.id; });
    for (const auto& [id, display] : displaysOf) {
        const usize at = CreatureAt(id);
        if (const Model* model = ModelOf(display); model && at < creatures_.size())
            looksOf_.emplace_back(static_cast<u32>(at), model);
    }
    std::sort(looksOf_.begin(), looksOf_.end(), [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first < b.first : a.second->id < b.second->id;
    });
    looksOf_.erase(std::unique(looksOf_.begin(), looksOf_.end()), looksOf_.end());
    for (const auto& [at, model] : looksOf_) {
        if (!IsCreature(*model) && !IsCharacter(*model))
            continue;
        const Creature& creature = creatures_[at];
        Known& known = known_[model];
        if (const auto type = CreatureTypeOfGame(creature.type))
            ++known.types[static_cast<usize>(*type)];
        if (!creature.helper && !creature.name.empty())
            known.creatures.Add(creature.name);
    }
    for (const Creature& creature : creatures_)
        if (!creature.helper)
            Learn(creature.name);

    if (const auto table = part_.tables.Open("battlepetspecies", 841622, 6))
        EachRow(*table, [&](const db::Row& row) {
            const usize at = CreatureAt(U(row, 3));
            if (at == creatures_.size())
                return;
            for (auto look = std::lower_bound(looksOf_.begin(), looksOf_.end(), at,
                                              [](const auto& each, usize want) { return each.first < want; });
                 look != looksOf_.end() && look->first == at; ++look)
                known_[look->second].pets.push_back({U(row, 6), creatures_[at].name});
        });
}

void Sorter::ReadMounts() {
    std::unordered_map<u32, std::string_view> names;
    if (const auto table = part_.tables.Open("mount", 921760, 0))
        EachRow(*table, [&](const db::Row& row) {
            const std::string_view name = Keep(S(row, 0));
            names.emplace(row.id(), name);
            if (!IsHelperName(name))
                Learn(PlainName(name));
        });
    if (const auto table = part_.tables.Open("mountxdisplay", 1576117, 0))
        EachRow(*table, [&](const db::Row& row) {
            const Model* model = ModelOf(U(row, 0));
            if (!model)
                return;
            Known& known = known_[model];
            known.mount = true;
            const auto name = names.find(row.relationId().value_or(0));
            if (name != names.end() && !name->second.empty())
                known.mounts.Add(name->second);
        });
}

void Sorter::ReadBosses() {
    const auto table = part_.tables.Open("journalencountercreature", 1301155, 6);
    if (!table)
        return;
    const Journal& journal = part_.journal;
    std::unordered_map<u32, u32> orderOf;
    if (const auto encounters = part_.tables.Open("journalencounter", 1240336, 6))
        EachRow(*encounters, [&](const db::Row& row) { orderOf.emplace(row.id(), U(row, 6)); });
    EachRow(*table, [&](const db::Row& row) {
        const std::string_view name = Keep(S(row, 0));
        if (!IsHelperName(name))
            Learn(PlainName(name));
        const Model* model = ModelOf(U(row, 4));
        if (!model || name.empty())
            return;
        known_[model].bosses.Add(name);
        // Many bosses are somebody of a playable race, dressed: the model alone is
        // a bare human.
        const Journal::Encounter* encounter = journal.FindEncounter(U(row, 3));
        const auto instance = journal.instanceAt.find(encounter ? encounter->instance : 0);
        if (encounter && instance != journal.instanceAt.end() && !IsCharacter(*model))
            bosses_.push_back({instance->second, model, orderOf[encounter->id], U(row, 6), name});
    });
}

// ---- Kinds and looks -------------------------------------------------------

void Sorter::FindKinds() {
    for (const Model& model : part_.models.All()) {
        if (!IsCreature(model) || part_.rows.Has(model.file))
            continue;
        File file{&model, model.Stem(), model.Folder()};
        if (const CreatureKind* kind = kinds_.OfFile(file.folder, file.stem)) {
            file.type = kind->type;
            file.kind = kind->name;
        }
        file.main = static_cast<u32>(files_.size());
        byStem_[file.stem].push_back(file.main);
        files_.push_back(file);
    }
    std::unordered_map<u32, std::map<std::string_view, u32>> kindsOfSound;
    for (const File& file : files_)
        if (!file.kind.empty())
            for (const u32 sound : Of(file.model).sounds)
                ++kindsOfSound[sound][file.kind];
    for (File& file : files_)
        if (file.kind.empty())
            GuessKind(file, kindsOfSound);
}

void Sorter::GuessKind(File& file, const std::unordered_map<u32, std::map<std::string_view, u32>>& kindsOfSound) const {
    const Known& known = Of(file.model);
    std::map<std::string_view, double> says;
    // What sounds alike is alike, four times out of five.
    for (const u32 sound : known.sounds)
        if (const auto kinds = kindsOfSound.find(sound); kinds != kindsOfSound.end()) {
            const u32 all = std::accumulate(kinds->second.begin(), kinds->second.end(), 0u,
                                            [](u32 sum, const auto& each) { return sum + each.second; });
            for (const auto& [kind, times] : kinds->second)
                says[kind] += static_cast<double>(times) / all;
        }
    // Then its creatures' names, in an English install.
    if (says.empty())
        for (const auto& [name, times] : known.creatures.All())
            if (const CreatureKind* kind = kinds_.OfText(name))
                says[kind->name] += times;
    if (!says.empty()) {
        const auto most = std::max_element(says.begin(), says.end(),
                                           [](const auto& a, const auto& b) { return a.second < b.second; });
        const CreatureKind* kind = CreatureKinds::Named(most->first);
        file.type = kind->type;
        file.kind = kind->name;
    } else if (const auto most = std::max_element(known.types.begin(), known.types.end()); *most > 0) {
        file.type = static_cast<CreatureType>(most - known.types.begin());
        file.kind = RestOf(file.type);
    }
}

/// `bear/bear_armored` is another look of `bear/bear`, but not `ram/ramrider`.
void Sorter::JoinFolder(std::span<const u32> files) {
    const std::string_view folder = files_[files.front()].folder;
    // What a spell or a quest shows has nothing in common.
    if (files.size() < 2 || IsOneOf(folder, "spells questobjects uichest rowboat_vehicle"))
        return;
    u32 main = files.front();
    for (const u32 file : files) {
        const std::string_view stem = files_[file].stem, best = files_[main].stem;
        if (best != folder && (stem == folder || stem.size() < best.size()))
            main = file;
    }
    const std::string_view name = files_[main].stem;
    for (const u32 file : files) {
        const std::string_view stem = files_[file].stem;
        if (!stem.starts_with(name) || stem.size() == name.size())
            continue;
        const WordList words = words_.Of(stem.substr(name.size()));
        const std::string_view kind = kinds_.KindWord(words);
        const bool other = !kind.empty() &&
                           !IsOneOf(kind, "cannon turret gun saw tentacle portal glaive catapult eye orb") &&
                           kinds_.OfWord(kind)->name != files_[main].kind;
        if (!words.empty() && !other && !kinds_.WhoIs(words))
            Join(file, main);
    }
}

/// Without the words for a state of it: `bearmount_low` is a look of `bearmount`, or
/// else of `bear`. Until @p joined finds one.
template <typename F>
bool Sorter::TryShorterNames(std::string_view stem, F&& joined) const {
    constexpr std::string_view kStates =
        "low lowpoly lowres megalow sdr hd legacy basic nonflying unarmed damaged destroyed unshaded lootable wounded "
        "collision ponytail felfx invisible unmounted broken baked bp q quest simple small large xlarge flat gold no "
        "noarmor nofx noeffect mount pet critter taxi creature vehicle boss battlepet plain flag";
    const WordList words = words_.Of(stem);
    for (usize i = words.size(); i-- > 1;) {
        const bool negated = words[i - 1] == "no";
        // `demolisher2` is another demolisher; in `demolisher_wounded2` it counts for nothing.
        if (IsNumber(words[i]) && IsOneOf(words[i - 1], kStates))
            continue;
        const bool ofMount = words[i - 1] == "mount" && IsOneOf(words[i], "elite special");
        if (!negated && !ofMount && !IsOneOf(words[i], kStates))
            break;
        std::string_view before = stem.substr(0, static_cast<usize>(words[i].data() - stem.data()));
        while (before.ends_with('_'))
            before.remove_suffix(1);
        if (!negated && joined(before))
            return true;
    }
    return joined(stem.substr(0, stem.rfind('_')));
}

void Sorter::JoinLooks() {
    std::map<std::string_view, std::vector<u32>> folders;
    for (u32 i = 0; i < files_.size(); ++i)
        folders[files_[i].folder].push_back(i);
    for (const auto& [folder, files] : folders)
        JoinFolder(files);
    for (u32 i = 0; i < files_.size(); ++i)
        if (MainOf(i) == i)
            TryShorterNames(files_[i].stem, [&](std::string_view name) {
                const auto it = byStem_.find(name);
                if (it == byStem_.end() || it->second.front() == i)
                    return false;
                Join(i, it->second.front());
                return true;
            });
}

/// The files of each row, the main one first.
std::vector<std::vector<u32>> Sorter::RowsOfFiles() const {
    std::vector<std::vector<u32>> all(files_.size());
    for (u32 i = 0; i < files_.size(); ++i)
        if (MainOf(i) == i)
            all[i].push_back(i);
    for (u32 i = 0; i < files_.size(); ++i)
        if (const u32 main = MainOf(i); main != i)
            all[main].push_back(i);
    std::erase_if(all, [](const std::vector<u32>& row) { return row.empty(); });
    return all;
}

// ---- Rows ------------------------------------------------------------------

CreatureTitle Sorter::TitleOf(const File& file) const {
    const Known& known = Of(file.model);
    NameCounts names = known.creatures;
    for (const auto& [name, times] : known.mounts.All())
        names.Add(name, 3);
    for (const auto& [name, times] : known.bosses.All())
        names.Add(name, 2 * times);
    CreatureTitle title = titles_.Of(file.stem, names, known.mount && names.All().size() == 1);
    if (title.text.empty())
        title.text = std::string(Word("Creature model")) + " " + std::to_string(file.model->id);
    return title;
}

void Sorter::Put(std::initializer_list<NameId> levels, std::string_view key, std::string_view title,
                 std::string_view note, std::span<const Shows> shows) {
    for (const Shows& each : shows) {
        const bool ofOthers =
            !IsCreature(*each.model) && !IsCharacter(*each.model) && !part_.rows.Has(each.model->file);
        Row& row = part_.rows.Put(levels, 0, key, title, note, each.model->file, each.look);
        if (ofOthers)
            part_.rows.LeaveOpen(each.model->file);
        std::vector<std::string_view> names;
        const auto add = [&](std::string_view name) {
            if (!IsHelperName(name) && std::find(names.begin(), names.end(), name) == names.end())
                names.push_back(name);
        };
        const Known& known = Of(each.model);
        for (const NameCounts* some : {&known.creatures, &known.mounts, &known.bosses})
            for (const auto& [name, times] : some->All())
                add(name);
        for (const Known::Pet& pet : known.pets)
            add(pet.name);
        if (names.size() <= kManyNames)
            for (const std::string_view name : names)
                AddWord(row, name);
    }
}

void Sorter::PutCreatures() {
    for (const std::vector<u32>& row : RowsOfFiles()) {
        const File& main = files_[row.front()];
        const bool unknown = main.kind.empty(), helper = main.kind == kHelpers;
        if (IsOfFilm(main.stem) && main.type != CreatureType::Thing)
            continue; // PutStory has it.
        std::vector<Shows> shows;
        for (const u32 file : row) {
            const File& each = files_[file];
            shows.push_back({each.model, file == row.front() ? std::string() : titles_.LookOf(each.stem, main.stem)});
            if (unknown || helper)
                hidden_.insert(each.model);
        }
        const CreatureTitle title = TitleOf(main);
        const std::string key = "c" + std::to_string(main.model->id);
        if (unknown)
            Put({Own(kPlaceholders), Own("Creatures without a name")}, key, title.text, title.note, shows);
        else if (helper)
            Put({Own(kPlaceholders), Own(kCreatures)}, key, title.text, title.note, shows);
        else
            Put({Own(kCreatures), Own(FolderOf(main.type)), Own(main.kind)}, key, title.text, title.note, shows);
    }
}

void Sorter::PutStory() {
    struct Outfit {
        std::vector<u32> files;
        bool film = false, odd = false;
    };
    struct Person {
        std::vector<Outfit> outfits;
        NameCounts names; ///< Those of all his outfits that are his own.
        const CreatureKind* kind = nullptr; ///< What he is; an outfit's file may name another.
    };
    std::map<std::string_view, Person> people;
    for (std::vector<u32>& row : RowsOfFiles()) {
        const File& main = files_[row.front()];
        const WordList words = words_.Of(main.stem);
        const Individual* who = kinds_.WhoIs(words);
        const bool film = IsOfFilm(main.stem) && main.type != CreatureType::Thing;
        if (!film && !(who && who->story))
            continue;
        const auto any = [&](std::string_view list) {
            return std::any_of(words.begin(), words.end(), [&](std::string_view word) { return IsOneOf(word, list); });
        };
        // Something of his, not he.
        if (!film && any("mount murloc horse slime totem pet iceblock missile abyssal ward whelp dragonwhelp"))
            continue;
        Person& person = people[who ? who->name : main.stem];
        if (who)
            person.kind = who->kind;
        for (const u32 file : row)
            for (const NameCounts* names : {&Of(files_[file].model).creatures, &Of(files_[file].model).bosses})
                for (const auto& [name, times] : names->All())
                    if (who && IsOwnName(name, who->name))
                        person.names.Add(name, times);
        const bool odd =
            any("shadowlands disguise disguised undead dark spirit visage dungeon young midnight drake bear "
                "mech chrome elemental worgen human");
        person.outfits.push_back({std::move(row), film, odd});
    }
    for (auto& [name, person] : people) {
        // He as he is, not in a disguise.
        const auto rank = [&](const Outfit& outfit) {
            return std::tuple(outfit.film, outfit.odd, files_[outfit.files.front()].stem.size());
        };
        const auto best = std::min_element(person.outfits.begin(), person.outfits.end(),
                                           [&](const Outfit& a, const Outfit& b) { return rank(a) < rank(b); });
        std::rotate(person.outfits.begin(), best, best + 1);
        const File& main = files_[person.outfits.front().files.front()];
        std::vector<Shows> shows;
        for (const Outfit& outfit : person.outfits)
            for (const u32 file : outfit.files)
                shows.push_back(
                    {files_[file].model, shows.empty() ? std::string() : titles_.LookOf(files_[file].stem, main.stem)});
        const std::vector<std::string_view> names = person.names.Ranked();
        const std::string_view kind = person.kind ? person.kind->name : main.kind;
        Put({Own(kCharacters), Own("Story characters"), Own(FolderOf(person.kind ? person.kind->type : main.type)),
             kind.empty() ? NameId(0) : Own(kind)},
            name, names.empty() ? TitleOf(main).text : names.front(), {}, shows);
    }
}

void Sorter::PutCharacters() {
    struct Race {
        std::string_view name;
        bool playable = false;
        std::string_view side;
    };
    constexpr std::string_view kBothSides = "Both factions";
    std::unordered_map<std::string, Race> races;
    if (const auto table = part_.tables.Open("chrraces", 1305311, 36))
        EachRow(*table, [&](const db::Row& row) {
            std::string file;
            for (const char c : S(row, 1))
                file.push_back(static_cast<char>(LowerAscii(c)));
            Race& race = races.try_emplace(std::move(file), Race{Keep(S(row, 2))}).first->second;
            if (I(row, 28) < 0)
                return;
            race.playable = true;
            // One that can choose has a row for each side.
            const i32 id = I(row, 36);
            const std::string_view side = id == 0 ? "Alliance" : id == 1 ? "Horde" : kBothSides;
            race.side = race.side.empty() || race.side == side ? side : kBothSides;
        });
    struct Version {
        const Model* model = nullptr;
        std::string_view stem;
        bool hd = false, old = false, upright = false;
    };
    std::map<std::string, std::vector<Version>> bodies;
    for (const Model& model : part_.models.All()) {
        if (!IsCharacter(model) || part_.rows.Has(model.file))
            continue;
        Version version{&model, model.Stem()};
        std::string body(version.stem);
        const auto without = [&](std::string_view part) {
            const usize at = body.find(part);
            if (at != std::string::npos)
                body.erase(at, part.size());
            return at != std::string::npos;
        };
        version.hd = without("_hd");
        version.old = without("_sdr");
        version.upright = without("upright");
        without("_low");
        bodies[body].push_back(version);
    }
    for (auto& [body, versions] : bodies) {
        std::stable_sort(versions.begin(), versions.end(), [](const Version& a, const Version& b) {
            return std::tuple(!a.hd, a.old, a.upright) < std::tuple(!b.hd, b.old, b.upright);
        });
        const std::string_view path = versions.front().model->path;
        std::string_view folder = path.substr(path.find('/') + 1);
        folder = folder.substr(0, folder.find('/'));
        // The dragons of skyriding, and what is made of parts like them.
        if (folder.starts_with("rostrum") || folder.starts_with("companion")) {
            for (const Version& version : versions) {
                const std::string_view own = version.stem.substr(folder.starts_with("rostrum") ? 7 : 9);
                const NameCounts& names = Of(version.model).mounts;
                const CreatureTitle title = names.All().empty() ? titles_.OfFile(own) : titles_.Of(own, names, true);
                Put({Own(kMounts), Own("Skyriding companions")}, version.stem, title.text, {},
                    std::array{Shows{version.model, {}}});
            }
            continue;
        }
        while (folder.ends_with('_'))
            folder.remove_suffix(1);
        const auto race = races.find(std::string(folder));
        std::string title;
        if (race != races.end()) {
            title = race->second.name;
            if (body.ends_with("male"))
                title.append(", ").append(Word(body.ends_with("female") ? "female" : "male"));
        } else {
            title = titles_.OfFile(body).text;
        }
        std::vector<Shows> shows;
        for (const Version& version : versions) {
            std::string look;
            if (!shows.empty()) {
                if (version.upright)
                    look = Word("Upright");
                if (version.old)
                    look.append(look.empty() ? "" : ", ").append(Word("Standard detail"));
                if (look.empty())
                    look = versions.front().hd ? Word("Classic version") : version.stem;
            }
            shows.push_back({version.model, std::move(look)});
        }
        if (race != races.end() && race->second.playable)
            Put({Own(kCharacters), Own("Playable races"), Own(race->second.side)}, body, title, {}, shows);
        else
            Put({Own(kCharacters), Own("Other peoples")}, body, title, {}, shows);
    }
}

void Sorter::PutMounts() {
    struct Mount {
        const Model* model = nullptr;
        std::string_view stem;
        CreatureType type = CreatureType::Mechanical;
        std::string_view kind = "Cars, bikes and carts";
    };
    std::vector<Mount> mounts;
    std::unordered_set<const Model*> creatures;
    for (const File& file : files_) {
        creatures.insert(file.model);
        if (file.kind.empty() || hidden_.contains(file.model))
            continue;
        const WordList words = words_.Of(file.stem);
        const bool named = std::find(words.begin(), words.end(), "mount") != words.end() ||
                           (!words.empty() && IsOneOf(words[0], "riding vicious"));
        if (named || Of(file.model).mount)
            mounts.push_back({file.model, file.stem, file.type, file.kind});
    }
    // A cart or a boat of the world that somebody rides.
    for (const auto& [model, known] : known_)
        if (known.mount && !creatures.contains(model) && !IsCharacter(*model) && !part_.rows.Has(model->file))
            mounts.push_back({model, model->Stem()});
    std::sort(mounts.begin(), mounts.end(), [](const Mount& a, const Mount& b) { return a.model->id < b.model->id; });

    std::unordered_map<std::string_view, usize> byStem, ofKind;
    for (usize i = 0; i < mounts.size(); ++i) {
        byStem.emplace(mounts[i].stem, i);
        ++ofKind[mounts[i].kind];
    }
    std::vector<std::vector<Shows>> looks(mounts.size());
    std::vector<usize> mainOf(mounts.size());
    for (usize i = 0; i < mounts.size(); ++i) {
        mainOf[i] = i;
        // One that the game has no mount of is another look of the one it is named after.
        if (Of(mounts[i].model).mounts.All().empty())
            TryShorterNames(mounts[i].stem, [&](std::string_view name) {
                const auto it = byStem.find(name);
                if (it == byStem.end() || Of(mounts[it->second].model).mounts.All().empty())
                    return false;
                mainOf[i] = it->second;
                return true;
            });
    }
    for (usize i = 0; i < mounts.size(); ++i)
        if (const usize main = mainOf[i]; main == i)
            looks[i].insert(looks[i].begin(), Shows{mounts[i].model, {}});
        else
            looks[main].push_back({mounts[i].model, titles_.LookOf(mounts[i].stem, mounts[main].stem)});
    for (usize i = 0; i < mounts.size(); ++i) {
        if (looks[i].empty())
            continue;
        const Mount& main = mounts[i];
        std::string_view folder = main.kind;
        if (ofKind[main.kind] < kFewMounts || main.kind == RestOf(main.type))
            folder = main.type == CreatureType::Beast        ? "Other beasts"
                     : main.type == CreatureType::Dragonkin  ? "Other dragonkin"
                     : main.type == CreatureType::Mechanical ? "Machines"
                     : main.type == CreatureType::Thing      ? "Carpets, brooms and books"
                                                             : "Other creatures";
        const NameCounts& names = Of(main.model).mounts;
        const CreatureTitle title =
            names.All().empty() ? titles_.Of(main.stem, Of(main.model).creatures) : titles_.Of(main.stem, names, true);
        std::string note;
        if (names.All().size() > 1)
            note = std::to_string(names.All().size()) + " " + std::string(Word("looks"));
        Put({Own(kMounts), Own(folder)}, main.stem, title.text, note, looks[i]);
    }
}

void Sorter::PutPets() {
    std::map<std::pair<u32, u32>, std::pair<const Model*, NameCounts>> rows; // By family and model.
    for (const auto& [model, known] : known_)
        for (const Known::Pet& pet : known.pets)
            if (pet.family < std::size(kFamilies) && !hidden_.contains(model)) {
                auto& row = rows[{pet.family, model->id}];
                row.first = model;
                if (!pet.name.empty())
                    row.second.Add(pet.name);
            }
    for (const auto& [key, row] : rows) {
        const auto& [model, names] = row;
        if (!IsCreature(*model) && !IsCharacter(*model) && part_.rows.Has(model->file))
            continue;
        const CreatureTitle title = titles_.Of(model->Stem(), names, true);
        std::string note;
        if (names.All().size() > 1)
            note = std::to_string(names.All().size()) + " " + std::string(Word("pets"));
        Put({Own(kPets), Own(kFamilies[key.first])}, std::to_string(key.second), title.text, note,
            std::array{Shows{model, {}}});
    }
}

void Sorter::PutBosses() {
    std::stable_sort(bosses_.begin(), bosses_.end(), [](const Boss& a, const Boss& b) {
        return std::tuple(a.instance, a.model->id, a.encounter, a.order) <
               std::tuple(b.instance, b.model->id, b.encounter, b.order);
    });
    for (usize i = 0, end = 0; i < bosses_.size(); i = end) {
        const Boss& boss = bosses_[i];
        std::vector<std::string_view> names;
        for (end = i;
             end < bosses_.size() && bosses_[end].instance == boss.instance && bosses_[end].model == boss.model; ++end)
            if (std::find(names.begin(), names.end(), bosses_[end].name) == names.end())
                names.push_back(bosses_[end].name);
        const Model* model = boss.model;
        if (hidden_.contains(model))
            continue;
        std::string title(names[0]);
        if (names.size() > 1)
            title.append(" / ").append(names[1]).append(names.size() > 2 ? " / ..." : "");
        const Journal::Instance& in = part_.journal.instances[boss.instance];
        const bool dated = in.expansion < kExpansions;
        const NameId expansion = Own(dated ? ExpansionName(in.expansion) : "Other");
        const std::string key = std::to_string(in.id) + " " + std::to_string(model->id);
        const std::array shows{Shows{model, {}}};
        Put({Own(kBosses), expansion, part_.names.Text(in.name)}, key, title, titles_.OfFile(model->Stem()).text,
            shows);
        if (dated && !in.world)
            Put({Own("Dungeons and raids"), expansion, Journal::Place(in, part_.names), Own(kBosses)}, key, title, {},
                shows);
    }
}

} // namespace

void SortCreatures(Part& part) {
    Sorter(part).Run();
}

} // namespace whiteout::flakes::io::wow::smart

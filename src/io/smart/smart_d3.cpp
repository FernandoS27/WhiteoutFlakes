#if WDX_ENABLE_D3

#include "io/smart/d3_names.h"
#include "io/smart/read_files.h"
#include "io/smart/smart_diablo.h"
#include "io/smart/smart_games.h"

#include "io/d3/d3_plain_looks.h"
#include "io/progress.h"
#include "io/storage/casc_registry.h"

#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d3/native/character.h>
#include <whiteout/sno/d3/native/d3_native.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::io {

namespace {

namespace sno = ::whiteout::sno;
namespace d3n = ::whiteout::sno::d3::native;

/// The tag an actor has its kind of gizmo under.
constexpr u32 kGizmoKindTag = 0x10301;
/// Fewer rows of a place than this are with the others.
constexpr usize kFewOfPlace = 4;
/// A model of more items than this is not called as one of them: what all belts look
/// like on the ground.
constexpr usize kNamesOfItem = 3;

/// One of the game's text files, by the hash of its keys: the engine's own way,
/// blind to case.
using Texts = std::unordered_map<u32, std::string>;

std::string_view Find(const Texts& texts, u32 key) {
    const auto it = texts.find(key);
    return it == texts.end() ? std::string_view() : std::string_view(it->second);
}

/// Whether players read it: some texts are a file's name, or say `[temp]` or `{PH}`.
bool IsRealName(std::string_view name) {
    return !name.empty() && name.front() != '[' && name.front() != '{' && !name.starts_with("TEMP") &&
           name.find('_') == std::string_view::npos;
}

/// Whether @p stem, an actor's name in small letters, is not of the common creature
/// that @p model shows: of a unique one, or one for an event, a rift or a patch.
bool IsSpecial(std::string_view stem, std::string_view model) {
    const std::string_view rest = stem.starts_with(model) ? stem.substr(model.size()) : stem;
    static constexpr std::array<std::string_view, 16> kSpecial = {
        "unique", "event", "boss",    "setdung", "lr_",  "adventure", "bounty",    "ghost",
        "test",   "temp",  "corpse",  "dead",    "uber", "summoned",  "challenge", "spawner"};
    return std::any_of(kSpecial.begin(), kSpecial.end(),
                       [&](std::string_view word) { return rest.find(word) != std::string_view::npos; }) ||
           (rest.size() > 1 && rest[0] == 'p' && rest[1] >= '0' && rest[1] <= '9');
}

/// What is counted most, and the first of several.
template <typename Key>
Key Commonest(const std::map<Key, u32>& counts, Key none) {
    const auto most =
        std::max_element(counts.begin(), counts.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    return most == counts.end() ? none : most->first;
}

struct ActorRow {
    u32 file = 0;
    i32 id = 0;
    bool read = false;
    ActorType type = ActorType::Invalid;
    i32 object = -1;
    i32 monster = -1; ///< What its `.mon` says of its kind.
    std::string_view model;
};

struct Model {
    std::string_view name;
    u32 file = kNoIndex;
    std::vector<const ActorRow*> actors;
    bool particles = false; ///< One actor of a model that has nothing to see itself.

    bool DrawnBy(ActorType type) const {
        return std::any_of(actors.begin(), actors.end(), [&](const ActorRow* actor) { return actor->type == type; });
    }
    /// Whether it is an effect's: an item or a prop may borrow it, as `rageSphere`.
    bool IsEffect() const {
        const auto effects = std::count_if(actors.begin(), actors.end(), [](const ActorRow* actor) {
            return actor->type == ActorType::ClientEffect || actor->type == ActorType::Projectile;
        });
        return static_cast<usize>(effects) * 2 > actors.size();
    }
};

D3Use UseOf(const Model& model) {
    D3Use use;
    std::map<i32, u32> objects, monsters;
    for (const ActorRow* actor : model.actors) {
        use.types |= 1u << static_cast<u32>(actor->type);
        // Doors and chests are kinds that say nothing (D3FolderOf).
        if (actor->object > 1)
            ++objects[actor->object];
        if (actor->monster >= 0)
            ++monsters[actor->monster];
    }
    if (model.particles)
        use.types = 1u << static_cast<u32>(ActorType::ClientEffect);
    else if (model.IsEffect())
        for (const ActorType borrower : {ActorType::Item, ActorType::ServerProp, ActorType::Environment})
            use.types &= ~(1u << static_cast<u32>(borrower));
    use.object = Commonest(objects, -1);
    use.monster = Commonest(monsters, -1);
    return use;
}

class Reader {
public:
    explicit Reader(const SmartGame& game)
        : game_(game), storage_(game.casc.Storage()), out_(game.list, game.words) {}

    StorageViewPtr Run() {
        const auto toc = storage_.readFile("Base\\CoreTOC.dat");
        if (!toc || !toc_.parse(*toc))
            return nullptr;
        game_.progress.Begin("Sorting models", 10);
        FindActors();
        {
            ProgressMonitor step = game_.progress.Split(8);
            step.Begin("Reading actors", actors_.size());
            if (!ForEachFile(actors_.size(), step, [&](usize i) { ReadActor(actors_[i]); }))
                return nullptr;
        }
        FindModels();
        ReadItems();
        SortItems();
        SortModels();
        WriteRows();
        AddRest();
        return out_.Finish();
    }

private:
    struct ItemUse {
        std::string_view type, name;
    };
    struct Item {
        std::string model;
        std::string plain; ///< Its key among the names, of a plain one.
        std::map<std::string_view, u32> types, names;
        std::vector<DiabloView::Look> looks;
    };
    /// A row to be. Its folder is made when it is known how many there are in it.
    struct Row {
        SmartWord top = SmartWord::Other, in = SmartWord::Other;
        std::string_view folder; ///< What the game calls it, instead of `in`.
        std::string_view title;  ///< Empty for the file's name.
        std::string model;
        std::vector<DiabloView::Look> looks;
    };

    std::string_view NameOf(i32 id) const {
        const sno::TocEntry* entry = id > 0 ? toc_.findById(id) : nullptr;
        return entry ? std::string_view(entry->name) : std::string_view();
    }
    std::string_view StemOf(const ActorRow& actor) const {
        return FileStem(game_.list.Name(actor.file));
    }

    /// Each file is read once and kept: the rows have their names from there.
    const Texts& TextsOf(std::string_view stem) {
        const auto [at, fresh] = texts_.try_emplace(std::string(stem));
        Texts& out = at->second;
        if (!fresh)
            return out;
        for (const std::string& locale : {game_.words.locale, std::string("enUS"), std::string("enGB")}) {
            const auto bytes = storage_.readFile(locale + "\\StringList\\" + at->first + ".stl");
            const auto list = bytes ? d3n::parseStringList(*bytes) : std::nullopt;
            if (!list)
                continue;
            out.reserve(list->arEntries.size());
            for (const auto& e : list->arEntries)
                if (const std::string_view key = d3n::stlText(e.szKey); !key.empty()) {
                    // A few begin with a space.
                    std::string_view value = d3n::stlText(e.szValue);
                    value.remove_prefix(std::min(value.find_first_not_of(' '), value.size()));
                    out.emplace(d3n::gbidHash(key), value);
                }
            break;
        }
        return out;
    }

    void FindActors() {
        const StorageList& list = game_.list;
        const u32 folder = list.raw.FindFolder("Base\\Actor");
        if (folder == kNoIndex)
            return;
        std::unordered_map<std::string, i32> ids;
        for (const sno::TocEntry& e : toc_.entriesForGroup(sno::SnoGroup::Actor))
            ids.emplace(LowerText(e.name), e.snoId);
        const StorageFolder& in = list.raw.folders[folder];
        actors_.resize(in.itemCount);
        for (u32 i = 0; i < in.itemCount; ++i) {
            actors_[i].file = in.firstItem + i;
            if (const auto id = ids.find(LowerText(StemOf(actors_[i]))); id != ids.end())
                actors_[i].id = id->second;
        }
    }

    void ReadActor(ActorRow& row) const {
        const auto bytes = storage_.readFile(game_.list.ArchivePath(row.file));
        const auto actor = bytes ? d3n::parseActor(*bytes) : std::nullopt;
        if (!actor)
            return;
        row.read = true;
        row.type = static_cast<ActorType>(actor->eActorType);
        row.model = NameOf(actor->snoAppearance.id);
        for (const auto& tag : actor->arTagMap)
            if (tag.dwTagId == kGizmoKindTag)
                row.object = static_cast<i32>(tag.dwValue);
        if (row.type != ActorType::Monster)
            return;
        const std::string_view monster = NameOf(actor->snoMonster.id);
        const auto said = monster.empty() ? std::nullopt
                                          : storage_.readFile("Base\\Monster\\" + std::string(monster) + ".mon");
        // The asset's header, then its flags and three ids: the parser has no
        // struct of these.
        constexpr usize kKindAt = 40;
        if (said && said->size() >= kKindAt + 4)
            std::memcpy(&row.monster, said->data() + kKindAt, 4);
    }

    // Tests and marks are put away here, and what only makes particles is a row for
    // each actor: that is another effect every time.
    void FindModels() {
        const StorageList& list = game_.list;
        if (const u32 folder = list.raw.FindFolder("Base\\Appearance"); folder != kNoIndex) {
            const StorageFolder& in = list.raw.folders[folder];
            for (u32 file = in.firstItem; file < in.firstItem + in.itemCount; ++file) {
                const std::string_view name = FileStem(list.Name(file));
                if (IsD3Mark(D3BareName(name)))
                    marks_.emplace(LowerText(name), file);
                else
                    models_[LowerText(name)] = {name, file, {}, false};
            }
        }
        for (const ActorRow& row : actors_) {
            const std::string bare = D3BareName(row.model);
            const bool mark = IsD3Mark(bare);
            const bool shows = row.type == ActorType::ClientEffect || row.type == ActorType::Projectile ||
                               row.type == ActorType::Item;
            if (mark)
                marks_.erase(LowerText(row.model));
            if (!row.read) {
                out_.AddFile(row.file, out_.Top(SmartWord::Other));
            } else if ((mark && !shows) || IsHiddenName(StemOf(row))) {
                out_.AddFile(row.file, out_.Placeholders());
                hidden_.emplace(LowerText(row.model));
            } else if (mark || IsD3Emitter(bare)) {
                Model& model = models_[LowerText(row.model) + '\n' + LowerText(StemOf(row))];
                model.name = StemOf(row);
                model.particles = true;
                model.actors.push_back(&row);
                hidden_.emplace(LowerText(row.model));
            } else {
                Model& model = models_[LowerText(row.model)];
                if (model.name.empty())
                    model.name = row.model;
                model.actors.push_back(&row);
            }
        }
        for (const auto& [name, file] : marks_)
            out_.AddFile(file, out_.Placeholders());
        // A model whose only actors are elsewhere has been shown with them.
        std::erase_if(models_, [&](const auto& entry) {
            return entry.second.actors.empty() && hidden_.contains(entry.first);
        });
    }

    // The tables have the legendary items alone.
    void ReadItems() {
        const Texts &names = TextsOf("Items"), &types = TextsOf("ItemTypeNames");
        for (const sno::TocEntry& e : toc_.entriesForGroup(sno::SnoGroup::GameBalance)) {
            const auto bytes = storage_.readFile("Base\\GameBalance\\" + e.name + ".gam");
            const auto table = bytes ? d3n::parseGameBalance(*bytes) : std::nullopt;
            if (!table)
                continue;
            for (const auto& item : table->arItems)
                if (item.snoActor.id > 0)
                    uses_[item.snoActor.id].push_back(
                        {Find(types, item.gbidItemType), Find(names, d3n::gbidHash(std::string_view(item.szName)))});
        }
    }

    void TakeItem(Item& item, const Model& model) {
        if (model.actors.empty())
            item.looks.push_back({model.file, {}});
        for (const ActorRow* actor : model.actors) {
            const auto uses = uses_.find(actor->id);
            if (uses == uses_.end()) {
                item.looks.push_back({actor->file, {}});
                continue;
            }
            for (const ItemUse& use : uses->second) {
                const std::string_view name = IsRealName(use.name) ? use.name : std::string_view();
                if (!name.empty())
                    ++item.names[name];
                if (IsRealName(use.type))
                    ++item.types[use.type];
                // One look is often several items' with one name.
                if (std::none_of(item.looks.begin(), item.looks.end(), [&](const DiabloView::Look& look) {
                        return look.file == actor->file && look.name == name;
                    }))
                    item.looks.push_back({actor->file, name});
            }
        }
    }

    // An item is there for each class and sex, for each side of the body, and as it
    // lies on the ground: they are one row. The files' names tell what it is, and what
    // a plain one is called (d3_plain_looks.h); the tables have the others' names.
    void SortItems() {
        std::map<std::string, Item> items;
        // The Crusader's and the Necromancer's cuts came later, with files of their own:
        // `x1_Helm_norm_base_02` is a Leather Hood as `Helm_norm_base_02` is.
        const auto keyOf = [](const std::string& whole) {
            const auto plain = D3PlainLookOf(whole);
            return plain && !plain->nameKey.empty() ? plain->nameKey : LowerText(whole);
        };
        std::erase_if(models_, [&](const auto& entry) {
            const Model& model = entry.second;
            if (!model.DrawnBy(ActorType::Item) || model.IsEffect() || model.DrawnBy(ActorType::Monster) ||
                model.DrawnBy(ActorType::Critter) || IsHiddenName(model.name))
                return false;
            const std::string whole = D3WholeItem(model.name);
            Item& item = items[keyOf(whole)];
            if (item.model.empty() || whole.size() < item.model.size())
                item.model = whole;
            if (const auto plain = D3PlainLookOf(whole))
                item.plain = plain->nameKey;
            TakeItem(item, model);
            return true;
        });
        // Cuts of an item that only an effect draws, or nothing at all.
        std::erase_if(models_, [&](const auto& entry) {
            const Model& model = entry.second;
            const auto item = items.find(keyOf(D3WholeItem(model.name)));
            if (item == items.end() || (UseOf(model).types & ~(1u << static_cast<u32>(ActorType::ClientEffect))) != 0)
                return false;
            TakeItem(item->second, model);
            return true;
        });
        const Texts &names = TextsOf("Items"), &types = TextsOf("ItemTypeNames");
        for (auto& [key, item] : items) {
            Row row{SmartWord::Items, SmartWord::OtherItems, {}, {}, item.model, std::move(item.looks)};
            row.folder = Find(types, d3n::gbidHash(D3TypeOfFamily(D3ItemFamily(item.model))));
            if (row.folder.empty())
                row.folder = Commonest(item.types, std::string_view());
            if (!item.plain.empty())
                row.title = Find(names, d3n::gbidHash(item.plain));
            if (row.title.empty() && item.names.size() <= kNamesOfItem)
                row.title = Commonest(item.names, std::string_view());
            // Of a weapon there is one that is not on the ground.
            const std::string whole = LowerText(item.model);
            std::stable_partition(row.looks.begin(), row.looks.end(), [&](const DiabloView::Look& look) {
                return LowerText(FileStem(game_.list.Name(look.file))) == whole;
            });
            rows_.push_back(std::move(row));
        }
    }

    /// The name of the row a model is in: its own, or that of the thing it is one
    /// more model of.
    std::string RowKey(const std::string& name, const Model& model, const D3Folder& folder) const {
        if (folder.top == SmartWord::Classes && folder.in == SmartWord::Classes) {
            // `Wizard_Male`, `_characterSelect`, `_oneBatch`
            const std::string bare = D3BareName(name);
            const usize sex = bare.find("male");
            return sex == std::string::npos ? name : bare.substr(0, sex + 4);
        }
        // What is left when it breaks.
        constexpr std::string_view kDebris = "_client";
        if (name.ends_with(kDebris) && !model.DrawnBy(ActorType::Gizmo) && !model.DrawnBy(ActorType::Monster))
            if (std::string of = name.substr(0, name.size() - kDebris.size()); models_.contains(of))
                return of;
        return name;
    }

    /// Some models are called for what they look like alone, as `doubleStrike`: their
    /// actors tell whose they are, where these agree.
    D3Folder PlaceOf(const Model& model, const D3Use& use) const {
        const D3Folder own = D3FolderOf(model.name, use);
        if (!own.IsRest() || model.actors.empty())
            return own;
        const D3Folder told = D3FolderOf(StemOf(*model.actors.front()), use);
        const bool agree = std::all_of(model.actors.begin(), model.actors.end(), [&](const ActorRow* actor) {
            return D3FolderOf(StemOf(*actor), use) == told;
        });
        return agree && told.top != SmartWord::Placeholders ? told : own;
    }

    void SortModels() {
        std::unordered_set<std::string> scenes;
        for (const sno::TocEntry& e : toc_.entriesForGroup(sno::SnoGroup::Scene))
            scenes.insert(LowerText(e.name));
        struct Group {
            std::string_view name;
            D3Folder folder;
            std::vector<const Model*> models;
        };
        std::map<std::string, Group> groups;
        for (const auto& [name, model] : models_) {
            D3Use use = UseOf(model);
            use.scene = scenes.contains(name);
            const D3Folder folder = PlaceOf(model, use);
            Group& group = groups[RowKey(name, model, folder)];
            // The shortest is the thing itself.
            if (group.models.empty() || model.name.size() < group.name.size()) {
                group.name = model.name;
                group.folder = folder;
            }
            group.models.push_back(&model);
        }
        for (const auto& [key, group] : groups) {
            const std::string_view folder =
                group.folder.name.key.empty()
                    ? std::string_view()
                    : Find(TextsOf(group.folder.name.list), d3n::gbidHash(group.folder.name.key));
            const bool named = !group.folder.name.key.empty();
            Row row{group.folder.top, named ? Rest(group.folder.top) : group.folder.in, folder, {},
                    std::string(group.name), {}};
            AddLooks(row, group.models);
            rows_.push_back(std::move(row));
        }
    }

    /// Where in @p top the few of a place are, and those of one the game has no name for.
    static SmartWord Rest(SmartWord top) {
        switch (top) {
        case SmartWord::Monsters:
            return SmartWord::OtherMonsters;
        case SmartWord::Items:
            return SmartWord::OtherItems;
        case SmartWord::Scenery:
            return SmartWord::Props;
        case SmartWord::SkillsAndEffects:
            return SmartWord::Other;
        default:
            return top;
        }
    }

    // A row opens, and is called as, the common creature its model is of: the actor with
    // the model's name, or what most others are. A unique one lends its name to no other.
    void AddLooks(Row& row, const std::vector<const Model*>& models) {
        enum Order : int { Own, OwnA, More, OwnUnnamed, Others, Special, Unnamed };
        struct Candidate {
            std::tuple<int, u32, usize> order;
            DiabloView::Look look;
        };
        const Texts& monsters = TextsOf("Monsters");
        const std::string main = LowerText(row.model);
        std::map<std::string_view, u32> counts;
        std::vector<Candidate> all;
        for (const Model* model : models) {
            if (model->actors.empty())
                all.push_back({{Unnamed + 1, 0, 0}, {model->file, {}}});
            for (const ActorRow* actor : model->actors) {
                const std::string stem = LowerText(StemOf(*actor));
                std::string_view name;
                if ((actor->type == ActorType::Monster || actor->type == ActorType::Critter) &&
                    row.top != SmartWord::Classes)
                    name = Find(monsters, d3n::gbidHash(stem));
                if (!IsRealName(name))
                    name = {};
                const bool own = stem == main, ownA = stem == main + "_a";
                int order = Unnamed;
                if (name.empty())
                    // Somebody has a name, whichever of the actors has it.
                    order = (own || ownA) && row.top != SmartWord::Characters ? OwnUnnamed : Unnamed;
                else if (own || ownA)
                    order = own ? Own : OwnA;
                else if (IsSpecial(stem, main))
                    order = Special;
                else
                    order = std::string_view(stem).starts_with(main) ? More : Others;
                all.push_back({{order, 0, stem.size()}, {actor->file, name}});
                ++counts[name];
            }
        }
        for (Candidate& each : all)
            std::get<1>(each.order) = ~counts[each.look.name];
        const auto lead = std::min_element(all.begin(), all.end(),
                                           [](const Candidate& a, const Candidate& b) { return a.order < b.order; });
        std::rotate(all.begin(), lead, lead + 1);
        for (const Candidate& each : all)
            row.looks.push_back(each.look);
        row.title = row.looks.front().name;
    }

    u32 FolderOf(const Row& row, usize count) {
        if (row.top == SmartWord::Placeholders)
            return out_.Placeholders();
        if (row.top == SmartWord::Items)
            return out_.ItemFolder(row.folder, count);
        if (!row.folder.empty() && count >= kFewOfPlace)
            return out_.In(row.top, row.folder);
        if (row.in == row.top)
            return out_.Top(row.top);
        switch (row.in) {
        case SmartWord::Bosses:
            return out_.In(row.top, row.in, 0);
        case SmartWord::Other:
        case SmartWord::OtherMonsters:
        case SmartWord::OtherObjects:
            return out_.In(row.top, row.in, SmartViewBuilder::kLast);
        default:
            return out_.In(row.top, row.in);
        }
    }

    void WriteRows() {
        std::map<std::tuple<SmartWord, SmartWord, std::string_view>, usize> sizes;
        for (const Row& row : rows_)
            ++sizes[{row.top, row.in, row.folder}];
        std::vector<u32> folders;
        std::map<std::pair<u32, std::string_view>, u32> titles;
        for (const Row& row : rows_) {
            folders.push_back(FolderOf(row, sizes[{row.top, row.in, row.folder}]));
            ++titles[{folders.back(), row.title}];
        }
        // A dozen villagers are told apart by their models.
        for (usize i = 0; i < rows_.size(); ++i) {
            const Row& row = rows_[i];
            std::string title(row.title);
            if (title.empty() && row.looks.size() > 1)
                title = row.model;
            else if (!title.empty() && titles[{folders[i], row.title}] > 1)
                title += " (" + row.model + ")";
            out_.AddRow(folders[i], title, row.looks);
        }
    }

    void AddRest() {
        const StorageList& list = game_.list;
        const u32 actors = list.raw.FindFolder("Base\\Actor"), models = list.raw.FindFolder("Base\\Appearance");
        for (u32 f = 0; f < list.raw.folders.size(); ++f) {
            const StorageFolder& in = list.raw.folders[f];
            for (u32 file = in.firstItem; f != actors && f != models && file < in.firstItem + in.itemCount; ++file)
                out_.AddFile(file, list.files[file].Type() == BrowseType::Textures ? out_.Textures()
                                                                                   : out_.Top(SmartWord::Other));
        }
    }

    const SmartGame& game_;
    const ::whiteout::storages::casc::Storage& storage_;
    DiabloView out_;
    sno::CoreToc toc_;
    std::vector<ActorRow> actors_;
    std::map<std::string, Texts> texts_;
    std::map<std::string, Model> models_; ///< By name in small letters.
    std::map<std::string, u32> marks_;    ///< The files of marks no actor has.
    std::unordered_set<std::string> hidden_;
    std::unordered_map<i32, std::vector<ItemUse>> uses_; ///< By actor.
    std::vector<Row> rows_;
};

} // namespace

StorageViewPtr SmartViewOfDiablo3(const SmartGame& game) {
    return Reader(game).Run();
}

} // namespace whiteout::flakes::io

#endif // WDX_ENABLE_D3

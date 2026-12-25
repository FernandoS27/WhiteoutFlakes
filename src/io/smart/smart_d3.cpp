#if WDX_ENABLE_D3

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
#include <optional>

namespace whiteout::flakes::io {

namespace {

namespace sno = ::whiteout::sno;
namespace d3n = ::whiteout::sno::d3::native;

/// What a `.mon` says of its kind, as the game's program names it.
struct MonsterKind {
    i32 type = -1, race = 0, rank = 0;
};

SmartWord MonsterFolder(const MonsterKind& m) {
    constexpr i32 kBoss = 7;
    if (m.rank == kBoss)
        return SmartWord::Bosses;
    switch (m.race) {
    case 1:
        return SmartWord::Fallen;
    case 2:
        return SmartWord::Goatmen;
    case 4:
        return SmartWord::Skeletons;
    case 5:
        return SmartWord::Zombies;
    case 6:
        return SmartWord::Spiders;
    case 7:
        return SmartWord::Triune;
    case 8:
        return SmartWord::WoodWraiths;
    case 3: // Rogue
    case 9:
        return SmartWord::Humans;
    case 10:
        return SmartWord::Animals;
    case 11:
        return SmartWord::TreasureGoblins;
    case 12:
        return SmartWord::Angels;
    default:
        break;
    }
    switch (m.type) {
    case 0:
        return SmartWord::OtherUndead;
    case 1:
        return SmartWord::OtherDemons;
    case 2:
        return SmartWord::OtherBeasts;
    case 3:
        return SmartWord::Humans;
    case 4:
        return SmartWord::Breakables;
    case 5:
        return SmartWord::Scenery;
    case 6:
    case 7:
        return SmartWord::Allies;
    case 8:
        return SmartWord::Helpers;
    case 9:
        return SmartWord::Angels;
    default:
        return SmartWord::OtherMonsters;
    }
}

/// One of the game's text files, by the hash of its keys: the engine's own way,
/// blind to case.
using Texts = std::unordered_map<u32, std::string>;

struct ItemUse {
    std::string folder, name;
};

/// The item an actor is a part or a cut of, by its name: `shoulderPad_wizF_norm_base_02_L`
/// is of `shoulderPads_norm_base_02`, `Axe_norm_base_flippy_01` of `Axe_norm_base_01`.
/// Empty when it is one itself.
std::string WholeItemOf(std::string_view stem) {
    static constexpr std::array<std::string_view, 17> kParts = {
        "barbm", "barbf", "cdrm", "cdrf", "dhm", "dhf", "monkm", "monkf", "nmm",
        "nmf",   "wdm",   "wdf",  "wizm", "wizf", "flippy", "l", "r"};
    const std::string lower = LowerText(stem);
    std::string out;
    for (std::string_view rest = lower; !rest.empty();) {
        const usize cut = rest.find('_');
        const std::string_view word = rest.substr(0, cut);
        rest = cut == std::string_view::npos ? std::string_view() : rest.substr(cut + 1);
        if (std::find(kParts.begin(), kParts.end(), word) != kParts.end())
            continue;
        if (!out.empty())
            out += '_';
        out += word;
        if (word == "shoulderpad")
            out += 's';
    }
    return out == lower ? std::string() : out;
}

class Reader {
public:
    explicit Reader(const SmartGame& game) : game_(game), storage_(game.casc.Storage()) {}

    StorageViewPtr Run() {
        const auto toc = storage_.readFile("Base\\CoreTOC.dat");
        if (!toc || !toc_.parse(*toc))
            return nullptr;
        game_.progress.Begin("Sorting models", 10);
        monsters_ = ReadTexts("Monsters");
        FindActors();
        {
            ProgressMonitor step = game_.progress.Split(8);
            step.Begin("Reading actors", actors_.size());
            if (!ForEachFile(actors_.size(), step, [&](usize i) { ReadActor(actors_[i]); }))
                return nullptr;
        }
        ReadItems();
        return Sort();
    }

private:
    struct ActorRow {
        u32 file = 0;
        i32 id = 0;
        bool read = false;
        ActorType type = ActorType::Invalid;
        i32 object = -1;
        std::string_view model;
        MonsterKind monster;
    };

    std::string_view NameOf(i32 id) const {
        const sno::TocEntry* entry = id > 0 ? toc_.findById(id) : nullptr;
        return entry ? std::string_view(entry->name) : std::string_view();
    }

    Texts ReadTexts(const char* stem) const {
        Texts out;
        for (const std::string& locale : {game_.words.locale, std::string("enUS"), std::string("enGB")}) {
            const auto bytes = storage_.readFile(locale + "\\StringList\\" + stem + ".stl");
            const auto list = bytes ? d3n::parseStringList(*bytes) : std::nullopt;
            if (!list)
                continue;
            out.reserve(list->arEntries.size());
            for (const auto& e : list->arEntries)
                if (const std::string_view key = d3n::stlText(e.szKey); !key.empty())
                    out.emplace(d3n::gbidHash(key), d3n::stlText(e.szValue));
            break;
        }
        return out;
    }

    static std::string_view Find(const Texts& texts, u32 key) {
        const auto it = texts.find(key);
        return it == texts.end() ? std::string_view() : std::string_view(it->second);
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
            if (const auto id = ids.find(LowerText(FileStem(list.Name(actors_[i].file)))); id != ids.end())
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
        if (said && said->size() >= kKindAt + 12) {
            std::memcpy(&row.monster.type, said->data() + kKindAt, 4);
            std::memcpy(&row.monster.race, said->data() + kKindAt + 4, 4);
            std::memcpy(&row.monster.rank, said->data() + kKindAt + 8, 4);
        }
    }

    // The tables have the legendary items, and the plain ones are told by their
    // actors' names (d3_plain_looks.h).
    void ReadItems() {
        const Texts names = ReadTexts("Items"), types = ReadTexts("ItemTypeNames");
        const auto use = [&](i32 actor, u32 type, std::string_view name) {
            const std::string_view folder = Find(types, type);
            items_[actor].push_back({std::string(folder), std::string(name)});
            ++typeSizes_[std::string(folder)];
        };
        for (const sno::TocEntry& e : toc_.entriesForGroup(sno::SnoGroup::GameBalance)) {
            const auto bytes = storage_.readFile("Base\\GameBalance\\" + e.name + ".gam");
            const auto table = bytes ? d3n::parseGameBalance(*bytes) : std::nullopt;
            if (!table)
                continue;
            for (const auto& item : table->arItems)
                if (item.snoActor.id > 0)
                    use(item.snoActor.id, item.gbidItemType, Find(names, d3n::gbidHash(std::string_view(item.szName))));
        }
        for (const ActorRow& row : actors_)
            if (row.type == ActorType::Item && !items_.contains(row.id))
                if (const auto look = D3PlainLookOf(FileStem(game_.list.Name(row.file))))
                    use(row.id, d3n::gbidHash(look->type), Find(names, d3n::gbidHash(look->nameKey)));
        std::unordered_map<std::string, i32> whole;
        for (const ActorRow& row : actors_)
            if (items_.contains(row.id))
                whole.emplace(LowerText(FileStem(game_.list.Name(row.file))), row.id);
        for (const ActorRow& row : actors_)
            if (row.type == ActorType::Item && !items_.contains(row.id))
                if (const auto of = whole.find(WholeItemOf(FileStem(game_.list.Name(row.file)))); of != whole.end()) {
                    const std::vector<ItemUse> uses = items_[of->second];
                    items_[row.id] = uses;
                }
    }

    StorageViewPtr Sort() {
        const StorageList& list = game_.list;
        DiabloView out(list, game_.words, /*diablo4=*/false);
        for (const ActorRow& row : actors_) {
            DiabloView::Actor actor{row.file, row.type, row.object, row.model, {}, {}};
            const std::string_view stem = FileStem(list.Name(row.file));
            if (!row.read) {
                out.AddFile(row.file, out.Top(SmartWord::Other));
            } else if (row.type == ActorType::Monster) {
                const SmartWord word = MonsterFolder(row.monster);
                actor.name = Find(monsters_, d3n::gbidHash(stem));
                out.Add(actor, out.In(SmartWord::Monsters, word,
                                      word == SmartWord::Bosses          ? 0
                                      : word == SmartWord::OtherMonsters ? SmartViewBuilder::kLast
                                                                         : SmartViewBuilder::kByName));
            } else if (row.type == ActorType::CustomBrain) {
                // The heroes of the login screen; one is a monster's arm.
                const bool hero = LowerText(stem).ends_with("_characterselect");
                out.Add(actor, hero ? out.Top(SmartWord::Classes)
                                    : out.In(SmartWord::Monsters, SmartWord::OtherMonsters, SmartViewBuilder::kLast));
            } else if (const auto uses = items_.find(row.id); row.type == ActorType::Item && uses != items_.end()) {
                for (const ItemUse& use : uses->second) {
                    actor.name = use.name;
                    out.Add(actor, out.ItemFolder(use.folder, typeSizes_.at(use.folder)));
                }
            } else {
                out.Add(actor, out.FolderOf(actor));
            }
        }
        const u32 actors = list.raw.FindFolder("Base\\Actor"), models = list.raw.FindFolder("Base\\Appearance");
        for (u32 f = 0; f < list.raw.folders.size(); ++f) {
            const StorageFolder& in = list.raw.folders[f];
            for (u32 file = in.firstItem; f != actors && file < in.firstItem + in.itemCount; ++file) {
                if (f != models)
                    out.AddFile(file, list.files[file].Type() == BrowseType::Textures ? out.Textures()
                                                                                      : out.Top(SmartWord::Other));
                else if (!out.Draws(FileStem(list.Name(file))))
                    out.AddFile(file, out.Top(SmartWord::Unplaced));
            }
        }
        return out.Finish();
    }

    const SmartGame& game_;
    const ::whiteout::storages::casc::Storage& storage_;
    sno::CoreToc toc_;
    std::vector<ActorRow> actors_;
    Texts monsters_;
    std::unordered_map<i32, std::vector<ItemUse>> items_; ///< By actor.
    std::unordered_map<std::string, usize> typeSizes_;    ///< How many items a folder would have.
};

} // namespace

StorageViewPtr SmartViewOfDiablo3(const SmartGame& game) {
    return Reader(game).Run();
}

} // namespace whiteout::flakes::io

#endif // WDX_ENABLE_D3

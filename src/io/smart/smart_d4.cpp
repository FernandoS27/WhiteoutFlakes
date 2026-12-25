#if WDX_ENABLE_D4

#include "io/smart/read_files.h"
#include "io/smart/smart_diablo.h"
#include "io/smart/smart_games.h"

#include "io/progress.h"
#include "io/storage/casc_registry.h"
#include "io/storage/storage_paths.h"

#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/interface.h>
#include <whiteout/sno/sno_value.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>

namespace whiteout::flakes::io {

namespace {

namespace sno = ::whiteout::sno;
using sno::SnoValue;

/// What is kept of an actor from one build to the next, by its content.
struct ActorFact {
    u64 key = 0;
    i32 model = -1;
    i32 family = -1; ///< Of a monster.
    u8 type = 0;
    u8 object = 0xFF;
    u8 flags = 0;
    u8 read = 0;
    u32 zero = 0;
};
static_assert(sizeof(ActorFact) == 24);
constexpr u8 kNpc = 1, kWorldBoss = 2;

const SnoValue* Field(const SnoValue* of, const char* name) {
    if (!of || !of->isObject())
        return nullptr;
    const auto& fields = of->asObject();
    const auto it = fields.find(name);
    return it == fields.end() ? nullptr : &it->second;
}
i32 Number(const SnoValue* v, i32 none) {
    if (!v)
        return none;
    return v->isInt()    ? v->asInt()
           : v->isUint() ? static_cast<i32>(v->asUint())
           : v->isBool() ? static_cast<i32>(v->asBool())
           : v->isByte() ? static_cast<i32>(v->asByte())
                         : none;
}
i32 RefId(const SnoValue* v) {
    return v && v->isRef() ? v->asRef().snoId : -1;
}
const SnoValue* FirstOf(const SnoValue* v) {
    if (!v || !v->isArray() || !v->asArray().isArray())
        return nullptr;
    const auto& rows = v->asArray().asValueData();
    return rows.empty() ? nullptr : &rows[0];
}

/// `JP` of `jajp_base\meta\Actor`; empty for what every region has.
std::string RegionOf(std::string_view path) {
    const std::string_view top = path.substr(0, path.find('\\'));
    if (top.size() != 9 || !top.ends_with("_base"))
        return {};
    std::string out(top.substr(2, 2));
    for (char& c : out)
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - ('a' - 'A'));
    return out;
}

/// A family as a folder: one of the viewer's own words, or a name.
struct FamilyFolder {
    std::optional<SmartWord> word;
    std::string name;
};

/// Of a family the game has no text for, by what its makers call it. Empty for one
/// that is no kind of monster: a season's odds and ends, a hero's skills in a test.
FamilyFolder FolderOfUnnamed(std::string_view family) {
    const std::string lower = LowerText(family);
    const auto has = [&](std::string_view part) { return lower.find(part) != std::string::npos; };
    if (has("boss"))
        return {SmartWord::Bosses, {}};
    if (lower == "wildlife" || lower == "ambient")
        return {SmartWord::Animals, {}};
    if (lower == "treasure_goblin")
        return {SmartWord::TreasureGoblins, {}};
    if (lower == "angel")
        return {SmartWord::Angels, {}};
    if (lower.ends_with("_skills") || lower.ends_with("pet") || lower == "bounty_followers")
        return {SmartWord::Allies, {}};
    // `S02_BloodSeekers`: a season's own.
    if (family.size() > 4 && lower[0] == 's' && lower[3] == '_' && lower[1] >= '0' && lower[1] <= '9')
        family.remove_prefix(4);
    static constexpr std::array<std::string_view, 9> kNoKind = {"npc",         "mount",          "default",
                                                                "fallback",    "quest",          "localevents",
                                                                "harvestnodes", "monsteraffixes", "monsterwarehouse"};
    const std::string plain = LowerText(family);
    if (family.empty() || family.find_first_of("_0123456789 ") != std::string_view::npos || plain == "misc" ||
        std::find(kNoKind.begin(), kNoKind.end(), plain) != kNoKind.end())
        return {};
    // `corruptAmazon`
    FamilyFolder out;
    for (usize i = 0; i < family.size(); ++i) {
        const char c = family[i];
        const bool capital = c >= 'A' && c <= 'Z';
        if (i > 0 && capital)
            out.name += ' ';
        out.name += i == 0 && c >= 'a' && c <= 'z' ? static_cast<char>(c - ('a' - 'A')) : c;
    }
    return out;
}

class Reader {
public:
    explicit Reader(const SmartGame& game) : game_(game), storage_(game.casc.Storage()) {}

    StorageViewPtr Run() {
        sno_ = sno::d4::Game::open([this](const std::string& path) { return storage_.readFile(path); });
        if (!sno_)
            return nullptr;
        ProgressMonitor& m = game_.progress;
        m.Begin("Sorting models", 10);
        // The table finds a name by looking through all of them.
        const auto texts = sno_->toc().entriesForGroup(sno::SnoGroup::StringList);
        texts_.reserve(texts.size());
        for (const sno::TocEntry& text : texts)
            texts_.emplace(LowerText(text.name), text.name);
        FindActors();
        {
            ProgressMonitor step = m.Split(6);
            if (!ReadActors(step))
                return nullptr;
        }
        {
            ProgressMonitor step = m.Split(3);
            if (!ReadItems(step))
                return nullptr;
        }
        {
            ProgressMonitor step = m.Split(1);
            step.Begin("Reading names", actors_.size());
            if (!ForEachFile(actors_.size(), step, [&](usize i) {
                    ActorRow& row = actors_[i];
                    const auto type = static_cast<ActorType>(row.fact.type);
                    if (type == ActorType::Monster || type == ActorType::Gizmo || type == ActorType::Mount)
                        row.name = Name("Actor_", FileStem(game_.list.Name(row.file)), 0);
                }))
                return nullptr;
        }
        return Sort();
    }

private:
    struct ActorRow {
        u32 file = 0;
        ActorFact fact;
        std::string name;
    };
    struct ItemRow {
        i32 type = -1;
        std::string actor; ///< Its name, in lower case.
        std::string name;
    };

    std::string_view NameOf(i32 id) const {
        const sno::TocEntry* entry = id > 0 ? sno_->find(id) : nullptr;
        return entry ? std::string_view(entry->name) : std::string_view();
    }

    /// The text the game shows for `<prefix><name>`, in the viewer's language
    /// where the install has it. @p form 1 is the plural.
    std::string Name(std::string_view prefix, std::string_view name, usize form) const {
        const auto list = texts_.find(LowerText(std::string(prefix) + std::string(name)));
        const auto path = list != texts_.end() ? sno::d4::Game::path(sno::SnoGroup::StringList, list->second)
                                               : std::nullopt;
        if (!path)
            return {};
        std::optional<std::vector<u8>> bytes;
        if (mask_ != 0)
            bytes = storage_.readFile(*path, mask_);
        if (!bytes || bytes->empty())
            bytes = storage_.readFile(*path);
        const auto file = bytes ? sno_->reader().parse(*bytes, sno::SnoGroup::StringList) : std::nullopt;
        if (!file)
            return {};
        for (const sno::d4::StringEntry& entry : sno::d4::readStringList(*file))
            if (entry.label == "Name") {
                std::string text = sno::d4::plainText(entry.text, form);
                // `|Dreg`: the mark of a word with forms, but no forms.
                if (text.starts_with('|'))
                    text.erase(0, 1);
                return text;
            }
        return {};
    }

    template <typename F>
    void ForFolders(std::string_view group, F&& each) const {
        const StorageView& raw = game_.list.raw;
        for (u32 f = 0; f < raw.folders.size(); ++f) {
            const StorageFolder& folder = raw.folders[f];
            if (folder.itemCount != 0 && CompareNames(raw.FolderName(f), group) == 0 &&
                CompareNames(raw.FolderName(folder.parent), "meta") == 0)
                each(folder, RegionOf(raw.PathOf(f)));
        }
    }

    void FindActors() {
        ForFolders("Actor", [&](const StorageFolder& in, const std::string&) {
            for (u32 file = in.firstItem; file < in.firstItem + in.itemCount; ++file)
                actors_.push_back({file, {}, {}});
        });
    }

    // Six tenths of the time this takes, so what was read once is kept.
    bool ReadActors(ProgressMonitor& progress) {
        std::unordered_map<u64, ActorFact> known;
        const std::vector<u8>& kept = game_.facts;
        known.reserve(kept.size() / sizeof(ActorFact));
        for (usize at = 0; at + sizeof(ActorFact) <= kept.size(); at += sizeof(ActorFact)) {
            ActorFact fact;
            std::memcpy(&fact, kept.data() + at, sizeof(fact));
            known.emplace(fact.key, fact);
        }
        std::vector<u32> fresh;
        for (u32 i = 0; i < actors_.size(); ++i) {
            const u64 key = game_.list.files[actors_[i].file].Key();
            const auto it = key != 0 ? known.find(key) : known.end();
            if (it != known.end())
                actors_[i].fact = it->second;
            else
                fresh.push_back(i);
            actors_[i].fact.key = key;
        }
        progress.Begin("Reading actors", fresh.size());
        if (!ForEachFile(fresh.size(), progress, [&](usize i) { ReadActor(actors_[fresh[i]]); }))
            return false;
        std::vector<ActorFact> facts;
        facts.reserve(actors_.size());
        for (const ActorRow& row : actors_)
            if (row.fact.key != 0 && row.fact.read != 0)
                facts.push_back(row.fact);
        std::sort(facts.begin(), facts.end(), [](const ActorFact& a, const ActorFact& b) { return a.key < b.key; });
        game_.facts.resize(facts.size() * sizeof(ActorFact));
        if (!facts.empty())
            std::memcpy(game_.facts.data(), facts.data(), game_.facts.size());
        return true;
    }

    void ReadActor(ActorRow& row) const {
        const auto bytes = storage_.readFile(game_.list.ArchivePath(row.file));
        const auto file = bytes ? sno_->reader().parse(*bytes, sno::SnoGroup::Actor) : std::nullopt;
        if (!file)
            return;
        const SnoValue* root = &file->root;
        const SnoValue* monster = FirstOf(Field(root, "ptMonsterData"));
        ActorFact& fact = row.fact;
        fact.type = static_cast<u8>(Number(Field(root, "eType"), 0));
        fact.object = static_cast<u8>(Number(Field(root, "eActorGizmoType"), -1));
        fact.model = RefId(Field(root, "snoAppearance"));
        fact.family = RefId(Field(monster, "snoMonsterFamily"));
        fact.flags = static_cast<u8>((Number(Field(monster, "fIsNPC"), 0) != 0 ? kNpc : 0) |
                                     (Number(Field(monster, "bIsWorldBoss"), 0) != 0 ? kWorldBoss : 0));
        fact.read = 1;
    }

    bool ReadItems(ProgressMonitor& progress) {
        const auto types = sno_->toc().entriesForGroup(sno::SnoGroup::ItemType);
        const auto items = sno_->toc().entriesForGroup(sno::SnoGroup::Item);
        const auto families = sno_->toc().entriesForGroup(sno::SnoGroup::MonsterFamily);
        progress.Begin("Reading items", items.size());
        PickLanguage(types);
        for (const sno::TocEntry& type : types)
            typeNames_[type.snoId] = Name("ItemType_", type.name, 1);
        for (const sno::TocEntry& family : families) {
            std::string name = Name("MonsterFamily_", family.name, 1);
            // Some are notes to the makers: `PH First Khazra`.
            const bool good = !name.empty() && !name.starts_with("PH") && !name.starts_with("[PH") &&
                              name.find('_') == std::string::npos;
            FamilyFolder folder = good ? FamilyFolder{{}, std::move(name)} : FolderOfUnnamed(family.name);
            if (folder.word || !folder.name.empty()) {
                familyByName_.emplace(LowerText(family.name), family.snoId);
                families_.emplace(family.snoId, std::move(folder));
            }
        }
        items_.resize(items.size());
        return ForEachFile(items.size(), progress, [&](usize i) {
            const auto file = sno_->parseEntry(items[i]);
            if (!file)
                return;
            ItemRow& row = items_[i];
            row.type = RefId(Field(&file->root, "snoItemType"));
            row.actor = LowerText(NameOf(RefId(Field(&file->root, "snoActor"))));
            if (!row.actor.empty())
                row.name = Name("Item_", items[i].name, 0);
        });
    }

    /// The viewer's language if a text can be read in it, else English, else
    /// whatever the install has.
    void PickLanguage(std::span<const sno::TocEntry> types) {
        for (const std::string& locale : {game_.words.locale, std::string("enUS")}) {
            mask_ = CascLocaleMask(locale);
            for (usize i = 0; mask_ != 0 && i < std::min<usize>(types.size(), 8); ++i)
                if (const auto path = sno::d4::Game::path(sno::SnoGroup::StringList, "ItemType_" + types[i].name);
                    path && storage_.readFile(*path, mask_))
                    return;
        }
        mask_ = 0;
    }

    StorageViewPtr Sort() {
        const StorageList& list = game_.list;
        DiabloView out(list, game_.words, /*diablo4=*/true);
        std::unordered_map<std::string, std::vector<const ItemRow*>> uses;
        std::unordered_map<std::string_view, usize> typeSizes;
        const auto typeOf = [&](const ItemRow& item) {
            const auto type = typeNames_.find(item.type);
            return type == typeNames_.end() ? std::string_view() : std::string_view(type->second);
        };
        for (const ItemRow& item : items_)
            if (!item.actor.empty()) {
                uses[item.actor].push_back(&item);
                ++typeSizes[typeOf(item)];
            }
        // First what every region has: a row opens its first file.
        std::vector<std::pair<const ActorRow*, std::string>> order;
        const StorageView& raw = list.raw;
        for (const ActorRow& row : actors_)
            order.emplace_back(&row, RegionOf(raw.PathOf(raw.FolderOfItem(row.file))));
        std::stable_partition(order.begin(), order.end(), [](const auto& each) { return each.second.empty(); });
        for (const auto& [row, region] : order) {
            const ActorFact& fact = row->fact;
            DiabloView::Actor actor{row->file,          static_cast<ActorType>(fact.type),
                                    fact.object == 0xFF ? -1 : fact.object,
                                    NameOf(fact.model), row->name, region};
            if (fact.read == 0) {
                out.AddFile(row->file, out.Top(SmartWord::Other), region);
                continue;
            }
            const auto items = uses.find(LowerText(FileStem(list.Name(row->file))));
            if (items != uses.end())
                for (const ItemRow* item : items->second) {
                    DiabloView::Actor as = actor;
                    as.type = ActorType::Item;
                    as.name = item->name;
                    out.Add(as, out.ItemFolder(typeOf(*item), typeSizes[typeOf(*item)]));
                }
            else if (actor.type == ActorType::Monster && (fact.flags & kNpc) != 0)
                out.Add(actor, out.Top(SmartWord::Characters));
            else if (actor.type == ActorType::Monster) {
                if ((fact.flags & kWorldBoss) != 0)
                    out.Add(actor, out.In(SmartWord::Monsters, SmartWord::WorldBosses, 0));
                const FamilyFolder* family = FamilyOf(*row);
                out.Add(actor, !family        ? out.FolderOf(actor)
                               : family->word ? out.In(SmartWord::Monsters, *family->word)
                                              : out.In(SmartWord::Monsters, family->name));
            } else
                out.Add(actor, out.FolderOf(actor));
        }
        AddRest(out);
        return out.Finish();
    }

    /// Its own family, or the one its name begins with: `demon_hellwyrm` has none.
    const FamilyFolder* FamilyOf(const ActorRow& row) const {
        auto it = families_.find(row.fact.family);
        if (it == families_.end()) {
            const std::string name = LowerText(FileStem(game_.list.Name(row.file)));
            const std::string word = name.substr(0, name.find('_'));
            auto id = familyByName_.find(word);
            if (id == familyByName_.end())
                id = familyByName_.find(word + 's');
            if (id != familyByName_.end())
                it = families_.find(id->second);
        }
        return it == families_.end() ? nullptr : &it->second;
    }

    void AddRest(DiabloView& out) const {
        const StorageList& list = game_.list;
        const StorageView& raw = list.raw;
        std::vector<std::pair<u32, std::string>> folders;
        for (u32 f = 0; f < raw.folders.size(); ++f)
            if (raw.folders[f].itemCount != 0)
                folders.emplace_back(f, RegionOf(raw.PathOf(f)));
        std::stable_partition(folders.begin(), folders.end(), [](const auto& f) { return f.second.empty(); });
        for (const auto& [f, region] : folders) {
            const std::string_view group = raw.FolderName(f), tier = raw.FolderName(raw.folders[f].parent);
            // The bulk of a region's copy is no model by itself.
            if (CompareNames(group, "Actor") == 0 || CompareNames(tier, "payload") == 0 ||
                CompareNames(tier, "paylow") == 0)
                continue;
            const bool models = CompareNames(group, "Appearance") == 0;
            const u32 last = raw.folders[f].firstItem + raw.folders[f].itemCount;
            for (u32 file = raw.folders[f].firstItem; file < last; ++file) {
                const std::string_view stem = FileStem(list.Name(file));
                if (models && out.Draws(stem)) {
                    if (!region.empty())
                        out.AddCopy(file, stem, region);
                    continue;
                }
                const u32 folder = models                                                 ? out.Top(SmartWord::Unplaced)
                                   : CompareNames(group, "Particle") == 0                 ? out.Top(SmartWord::Particles)
                                   : list.files[file].Type() == BrowseType::Textures ? out.Textures()
                                                                                          : out.Top(SmartWord::Other);
                out.AddFile(file, folder, region);
            }
        }
    }

    const SmartGame& game_;
    const ::whiteout::storages::casc::Storage& storage_;
    std::optional<sno::d4::Game> sno_;
    std::unordered_map<std::string, std::string_view> texts_; ///< The string lists, by name in lower case.
    u32 mask_ = 0; ///< The texts' language; 0 for any.
    std::vector<ActorRow> actors_;
    std::vector<ItemRow> items_;
    std::unordered_map<i32, std::string> typeNames_;
    std::unordered_map<i32, FamilyFolder> families_;
    std::unordered_map<std::string, i32> familyByName_;
};

} // namespace

StorageViewPtr SmartViewOfDiablo4(const SmartGame& game) {
    return Reader(game).Run();
}

} // namespace whiteout::flakes::io

#endif // WDX_ENABLE_D4

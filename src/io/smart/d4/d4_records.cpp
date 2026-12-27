#if WDX_ENABLE_D4

#include "io/smart/d4/d4_records.h"

#include "io/name_filter.h" // LowerAscii
#include "io/progress.h"
#include "io/smart/name_pattern.h"
#include "io/smart/read_files.h"
#include "io/smart/smart_games.h"
#include "io/storage/casc_registry.h"
#include "io/storage/storage_paths.h"

#include <whiteout/sno/d4/interface.h>
#include <whiteout/sno/d4/player.h>
#include <whiteout/sno/sno_value.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <unordered_set>
#include <utility>

namespace whiteout::flakes::io::d4::smart {

namespace {

using sno::SnoValue;

/// Ids below are the makers' stand-ins, and small numbers of any kind.
constexpr i32 kFirstId = 1000;
/// Where a number is not known to be an id, one below is taken for a count or a
/// place in the file. No model an effect, a person or a biome uses is below.
constexpr u32 kFirstModel = 100000;
constexpr i32 kLastId = 1 << 24;

/// The lists the rules ask for.
constexpr std::string_view kTextLists[] = {"actor_", "affix_",        "emote_",     "facialhair_",   "hairstyle_", "item_",
                                           "itemtype_", "jewelry_",   "levelarea_", "portal",        "power_",     "season_",
                                           "storeproduct_", "territory_", "zone_",  "skilltagnames"};
constexpr std::string_view kTextLabels[] = {"name", "transmogname", "series", "seasonname"};
/// Lists that only say in other languages what the folders are called in English:
/// classes, families of monsters, kinds of weapons.
struct NameList {
    std::string_view list, labels; ///< Those that begin like that.
};
constexpr NameList kNameLists[] = {
    {"general", "playerclass"}, {"challenge_global", "challenge_category_"}, {"itemrequirements", ""}};

const NameList* NameListOf(std::string_view lower) {
    const auto it = std::find_if(std::begin(kNameLists), std::end(kNameLists),
                                 [&](const NameList& names) { return names.list == lower; });
    return it == std::end(kNameLists) ? nullptr : it;
}

/// @brief `a.b.c`, each a field of the one before.
const SnoValue* Field(const SnoValue* of, std::string_view path) {
    while (of && !path.empty()) {
        const usize dot = path.find('.');
        if (!of->isObject())
            return nullptr;
        const auto& fields = of->asObject();
        const auto it = fields.find(std::string(path.substr(0, dot)));
        of = it == fields.end() ? nullptr : &it->second;
        path = dot == std::string_view::npos ? std::string_view() : path.substr(dot + 1);
    }
    return of;
}
i32 Number(const SnoValue* v, i32 none = 0) {
    if (!v)
        return none;
    return v->isInt()    ? v->asInt()
           : v->isUint() ? static_cast<i32>(v->asUint())
           : v->isBool() ? static_cast<i32>(v->asBool())
           : v->isByte() ? static_cast<i32>(v->asByte())
           : v->isWord() ? static_cast<i32>(v->asWord())
           : v->isGbid() ? static_cast<i32>(v->asGbid().raw)
                         : none;
}
i32 RefId(const SnoValue* v) {
    return v && v->isRef() && v->asRef().snoId > 0 ? v->asRef().snoId : -1;
}
std::span<const SnoValue> RowsOf(const SnoValue* v) {
    return v && v->isArray() && v->asArray().isArray() ? std::span<const SnoValue>(v->asArray().asValueData())
                                                       : std::span<const SnoValue>();
}
const SnoValue* FirstOf(const SnoValue* v) {
    const auto rows = RowsOf(v);
    return rows.empty() ? nullptr : &rows[0];
}
/// @brief The files an array names, itself or in @p field of each row.
std::vector<i32> RefsOf(const SnoValue* v, std::string_view field = {}) {
    std::vector<i32> out;
    if (!v || !v->isArray())
        return out;
    if (v->asArray().isRef()) {
        for (const sno::SnoRef& ref : v->asArray().asRefData())
            if (ref.snoId > 0)
                out.push_back(ref.snoId);
    } else if (v->asArray().isArray())
        for (const SnoValue& each : v->asArray().asValueData())
            if (const i32 id = RefId(Field(&each, field)); id > 0)
                out.push_back(id);
    return out;
}
/// How many numbers of an array are not 0.
u32 Marked(const SnoValue* v) {
    if (!v || !v->isArray())
        return 0;
    const sno::SnoArray& a = v->asArray();
    const auto count = [](const auto& all) {
        return static_cast<u32>(std::count_if(all.begin(), all.end(), [](auto each) { return each != 0; }));
    };
    if (a.isArray()) {
        u32 n = 0;
        for (const SnoValue& each : a.asValueData())
            n += Number(&each) != 0;
        return n;
    }
    return a.isInt() ? count(a.asIntData()) : a.isUint() ? count(a.asUintData()) : a.isByte() ? count(a.asByteData()) : 0;
}

/// Everything in @p v that is not a default, into one number.
void HashInto(u32& hash, const SnoValue& v) {
    const auto add = [&](u32 x) {
        if (x == 0 || x == 0xFFFFFFFFu)
            return;
        for (int i = 0; i < 4; ++i, x >>= 8)
            hash = (hash ^ (x & 0xFF)) * 16777619u;
    };
    if (v.isObject()) {
        for (const auto& [name, field] : v.asObject())
            HashInto(hash, field);
    } else if (v.isRef())
        add(static_cast<u32>(v.asRef().snoId));
    else if (v.isArray()) {
        const sno::SnoArray& a = v.asArray();
        if (a.isArray())
            for (const SnoValue& each : a.asValueData())
                HashInto(hash, each);
        else if (a.isRef())
            for (const sno::SnoRef& each : a.asRefData())
                add(static_cast<u32>(each.snoId));
        else if (a.isGbid())
            for (const sno::SnoGbid& each : a.asGbidData())
                add(each.raw);
        else if (a.isUint())
            for (const u32 each : a.asUintData())
                add(each);
        else if (a.isInt())
            for (const i32 each : a.asIntData())
                add(static_cast<u32>(each));
        else if (a.isByte())
            for (const u8 each : a.asByteData())
                add(each);
    } else
        add(static_cast<u32>(Number(&v)));
}

/// The region a name belongs to, by one of its first words.
std::string_view ZoneOf(std::string_view name) {
    static constexpr std::array<std::array<std::string_view, 2>, 15> kZones = {{{"frac", "Fractured Peaks"},
                                                                                {"scos", "Scosglen"},
                                                                                {"scosglen", "Scosglen"},
                                                                                {"step", "Dry Steppes"},
                                                                                {"kehj", "Kehjistan"},
                                                                                {"hawe", "Hawezar"},
                                                                                {"naha", "Nahantu"},
                                                                                {"skov", "Skovos"},
                                                                                {"tega", "Nahantu"},
                                                                                {"kurast", "Nahantu"},
                                                                                {"hell", "Hell"},
                                                                                {"x1", "Nahantu"},
                                                                                {"x2", "Skovos"},
                                                                                {"jakarta", "Tristram"},
                                                                                {"", ""}}};
    const std::string lower = Lower(name);
    std::string_view rest = lower;
    for (int i = 0; i < 4 && !rest.empty(); ++i) {
        const usize end = std::min(rest.find_first_of("_ "), rest.size());
        for (const auto& [word, zone] : kZones)
            if (!word.empty() && rest.substr(0, end) == word)
                return zone;
        rest.remove_prefix(std::min(end + 1, rest.size()));
    }
    return {};
}

bool IsBlank(std::string_view name) {
    return name.find_first_not_of(' ') == std::string_view::npos;
}

/// What the maker of a list means by @p name: the folder of a group's files.
struct GroupFolder {
    std::string_view name;
    SnoGroup group;
};
constexpr GroupFolder kGroupFolders[] = {{"Actor", SnoGroup::Actor},
                                         {"Appearance", SnoGroup::Appearance},
                                         {"Particle", SnoGroup::Particle},
                                         {"EffectGroup", SnoGroup::EffectGroup},
                                         {"Texture", SnoGroup::Texture}};

} // namespace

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

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        c = static_cast<char>(LowerAscii(c));
    return out;
}

class Records::Reader {
public:
    Reader(const SmartGame& game, Records& out) : game_(game), storage_(game.casc.Storage()), out_(out) {}

    bool Run() {
        ProgressMonitor& m = game_.progress;
        m.Begin("Sorting models", 100);
        auto open = sno::d4::Game::open([this](const std::string& path) { return storage_.readFile(path); });
        if (!open)
            return false;
        out_.game_ = std::make_unique<sno::d4::Game>(std::move(*open));
        MarkIds();
        FindFiles();
        return Texts(m.Split(12)) && Actors(m.Split(40)) && Items(m.Split(6)) && Small(m.Split(8)) &&
               Scan(m.Split(30)) && Owners();
    }

private:
    sno::d4::Game& Game() const {
        return *out_.game_;
    }

    void MarkIds() {
        group_.assign(static_cast<usize>(std::clamp(Game().toc().maxSnoId(), 0, kLastId)) + 1, 0);
        for (const SnoGroup group :
             {SnoGroup::Actor, SnoGroup::Appearance, SnoGroup::Particle, SnoGroup::MarkerSet, SnoGroup::EffectGroup})
            for (const sno::TocEntry& entry : out_.All(group))
                if (entry.snoId >= kFirstId && static_cast<usize>(entry.snoId) < group_.size())
                    group_[static_cast<usize>(entry.snoId)] = static_cast<u8>(group);
        for (const SnoGroup group : {SnoGroup::Actor, SnoGroup::Appearance, SnoGroup::Particle, SnoGroup::EffectGroup,
                                     SnoGroup::Scene, SnoGroup::SubZone, SnoGroup::LevelArea})
            for (const sno::TocEntry& entry : out_.All(group))
                out_.idOf_[Key(group, entry.name)] = entry.snoId;
    }

    /// The ids of @p bytes that are files of @p wanted, each once, in order. Many
    /// other numbers are ids too, by chance: with @p named only those count that
    /// have the group before them, as in every `snoname`.
    std::vector<i32> IdsIn(const std::vector<u8>& bytes, std::initializer_list<SnoGroup> wanted, bool named,
                           i32 self) const {
        std::vector<i32> out;
        u32 id = 0;
        for (usize at = 0; at + 4 <= bytes.size(); at += 4) {
            const u32 before = std::exchange(id, 0);
            std::memcpy(&id, bytes.data() + at, sizeof(id));
            if (id >= group_.size() || group_[id] == 0 || static_cast<i32>(id) == self ||
                (named ? before != group_[id] : id < kFirstModel))
                continue;
            if (std::find(wanted.begin(), wanted.end(), static_cast<SnoGroup>(group_[id])) != wanted.end())
                out.push_back(static_cast<i32>(id));
        }
        std::unordered_set<i32> seen;
        std::erase_if(out, [&](i32 id) { return !seen.insert(id).second; });
        return out;
    }

    // A list has a file for every region; the one all share comes first.
    void FindFiles() {
        const StorageView& raw = game_.list.raw;
        std::map<i32, std::vector<Copy>> copies;
        std::unordered_map<std::string, i32> ids;
        for (const GroupFolder& folder : kGroupFolders)
            for (const sno::TocEntry& entry : out_.All(folder.group))
                ids.emplace(Key(folder.group, entry.name), entry.snoId);
        for (const bool shared : {true, false})
            for (u32 f = 0; f < raw.folders.size(); ++f) {
                const StorageFolder& in = raw.folders[f];
                if (in.itemCount == 0 || CompareNames(raw.FolderName(in.parent), "meta") != 0)
                    continue;
                const auto* folder = std::find_if(std::begin(kGroupFolders), std::end(kGroupFolders),
                                                  [&](const GroupFolder& g) { return g.name == raw.FolderName(f); });
                const std::string region = RegionOf(raw.PathOf(f));
                if (folder == std::end(kGroupFolders) || region.empty() != shared)
                    continue;
                for (u32 file = in.firstItem; file < in.firstItem + in.itemCount; ++file) {
                    std::string_view name = game_.list.Name(file);
                    name = name.substr(0, name.rfind('.'));
                    // One the game keeps locked is listed by its id.
                    constexpr std::string_view kLocked = "_encrypted_";
                    if (name.starts_with(kLocked)) {
                        out_.fileOf_.try_emplace(std::atoi(std::string(name.substr(kLocked.size())).c_str()), file);
                        continue;
                    }
                    const auto it = ids.find(Key(folder->group, name));
                    if (it == ids.end())
                        continue;
                    if (!out_.fileOf_.try_emplace(it->second, file).second && !shared)
                        copies[it->second].push_back({file, {region[0], region[1]}});
                }
            }
        for (const auto& [id, rows] : copies)
            out_.copies_.Put(id, rows);
    }

    static std::string Key(SnoGroup group, std::string_view name) {
        return std::to_string(static_cast<i32>(group)) + ':' + Lower(name);
    }

    // --- Texts.

    std::optional<std::vector<u8>> ReadText(const std::string& name, u32 mask) const {
        const auto path = sno::d4::Game::path(SnoGroup::StringList, name);
        if (!path)
            return std::nullopt;
        return mask != 0 ? storage_.readFile(*path, mask) : storage_.readFile(*path);
    }
    /// Whether the install has texts in @p locale: 0 if not, else its mask.
    u32 MaskOf(std::string_view locale, const std::vector<const sno::TocEntry*>& lists) const {
        const u32 mask = CascLocaleMask(locale);
        for (usize i = 0; mask != 0 && i < std::min<usize>(lists.size(), 8); ++i)
            if (const auto bytes = ReadText(lists[i]->name, mask); bytes && !bytes->empty())
                return mask;
        return 0;
    }
    std::vector<std::array<std::string, 2>> Parse(const std::optional<std::vector<u8>>& bytes,
                                                  const NameList* names) const {
        std::vector<std::array<std::string, 2>> out;
        const auto file = bytes ? Game().reader().parse(*bytes, SnoGroup::StringList) : std::nullopt;
        if (!file)
            return out;
        for (const sno::d4::StringEntry& entry : sno::d4::readStringList(*file)) {
            std::string label = Lower(entry.label);
            // `PlayerClassRogueFemale` has the English of the plain one, and other words elsewhere.
            const bool wanted = names ? label.starts_with(names->labels) && !label.ends_with("male")
                                      : label.starts_with("primary_tag_") ||
                                            std::find(std::begin(kTextLabels), std::end(kTextLabels), label) !=
                                                std::end(kTextLabels);
            if (!wanted)
                continue;
            // A word in all its forms, to be put before another: `[ms]Uralter[fs]Uralte`.
            static const NamePattern forms(R"(\[[a-z]+\].*\[[a-z]+\])");
            if (entry.text.find('[') != std::string::npos && forms.In(entry.text))
                continue;
            std::string text = sno::d4::plainText(entry.text, 0);
            for (char& c : text)
                if (c == '\t' || c == '\n' || c == '\r')
                    c = ' ';
            out.push_back({std::move(label), std::move(text)});
        }
        return out;
    }

    bool Texts(ProgressMonitor progress) {
        std::vector<const sno::TocEntry*> lists;
        for (const sno::TocEntry& entry : out_.All(SnoGroup::StringList)) {
            const std::string name = Lower(entry.name);
            if (NameListOf(name) || std::any_of(std::begin(kTextLists), std::end(kTextLists),
                                                [&](std::string_view prefix) { return name.starts_with(prefix); }))
                lists.push_back(&entry);
        }
        const u32 english = MaskOf("enUS", lists);
        const u32 own = game_.words.locale == "enUS" ? 0 : MaskOf(game_.words.locale, lists);
        out_.texts_.resize(lists.size());
        std::vector<std::vector<std::array<std::string, 2>>> local(own != 0 ? lists.size() : 0);
        progress.Begin("Reading names", lists.size());
        if (!ForEachFile(lists.size(), progress, [&](usize i) {
                const std::string name = Lower(lists[i]->name);
                const NameList* names = NameListOf(name);
                out_.texts_[i] = {name, Parse(ReadText(lists[i]->name, english), names)};
                if (own != 0)
                    local[i] = Parse(ReadText(lists[i]->name, own), names);
            }))
            return false;
        for (u32 i = 0; i < out_.texts_.size(); ++i)
            out_.textAt_.emplace(out_.texts_[i].name, i);
        // One English word is several elsewhere (`Guard`): most of the lists decide.
        std::unordered_map<std::string_view, std::vector<std::pair<std::string_view, u32>>> votes;
        for (usize i = 0; i < local.size(); ++i)
            for (const auto& [label, text] : out_.texts_[i].texts)
                for (const auto& [localLabel, localText] : local[i])
                    if (label == localLabel && !localText.empty()) {
                        auto& of = votes[text];
                        const auto it = std::find_if(of.begin(), of.end(),
                                                     [&](const auto& vote) { return vote.first == localText; });
                        if (it == of.end())
                            of.emplace_back(localText, 1u);
                        else
                            ++it->second;
                    }
        for (const auto& [text, of] : votes)
            out_.local_.emplace(text, std::max_element(of.begin(), of.end(), [](const auto& a, const auto& b) {
                                          return a.second < b.second;
                                      })->first);
        return true;
    }

    // --- Actors: most of the time this takes, so what was read once is kept.

    bool Actors(ProgressMonitor progress) {
        std::unordered_map<u64, ActorFact> known;
        const std::vector<u8>& kept = game_.facts;
        known.reserve(kept.size() / sizeof(ActorFact));
        for (usize at = 0; at + sizeof(ActorFact) <= kept.size(); at += sizeof(ActorFact)) {
            ActorFact fact;
            std::memcpy(&fact, kept.data() + at, sizeof(fact));
            known.emplace(fact.key, fact);
        }
        std::vector<Actor>& actors = out_.actors_;
        std::vector<u32> fresh;
        for (const sno::TocEntry& entry : out_.All(SnoGroup::Actor)) {
            Actor actor{entry.snoId, {}};
            const u32 file = out_.FileOf(entry.snoId);
            const u64 key = file == kNoIndex ? 0 : game_.list.files[file].Key();
            const auto it = key != 0 ? known.find(key) : known.end();
            if (it != known.end())
                actor.fact = it->second;
            else if (file != kNoIndex)
                fresh.push_back(static_cast<u32>(actors.size()));
            actor.fact.key = key;
            out_.actorAt_.emplace(entry.snoId, static_cast<u32>(actors.size()));
            actors.push_back(actor);
        }
        progress.Begin("Reading actors", fresh.size());
        if (!ForEachFile(fresh.size(), progress, [&](usize i) { ReadActor(actors[fresh[i]]); }))
            return false;
        std::vector<ActorFact> facts;
        facts.reserve(actors.size());
        for (const Actor& actor : actors)
            if (actor.fact.key != 0 && actor.Is(ActorFact::kRead))
                facts.push_back(actor.fact);
        std::sort(facts.begin(), facts.end(), [](const ActorFact& a, const ActorFact& b) { return a.key < b.key; });
        game_.facts.resize(facts.size() * sizeof(ActorFact));
        if (!facts.empty())
            std::memcpy(game_.facts.data(), facts.data(), game_.facts.size());
        return true;
    }

    void ReadActor(Actor& actor) const {
        const auto bytes = storage_.readFile(game_.list.ArchivePath(out_.FileOf(actor.id)));
        const auto file = bytes ? Game().reader().parse(*bytes, SnoGroup::Actor) : std::nullopt;
        if (!file)
            return;
        const SnoValue* root = &file->root;
        const SnoValue* monster = FirstOf(Field(root, "ptMonsterData"));
        const SnoValue* npc = FirstOf(Field(root, "ptNPCData"));
        ActorFact& fact = actor.fact;
        fact.type = static_cast<ActorKind>(std::clamp(Number(Field(root, "eType")), 0, 14));
        fact.gizmo = static_cast<u8>(std::clamp(Number(Field(root, "eActorGizmoType")), 0, 0xFF));
        fact.model = RefId(Field(root, "snoAppearance"));
        fact.family = RefId(Field(monster, "snoMonsterFamily"));
        fact.rarity = static_cast<u8>(std::clamp(Number(Field(monster, "eOverriddenMonsterRarity")), 0, 0xFF));
        fact.npcSet = RefId(Field(npc, "snoNPCComponentSet"));
        u32 clothes = 2166136261u;
        if (const SnoValue* looks = Field(npc, "tGeneratedLooks"))
            HashInto(clothes, *looks);
        const bool dressed = clothes != 2166136261u || fact.npcSet > 0;
        fact.look = clothes;
        for (const char* field : {"tDefaultLook.dwLookHash", "eVariantType", "dwDefaultShaderMapOverride"}) {
            fact.look = (fact.look ^ 0x5Du) * 16777619u; // Which of them it is counts too.
            if (const SnoValue* v = Field(root, field))
                HashInto(fact.look, *v);
        }
        fact.look = (fact.look ^ static_cast<u32>(fact.npcSet)) * 16777619u;
        fact.flags = static_cast<u8>(ActorFact::kRead | (Number(Field(monster, "fIsNPC")) != 0 ? ActorFact::kNpc : 0) |
                                     (dressed ? ActorFact::kDressed : 0));
    }

    // --- Items and the shop.

    template <typename F>
    bool EachOf(SnoGroup group, ProgressMonitor progress, const char* what, F&& each) const {
        const auto entries = out_.All(group);
        progress.Begin(what, entries.size());
        return ForEachFile(entries.size(), progress, [&](usize i) {
            if (const auto file = ParseMeta(entries[i]))
                each(i, entries[i], file->root);
        });
    }
    std::optional<std::vector<u8>> Bytes(const sno::TocEntry& entry) const {
        const auto path = IsBlank(entry.name) ? std::nullopt : sno::d4::Game::path(entry.group, entry.name);
        return path ? storage_.readFile(*path) : std::nullopt;
    }
    /// A file without its payload: a scene's is large, and says nothing here.
    std::optional<sno::SnoFile> ParseMeta(const sno::TocEntry& entry) const {
        const auto bytes = Bytes(entry);
        return bytes ? Game().reader().parse(*bytes, entry.group) : std::nullopt;
    }

    bool Items(ProgressMonitor progress) {
        progress.Begin("Reading items", 10);
        out_.items_.resize(out_.All(SnoGroup::Item).size());
        if (!EachOf(SnoGroup::Item, progress.Split(6), "Reading items",
                    [&](usize i, const sno::TocEntry& entry, const SnoValue& root) {
                        out_.items_[i] = {entry.snoId,
                                          entry.name,
                                          RefId(Field(&root, "snoItemType")),
                                          RefId(Field(&root, "snoActor")),
                                          Number(Field(&root, "eMagicType")),
                                          static_cast<u32>(Number(Field(&root, "dwComponentStyle"))),
                                          Marked(Field(&root, "fUsableByClass")),
                                          Number(Field(&root, "bIsTransmog")) != 0};
                    }))
            return false;
        std::erase_if(out_.items_, [](const Item& item) { return item.id < 0; });
        out_.products_.resize(out_.All(SnoGroup::StoreProduct).size());
        if (!EachOf(SnoGroup::StoreProduct, progress.Split(3), "Reading items",
                    [&](usize i, const sno::TocEntry& entry, const SnoValue& root) {
                        out_.products_[i] = {entry.snoId,
                                             entry.name,
                                             RefId(Field(&root, "snoItemTransmog")),
                                             Number(Field(&root, "ePointOfOrigin")),
                                             RefId(Field(&root, "snoAssociatedSeason")),
                                             RefsOf(Field(&root, "arBundledProducts"))};
                    }))
            return false;
        std::erase_if(out_.products_, [](const Product& product) { return product.id < 0; });
        for (const SnoGroup group : {SnoGroup::HairStyle, SnoGroup::FacialHair, SnoGroup::Jewelry})
            for (const sno::TocEntry& entry : out_.All(group))
                if (const auto file = ParseMeta(entry))
                    out_.bodyStyles_.push_back(
                        {group, entry.name, static_cast<u32>(Number(Field(&file->root, "dwSubObjectStyle")))});
        for (const sno::TocEntry& entry : out_.All(SnoGroup::PlayerClass))
            if (const auto player = Game().playerClass(entry.snoId))
                out_.players_.push_back({Lower(entry.name), {player->actorMale, player->actorFemale}});
        return true;
    }

    // --- Scenes, sub zones and powers.

    bool Small(ProgressMonitor progress) {
        progress.Begin("Reading places", 10);
        const auto scenes = out_.All(SnoGroup::Scene);
        std::vector<std::vector<i32>> areas(scenes.size());
        setsOfScenes_.resize(scenes.size());
        if (!EachOf(SnoGroup::Scene, progress.Split(2), "Reading places",
                    [&](usize i, const sno::TocEntry&, const SnoValue& root) {
                        std::vector<i32> ids = RefsOf(Field(&root, "tLevelAreaGrid.arSnos"));
                        std::unordered_set<i32> seen;
                        std::erase_if(ids, [&](i32 id) { return !seen.insert(id).second; });
                        areas[i] = std::move(ids);
                        setsOfScenes_[i] = RefsOf(Field(&root, "arLayers"), "snoLayerMarkerset");
                        setsOfScenes_[i].push_back(RefId(Field(&root, "snoAppearance")));
                    }))
            return false;
        const auto zones = out_.All(SnoGroup::SubZone);
        std::vector<std::vector<i32>> within(zones.size());
        std::vector<i32> territory(zones.size(), -1);
        setsOfZones_.resize(zones.size());
        if (!EachOf(SnoGroup::SubZone, progress.Split(1), "Reading places",
                    [&](usize i, const sno::TocEntry&, const SnoValue& root) {
                        within[i] = RefsOf(Field(&root, "arLevelAreas"));
                        setsOfZones_[i] = RefsOf(Field(&root, "arWorldMarkerSets"), "snoMarkerSet");
                        territory[i] = RefId(Field(&root, "snoTerritory"));
                    }))
            return false;
        std::unordered_map<i32, i32> ofArea;
        for (usize i = 0; i < zones.size(); ++i)
            if (territory[i] > 0 && !out_.Title("Territory_", out_.Name(territory[i])).empty())
                for (const i32 area : within[i])
                    ofArea.try_emplace(area, territory[i]);
        for (usize i = 0; i < scenes.size(); ++i) {
            out_.areas_.Put(scenes[i].snoId, areas[i]);
            std::vector<std::pair<i32, u32>> counts;
            for (const i32 area : areas[i])
                if (const auto it = ofArea.find(area); it != ofArea.end()) {
                    const auto at = std::find_if(counts.begin(), counts.end(),
                                                 [&](const auto& count) { return count.first == it->second; });
                    if (at == counts.end())
                        counts.emplace_back(it->second, 1u);
                    else
                        ++at->second;
                }
            const auto most = std::max_element(counts.begin(), counts.end(),
                                               [](const auto& a, const auto& b) { return a.second < b.second; });
            if (most != counts.end())
                out_.territory_.emplace(scenes[i].snoId, most->first);
        }

        std::vector<u32> tags(out_.All(SnoGroup::Power).size());
        if (!EachOf(SnoGroup::Power, progress.Split(7), "Reading skills",
                    [&](usize i, const sno::TocEntry&, const SnoValue& root) {
                        tags[i] = static_cast<u32>(Number(Field(&root, "tPrimaryTag.gbidSkillTag")));
                    }))
            return false;
        for (usize i = 0; i < tags.size(); ++i)
            if (tags[i] != 0 && tags[i] != 0xFFFFFFFFu)
                out_.skillTag_.emplace(out_.All(SnoGroup::Power)[i].snoId, tags[i]);
        return true;
    }

    // --- What refers to what.

    /// What a field of the root names, for every file of @p group. Parsing them all
    /// takes seconds, but the field stands at one place in all of them: the one
    /// where most have the id of a @p wanted.
    bool ScanField(SnoGroup group, SnoGroup wanted, ProgressMonitor progress, const char* what,
                   std::vector<i32>& out) const {
        const auto entries = out_.All(group);
        std::vector<std::vector<std::pair<u32, i32>>> found(entries.size());
        progress.Begin(what, entries.size());
        if (!ForEachFile(entries.size(), progress, [&](usize i) {
                const auto bytes = Bytes(entries[i]);
                for (usize at = 0; bytes && at + 4 <= bytes->size(); at += 4) {
                    i32 id = 0;
                    std::memcpy(&id, bytes->data() + at, sizeof(id));
                    if (Is(id, wanted))
                        found[i].emplace_back(static_cast<u32>(at), id);
                }
            }))
            return false;
        std::map<u32, u32> places;
        for (const auto& file : found)
            for (const auto& [at, id] : file)
                ++places[at];
        const auto place = std::max_element(places.begin(), places.end(),
                                            [](const auto& a, const auto& b) { return a.second < b.second; });
        out.assign(entries.size(), -1);
        for (usize i = 0; place != places.end() && i < found.size(); ++i)
            for (const auto& [at, id] : found[i])
                if (at == place->first)
                    out[i] = id;
        return true;
    }

    bool ScanGroup(SnoGroup group, std::initializer_list<SnoGroup> wanted, bool named, ProgressMonitor progress,
                   const char* what, std::vector<std::vector<i32>>& out) const {
        const auto entries = out_.All(group);
        out.resize(entries.size());
        progress.Begin(what, entries.size());
        return ForEachFile(entries.size(), progress, [&](usize i) {
            if (const auto bytes = Bytes(entries[i]))
                out[i] = IdsIn(*bytes, wanted, named, entries[i].snoId);
        });
    }

    /// Parse the files of @p group that may name a @p wanted, a few out of many:
    /// @p take puts what a file names into its row of @p out.
    template <typename F>
    bool EachNaming(SnoGroup group, SnoGroup wanted, ProgressMonitor progress, const char* what,
                    std::vector<std::vector<i32>>& out, F&& take) const {
        progress.Begin(what, 2);
        if (!ScanGroup(group, {wanted}, false, progress.Split(1), what, out))
            return false;
        std::vector<u32> rows;
        for (u32 i = 0; i < out.size(); ++i)
            if (!out[i].empty())
                rows.push_back(i);
        ProgressMonitor each = progress.Split(1);
        each.Begin(what, rows.size());
        return ForEachFile(rows.size(), each, [&](usize i) {
            out[rows[i]].clear();
            if (const auto file = ParseMeta(out_.All(group)[rows[i]]))
                take(file->root, out[rows[i]]);
        });
    }

    bool Scan(ProgressMonitor progress) {
        progress.Begin("Reading effects", 20);
        std::vector<std::vector<i32>> found;
        const auto marks = [&](SnoGroup group, std::unordered_set<i32>& out) {
            if (!ScanGroup(group, {SnoGroup::Appearance}, false, progress.Split(1), "Reading effects", found))
                return false;
            for (const auto& ids : found)
                out.insert(ids.begin(), ids.end());
            return true;
        };
        if (!marks(SnoGroup::NpcComponentSet, ofPeople_) || !marks(SnoGroup::Biome, ofGround_) ||
            !marks(SnoGroup::AppearanceSet, ofItems_))
            return false;

        const auto systems = out_.All(SnoGroup::Particle), effects = out_.All(SnoGroup::EffectGroup);
        std::vector<i32> actors;
        std::vector<std::vector<i32>> models, groups;
        const auto isModel = [&](const SnoValue* ref) { return Is(RefId(ref), SnoGroup::Appearance); };
        if (!ScanField(SnoGroup::Particle, SnoGroup::Actor, progress.Split(4), "Reading effects", actors) ||
            !EachNaming(SnoGroup::Particle, SnoGroup::Appearance, progress.Split(4), "Reading effects", models,
                        [&](const SnoValue& root, std::vector<i32>& out) {
                            if (const SnoValue* model = Field(&root, "snoAppearance"); isModel(model))
                                out.push_back(RefId(model));
                        }) ||
            !ScanGroup(SnoGroup::EffectGroup, {SnoGroup::Particle}, true, progress.Split(1), "Reading effects",
                       groups) ||
            !EachNaming(SnoGroup::EffectGroup, SnoGroup::Appearance, progress.Split(2), "Reading effects", found,
                        [&](const SnoValue& root, std::vector<i32>& out) {
                            for (const SnoValue& effect : RowsOf(Field(&root, "ptEffects")))
                                for (const SnoValue& event :
                                     RowsOf(Field(&effect, "tMsgTriggeredEvents.ptTriggerEvent")))
                                    for (const char* field : {"snoAppearance", "snoAppearanceOverride"})
                                        if (const SnoValue* model = Field(&event, field); isModel(model))
                                            out.push_back(RefId(model));
                        }))
            return false;
        for (const auto& ids : found)
            ofEffects_.insert(ids.begin(), ids.end());
        std::map<i32, std::vector<i32>> emitters;
        for (usize i = 0; i < systems.size(); ++i) {
            if (actors[i] > 0)
                emitters[actors[i]].push_back(systems[i].snoId);
            for (const i32 id : models[i])
                emitters[id].push_back(systems[i].snoId);
        }
        for (const auto& [id, by] : emitters) {
            out_.emitters_.Put(id, by);
            ofEffects_.insert(id);
        }
        for (usize i = 0; i < groups.size(); ++i)
            out_.systems_.Put(effects[i].snoId, groups[i]);
        return Places(progress);
    }

    bool Is(i32 id, SnoGroup group) const {
        return static_cast<usize>(id) < group_.size() && group_[static_cast<usize>(id)] == static_cast<u8>(group);
    }

    // --- Where actors stand: a scene has marker sets, those have others, and
    //     each says which actors it puts down.

    std::string_view Keep(std::string text) {
        const auto [it, fresh] = kept_.try_emplace(std::move(text), nullptr);
        if (fresh) {
            out_.placeNames_.push_back(std::make_unique<std::string>(it->first));
            it->second = out_.placeNames_.back().get();
        }
        return *it->second;
    }

    bool Places(ProgressMonitor& progress) {
        using Named = std::pair<PlaceKind, std::string_view>;
        std::vector<std::vector<i32>> sets;
        if (!ScanGroup(SnoGroup::MarkerSet, {SnoGroup::Actor, SnoGroup::MarkerSet}, true, progress.Split(10),
                       "Reading places", sets))
            return false;
        // One root is a scene or a sub zone, and says these places.
        std::vector<std::vector<Named>> roots;
        std::unordered_map<i32, std::vector<u32>> rootsOf; // A marker set's own.
        std::unordered_map<i32, std::set<u32>> standsIn;   // A thing's.
        static const NamePattern code(
            R"((_(C?[NSEW]{1,4}\d*|TR?\d*|\d+|Arena|Entrance|Exit|Phase\d+|[NSEW]\d+))+$)");
        const auto entriesOfScenes = out_.All(SnoGroup::Scene);
        for (usize i = 0; i < setsOfScenes_.size(); ++i) {
            const u32 root = static_cast<u32>(roots.size());
            std::set<Named> names;
            for (const i32 area : out_.AreasOf(entriesOfScenes[i].snoId)) {
                names.emplace(PlaceKind::Area, out_.Name(area));
                if (const std::string_view zone = ZoneOf(out_.Name(area)); !zone.empty())
                    names.emplace(PlaceKind::Zone, zone);
            }
            if (const std::string& name = entriesOfScenes[i].name; !name.starts_with("Sanctuary_"))
                names.emplace(PlaceKind::Tiles, Keep(code.Replace(name, "", 1)));
            roots.emplace_back(names.begin(), names.end());
            for (const i32 id : setsOfScenes_[i])
                if (Is(id, SnoGroup::MarkerSet))
                    rootsOf[id].push_back(root);
                else if (Is(id, SnoGroup::Appearance)) {
                    standsIn[id].insert(root);
                    ofGround_.insert(id);
                }
        }
        for (usize i = 0; i < setsOfZones_.size(); ++i) {
            const u32 root = static_cast<u32>(roots.size());
            const std::string_view name = out_.All(SnoGroup::SubZone)[i].name;
            roots.push_back({{PlaceKind::SubZone, name}});
            if (const std::string_view zone = ZoneOf(name); !zone.empty())
                roots.back().emplace_back(PlaceKind::Zone, zone);
            for (const i32 id : setsOfZones_[i])
                rootsOf[id].push_back(root);
        }
        std::unordered_map<i32, std::vector<i32>> holders;
        const auto entries = out_.All(SnoGroup::MarkerSet);
        for (usize i = 0; i < sets.size(); ++i)
            for (const i32 id : sets[i])
                if (Is(id, SnoGroup::MarkerSet))
                    holders[id].push_back(entries[i].snoId);
        for (usize i = 0; i < sets.size(); ++i) {
            const bool any = std::any_of(sets[i].begin(), sets[i].end(), [&](i32 id) { return Is(id, SnoGroup::Actor); });
            if (!any)
                continue;
            // Itself, and the sets that hold it, up to eight steps away.
            std::vector<i32> all{entries[i].snoId};
            std::unordered_set<i32> seen{entries[i].snoId};
            for (usize from = 0, step = 0; step < 8 && from < all.size(); ++step)
                for (const usize last = all.size(); from < last; ++from)
                    if (const auto it = holders.find(all[from]); it != holders.end())
                        for (const i32 holder : it->second)
                            if (seen.insert(holder).second)
                                all.push_back(holder);
            std::set<u32> found;
            for (const i32 set : all)
                if (const auto it = rootsOf.find(set); it != rootsOf.end())
                    found.insert(it->second.begin(), it->second.end());
            if (!found.empty())
                for (const i32 id : sets[i])
                    if (Is(id, SnoGroup::Actor))
                        standsIn[id].insert(found.begin(), found.end());
        }
        for (const auto& [id, in] : standsIn) {
            std::map<Named, u32> counts;
            for (const u32 root : in)
                for (const Named& name : roots[root])
                    ++counts[name];
            std::vector<Place> places;
            for (const auto& [name, count] : counts)
                places.push_back({name.first, name.second, count});
            out_.places_.Put(id, places);
        }
        return true;
    }

    // --- Whose a model is: the first word goes to what its actors are, and for
    //     one no actor draws to what else refers to it.

    static Area AreaOf(ActorKind kind) {
        switch (kind) {
        case ActorKind::Monster:
        case ActorKind::Critter:
        case ActorKind::Player:
        case ActorKind::CustomBrain:
        case ActorKind::Mount:
            return Area::Creatures;
        case ActorKind::Item:
            return Area::Items;
        case ActorKind::ClientEffect:
        case ActorKind::Projectile:
        case ActorKind::Invalid:
            return Area::Effects;
        default:
            return Area::World;
        }
    }
    static int RankOf(ActorKind kind) {
        static constexpr std::array<int, 15> kRank = {14, 2, 5, 9, 6, 7, 3, 0, 4, 12, 10, 13, 8, 11, 1};
        return kRank[static_cast<usize>(kind)];
    }

    bool Owners() {
        std::map<i32, std::vector<u32>> drawers;
        for (u32 i = 0; i < out_.actors_.size(); ++i) {
            const Actor& actor = out_.actors_[i];
            if (Is(actor.fact.model, SnoGroup::Appearance) || out_.GroupOf(actor.fact.model) == SnoGroup::Appearance)
                drawers[actor.fact.model].push_back(i);
            else if (actor.Is(ActorFact::kRead))
                out_.owner_.emplace(actor.id, AreaOf(actor.fact.type));
        }
        for (const auto& [model, by] : drawers)
            out_.drawers_.Put(model, by);
        std::vector<const sno::TocEntry*> rest;
        std::unordered_set<std::string> creatures;
        for (const sno::TocEntry& entry : out_.All(SnoGroup::Appearance)) {
            const auto by = out_.Drawers(entry.snoId);
            Area area = Area::None;
            if (!by.empty())
                area = AreaOf(out_.actors_[*std::min_element(by.begin(), by.end(), [&](u32 a, u32 b) {
                                               return RankOf(out_.actors_[a].fact.type) < RankOf(out_.actors_[b].fact.type);
                                           })].fact.type);
            else if (ofPeople_.contains(entry.snoId))
                area = Area::Creatures;
            else if (ofGround_.contains(entry.snoId))
                area = Area::World;
            else if (ofItems_.contains(entry.snoId))
                area = Area::Items;
            else if (ofEffects_.contains(entry.snoId))
                area = Area::Effects;
            else {
                rest.push_back(&entry);
                continue;
            }
            out_.owner_.emplace(entry.snoId, area);
            if (area == Area::Creatures)
                creatures.insert(Lower(entry.name));
        }
        // What no small record knows: a skin over a monster's model, a part of a
        // person, a locked name; else a piece of the world.
        static const NamePattern skin(
            R"(_(brambles_red|brambles|firechains?|hatred|malignant|spikechain|toxified|vines|apparition(_temp)?|drowned_01|rockify|blood_dump|look_\w+|baselook|forced-lod-0|remesh)$)");
        static const NamePattern layer(R"(_(muscle|skeleton)$)");
        static const NamePattern person(R"(^(npc[mfch]_|cmp_))");
        for (const sno::TocEntry* entry : rest) {
            const std::string name = Lower(entry->name);
            const std::string bare = skin.Replace(skin.Replace(name, ""), ""), base = layer.Replace(bare, "");
            const bool ours = IsBlank(name) || person.In(name) || entry->name.starts_with("skeleton_") ||
                              entry->name.starts_with("worldboss_") ||
                              (bare != name && (creatures.contains(bare) || creatures.contains(base) ||
                                                creatures.contains(base + "_male")));
            out_.owner_.emplace(entry->snoId, ours ? Area::Creatures : Area::World);
        }
        for (const sno::TocEntry& entry : out_.All(SnoGroup::Particle))
            out_.owner_.emplace(entry.snoId, Area::Effects);
        return true;
    }

    const SmartGame& game_;
    const ::whiteout::storages::casc::Storage& storage_;
    Records& out_;
    std::vector<u8> group_; ///< The group of an id, for those that are looked for.
    std::vector<std::vector<i32>> setsOfScenes_, setsOfZones_; ///< Their marker sets, and a scene's ground.
    std::unordered_set<i32> ofPeople_, ofGround_, ofItems_, ofEffects_;
    std::unordered_map<std::string, const std::string*> kept_;
};

Records::Records() = default;
Records::~Records() = default;

std::unique_ptr<const Records> Records::Read(const SmartGame& game) {
    std::unique_ptr<Records> out(new Records());
    if (!Reader(game, *out).Run())
        return nullptr;
    return out;
}

std::string_view Records::Name(i32 id) const {
    const sno::TocEntry* entry = id > 0 ? game_->find(id) : nullptr;
    return entry ? std::string_view(entry->name) : std::string_view();
}
SnoGroup Records::GroupOf(i32 id) const {
    const sno::TocEntry* entry = id > 0 ? game_->find(id) : nullptr;
    return entry ? entry->group : SnoGroup::None;
}
std::span<const sno::TocEntry> Records::All(SnoGroup group) const {
    return game_->toc().entriesForGroup(group);
}
i32 Records::Find(SnoGroup group, std::string_view name) const {
    const auto it = idOf_.find(std::to_string(static_cast<i32>(group)) + ':' + Lower(name));
    return it == idOf_.end() ? -1 : it->second;
}

std::string_view Records::Text(std::string_view list, std::string_view label) const {
    const auto it = textAt_.find(Lower(list));
    if (it == textAt_.end())
        return {};
    const std::string wanted = Lower(label);
    for (const auto& [name, text] : texts_[it->second].texts)
        if (name == wanted)
            return text;
    return {};
}
std::string_view Records::Title(std::string_view prefix, std::string_view name) const {
    return Text(std::string(prefix) + std::string(name));
}
std::vector<std::string_view> Records::ListsOf(std::string_view prefix) const {
    std::vector<std::string_view> out;
    for (const TextList& list : texts_)
        if (list.name.starts_with(prefix))
            out.push_back(list.name);
    return out;
}
std::string_view Records::Local(std::string_view english) const {
    const auto it = local_.find(english);
    return it == local_.end() ? english : std::string_view(it->second);
}

const Actor* Records::FindActor(i32 id) const {
    const auto it = actorAt_.find(id);
    return it == actorAt_.end() ? nullptr : &actors_[it->second];
}
std::span<const u32> Records::Drawers(i32 appearance) const {
    return drawers_.Of(appearance);
}
Area Records::OwnerOf(i32 id) const {
    const auto it = owner_.find(id);
    return it == owner_.end() ? Area::None : it->second;
}
std::string_view Records::SeasonName(u32 number) const {
    const std::string n = std::to_string(number);
    std::string_view name = Text("Season_Season " + n, "SeasonName");
    if (name.empty())
        name = Text("Season_Season" + std::string(number < 10 ? "0" : "") + n, "SeasonName");
    return name;
}
std::array<i32, 2> Records::PlayerActors(std::string_view name) const {
    const std::string low = Lower(name);
    for (const auto& [known, actors] : players_)
        if (known.ends_with(low))
            return actors;
    return {-1, -1};
}
std::span<const Place> Records::PlacesOf(i32 id) const {
    return places_.Of(id);
}
std::span<const i32> Records::AreasOf(i32 scene) const {
    return areas_.Of(scene);
}
i32 Records::TerritoryOf(i32 scene) const {
    const auto it = territory_.find(scene);
    return it == territory_.end() ? -1 : it->second;
}
u32 Records::SkillTagOf(i32 power) const {
    const auto it = skillTag_.find(power);
    return it == skillTag_.end() ? 0 : it->second;
}
std::span<const i32> Records::EmittersOf(i32 id) const {
    return emitters_.Of(id);
}
std::span<const i32> Records::SystemsOf(i32 effectGroup) const {
    return systems_.Of(effectGroup);
}
u32 Records::FileOf(i32 id) const {
    const auto it = fileOf_.find(id);
    return it == fileOf_.end() ? kNoIndex : it->second;
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4

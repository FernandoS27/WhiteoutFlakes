#include "io/ow/ow_catalog.h"

#include "io/file_content_provider.h"
#include "io/ow/ow_files.h"
#include "io/ow/ow_paths.h"
#include "io/progress.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/ow/parser.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <tuple>
#include <type_traits>

namespace whiteout::flakes::io {

namespace {

/// The keys once each: a hero look names some twice.
std::vector<u64> Distinct(std::span<const u64> keys) {
    std::vector<u64> out(keys.begin(), keys.end());
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

/// The files of the global region that the catalog reads.
struct Listing {
    std::vector<ow::Guid> entities;
    std::vector<ow::Guid> looks;
    std::vector<ow::Guid> heroes;
    std::vector<ow::Guid> placing; ///< OwPlacesModels
    std::string locale;
};

Listing List(IContentProvider& provider) {
    Listing out;
    const auto add = [&out](std::string_view path) {
        if (!OwIsOfRegion(path, kOwRegion))
            return;
        const ow::Guid guid = OwGuidOfPath(path);
        switch (ow::assetType(guid)) {
        case ow::AssetType::Entity:
            out.entities.push_back(guid);
            break;
        case ow::AssetType::Look:
        case ow::AssetType::HeroLook:
            out.looks.push_back(guid);
            break;
        case ow::AssetType::Hero:
            out.heroes.push_back(guid);
            break;
        case ow::AssetType::Text:
            // The first by name, whatever order they come in.
            if (std::string locale = OwLocaleOfPath(path);
                !locale.empty() && (out.locale.empty() || locale < out.locale))
                out.locale = std::move(locale);
            break;
        default:
            if (OwPlacesModels(guid))
                out.placing.push_back(guid);
            break;
        }
    };
    if (const auto* files = dynamic_cast<const FileContentProvider*>(&provider))
        files->ForEachStoredFile(add);
    else
        for (const std::string& path : provider.ListFiles(
                 "contentmanifestfiles/windows-" + std::string(kOwRegion), true))
            add(path);
    for (std::vector<ow::Guid>* guids : {&out.entities, &out.looks, &out.heroes, &out.placing}) {
        std::sort(guids->begin(), guids->end());
        guids->erase(std::unique(guids->begin(), guids->end()), guids->end());
    }
    return out;
}

/// The kept file: this head, the stamp, then the tables as they are in memory.
/// It never leaves the machine that wrote it.
struct FileHead {
    char magic[4] = {'O', 'W', 'C', 'T'};
    u32 version = 4; ///< Of the tables, and of what is read into them.
    u32 stamp = 0;   ///< Bytes of it.
    u32 heroes = 0;
    u64 uses = 0;
    u64 looks = 0;
    u64 keys = 0;
    u64 known = 0;
    u64 hash = 0; ///< Of everything after the head.
};

/// A hero in the kept file; the bytes of its name follow.
struct HeroHead {
    ow::Guid guid = 0;
    ow::Guid entity = 0;
    ow::Guid emoteEntity = 0;
    u32 playable = 0;
    u32 name = 0;
};

u64 HashOf(std::span<const char> bytes) {
    u64 hash = 0xCBF29CE484222325ull;
    // By words: megabytes are read at every start.
    usize i = 0;
    for (; i + 8 <= bytes.size(); i += 8) {
        u64 word;
        std::memcpy(&word, bytes.data() + i, 8);
        hash = (hash ^ word) * 0x100000001B3ull;
        hash ^= hash >> 32;
    }
    for (; i < bytes.size(); ++i)
        hash = (hash ^ static_cast<u8>(bytes[i])) * 0x100000001B3ull;
    return hash;
}

} // namespace

OwCatalog::OwCatalog(std::vector<Use> uses, std::span<const LookKeys> looks,
                     std::vector<OwHeroEntry> heroes, const OwPlacedLooks& placed)
    : uses_(std::move(uses)), heroes_(std::move(heroes)) {
    std::sort(heroes_.begin(), heroes_.end(),
              [](const OwHeroEntry& a, const OwHeroEntry& b) { return a.guid < b.guid; });
    std::sort(uses_.begin(), uses_.end(), [](const Use& a, const Use& b) {
        return std::tie(a.model, a.entity) < std::tie(b.model, b.entity);
    });

    std::vector<const LookKeys*> byGuid;
    byGuid.reserve(looks.size());
    for (const LookKeys& look : looks)
        byGuid.push_back(&look);
    std::sort(byGuid.begin(), byGuid.end(),
              [](const LookKeys* a, const LookKeys* b) { return a->look < b->look; });
    for (const LookKeys* look : byGuid) {
        const std::vector<u64> keys = Distinct(look->keys);
        const u32 index = static_cast<u32>(looks_.size());
        looks_.push_back({look->look, static_cast<u32>(keys.size())});
        for (const u64 key : keys)
            keys_.push_back({key, index});
    }
    std::sort(keys_.begin(), keys_.end(), [](const KeyEntry& a, const KeyEntry& b) {
        return std::tie(a.key, a.look) < std::tie(b.key, b.look);
    });

    std::unordered_map<Guid, const Use*> byEntity;
    for (const Use& use : uses_)
        byEntity.emplace(use.entity, &use);
    std::map<std::pair<Guid, Guid>, OwPlacedCount> counts; // by the model
    for (const auto& [what, count] : placed) {
        auto [object, look] = what;
        if (const auto use = byEntity.find(object); use != byEntity.end()) {
            object = use->second->model;
            if (look == 0)
                look = use->second->look;
        } else if (ow::assetType(object) == ow::AssetType::Entity) {
            continue; // draws nothing
        }
        if (object == 0 || look == 0)
            continue;
        OwPlacedCount& of = counts[{object, look}];
        of.onMaps += count.onMaps;
        of.byEffects += count.byEffects;
    }
    std::map<std::pair<Guid, Guid>, usize> entities; // the first with that model and look
    for (usize i = 0; i < uses_.size(); ++i)
        if (uses_[i].look != 0) {
            const std::pair key{uses_[i].model, uses_[i].look};
            entities.emplace(key, i);
            counts.try_emplace(key);
        }
    known_.reserve(counts.size());
    for (const auto& [what, count] : counts)
        known_.push_back({what.first, what.second, count.onMaps, count.byEffects});
    const auto entity = [&](const KnownLook& known) {
        const auto it = entities.find({known.model, known.look});
        return it == entities.end() ? uses_.size() : it->second;
    };
    std::sort(known_.begin(), known_.end(), [&](const KnownLook& a, const KnownLook& b) {
        return std::tuple(a.model, b.onMaps, entity(a), b.byEffects, a.look) <
               std::tuple(b.model, a.onMaps, entity(b), a.byEffects, b.look);
    });
    Index();
}

void OwCatalog::Index() {
    taken_.assign(looks_.size(), 0);
    for (const KnownLook& known : known_) {
        const auto it = std::lower_bound(looks_.begin(), looks_.end(), known.look,
                                         [](const LookEntry& e, Guid g) { return e.guid < g; });
        if (it != looks_.end() && it->guid == known.look)
            taken_[static_cast<usize>(it - looks_.begin())] = 1;
    }
}

bool OwCatalog::Save(const std::filesystem::path& file, std::string_view stamp) const {
    std::vector<char> body(stamp.begin(), stamp.end());
    const auto append = [&body](const void* data, usize bytes) {
        const char* from = static_cast<const char*>(data);
        body.insert(body.end(), from, from + bytes);
    };
    append(uses_.data(), uses_.size() * sizeof(Use));
    append(looks_.data(), looks_.size() * sizeof(LookEntry));
    append(keys_.data(), keys_.size() * sizeof(KeyEntry));
    append(known_.data(), known_.size() * sizeof(KnownLook));
    for (const OwHeroEntry& hero : heroes_) {
        const HeroHead row{hero.guid, hero.entity, hero.emoteEntity, hero.playable ? 1u : 0u,
                           static_cast<u32>(hero.name.size())};
        append(&row, sizeof(row));
        append(hero.name.data(), hero.name.size());
    }
    FileHead head;
    head.stamp = static_cast<u32>(stamp.size());
    head.heroes = static_cast<u32>(heroes_.size());
    head.uses = uses_.size();
    head.looks = looks_.size();
    head.keys = keys_.size();
    head.known = known_.size();
    head.hash = HashOf(body);

    // Written beside it and moved over: another viewer may be reading it.
    std::filesystem::path part = file;
    part += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::error_code ec;
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(&head), sizeof(head));
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
        out.close();
        if (!out) {
            std::filesystem::remove(part, ec);
            return false;
        }
    }
    std::filesystem::rename(part, file, ec);
    if (!ec)
        return true;
    std::filesystem::remove(part, ec);
    return false;
}

std::unique_ptr<OwCatalog> OwCatalog::Load(const std::filesystem::path& file,
                                           std::string_view stamp) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in)
        return nullptr;
    const std::streamoff size = in.tellg();
    FileHead head;
    if (size < static_cast<std::streamoff>(sizeof(head)))
        return nullptr;
    in.seekg(0);
    in.read(reinterpret_cast<char*>(&head), sizeof(head));
    const FileHead mine;
    if (!in || std::memcmp(head.magic, mine.magic, sizeof(mine.magic)) != 0 ||
        head.version != mine.version || head.stamp != stamp.size())
        return nullptr;
    std::vector<char> body(static_cast<usize>(size) - sizeof(head));
    in.read(body.data(), static_cast<std::streamsize>(body.size()));
    if (!in || body.size() < stamp.size() ||
        std::string_view(body.data(), stamp.size()) != stamp || HashOf(body) != head.hash)
        return nullptr;

    usize at = stamp.size();
    // Counts are checked against what is left, so a wrong one allocates nothing.
    const auto take = [&](auto& to, u64 count) {
        using Row = typename std::remove_reference_t<decltype(to)>::value_type;
        if (count > (body.size() - at) / sizeof(Row))
            return false;
        to.resize(static_cast<usize>(count));
        if (count != 0)
            std::memcpy(to.data(), body.data() + at, to.size() * sizeof(Row));
        at += to.size() * sizeof(Row);
        return true;
    };
    std::unique_ptr<OwCatalog> out(new OwCatalog);
    if (!take(out->uses_, head.uses) || !take(out->looks_, head.looks) ||
        !take(out->keys_, head.keys) || !take(out->known_, head.known))
        return nullptr;
    for (const KeyEntry& entry : out->keys_)
        if (entry.look >= out->looks_.size())
            return nullptr;
    for (u32 i = 0; i < head.heroes; ++i) {
        std::vector<HeroHead> row;
        std::string name;
        if (!take(row, 1) || !take(name, row[0].name))
            return nullptr;
        out->heroes_.push_back({row[0].guid, row[0].entity, std::move(name), row[0].playable != 0,
                                row[0].emoteEntity});
    }
    out->Index();
    return out;
}

std::unique_ptr<OwCatalog> OwCatalog::Read(IContentProvider& provider, ProgressMonitor* progress,
                                           const std::filesystem::path& kept) {
    const auto begin = std::chrono::steady_clock::now();
    const auto ms = [](auto from, auto to) {
        return static_cast<long long>(
            std::chrono::duration_cast<std::chrono::milliseconds>(to - from).count());
    };
    const auto* install = dynamic_cast<const FileContentProvider*>(&provider);
    const std::string stamp = !kept.empty() && install && install->Game() == ProductId::Overwatch
                                  ? install->InstallStamp()
                                  : std::string();
    if (!stamp.empty())
        if (auto out = Load(kept, stamp)) {
            std::fprintf(stderr, "[ow] catalog: %zu drawn entities, %zu looks, %zu heroes in %lld ms, as kept\n",
                         out->UseCount(), out->LookCount(), out->heroes_.size(),
                         ms(begin, std::chrono::steady_clock::now()));
            return out;
        }
    if (progress)
        progress->Begin("Listing the files");
    const Listing files = List(provider);
    if (files.entities.empty())
        return nullptr;
    const auto listed = std::chrono::steady_clock::now();
    if (progress)
        progress->Begin("Reading entities and looks", files.entities.size() + files.looks.size());

    ow::Parser parser;
    std::vector<Use> uses;
    OwReadFiles(
        provider, files.entities,
        [&](usize i, std::vector<u8>&& bytes) {
            const auto entity = parser.parseEntity(bytes);
            if (entity && entity->model != 0)
                uses.push_back({entity->model, files.entities[i], entity->look,
                                entity->blendTreeSet, entity->animation});
        },
        progress);
    std::vector<LookKeys> looks;
    OwReadFiles(
        provider, files.looks,
        [&](usize i, std::vector<u8>&& bytes) {
            const auto look = parser.parseLook(bytes);
            if (!look)
                return;
            LookKeys& row = looks.emplace_back();
            row.look = files.looks[i];
            for (const ow::LookEntry& entry : look->entries)
                row.keys.push_back(entry.key);
        },
        progress);
    const auto dressed = std::chrono::steady_clock::now();
    if (progress)
        progress->Begin("Reading what stands on the maps", files.placing.size());
    const OwPlacedLooks placed = OwReadPlacements(provider, files.placing, progress);
    if (progress && progress->Cancelled())
        return nullptr;

    const auto read = std::chrono::steady_clock::now();

    const auto readOne = [&](const std::string& path) {
        return provider.ReadFile(path).value_or(std::vector<u8>{});
    };
    auto out = std::make_unique<OwCatalog>(std::move(uses), looks,
                                           OwListHeroes(files.heroes, files.locale, readOne),
                                           placed);
    const auto end = std::chrono::steady_clock::now();
    std::fprintf(
        stderr,
        "[ow] catalog: %zu drawn entities, %zu looks, %zu heroes in %lld ms"
        " (%lld listing, %lld reading, %lld the maps)\n",
        out->UseCount(), out->LookCount(), out->heroes_.size(), ms(begin, end),
        ms(begin, listed), ms(listed, dressed), ms(dressed, read));
    if (!stamp.empty() && !out->Save(kept, stamp))
        std::fprintf(stderr, "[ow] the catalog cannot be kept: %s\n", PathToUtf8(kept).c_str());
    return out;
}

std::span<const OwCatalog::Use> OwCatalog::UsesOf(Guid model) const {
    const auto first = std::lower_bound(uses_.begin(), uses_.end(), model,
                                        [](const Use& use, Guid guid) { return use.model < guid; });
    auto last = first;
    while (last != uses_.end() && last->model == model)
        ++last;
    return {first, last};
}

std::span<const OwCatalog::KnownLook> OwCatalog::LooksOf(Guid model) const {
    const auto [first, last] =
        std::equal_range(known_.begin(), known_.end(), KnownLook{model},
                         [](const KnownLook& a, const KnownLook& b) { return a.model < b.model; });
    return {first, last};
}

models::ow::Guid OwCatalog::GuessLook(Guid model, std::span<const u64> keys) const {
    constexpr Guid kNumber = 0xFFFFFFFF;
    // Where the looks of the nearest models of its type lie, six to a side.
    std::vector<Guid> near;
    const auto here = std::lower_bound(known_.begin(), known_.end(), model,
                                       [](const KnownLook& a, Guid g) { return a.model < g; });
    const auto walk = [&](auto at, auto end) {
        usize models = 0;
        for (Guid last = 0; at != end; ++at) {
            if (at->model == model)
                continue;
            if (ow::assetType(at->model) != ow::assetType(model) || (at->model != last && ++models > 6))
                break;
            const Guid number = at->look & kNumber;
            if (at->model != last)
                near.push_back(number);
            else
                near.back() = std::min(near.back(), number);
            last = at->model;
        }
    };
    walk(here, known_.end());
    walk(std::make_reverse_iterator(here), known_.rend());
    std::sort(near.begin(), near.end());
    const Guid expected = near.empty() ? 0 : near[near.size() / 2];

    const std::vector<u64> wanted = Distinct(keys);
    std::unordered_map<u32, u32> shared; // look -> how many of the keys it has
    for (const u64 key : wanted) {
        auto it = std::lower_bound(keys_.begin(), keys_.end(), key,
                                   [](const KeyEntry& entry, u64 k) { return entry.key < k; });
        for (; it != keys_.end() && it->key == key; ++it)
            ++shared[it->look];
    }
    // A hero's look is no other model's.
    const ow::AssetType type = ow::assetType(model) == ow::AssetType::HeroModel
                                   ? ow::AssetType::HeroLook
                                   : ow::AssetType::Look;
    Guid best = 0;
    // Of its type; the most keys; nobody's; just those keys; the nearest; the lowest.
    std::tuple<bool, u32, bool, bool, i64, i64> bestRank;
    for (const auto& [index, count] : shared) {
        const LookEntry& look = looks_[index];
        const i64 away = std::abs(static_cast<i64>(look.guid & kNumber) - static_cast<i64>(expected));
        const std::tuple rank{ow::assetType(look.guid) == type,
                              count,
                              taken_[index] == 0,
                              look.keyCount == count,
                              -away,
                              -static_cast<i64>(index)};
        if (best == 0 || rank > bestRank) {
            best = look.guid;
            bestRank = rank;
        }
    }
    return best;
}

const std::string* OwCatalog::HeroName(Guid guid) const {
    const auto it =
        std::lower_bound(heroes_.begin(), heroes_.end(), guid,
                         [](const OwHeroEntry& hero, Guid g) { return hero.guid < g; });
    return it == heroes_.end() || it->guid != guid ? nullptr : &it->name;
}

models::ow::Guid OwCatalog::HeroOf(Guid model) const {
    return HeroWith(model, &OwHeroEntry::entity);
}

models::ow::Guid OwCatalog::EmoterOf(Guid model) const {
    return HeroWith(model, &OwHeroEntry::emoteEntity);
}

models::ow::Guid OwCatalog::HeroWith(Guid model, Guid OwHeroEntry::*entity) const {
    const std::span<const Use> uses = UsesOf(model);
    if (uses.empty())
        return 0;
    const OwHeroEntry* best = nullptr;
    for (const OwHeroEntry& hero : heroes_)
        if ((!best || (hero.playable && !best->playable)) &&
            std::any_of(uses.begin(), uses.end(),
                        [&](const Use& use) { return use.entity == hero.*entity; }))
            best = &hero;
    return best ? best->guid : 0;
}

} // namespace whiteout::flakes::io

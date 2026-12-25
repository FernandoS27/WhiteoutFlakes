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
#include <cstring>
#include <fstream>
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
            break;
        }
    };
    if (const auto* files = dynamic_cast<const FileContentProvider*>(&provider))
        files->ForEachStoredFile(add);
    else
        for (const std::string& path : provider.ListFiles(
                 "contentmanifestfiles/windows-" + std::string(kOwRegion), true))
            add(path);
    for (std::vector<ow::Guid>* guids : {&out.entities, &out.looks, &out.heroes}) {
        std::sort(guids->begin(), guids->end());
        guids->erase(std::unique(guids->begin(), guids->end()), guids->end());
    }
    return out;
}

/// The kept file: this head, the stamp, then the tables as they are in memory.
/// It never leaves the machine that wrote it.
struct FileHead {
    char magic[4] = {'O', 'W', 'C', 'T'};
    u32 version = 2; ///< Of the tables, and of what is read into them.
    u32 stamp = 0;   ///< Bytes of it.
    u32 heroes = 0;
    u64 uses = 0;
    u64 looks = 0;
    u64 keys = 0;
    u64 hash = 0; ///< Of everything after the head.
};

/// A hero in the kept file; the bytes of its name follow.
struct HeroHead {
    ow::Guid guid = 0;
    ow::Guid entity = 0;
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
                     std::vector<OwHeroEntry> heroes)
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
    for (const OwHeroEntry& hero : heroes_) {
        const HeroHead row{hero.guid, hero.entity, hero.playable ? 1u : 0u,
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
        !take(out->keys_, head.keys))
        return nullptr;
    for (const KeyEntry& entry : out->keys_)
        if (entry.look >= out->looks_.size())
            return nullptr;
    for (u32 i = 0; i < head.heroes; ++i) {
        std::vector<HeroHead> row;
        std::string name;
        if (!take(row, 1) || !take(name, row[0].name))
            return nullptr;
        out->heroes_.push_back({row[0].guid, row[0].entity, std::move(name), row[0].playable != 0});
    }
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
    if (progress && progress->Cancelled())
        return nullptr;

    const auto read = std::chrono::steady_clock::now();

    const auto readOne = [&](const std::string& path) {
        return provider.ReadFile(path).value_or(std::vector<u8>{});
    };
    auto out = std::make_unique<OwCatalog>(std::move(uses), looks,
                                           OwListHeroes(files.heroes, files.locale, readOne));
    const auto end = std::chrono::steady_clock::now();
    std::fprintf(
        stderr,
        "[ow] catalog: %zu drawn entities, %zu looks, %zu heroes in %lld ms"
        " (%lld listing, %lld reading)\n",
        out->UseCount(), out->LookCount(), out->heroes_.size(), ms(begin, end),
        ms(begin, listed), ms(listed, read));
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

models::ow::Guid OwCatalog::LookFor(Guid model, std::span<const u64> keys) const {
    if (model != 0)
        for (const Use& use : UsesOf(model))
            if (use.look != 0)
                return use.look;

    const std::vector<u64> wanted = Distinct(keys);
    std::unordered_map<u32, u32> shared; // look -> how many of the keys it has
    for (const u64 key : wanted) {
        auto it = std::lower_bound(keys_.begin(), keys_.end(), key,
                                   [](const KeyEntry& entry, u64 k) { return entry.key < k; });
        for (; it != keys_.end() && it->key == key; ++it)
            ++shared[it->look];
    }
    Guid best = 0;
    // An exact look first, then the most keys, then the lowest GUID.
    std::tuple<bool, u32> bestRank{false, 0};
    u32 bestLook = 0;
    for (const auto& [look, count] : shared) {
        const std::tuple rank{count == wanted.size() && looks_[look].keyCount == count, count};
        if (best == 0 || rank > bestRank || (rank == bestRank && look < bestLook)) {
            best = looks_[look].guid;
            bestRank = rank;
            bestLook = look;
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
    const std::span<const Use> uses = UsesOf(model);
    if (uses.empty())
        return 0;
    const OwHeroEntry* best = nullptr;
    for (const OwHeroEntry& hero : heroes_)
        if ((!best || (hero.playable && !best->playable)) &&
            std::any_of(uses.begin(), uses.end(),
                        [&](const Use& use) { return use.entity == hero.entity; }))
            best = &hero;
    return best ? best->guid : 0;
}

} // namespace whiteout::flakes::io

#if WDX_ENABLE_OVERWATCH

#include "io/smart/ow/ow_facts.h"

#include "io/progress.h"
#include "io/smart/read_files.h"
#include "io/storage/casc_registry.h"

#include <whiteout/models/ow/parser.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <mutex>
#include <span>
#include <unordered_set>

namespace whiteout::flakes::io::overwatch {

namespace {

namespace casc = ::whiteout::storages::casc;
using ow::AssetType;

constexpr u16 kSkin = static_cast<u16>(AssetType::Skin), kUnlock = 0x0A5, kMapHeader = 0x09F, kMapPiece = 0x0BC;
/// A map piece's GUID has its kind above its map's id. These two hold what stands
/// in the map: models, and entities that draw them.
constexpr u32 kPieceModels = 0x1, kPieceEntities = 0xB;

class Reader {
public:
    Reader(const SmartGame& game, Facts& facts) : game_(game), storage_(game.casc.Storage()), f_(facts) {}

    bool Run() {
        ProgressMonitor& m = game_.progress;
        FindFiles();
        FindListed();
        const bool read = [&] {
            ProgressMonitor step = m.Split(3);
            return ReadEntities(step);
        }() && [&] {
            ProgressMonitor step = m.Split(2);
            return ReadUnlocks(step);
        }() && [&] {
            ProgressMonitor step = m.Split(4);
            return ReadMaps(step);
        }() && ReadTexts();
        return read && !f_.entities.empty();
    }

private:
    /// Every file that says something, by its kind: the list has only what can be
    /// opened.
    void FindFiles() {
        storage_.enumerate([&](const casc::EnumerateEntry& e) {
            if (!OwIsOfRegion(e.path, kOwRegion)) {
                // The resource graphs are beside the regions' folders.
                if (e.path.ends_with("spwin_rdev_eext.trg"))
                    graphs_.emplace_back(e.path);
                return true;
            }
            const Guid guid = OwGuidOfPath(e.path);
            const u16 type = static_cast<u16>(ow::assetType(guid));
            const u32 kind = static_cast<u32>(guid >> 32) & 0xFFu;
            if (type == static_cast<u16>(AssetType::Text)) {
                if (locale_.empty())
                    locale_ = OwLocaleOfPath(e.path);
            } else if (type == static_cast<u16>(AssetType::Entity) || type == static_cast<u16>(AssetType::Hero) ||
                       type == kSkin || type == kUnlock || type == kMapHeader ||
                       (type == kMapPiece && (kind == kPieceModels || kind == kPieceEntities))) {
                files_[type].push_back(guid);
            }
            return true;
        });
        // Two graphs say the same of the skins; `winprism_`, unlike `win_`, is not
        // encrypted.
        std::sort(graphs_.rbegin(), graphs_.rend());
        for (auto& [type, guids] : files_) {
            std::sort(guids.begin(), guids.end());
            guids.erase(std::unique(guids.begin(), guids.end()), guids.end());
        }
    }

    void FindListed() {
        const StorageList& list = game_.list;
        f_.guids.resize(list.files.size());
        for (u32 file = 0; file < list.files.size(); ++file) {
            const BrowseType type = list.files[file].Type();
            f_.guids[file] = OwGuidOfPath(list.ArchivePath(file));
            if (type == BrowseType::OwModel)
                f_.models.emplace(f_.guids[file], file);
            else if (type == BrowseType::OwHero)
                (ow::assetType(f_.guids[file]) == AssetType::Skin ? f_.skins : f_.heroes)
                    .emplace(f_.guids[file], file);
        }
    }

    /// Reads @p guids @p window at a time: a batch costs a fraction of as many
    /// reads, and a map's pieces are too large to hold all of.
    bool ReadAll(const std::vector<Guid>& guids, usize window, ProgressMonitor* progress,
                 const std::function<std::string(Guid)>& pathOf,
                 const std::function<void(std::span<const Guid>, std::vector<casc::BatchReadResult>&&)>& each) const {
        for (usize at = 0; at < guids.size(); at += window) {
            const std::span<const Guid> some = std::span(guids).subspan(at, std::min(window, guids.size() - at));
            std::vector<casc::BatchReadRequest> asks(some.size());
            for (usize i = 0; i < some.size(); ++i)
                asks[i].path = std::string(OwLookupPath(pathOf(some[i])));
            each(some, storage_.readBatch(asks));
            if (progress)
                progress->Worked(some.size());
            if (game_.progress.Cancelled())
                return false;
        }
        return true;
    }
    template <typename F>
    bool ReadEach(u16 type, ProgressMonitor& progress, F&& each) {
        return ReadAll(files_[type], 4096, &progress, OwAssetPath,
                       [&](std::span<const Guid> guids, std::vector<casc::BatchReadResult>&& read) {
                           for (usize i = 0; i < guids.size(); ++i)
                               if (read[i].success)
                                   each(guids[i], read[i].data);
                       });
    }

    bool ReadEntities(ProgressMonitor& progress) {
        constexpr u16 kEntity = static_cast<u16>(AssetType::Entity), kHero = static_cast<u16>(AssetType::Hero);
        progress.Begin("Reading heroes", files_[kEntity].size() + files_[kHero].size());
        return ReadEach(kEntity, progress,
                        [&](Guid guid, const std::vector<u8>& bytes) {
                            const auto entity = parser_.parseEntity(bytes);
                            if (!entity)
                                return;
                            Facts::Entity& row = f_.entities[guid];
                            row.model = entity->model;
                            for (const ow::ChildEntity& child : entity->children)
                                if (child.entity != 0)
                                    row.children.push_back(child.entity);
                        }) &&
               ReadEach(kHero, progress, [&](Guid guid, const std::vector<u8>& bytes) {
                   if (auto hero = parser_.parseHero(bytes); hero && hero->entity != 0) {
                       f_.texts[hero->name];
                       f_.heroRows.emplace(guid, std::move(*hero));
                   }
               });
    }

    bool ReadUnlocks(ProgressMonitor& progress) {
        progress.Begin("Reading skins", files_[kSkin].size() + files_[kUnlock].size());
        const bool read = ReadEach(kSkin, progress, [&](Guid guid, const std::vector<u8>& bytes) {
            if (const auto skin = parser_.parseSkin(bytes); skin && skin->hero != 0)
                f_.skinRows.emplace(guid, *skin);
        }) && ReadEach(kUnlock, progress, [&](Guid, const std::vector<u8>& bytes) {
            const auto unlock = parser_.parseUnlock(bytes);
            if (!unlock || unlock->name == 0 || (unlock->theme == 0 && unlock->charm == 0 && unlock->souvenir == 0))
                return;
            f_.texts[unlock->name];
            f_.unlocks.push_back(*unlock);
        });
        for (const std::string& path : graphs_) {
            if (!read || !f_.swaps.empty())
                break;
            auto graph = storage_.readFile(path);
            if (!graph)
                continue;
            if (auto skins = casc::parseOwSkins(*graph, std::string_view(path).substr(path.find_last_of("\\/") + 1)))
                f_.swaps = std::move(*skins);
        }
        return read;
    }

    bool ReadMaps(ProgressMonitor& progress) {
        const std::vector<Guid>& pieces = files_[kMapPiece];
        progress.Begin("Reading maps", files_[kMapHeader].size() + pieces.size());
        std::unordered_map<u32, std::set<Guid>> names; // Of a map's id: its headers' texts.
        if (!ReadEach(kMapHeader, progress, [&](Guid, const std::vector<u8>& bytes) {
                const auto header = parser_.parseMapHeader(bytes);
                if (!header || header->name == 0)
                    return;
                f_.texts[header->name];
                for (const Guid map : header->maps)
                    names[static_cast<u32>(map)].insert(header->name);
            }))
            return false;
        std::mutex mutex;
        return ReadAll(pieces, 256, &progress, OwAssetPath,
                       [&](std::span<const Guid> guids, std::vector<casc::BatchReadResult>&& read) {
                           ProgressMonitor inert;
                           ForEachFile(guids.size(), inert, [&](usize i) {
                               const std::unordered_set<Guid> placed = PlacedBy(read[i].data);
                               if (placed.empty())
                                   return;
                               const auto of = names.find(static_cast<u32>(guids[i]));
                               std::lock_guard lock(mutex);
                               for (const Guid guid : placed) {
                                   std::set<Guid>& maps = f_.standsIn[guid];
                                   if (of != names.end())
                                       maps.insert(of->second.begin(), of->second.end());
                               }
                           });
                       });
    }

    /// The models and entities a map piece names. Its records are of many shapes,
    /// and a GUID of a file there is is nothing else.
    std::unordered_set<Guid> PlacedBy(std::span<const u8> bytes) const {
        std::unordered_set<Guid> out;
        for (usize at = 0; at + 8 <= bytes.size(); at += 4) {
            // The type is all in the highest two bytes.
            u16 top = 0;
            std::memcpy(&top, bytes.data() + at + 6, 2);
            if (top != kModelTop && top != kHeroModelTop && top != kEntityTop)
                continue;
            Guid guid = 0;
            std::memcpy(&guid, bytes.data() + at, 8);
            if (f_.models.contains(guid) || f_.entities.contains(guid))
                out.insert(guid);
        }
        return out;
    }
    static constexpr u16 kModelTop = 0x0D00, kHeroModelTop = 0x0E88, kEntityTop = 0x0400;
    static_assert(ow::assetType(static_cast<Guid>(kModelTop) << 48) == AssetType::Model &&
                  ow::assetType(static_cast<Guid>(kHeroModelTop) << 48) == AssetType::HeroModel &&
                  ow::assetType(static_cast<Guid>(kEntityTop) << 48) == AssetType::Entity);

    /// The texts asked for so far, in the language the install has.
    bool ReadTexts() {
        std::vector<Guid> guids;
        for (const auto& [guid, text] : f_.texts)
            if (guid != 0)
                guids.push_back(guid);
        std::sort(guids.begin(), guids.end());
        return ReadAll(guids, 8192, nullptr, [&](Guid guid) { return OwTextPath(guid, locale_); },
                       [&](std::span<const Guid> some, std::vector<casc::BatchReadResult>&& read) {
                           for (usize i = 0; i < some.size(); ++i)
                               if (read[i].success)
                                   if (auto text = parser_.parseText(read[i].data))
                                       f_.texts[some[i]] = std::move(*text);
                       });
    }

    const SmartGame& game_;
    const casc::Storage& storage_;
    Facts& f_;
    ow::Parser parser_;
    std::map<u16, std::vector<Guid>> files_; ///< By type.
    std::vector<std::string> graphs_;
    std::string locale_;
};

} // namespace

bool Facts::Read(const SmartGame& game) {
    return Reader(game, *this).Run();
}

std::string_view Facts::TextOf(Guid guid) const {
    const auto it = texts.find(guid);
    std::string_view text = it == texts.end() ? std::string_view() : std::string_view(it->second);
    text.remove_prefix(std::min(text.find_first_not_of(' '), text.size()));
    return text.substr(0, text.find_last_not_of(' ') + 1);
}

std::vector<Guid> Facts::DrawnBy(Guid entity) const {
    std::vector<Guid> out;
    std::unordered_set<Guid> seen{entity};
    std::vector<Guid> open{entity};
    while (!open.empty()) {
        const auto it = entities.find(open.back());
        open.pop_back();
        if (it == entities.end())
            continue;
        if (models.contains(it->second.model) && std::find(out.begin(), out.end(), it->second.model) == out.end())
            out.push_back(it->second.model);
        for (const Guid child : it->second.children)
            if (seen.insert(child).second)
                open.push_back(child);
    }
    return out;
}

} // namespace whiteout::flakes::io::overwatch

#endif // WDX_ENABLE_OVERWATCH

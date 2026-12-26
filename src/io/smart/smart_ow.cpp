#if WDX_ENABLE_OVERWATCH

// Overwatch names no model, but it says what most of them are for: a hero's
// entities draw them, a skin puts them in the place of others, a map stands them
// somewhere. Skins have names, and are the hero to open in them. What none of these say is left to a listfile (io/ow/ow_names.h).

#include "io/smart/read_files.h"
#include "io/smart/smart_games.h"
#include "io/smart/smart_view_builder.h"

#include "io/ow/ow_paths.h"
#include "io/progress.h"
#include "io/storage/casc_registry.h"

#include <whiteout/models/ow/parser.h>
#include <whiteout/storages/casc/ow_skins.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace whiteout::flakes::io {

namespace {

namespace casc = ::whiteout::storages::casc;
using ow::AssetType;
using ow::Guid;

constexpr u16 kSkin = static_cast<u16>(AssetType::Skin), kUnlock = 0x0A5, kMapHeader = 0x09F, kMapPiece = 0x0BC;
/// A map piece's GUID has its kind above its map's id. These two hold what stands
/// in the map: models, and entities that draw them.
constexpr u32 kPieceModels = 0x1, kPieceEntities = 0xB;

std::string_view StemOf(std::string_view name) {
    return name.substr(0, name.rfind('.'));
}

class Reader {
public:
    explicit Reader(const SmartGame& game)
        : game_(game), storage_(game.casc.Storage()), out_(game.list, game.words) {}

    StorageViewPtr Run() {
        ProgressMonitor& m = game_.progress;
        m.Begin("Sorting models", 10);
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
        if (!read || entities_.empty())
            return nullptr;
        PlaceHeroes();
        PlaceSkins();
        PlaceKeepsakes();
        PlaceMaps();
        PlaceRest();
        return out_.Finish(/*lift=*/false);
    }

private:
    struct EntityRow {
        Guid model = 0;
        std::vector<Guid> children;
    };
    struct HeroRow {
        ow::Hero hero;
        u32 folder = 0;
    };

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
        guids_.resize(list.files.size());
        for (u32 file = 0; file < list.files.size(); ++file) {
            const BrowseType type = list.files[file].Type();
            guids_[file] = OwGuidOfPath(list.ArchivePath(file));
            if (type == BrowseType::OwModel)
                models_.emplace(guids_[file], file);
            else if (type == BrowseType::OwHero)
                (ow::assetType(guids_[file]) == AssetType::Skin ? skinFiles_ : heroFiles_)
                    .emplace(guids_[file], file);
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
                            EntityRow& row = entities_[guid];
                            row.model = entity->model;
                            for (const ow::ChildEntity& child : entity->children)
                                if (child.entity != 0)
                                    row.children.push_back(child.entity);
                        }) &&
               ReadEach(kHero, progress, [&](Guid guid, const std::vector<u8>& bytes) {
                   if (auto hero = parser_.parseHero(bytes); hero && hero->entity != 0) {
                       texts_[hero->name];
                       heroes_.emplace(guid, HeroRow{std::move(*hero), 0});
                   }
               });
    }

    bool ReadUnlocks(ProgressMonitor& progress) {
        progress.Begin("Reading skins", files_[kSkin].size() + files_[kUnlock].size());
        const bool read = ReadEach(kSkin, progress, [&](Guid guid, const std::vector<u8>& bytes) {
            if (const auto skin = parser_.parseSkin(bytes); skin && skin->hero != 0)
                heroOfSkin_.emplace(guid, skin->hero);
        }) && ReadEach(kUnlock, progress, [&](Guid, const std::vector<u8>& bytes) {
            const auto unlock = parser_.parseUnlock(bytes);
            if (!unlock || unlock->name == 0 || (unlock->theme == 0 && unlock->charm == 0 && unlock->souvenir == 0))
                return;
            texts_[unlock->name];
            unlocks_.push_back(*unlock);
        });
        for (const std::string& path : graphs_) {
            if (!read || !skins_.empty())
                break;
            auto graph = storage_.readFile(path);
            if (!graph)
                continue;
            if (auto skins = casc::parseOwSkins(*graph, std::string_view(path).substr(path.find_last_of("\\/") + 1)))
                skins_ = std::move(*skins);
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
                texts_[header->name];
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
                                   std::set<Guid>& maps = standsIn_[guid];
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
            if (models_.contains(guid) || entities_.contains(guid))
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
        for (const auto& [guid, text] : texts_)
            if (guid != 0)
                guids.push_back(guid);
        std::sort(guids.begin(), guids.end());
        return ReadAll(guids, 8192, nullptr, [&](Guid guid) { return OwTextPath(guid, locale_); },
                       [&](std::span<const Guid> some, std::vector<casc::BatchReadResult>&& read) {
                           for (usize i = 0; i < some.size(); ++i)
                               if (read[i].success)
                                   if (auto text = parser_.parseText(read[i].data))
                                       texts_[some[i]] = std::move(*text);
                       });
    }
    std::string_view TextOf(Guid guid) const {
        const auto it = texts_.find(guid);
        std::string_view text = it == texts_.end() ? std::string_view() : std::string_view(it->second);
        text.remove_prefix(std::min(text.find_first_not_of(' '), text.size()));
        return text.substr(0, text.find_last_not_of(' ') + 1);
    }

    /// The models @p entity draws, itself and with what it carries.
    std::vector<Guid> DrawnBy(Guid entity) const {
        std::vector<Guid> out;
        std::unordered_set<Guid> seen{entity};
        std::vector<Guid> open{entity};
        while (!open.empty()) {
            const auto it = entities_.find(open.back());
            open.pop_back();
            if (it == entities_.end())
                continue;
            if (models_.contains(it->second.model) &&
                std::find(out.begin(), out.end(), it->second.model) == out.end())
                out.push_back(it->second.model);
            for (const Guid child : it->second.children)
                if (seen.insert(child).second)
                    open.push_back(child);
        }
        return out;
    }

    /// The name a listfile gives @p file; empty without one.
    std::string_view GivenName(u32 file) const {
        const std::string& path = OwDisplayPath(guids_[file]);
        const std::string_view name = game_.list.Name(file);
        return path.size() > name.size() && path.ends_with(name) ? std::string_view() : StemOf(name);
    }
    /// What that name says beyond the folders it is in, as words: "rifle cartridge"
    /// of `heroes\ana\sakura\ana_sakura_rifle_cartridge`.
    std::string GivenTitle(u32 file) const {
        std::string_view name = GivenName(file);
        const std::string path = name.empty() ? std::string() : game_.list.PathOf(file);
        for (usize at = 0, end; (end = path.find('\\', at)) != std::string::npos; at = end + 1) {
            const std::string_view folder = std::string_view(path).substr(at, end - at);
            if (name.size() > folder.size() + 1 && name.starts_with(folder) && name[folder.size()] == '_')
                name.remove_prefix(folder.size() + 1);
        }
        std::string title(name);
        std::replace(title.begin(), title.end(), '_', ' ');
        return title;
    }
    /// One more place for @p model, once in each folder.
    void Place(u32 folder, Guid model, std::string_view title = {}, std::string_view note = {}) {
        const u32 file = models_.at(model);
        if (!inFolder_.emplace(folder, file).second)
            return;
        placed_.insert(model);
        out_.Add(folder, file, title, note);
    }
    /// Several models of one thing. The game names the thing, not which of them each
    /// is: that is for a listfile to say, and a number does without one.
    void PlaceNumbered(u32 folder, std::span<const Guid> models, std::string_view name) {
        for (usize i = 0; i < models.size(); ++i) {
            const std::string given = models.size() == 1 ? std::string(name) : GivenTitle(models_.at(models[i]));
            Place(folder, models[i], given.empty() ? std::string(name) + ' ' + std::to_string(i + 1) : given);
        }
    }

    void PlaceHeroes() {
        const u32 all = out_.Folder(0, SmartWord::Heroes, 0);
        for (auto& [guid, row] : heroes_) {
            std::string name(TextOf(row.hero.name));
            if (name.empty()) {
                char index[24];
                std::snprintf(index, sizeof(index), "%03llX", static_cast<unsigned long long>(ow::assetIndex(guid)));
                name = index;
            }
            row.folder = out_.Folder(row.hero.playable ? all : out_.Folder(all, SmartWord::OtherHeroes, SmartViewBuilder::kLast),
                                     name);
            if (const auto file = heroFiles_.find(guid); file != heroFiles_.end())
                out_.Add(row.folder, file->second, name);
            std::vector<Guid> drawn;
            std::vector<Guid> from{row.hero.entity};
            from.insert(from.end(), row.hero.otherEntities.begin(), row.hero.otherEntities.end());
            for (const Guid entity : from)
                for (const Guid model : DrawnBy(entity)) {
                    drawn.push_back(model);
                    // A player's hero before a boss of the same looks.
                    if (const auto [it, fresh] = heroOf_.emplace(model, &row); !fresh && row.hero.playable)
                        if (!it->second->hero.playable)
                            it->second = &row;
                }
            if (!drawn.empty())
                PlaceNumbered(out_.Folder(row.folder, SmartWord::InTheMatch, 0), Unique(drawn), name);
        }
    }

    static std::vector<Guid> Unique(std::vector<Guid> guids) {
        std::unordered_set<Guid> seen;
        std::erase_if(guids, [&](Guid guid) { return !seen.insert(guid).second; });
        return guids;
    }

    /// The skins themselves, by name in their hero's folder, and one without a name
    /// with the others that have none.
    void PlaceSkinFiles(const std::unordered_map<Guid, Guid>& themeNames) {
        std::map<std::pair<u32, std::string>, std::vector<Guid>> named; // In the same order each time.
        std::map<Guid, u32> others;
        for (const auto& [skin, file] : skinFiles_) {
            const auto of = heroOfSkin_.find(skin);
            const auto hero = of == heroOfSkin_.end() ? heroes_.end() : heroes_.find(of->second);
            const u32 folder = hero != heroes_.end() ? hero->second.folder : OtherHeroes();
            if (const auto name = themeNames.find(skin); name != themeNames.end())
                named[{folder, std::string(TextOf(name->second))}].push_back(skin);
            else
                others.emplace(skin, folder);
        }
        for (auto& [where, skins] : named) {
            std::sort(skins.begin(), skins.end());
            for (usize i = 0; i < skins.size(); ++i)
                AddSkin(where.first, skins[i],
                        skins.size() == 1 ? where.second : where.second + ' ' + std::to_string(i + 1));
        }
        for (const auto& [skin, folder] : others)
            AddSkin(out_.Folder(folder, SmartWord::Other, SmartViewBuilder::kLast), skin);
    }
    void AddSkin(u32 folder, Guid skin, std::string_view title = {}) {
        out_.Add(folder, skinFiles_.at(skin), title);
    }
    u32 OtherHeroes() {
        return out_.Folder(out_.Folder(0, SmartWord::Heroes, 0), SmartWord::OtherHeroes, SmartViewBuilder::kLast);
    }

    // A skin is a list of files that take the place of others. Its own file says
    // whose it is; where that is missing, it is the hero's whose models it replaces.
    void PlaceSkins() {
        std::unordered_map<Guid, Guid> themeNames;
        for (const ow::Unlock& unlock : unlocks_)
            if (unlock.theme != 0 && !TextOf(unlock.name).empty())
                themeNames.emplace(unlock.theme, unlock.name);
        PlaceSkinFiles(themeNames);
        std::map<std::pair<u32, std::string>, std::vector<Guid>> skins;
        for (const casc::OwSkin& skin : skins_) {
            const HeroRow* hero = nullptr;
            if (const auto of = heroOfSkin_.find(skin.theme); of != heroOfSkin_.end())
                if (const auto it = heroes_.find(of->second); it != heroes_.end())
                    hero = &it->second;
            const bool said = hero != nullptr;
            std::vector<Guid> models;
            for (const casc::OwSkinSwap& swap : skin.swaps) {
                if (const auto it = heroOf_.find(swap.source);
                    !said && it != heroOf_.end() && (!hero || !hero->hero.playable))
                    hero = it->second;
                if (models_.contains(swap.target) && !heroOf_.contains(swap.target))
                    models.push_back(swap.target);
            }
            const auto name = themeNames.find(skin.theme);
            if (models.empty() || (!hero && name == themeNames.end()))
                continue;
            const u32 parent = hero ? hero->folder : OtherHeroes();
            std::vector<Guid>& all = skins[{parent, std::string(name == themeNames.end() ? std::string_view()
                                                                                         : TextOf(name->second))}];
            all.insert(all.end(), models.begin(), models.end());
        }
        // The named first: what only a skin without a name has goes to the others.
        for (const bool named : {true, false})
            for (auto& [where, models] : skins) {
                if (where.second.empty() == named)
                    continue;
                models = Unique(std::move(models));
                if (!named)
                    std::erase_if(models, [&](Guid model) { return placed_.contains(model); });
                if (models.empty())
                    continue;
                if (!named)
                    for (const Guid model : models)
                        Place(out_.Folder(where.first, SmartWord::Other, SmartViewBuilder::kLast), model);
                else
                    PlaceNumbered(out_.Folder(out_.Folder(where.first, SmartWord::SkinModels, 1), where.second),
                                  models, where.second);
            }
    }

    void PlaceKeepsakes() {
        std::map<std::pair<SmartWord, std::string>, std::vector<Guid>> things;
        for (const ow::Unlock& unlock : unlocks_)
            for (const auto& [entity, word] : {std::pair{unlock.souvenir, SmartWord::Souvenirs},
                                               std::pair{unlock.charm, SmartWord::Charms}})
                if (entity != 0 && !TextOf(unlock.name).empty()) {
                    std::vector<Guid>& models = things[{word, std::string(TextOf(unlock.name))}];
                    for (const Guid model : DrawnBy(entity))
                        models.push_back(model);
                }
        // What many of them hang on is none of theirs.
        std::unordered_map<Guid, usize> uses;
        for (auto& [thing, models] : things)
            for (const Guid model : models = Unique(std::move(models)))
                ++uses[model];
        const auto shared = [&](Guid model) { return uses[model] > 3; };
        for (auto& [thing, models] : things) {
            const u32 folder = out_.Folder(0, thing.first, thing.first == SmartWord::Souvenirs ? 2 : 3);
            for (const Guid model : models)
                if (shared(model))
                    Place(out_.Folder(folder, SmartWord::Other, SmartViewBuilder::kLast), model);
            std::erase_if(models, shared);
            PlaceNumbered(folder, models, thing.second);
        }
    }

    void PlaceMaps() {
        std::map<Guid, std::set<std::string>> at; // By model, for the same order each time.
        for (const auto& [guid, maps] : standsIn_) {
            std::set<std::string> names;
            for (const Guid map : maps)
                if (const std::string_view name = TextOf(map); !name.empty())
                    names.emplace(name);
            const std::vector<Guid> drawn = models_.contains(guid) ? std::vector<Guid>{guid} : DrawnBy(guid);
            for (const Guid model : drawn)
                // What a hero has with them in a map is the hero's.
                if (!heroOf_.contains(model))
                    at[model].insert(names.begin(), names.end());
        }
        // The menus are maps as well, each with a model or two in it.
        constexpr usize kFewModels = 10;
        std::map<std::string, usize> sizes;
        for (const auto& [model, names] : at)
            for (const std::string& name : names)
                ++sizes[name];
        const u32 maps = out_.Folder(0, SmartWord::Maps, 1);
        for (auto& [model, names] : at) {
            std::string menu;
            std::erase_if(names, [&](const std::string& name) {
                if (sizes[name] >= kFewModels)
                    return false;
                if (menu.empty())
                    menu = name;
                return true;
            });
            if (names.empty() && !placed_.contains(model))
                Place(out_.Folder(maps, SmartWord::Other, SmartViewBuilder::kLast), model, {}, menu);
            for (const std::string& name : names) {
                // The other places it is in.
                std::string also;
                usize told = 0;
                for (const std::string& other : names) {
                    if (other == name)
                        continue;
                    if (told == 2) {
                        also += ", ...";
                        break;
                    }
                    also += (told++ == 0 ? "" : ", ") + other;
                }
                Place(out_.Folder(maps, name), model, {}, also);
            }
        }
    }

    void PlaceRest() {
        const StorageList& list = game_.list;
        std::vector<std::pair<Guid, u32>> rest;
        for (const auto& [guid, file] : models_) {
            if (placed_.contains(guid))
                continue;
            if (GivenName(file).empty())
                rest.emplace_back(guid, file);
            else
                PlaceGiven(file, 0);
        }
        for (const auto& [guid, file] : heroFiles_)
            if (!heroes_.contains(guid))
                PlaceGiven(file, 0);
        // Runs of ids: files that came to the game together are next to each other.
        std::sort(rest.begin(), rest.end());
        constexpr usize kRun = 500;
        for (usize at = 0; at < rest.size(); at += kRun) {
            const usize end = std::min(at + kRun, rest.size());
            char name[64];
            std::snprintf(name, sizeof(name), "%03llX - %03llX",
                          static_cast<unsigned long long>(ow::assetIndex(rest[at].first)),
                          static_cast<unsigned long long>(ow::assetIndex(rest[end - 1].first)));
            const u32 folder = out_.Folder(out_.Folder(0, SmartWord::NotNamed, SmartViewBuilder::kLast), name);
            out_.Mark(folder, StorageFolder::kMade);
            for (usize i = at; i < end; ++i)
                out_.Add(folder, rest[i].second);
        }
        // The storage's own folders do for the textures, but for the one they are
        // all in.
        std::optional<u32> textures;
        for (u32 f = 0; f < list.raw.folders.size(); ++f) {
            const StorageFolder& in = list.raw.folders[f];
            for (u32 file = in.firstItem; file < in.firstItem + in.itemCount; ++file) {
                if (list.files[file].Type() != BrowseType::Textures)
                    continue;
                if (!textures)
                    textures = out_.Folder(0, SmartWord::Textures, SmartViewBuilder::kLast + 1);
                PlaceGiven(file, *textures);
            }
        }
    }

    /// @p file where its path has it, below @p parent.
    void PlaceGiven(u32 file, u32 parent) {
        const std::string path = game_.list.PathOf(file);
        std::string_view folders = std::string_view(path).substr(0, path.find_last_of('\\') == std::string::npos
                                                                         ? 0
                                                                         : path.find_last_of('\\'));
        if (parent != 0 && GivenName(file).empty())
            folders = folders.find('\\') == std::string_view::npos ? std::string_view()
                                                                   : folders.substr(folders.find('\\') + 1);
        out_.Add(out_.Folders(parent, folders), file);
    }

    const SmartGame& game_;
    const casc::Storage& storage_;
    SmartViewBuilder out_;
    ow::Parser parser_;

    std::map<u16, std::vector<Guid>> files_; ///< By type.
    std::vector<std::string> graphs_;
    std::string locale_;
    std::vector<Guid> guids_; ///< Of each file of the list.
    std::unordered_map<Guid, u32> models_, heroFiles_, skinFiles_;

    std::unordered_map<Guid, EntityRow> entities_;
    std::map<Guid, HeroRow> heroes_;
    std::vector<ow::Unlock> unlocks_;
    std::vector<casc::OwSkin> skins_;
    std::unordered_map<Guid, Guid> heroOfSkin_;
    std::unordered_map<Guid, std::set<Guid>> standsIn_; ///< A model or entity: the names of its maps.
    std::unordered_map<Guid, std::string> texts_;

    std::unordered_map<Guid, HeroRow*> heroOf_; ///< By model.
    std::unordered_set<Guid> placed_;
    std::set<std::pair<u32, u32>> inFolder_; ///< Folder and file.
};

} // namespace

StorageViewPtr SmartViewOfOverwatch(const SmartGame& game) {
    return Reader(game).Run();
}

} // namespace whiteout::flakes::io

#endif // WDX_ENABLE_OVERWATCH

#include "session/game_catalogs.h"

#include "io/file_content_provider.h"
#include "io/progress.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#if WDX_ENABLE_M2
#include "io/wow/animation_data_table.h"
#include "io/wow/bone_wind_table.h"
#include "io/wow/light_tables.h"
#include "io/wow/place_names.h"
#include "io/wow/wind_settings_table.h"
#include "renderer/profiles/wow/wow_character_appearance.h"
#include "renderer/profiles/wow/wow_replaceable_textures.h"
#endif
#if WDX_ENABLE_M3
#include "renderer/profiles/sc2_heroes/sc2_light_rig.h"
#include "renderer/profiles/sc2_heroes/sc2_model_catalog.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_asset_cache.h"
#endif
#if WDX_ENABLE_D4
#include "io/d4/d4_asset_cache.h"

#include <whiteout/sno/d4/game.h>
#endif

#include <memory>
#include <utility>

namespace whiteout::flakes {

namespace {

using renderer::model::ModelLoader;

#if WDX_ENABLE_M2
// The fourteen character tables, the skins' four, and the lighting, wind and
// animation tables every spawn reads.
std::optional<CatalogRead> WowTables(ModelLoader& loader, io::FileContentProvider& provider) {
    using Skins = renderer::profiles::wow::WowReplaceableTextures;
    using Characters = renderer::profiles::wow::WowCharacterAppearance;
    Skins& skins = loader.WowReplaceables();
    Characters& characters = loader.WowCharacters();
    skins.SetContentProvider(&provider);
    characters.SetContentProvider(&provider);
    if (skins.Table().Loaded() && characters.Tables().Loaded())
        return std::nullopt;

    struct Tables {
        Skins::Prepared skins;
        Characters::Prepared characters;
        io::wow::LightTables lights;
        io::wow::PlaceNames places;
        io::wow::WindSettingsTable wind;
        io::wow::BoneWindTable boneWind;
        io::wow::AnimationDataTable animations;
    };
    auto tables = std::make_shared<Tables>();
    tables->skins = skins.Prepare();
    tables->characters = characters.Prepare();
    return CatalogRead{
        "Reading client databases", 36,
        [tables, &provider](io::ProgressMonitor& m) {
            m.Begin("Client databases", 36);
            {
                io::ProgressMonitor step = m.Split(22);
                Characters::Read(tables->characters, &step);
            }
            if (m.Cancelled())
                return;
            {
                io::ProgressMonitor step = m.Split(8);
                Skins::Read(tables->skins, &step);
            }
            if (m.Cancelled())
                return;
            tables->lights.Load(provider);
            tables->places.Load(provider);
            tables->wind.Load(provider);
            tables->boneWind.Load(provider);
            tables->animations.Load(provider);
            m.Worked(6);
        },
        [tables, &loader] {
            loader.WowCharacters().Adopt(std::move(tables->characters));
            loader.WowReplaceables().Adopt(std::move(tables->skins));
            const auto take = [](auto& live, auto& read) {
                if (!live.Loaded() && read.Loaded())
                    live = std::move(read);
            };
            take(loader.WowLightTables(), tables->lights);
            take(loader.WowPlaceNames(), tables->places);
            take(loader.WowWindSettings(), tables->wind);
            take(loader.WowBoneWind(), tables->boneWind);
            take(loader.WowAnimationData(), tables->animations);
        }};
}
#endif

#if WDX_ENABLE_M3
// Which `.m3a` a model wants, the sounds and lights its events name, about
// 5,700 files; and the rigs it is lit by.
std::optional<CatalogRead> Sc2GameData(ModelLoader& loader, io::FileContentProvider& provider) {
    using Catalog = renderer::profiles::sc2_heroes::Sc2ModelCatalog;
    using Lights = renderer::profiles::sc2_heroes::Sc2LightRigs;
    Catalog& live = loader.Sc2Catalog();
    live.SetContentProvider(&provider);
    if (live.Loaded())
        return std::nullopt;

    struct GameData {
        Catalog::Prepared catalog;
        Lights::Prepared lights;
    };
    auto data = std::make_shared<GameData>();
    data->catalog = live.Prepare();
    return CatalogRead{"Reading the model catalog", 50,
                       [data, &provider](io::ProgressMonitor& m) {
                           Catalog::Read(data->catalog, &m);
                           if (!m.Cancelled())
                               data->lights = Lights::Read(provider);
                       },
                       [data, &loader] {
                           loader.Sc2Catalog().Adopt(std::move(data->catalog));
                           loader.Sc2LightRigs().Adopt(std::move(data->lights));
                       }};
}
#endif

#if WDX_ENABLE_D4
// The names of all 886k files, 0.5-0.9 s.
std::optional<CatalogRead> D4CoreToc(ModelLoader& loader, io::FileContentProvider& provider) {
    io::D4AssetCache& live = loader.D4Cache();
    live.SetContentProvider(&provider);
    if (live.Loaded())
        return std::nullopt;
    auto game = std::make_shared<std::shared_ptr<const sno::d4::Game>>();
    return CatalogRead{"Reading the CoreTOC", 30,
                       [game, &provider](io::ProgressMonitor& m) {
                           m.Begin("CoreTOC");
                           *game = io::D4AssetCache::OpenGame(&provider);
                       },
                       [game, &loader, &provider] {
                           if (io::D4AssetCache& cache = loader.D4Cache(); !cache.Loaded())
                               cache.Adopt(std::move(*game), &provider);
                       }};
}
#endif

#if WDX_ENABLE_OVERWATCH
// Which entities, looks and clips go with a model, about 55,000 small files, or
// what was kept of them from the last time.
std::optional<CatalogRead> OwEntities(ModelLoader& loader, io::FileContentProvider& provider) {
    io::OwAssetCache& live = loader.OwCache();
    live.SetContentProvider(&provider);
    if (live.CatalogTried())
        return std::nullopt;
    auto catalog = std::make_shared<std::unique_ptr<io::OwCatalog>>();
    return CatalogRead{"Reading entities and looks", 60,
                       [catalog, &provider, kept = live.CatalogFile()](io::ProgressMonitor& m) {
                           *catalog = io::OwCatalog::Read(provider, &m, kept);
                       },
                       [catalog, &loader, &provider] {
                           io::OwAssetCache& cache = loader.OwCache();
                           cache.SetContentProvider(&provider);
                           if (!cache.CatalogTried())
                               cache.AdoptCatalog(std::move(*catalog));
                       }};
}
#endif

} // namespace

std::optional<CatalogRead> UnreadCatalog(renderer::RenderService& service, io::FileContentProvider& provider) {
    [[maybe_unused]] ModelLoader& loader = service.Loader();
    switch (provider.Game()) {
#if WDX_ENABLE_M2
    case ProductId::Wow:
        return WowTables(loader, provider);
#endif
#if WDX_ENABLE_M3
    case ProductId::Sc2:
        return Sc2GameData(loader, provider);
#endif
#if WDX_ENABLE_D4
    case ProductId::D4:
        return D4CoreToc(loader, provider);
#endif
#if WDX_ENABLE_OVERWATCH
    case ProductId::Overwatch:
        return OwEntities(loader, provider);
#endif
    default:
        return std::nullopt;
    }
}

} // namespace whiteout::flakes

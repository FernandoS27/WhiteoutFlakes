#include "session/storage_session.h"

#include "localization.h"

#include "app/viewer_tuning.h"
#include "documents/model_formats.h"
#include "session/game_catalogs.h"
#include "session/game_profiles.h"
#include "io/file_content_provider.h"
#include "io/load_task.h"
#include "io/storage_keep.h"
#include "io/wem/wem_profiles.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "string_util.h"
#include "whiteout/flakes/util/path_utf8.h"
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_asset_cache.h"
#endif

#include <cstdio>
#include <optional>
#include <string>
#include <system_error>
#include <thread>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

// For the progress modal's title: the names the Settings profile list uses.
const char* GameDisplayName(ProductId game) {
    return GameProfileOf(game).displayName;
}

// Beside a CatalogRead's.
constexpr u64 kOpenWeight = 70;

bool Settled(const io::FileContentProvider& provider) {
    const io::StorageState state = provider.StoragesState();
    return state == io::StorageState::Open || state == io::StorageState::Failed;
}

} // namespace

StorageSession::StorageSession(renderer::RenderService& service, io::LoadTaskRunner& tasks)
    : service_(service), tasks_(tasks) {
    // The game the user was last working with. An ini read and nothing more:
    // which product the provider serves is decided by applying the same value,
    // and by content loaded later.
    settingsProfile_ = LoadIoProduct();
    // The Storage Explorer's lists, shown while a game's storage opens.
    io::SetStorageKeepFolder(SettingsIniPath().parent_path() / "storage");
    io::DropOldStorageKeeps();
#if WDX_ENABLE_OVERWATCH
    service_.Loader().OwCache().SetCatalogFile(SettingsIniPath().parent_path() / "ow_catalog.bin");
    service_.Loader().OwCache().SetClipLabels([] {
        return io::OwAssetCache::ClipLabels{i18n::tr("toolbar.ow_clips.partial"), i18n::tr("toolbar.ow_clips.additive")};
    });
#endif
}

io::FileContentProvider& StorageSession::Provider() {
    return service_.DefaultScene().GetContentProvider();
}

std::shared_ptr<io::IContentProvider> StorageSession::SharedProvider() {
    if (!sharedProvider_) {
        // Aliased without ownership (a no-op deleter): every document scene
        // shares this one provider and its CASC/MPQ/install configuration.
        io::IContentProvider* p = &Provider();
        sharedProvider_ = std::shared_ptr<io::IContentProvider>(p, [](io::IContentProvider*) {});
    }
    return sharedProvider_;
}

void StorageSession::SetSettingsProfile(ProductId game) {
    if (settingsProfile_ == game)
        return;
    settingsProfile_ = game;
    // Persisted so the next launch comes back here, and applied to nothing: a
    // profile's storage opens when that profile is needed, not when its
    // settings page is opened.
    SaveIoProduct(game);
}

void StorageSession::ApplyProfile(ProductId game, bool force) {
    auto& provider = Provider();
    if (!force && appliedProfiles_.count(game)) {
        // The slot already holds this profile's settings — and whatever the
        // session added to them, like keys AdoptNearbyWowKeys found beside a
        // model. Re-applying the ini would write its empty listfile back over
        // that, and a changed value invalidates the slot: the provider drops the
        // last reference to the install, the registry holds it only by weak_ptr,
        // and the next read re-parses indices, manifest and a 144 MB listfile.
        // Switching between two open models is supposed to be a pointer move.
        provider.SetGame(game);
        return;
    }
    if (onProfileApplying_)
        onProfileApplying_(game);
    ApplyIoPathOverrides(provider, game);
    appliedProfiles_.insert(game);
    // An edit asks again for what this install had not served.
    catalogs_.erase({game, provider.InstallKey()});
}

// Which game the provider serves decides which storage resolves a document's
// textures, and every document shares one provider whose game comes from
// Settings. So an `.m2` opened while that says Warcraft III loads its geometry —
// the `.skin` sits beside it on disk — and silently loses every texture, which
// are fileDataIDs with no WoW storage open.
//
// Warcraft III follows too, and not as a formality: with the panel left on
// StarCraft II or World of Warcraft an `.mdx` loses its CASC textures, the
// day/night rig, the IBL probes and every event SLK — all read during the load,
// and switching back does not repair them, because those are load-time decisions.
//
// Not persisted: the user opened a file, they did not pick a profile. The
// Settings panel reads its selection off the provider, so it still shows the
// truth for the session.
void StorageSession::FollowModelGame(const std::filesystem::path& path, wem::ProfileId wemProfile) {
    const ModelFormat* format = FindModelFormat(path);
    // A model authored in the editor (File ▸ New) has no file to belong to, and
    // its profile is the whole of what it is: the same answer an interchange
    // file gives, arrived at without one.
    if (!format && !(path.empty() && wemProfile != wem::ProfileId::Count))
        return;
    // One `.wem` opens as any profile it carries, and the profile decides which
    // game's storage its textures resolve against. A glTF import derives into
    // Reforged, so its answer is Warcraft III.
    const ProductId game = (!format || IsInterchangeKind(format->kind))
                               ? io::ProductForWemProfile(wemProfile)
                               : format->game;
    if (game == ProductId::Neutral)
        return;

    // Content is what makes a profile *needed*, and this is the only path that
    // moves the provider onto one: configuring a game is no reason to open it.
    settingsProfile_ = game;
    if (Provider().Game() != game) {
        ApplyProfile(game, /*force=*/false);
        // Assets that missed under the old game get their chance under the new
        // one. In a storage still to be opened that is `Prepare`'s to ask: a
        // frame's reads would wait the whole opening out.
        if (Settled(Provider()))
            service_.RetryUnloadedAssets();
    }
    if (game == ProductId::Wow)
        AdoptNearbyWowKeys(path);
}

// A loose `.m2` tree was extracted from an id-keyed root by something that
// needed a listfile, so one usually sits a directory or two above the model,
// next to the TACT key list the same extraction needed. Adopting them turns the
// extraction back into a storage that knows its names and can read the client
// databases. Session-only, like the game follow; Settings > IO always wins.
void StorageSession::AdoptNearbyWowKeys(const std::filesystem::path& modelPath) {
    auto& provider = Provider();
    bool wantListfile = provider.ListfilePath().empty();
    bool wantKeys = provider.TactKeyPath().empty();

    std::error_code ec;
    std::filesystem::path dir = modelPath.parent_path();
    for (i32 up = 0; up < tuning::kNearbyKeySearchLevels && (wantListfile || wantKeys); ++up) {
        for (const auto& entry : std::filesystem::directory_iterator(
                 dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
            const std::string name = tools::ToLowerAscii(io::PathToUtf8(entry.path().filename()));
            const bool isListfile =
                wantListfile && name.ends_with(".csv") && name.find("listfile") != std::string::npos;
            const bool isKeys = wantKeys && name.ends_with(".txt") && name.find("tactkey") != std::string::npos;
            if (!isListfile && !isKeys)
                continue;
            std::fprintf(stderr, "[viewer] adopting %s beside the content: %s\n",
                         isListfile ? "listfile" : "TACT keys", io::PathToUtf8(entry.path()).c_str());
            if (isListfile) {
                provider.SetListfilePath(entry.path());
                wantListfile = false;
            } else {
                provider.SetTactKeyPath(entry.path());
                wantKeys = false;
            }
        }
        const std::filesystem::path parent = dir.parent_path();
        if (parent == dir)
            break;
        dir = parent;
    }
}

void StorageSession::OpenStoragesAsync() {
    Prepare(SharedProvider(), /*catalogToo=*/false, Behind::Bar, [this] {
        if (Provider().StoragesState() == io::StorageState::Open)
            PrepareQuietly(SharedProvider(), {});
    });
}

bool StorageSession::WouldWait(const std::shared_ptr<io::IContentProvider>& provider) {
    auto* files = dynamic_cast<io::FileContentProvider*>(provider.get());
    if (!files)
        return false;
    if (!Settled(*files))
        return true;
    const auto asked = catalogs_.find({files->Game(), files->InstallKey()});
    return asked != catalogs_.end() ? !asked->second : UnreadCatalog(service_, *files).has_value();
}

void StorageSession::PrepareAsync(std::shared_ptr<io::IContentProvider> provider, std::function<void()> then) {
    Prepare(std::move(provider), /*catalogToo=*/true, Behind::Bar, std::move(then));
}

void StorageSession::PrepareQuietly(std::shared_ptr<io::IContentProvider> provider, std::function<void()> then) {
    Prepare(std::move(provider), /*catalogToo=*/true, Behind::NoBar, std::move(then));
}

void StorageSession::Prepare(std::shared_ptr<io::IContentProvider> provider, bool catalogToo, Behind behind,
                             std::function<void()> then) {
    auto* files = dynamic_cast<io::FileContentProvider*>(provider.get());
    const bool opens = files && !Settled(*files);
    if (!files || (!opens && (!catalogToo || !WouldWait(provider)))) {
        if (then)
            then();
        return;
    }
    const ProductId game = files->Game();
    const std::pair key(game, files->InstallKey());
    // One that another task is reading is in hand when this one's turn comes.
    std::optional<CatalogRead> catalog;
    if (catalogToo && !catalogs_.contains(key)) {
        catalog = UnreadCatalog(service_, *files);
        catalogs_[key] = !catalog;
    }

    std::string title =
        opens || !catalog ? std::string("Opening ") + GameDisplayName(game) : std::string(catalog->title);
    const u64 openWeight = opens ? kOpenWeight : 0;
    const u64 readWeight = catalog ? catalog->weight : 0;
    const io::TaskId task = tasks_.Run(
        std::move(title),
        [files, openWeight, readWeight, read = catalog ? catalog->read : nullptr](io::ProgressMonitor& m) {
            m.Begin("Preparing", openWeight + readWeight);
            if (openWeight) {
                io::ProgressMonitor step = m.Split(openWeight);
                step.Begin("Waiting for storage");
                // A read may be opening it already: wait that out rather than
                // queueing behind it, and stay cancellable.
                while (files->StoragesState() == io::StorageState::Opening) {
                    if (m.Cancelled())
                        return io::TaskResult::Fail("Cancelled");
                    std::this_thread::sleep_for(tuning::kStorageOpenPollInterval);
                }
                // Demanded, so a previously cancelled open is retried.
                files->OpenStorages(&step);
            }
            if (m.Cancelled())
                return io::TaskResult::Fail("Cancelled");
            if (read) {
                io::ProgressMonitor step = m.Split(readWeight);
                read(step);
            }
            // Always Ok. A storage that would not open and an install that cannot
            // serve its game's catalog are normal states: a model opens either
            // way and reports its own miss.
            return io::TaskResult::Ok();
        },
        [this, key, opens, adopt = catalog ? catalog->adopt : nullptr,
         then = std::move(then)](const io::TaskOutcome& out) {
            if (adopt && out.cancelled) {
                catalogs_.erase(key); // the next model asks again
            } else if (adopt) {
                adopt();
                catalogs_[key] = true;
                if (onCatalogRead_)
                    onCatalogRead_(key.first);
            }
            // Assets that missed while nothing was open get another chance.
            if (opens)
                service_.RetryUnloadedAssets();
            if (then)
                then();
        },
        /*cancellable=*/true, /*modal=*/behind == Behind::Bar);
    tasks_.Hold(task, std::move(provider));
}

} // namespace whiteout::flakes

// ============================================================================
// FileContentProvider — the async surface hosts read content through.
//
// What lives here: the request queue, the loose-file
// search path, the configuration a host can change, and the rule that a
// configuration change is paid for by the next read rather than at the moment
// it is made.
//
// What does not: anything that differs between games. Which storages a
// product opens, how it spells a path, whether it has archives or file ids at
// all — all of that is `storage/game_rules.cpp` and the sources under it. This
// class asks for a GameStorage and reads through it.
// ============================================================================

#include "file_resolver.h"
#include "io/file_content_provider.h"
#include "io/progress.h"
#include "io/storage/game_rules.h"
#include "io/storage/install_locator.h"
#include "io/storage/storage_paths.h"
#include "io/worker_pool.h"
#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/path_utf8.h"

#if WDX_ENABLE_D2R
#include "io/d2r/d2r_paths.h"
#endif
#if WDX_ENABLE_D4
#include "io/d4/d4_paths.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_names.h"
#include "io/ow/ow_paths.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {

namespace fs = std::filesystem;

static bool ReadDiskFile(const fs::path& resolved, std::vector<u8>& outBytes) {
    if (resolved.empty())
        return false;
    std::ifstream file(resolved, std::ios::binary | std::ios::ate);
    if (!file)
        return false;
    auto size = file.tellg();
    if (size <= 0)
        return false;
    outBytes.resize(static_cast<usize>(size));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(outBytes.data()), size);
    return true;
}

// ---- Async machinery --------------------------------------------------------

struct PendingRequest {
    RequestId id = kInvalidRequestId;
    ContentRef ref;
    Wc3ArtTier tier = Wc3ArtTier::Classic; ///< The provider's when it was asked.
    CompletionCallback cb;
};

struct CompletedRequest {
    RequestId id = kInvalidRequestId;
    CompletionCallback cb;
    RequestResult result;
};

struct FileContentProvider::Impl {
    // One open at a time. An open takes seconds and holds only this, so what is
    // configured, and what another game has open, stays readable meanwhile.
    std::mutex openMu;

    // ---- Storage state (guarded by storageMu) ----
    // Worker threads hold a *shared* lock while reading — the underlying CASC
    // and MPQ readers are themselves thread-safe, so N workers can decode in
    // parallel. Reconfiguration takes the *exclusive* lock so a storage is
    // never swapped out from under an in-flight read. The mutex is mutable
    // because HasCasc() / HasMpq() are logically-const observers that still
    // need to synchronise with worker reads.
    mutable std::shared_mutex storageMu;

    InstallLocator installs;

    // One per product, and each one keeps whatever it opened. Switching games
    // — from the settings panel, or because a loaded model turned out to be
    // another game's — only moves `active`; the storage the previous game was
    // reading through stays open behind it, so coming back costs nothing.
    // Opening a CASC install parses its indices and encoding tables, and doing
    // that again for a game already visited is the expensive thing this
    // arrangement exists to stop.
    struct GameSlot {
        // What the host has asked for; `storage` is what that resolved to.
        StorageConfig config;
        std::unique_ptr<GameStorage> storage;
        // Config filled in from the install scan. Deferred per slot because
        // ScanArchives walks a World of Warcraft install's Data/ directory,
        // which is work for a product the host may never select.
        bool configured = false;
        // Moves with the config, so that an open can tell it changed meanwhile.
        u32 revision = 0;
        // Where this slot's storage is in its life; atomic, so a read of an
        // open storage takes no lock to know it is.
        //
        // A bool cannot express this. Cancelled has to be told apart from
        // Failed — a user who cancels must be able to retry without editing a
        // setting, and a genuine failure must not be re-attempted on every
        // read — and Opening has to be told apart from Dirty, or a status
        // display reports "pending" for the whole of an open in flight.
        std::atomic<StorageState> state{StorageState::Dirty};
    };
    // Read on the lock-free path of EnsureStorage, so it cannot be a plain
    // ProductId: SetGame writes it under the exclusive lock while a worker may
    // be reading it to pick a slot.
    std::atomic<ProductId> active{ProductId::Wc3};
    // Where a path the active game misses is read next (`SetFallbackGame`).
    std::atomic<ProductId> fallback{ProductId::Neutral};
    // FileContentProvider::BuildStamp: moves with `active` and its product code.
    std::atomic<u64> buildStamp{0};
    void StampBuild() {
        const std::string& code = Slot().config.productCode;
        buildStamp = code.empty() ? 0 : std::hash<std::string>{}(code) | 1;
    }

    std::string hotsInstallPath; // active Heroes root, for the Sc2 product

    // The tier a read takes when it names none. Atomic so a render-thread
    // setter doesn't race a reader.
    std::atomic<Wc3ArtTier> artTier{Wc3ArtTier::Classic};

    FileResolver resolver;

    std::array<GameSlot, static_cast<usize>(ProductId::Overwatch) + 1> games; // indexed by ProductId

    // ---- Request queue (guarded by reqMu) ----
    // `pending` is the workers' input. `alive` tracks every id that has been
    // submitted but neither delivered (via Pump) nor cancelled — Wait spins
    // on its absence. `cancelled` records ids the worker should skip.
    std::mutex reqMu;
    std::condition_variable doneCv; // signalled when an id leaves `alive`
    std::deque<std::shared_ptr<PendingRequest>> pending;
    std::unordered_set<RequestId> alive;
    std::unordered_set<RequestId> cancelled;
    // Bumped once per queued completion. A pumping Wait wakes on it: `alive`
    // only changes when that same thread pumps, so waiting on `alive` alone
    // slept out the whole backstop on every sync read.
    u64 completionsQueued = 0;
    std::atomic<RequestId> nextId{1};

    // The first thread to call Pump() (or Wait()) is treated as the host's
    // Pump thread — callbacks fire here, and a Wait() on this thread runs
    // Pump in a loop so a single-threaded host doesn't deadlock during init
    // (sync ReadFile before the per-frame Pump loop has started). Other
    // threads that call Wait block on doneCv instead, letting the Pump
    // thread deliver callbacks for them.
    std::atomic<std::thread::id> pumpThread{};

    // ---- Completion queue (guarded by compMu) ----
    // Worker pushes; Pump (on the host thread) drains.
    std::mutex compMu;
    std::deque<CompletedRequest> completed;

    // The process's workers answer the requests, one a task. A task can reach
    // its turn after the provider is gone, so it comes in by the door, which
    // is then closed.
    struct Door {
        std::mutex mu;
        std::condition_variable left;
        Impl* impl = nullptr;
        u32 inside = 0;
    };
    std::shared_ptr<Door> door = std::make_shared<Door>();
    std::shared_ptr<::whiteout::utils::SimpleThreadPool> pool;

    // ----------------------------------------------------------------

    Impl() {
        door->impl = this;
        hotsInstallPath = installs.Hots();
        Configure(ProductId::Wc3);
        // Nothing is opened here: every slot starts dirty, so the first read
        // that needs one (or an observer that has to know) opens it. A scene
        // that is constructed and never read from costs nothing.
    }

    ~Impl() {
        std::unique_lock lk(door->mu);
        door->impl = nullptr;
        door->left.wait(lk, [&] { return door->inside == 0; });
    }

    GameSlot& Slot() {
        return games[static_cast<usize>(active.load(std::memory_order_acquire))];
    }
    const GameSlot& Slot() const {
        return games[static_cast<usize>(active.load(std::memory_order_acquire))];
    }

    // Fill in a slot's configuration from what is installed. Caller holds the
    // exclusive lock (or is the constructor, where nothing else can see this).
    void Configure(ProductId game) {
        GameSlot& s = games[static_cast<usize>(game)];
        if (s.configured)
            return;
        s.config.game = game;
        s.config.installPath = installs.PathFor(game);
        // The archive list belongs to the product: scanned for World of
        // Warcraft, whose names move with the expansion; fixed for Warcraft
        // III; empty for StarCraft II and Heroes, which never shipped one.
        s.config.archives = ScanArchives(game, s.config.installPath);
        s.configured = true;
    }

    // What a settings change costs: the storage that configuration opened is
    // closed now rather than left to be replaced on the next read. Nothing can
    // read through it again — the config it answered for is gone — so holding
    // an open CASC install for it would only cost memory. Caller holds the
    // exclusive lock.
    void Invalidate(ProductId game) {
        GameSlot& s = games[static_cast<usize>(game)];
        ++s.revision;
        s.state.store(StorageState::Dirty, std::memory_order_release);
        s.storage.reset();
    }

    // Realise the active slot's deferred build. Call WITHOUT storageMu held —
    // it takes the lock itself, and only for the call that does the work.
    //
    // @param demanded True when a caller explicitly asked to open (a host
    //        calling OpenStorages, typically from a background task), false
    //        when a read merely needs one. The difference is Cancelled: an
    //        explicit ask retries it, an incidental read does not. Otherwise
    //        the model load that was waiting behind a cancelled open would
    //        restart it immediately and Cancel would mean nothing.
    // @param progress Where to report. Null for a read-triggered open, which
    //        nobody asked to watch; non-null when a host ran OpenStorages as a
    //        task. Borrowed for the duration of the call only — it lives on
    //        the task body's stack, which is why it is a parameter and not a
    //        member the host installs once.
    // @param game The slot to realise; `Neutral` is the active one.
    void EnsureStorage(bool demanded = false, ProgressMonitor* progress = nullptr,
                       ProductId game = ProductId::Neutral) {
        const auto slot = [&]() -> GameSlot& {
            return game == ProductId::Neutral ? Slot() : games[static_cast<usize>(game)];
        };
        // Failed and Cancelled are terminal for a read: this is what stops every
        // later miss re-attempting a multi-second open that already answered.
        const auto settled = [&](const GameSlot& s) {
            const StorageState state = s.state.load(std::memory_order_acquire);
            return state == StorageState::Open || state == StorageState::Failed ||
                   (state == StorageState::Cancelled && !demanded);
        };
        if (settled(slot()))
            return;

        std::lock_guard one(openMu);
        GameSlot& s = slot();
        // Asked again: another thread may have opened it while this one waited,
        // and a setting may have changed while this one was opening.
        while (!settled(s)) {
            StorageConfig cfg;
            u32 revision = 0;
            {
                std::unique_lock sg(storageMu);
                s.state.store(StorageState::Opening, std::memory_order_release);
                cfg = s.config;
                cfg.secondaryPath = (cfg.game == ProductId::Sc2) ? hotsInstallPath : std::string{};
                revision = s.revision;
            }
            std::unique_ptr<GameStorage> built = BuildGameStorage(cfg, progress);
            // Cancellation is asked of the monitor rather than inferred from an
            // empty result: a product whose install simply is not there also
            // builds a storage with no sources, and that is Failed, not Cancelled.
            const bool cancelled = progress && progress->Cancelled();
            std::unique_lock sg(storageMu);
            if (s.revision != revision)
                continue;
            // Replaced wholesale rather than mutated: a storage set is only ever
            // consistent as a whole.
            s.storage = std::move(built);
            s.state.store(cancelled                                          ? StorageState::Cancelled
                          : s.storage->HasCasc() || s.storage->HasArchives() ? StorageState::Open
                                                                             : StorageState::Failed,
                          std::memory_order_release);
            return;
        }
    }

    RequestResult Answer(const ContentRef& ref, Wc3ArtTier tier) {
        // A read that cannot be answered any other way is what "actually
        // needed" means: this is where a deferred build is paid for, on a
        // worker thread rather than on whichever thread last touched a
        // setting. The shared lock lets any number of workers read
        // concurrently; only reconfiguration takes the exclusive one.
        RequestResult result;
        if (ref.IsFileId()) {
            // A fileDataID names a file in a CASC root manifest and
            // nowhere else, so there is nothing to try first.
            EnsureStorage();
            std::shared_lock sg(storageMu);
            ReadFileId(ref.fileId, result);
        } else {
            {
                std::shared_lock sg(storageMu);
                ReadDisk(ref.path, result);
            }
            // Only a disk miss is worth opening an install for. Every read
            // this process makes before content is loaded is an
            // engine-shipped asset sitting beside the executable — the BLS
            // shader pack, the PSO trace — and they all land above.
            if (!result.ok) {
                EnsureStorage();
                std::shared_lock sg(storageMu);
                ReadStorage(ref.path, tier, result);
            }
            const ProductId other = fallback.load(std::memory_order_acquire);
            if (!result.ok && other != ProductId::Neutral && other != active.load(std::memory_order_acquire)) {
                EnsureStorage(false, nullptr, other);
                std::shared_lock sg(storageMu);
                ReadStorage(ref.path, tier, result, &games[static_cast<usize>(other)]);
            }
#if WDX_ENABLE_D2R
            // Diablo II Resurrected's storage roots every name at `data:`
            // and no other game's does, so such a path is read there
            // whichever game is active: a `.wem` of a unit names its
            // textures so.
            if (!result.ok && other != ProductId::D2r &&
                active.load(std::memory_order_acquire) != ProductId::D2r && D2rIsCascPath(ref.path)) {
                {
                    std::unique_lock sg(storageMu);
                    Configure(ProductId::D2r);
                }
                EnsureStorage(false, nullptr, ProductId::D2r);
                std::shared_lock sg(storageMu);
                ReadStorage(ref.path, tier, result, &games[static_cast<usize>(ProductId::D2r)]);
            }
#endif
#if WDX_ENABLE_D4
            // The same for Diablo IV, whose storage roots every name at `base:`.
            if (!result.ok && other != ProductId::D4 &&
                active.load(std::memory_order_acquire) != ProductId::D4 && D4IsCascPath(ref.path)) {
                {
                    std::unique_lock sg(storageMu);
                    Configure(ProductId::D4);
                }
                EnsureStorage(false, nullptr, ProductId::D4);
                std::shared_lock sg(storageMu);
                ReadStorage(ref.path, tier, result, &games[static_cast<usize>(ProductId::D4)]);
            }
#endif
#if WDX_ENABLE_OVERWATCH
            // And for Overwatch, whose files are all in its manifests' folders.
            if (!result.ok && other != ProductId::Overwatch &&
                active.load(std::memory_order_acquire) != ProductId::Overwatch && OwIsCascPath(ref.path)) {
                {
                    std::unique_lock sg(storageMu);
                    Configure(ProductId::Overwatch);
                }
                EnsureStorage(false, nullptr, ProductId::Overwatch);
                std::shared_lock sg(storageMu);
                ReadStorage(ref.path, tier, result, &games[static_cast<usize>(ProductId::Overwatch)]);
            }
#endif
        }
        return result;
    }

    // Answers the request that has waited longest, if one still does.
    void AnswerNext() {
        std::shared_ptr<PendingRequest> req;
        {
            std::lock_guard lk(reqMu);
            // Skip those cancelled before we got to them.
            while (!pending.empty() && !req) {
                req = std::move(pending.front());
                pending.pop_front();
                if (cancelled.erase(req->id)) {
                    alive.erase(req->id);
                    doneCv.notify_all(); // unblock any Wait() pinned on this id
                    req.reset();
                }
            }
        }
        if (!req)
            return;

        RequestResult result = Answer(req->ref, req->tier);

        // Re-check cancellation between IO and delivery so a Cancel that
        // races the read still suppresses the callback.
        {
            std::lock_guard lk(reqMu);
            if (cancelled.erase(req->id)) {
                alive.erase(req->id);
                doneCv.notify_all();
                return;
            }
        }
        {
            std::lock_guard lk(compMu);
            completed.push_back(CompletedRequest{req->id, std::move(req->cb), std::move(result)});
        }
        // Under reqMu, so a pumping Wait between its check and its sleep
        // cannot miss it.
        {
            std::lock_guard lk(reqMu);
            ++completionsQueued;
        }
        doneCv.notify_all();
    }

    // A fileDataID names a file in a CASC root manifest and nowhere else —
    // there is no disk fallback, no archive fallback, and no extension to
    // probe. A miss is a miss.
    void ReadFileId(u32 fileId, RequestResult& out) const {
        const auto& storage = Slot().storage;
        if (!storage)
            return;
        SourceRead hit;
        if (!storage->ReadById(fileId, hit))
            return;
        out.data = std::move(hit.data);
        out.actualExt = std::move(hit.actualExt);
        out.ok = true;
    }

    // The loose-file half of a path read, and the half that needs no storage
    // open. Disk shadows the archives so a host can drop a modified asset next
    // to the model and have it win, which is the whole point of the base path.
    fs::path ResolveDisk(const std::string& path) const {
        const std::string norm = FileResolver::NormalizeSeparators(path);
        switch (ClassifyByExtension(GetLowerExtension(norm))) {
        case AssetKind::Texture:
            return resolver.ResolveTexture(norm);
        case AssetKind::Model:
            return resolver.ResolveModel(norm);
        case AssetKind::Sound:
            return resolver.ResolveSound(norm);
        case AssetKind::Other:
            return resolver.Resolve(norm, {});
        }
        return {};
    }

    void ReadDisk(const std::string& path, RequestResult& out) const {
#if WDX_ENABLE_OVERWATCH
        // A GUID is no loose file's name, and looking for one takes longer than
        // the read: opening a model asks for 55,000 of them.
        if (OwIsCascPath(path))
            return;
#endif
        const fs::path resolved = ResolveDisk(path);
        std::vector<u8> bytes;
        if (ReadDiskFile(resolved, bytes)) {
            std::string e = resolved.extension().string();
            for (auto& c : e)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            out.actualExt = std::move(e);
            out.data = std::move(bytes);
            out.ok = true;
        }
    }

    // The archive half, run only when ReadDisk missed: the active game's, or
    // @p slot's.
    void ReadStorage(const std::string& path, Wc3ArtTier tier, RequestResult& out,
                     const GameSlot* slot = nullptr) const {
        const auto& storage = (slot ? *slot : Slot()).storage;
        if (!storage)
            return;
        SourceRead hit;
        if (!storage->Read(path, tier, hit))
            return;
        out.data = std::move(hit.data);
        out.actualExt = std::move(hit.actualExt);
        out.ok = true;
    }
};

FileContentProvider::FileContentProvider() : impl_(std::make_unique<Impl>()) {
    const fs::path exeDir = ExecutableDirectory();
    if (!exeDir.empty()) {
        impl_->resolver.SetSystemBasePath(exeDir);
        std::printf("[FileContentProvider] Executable dir: %s\n", PathToUtf8(exeDir).c_str());
    }

    impl_->pool = SharedWorkerPool();
}

FileContentProvider::~FileContentProvider() = default;

FileContentProvider::FileContentProvider(FileContentProvider&&) noexcept = default;
FileContentProvider& FileContentProvider::operator=(FileContentProvider&&) noexcept = default;

void FileContentProvider::SetBasePath(const std::filesystem::path& basePath) {
    std::unique_lock sg(impl_->storageMu);
    impl_->resolver.SetBasePath(basePath);
}

std::filesystem::path FileContentProvider::BasePath() const {
    std::shared_lock sg(impl_->storageMu);
    return impl_->resolver.BasePath();
}

std::filesystem::path FileContentProvider::LooseFileFor(const std::string& path) const {
    std::shared_lock sg(impl_->storageMu);
    return impl_->ResolveDisk(path);
}

void FileContentProvider::SetSystemBasePath(const std::filesystem::path& root) {
    std::unique_lock sg(impl_->storageMu);
    impl_->resolver.SetSystemBasePath(root);
}

// ---- Async surface ----------------------------------------------------------

RequestId FileContentProvider::Request(const ContentRef& ref, CompletionCallback cb) {
    if (ref.Empty() || !cb)
        return kInvalidRequestId;
#if defined(__EMSCRIPTEN__)
    // Web build: there are no workers. Pushing onto `pending`
    // would queue a request no one consumes, and a subsequent Wait()
    // would deadlock on doneCv. Synthesise an immediate "not found"
    // completion so Wait/Pump retire the request cleanly. The web host
    // installs a FetchContentProvider via SceneView::SetContentProvider
    // for real data; this stub only fires for code paths reached before
    // that swap-in (e.g. RenderPipeline::InitBlsShaders during startup).
    const RequestId id = impl_->nextId.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard lk(impl_->reqMu);
        impl_->alive.insert(id);
    }
    {
        std::lock_guard lk(impl_->compMu);
        impl_->completed.push_back(CompletedRequest{id, std::move(cb), RequestResult{}});
    }
    impl_->doneCv.notify_all();
    return id;
#else
    auto req = std::make_shared<PendingRequest>();
    req->id = impl_->nextId.fetch_add(1, std::memory_order_relaxed);
    req->ref = ref;
    req->tier = ArtTier();
    req->cb = std::move(cb);
    {
        std::lock_guard lk(impl_->reqMu);
        impl_->pending.push_back(req);
        impl_->alive.insert(req->id);
    }
    impl_->pool->submit({.fn =
                             [door = impl_->door] {
                                 Impl* impl = nullptr;
                                 {
                                     std::lock_guard lk(door->mu);
                                     if (!door->impl)
                                         return;
                                     impl = door->impl;
                                     ++door->inside;
                                 }
                                 impl->AnswerNext();
                                 std::lock_guard lk(door->mu);
                                 --door->inside;
                                 door->left.notify_all();
                             },
                         .background = true});
    return req->id;
#endif
}

void FileContentProvider::Cancel(RequestId id) {
    if (id == kInvalidRequestId)
        return;
    {
        std::lock_guard lk(impl_->reqMu);
        if (impl_->alive.erase(id))
            impl_->cancelled.insert(id);
    }
    impl_->doneCv.notify_all();
}

void FileContentProvider::Pump() {
    // First Pump() caller becomes the registered Pump thread — see Wait()
    // for why this matters. compare_exchange leaves a previously-set value
    // alone.
    std::thread::id expected{};
    impl_->pumpThread.compare_exchange_strong(expected, std::this_thread::get_id());

    std::deque<CompletedRequest> batch;
    {
        std::lock_guard lk(impl_->compMu);
        batch.swap(impl_->completed);
    }
    for (auto& c : batch) {
        // Late-cancel race: if Cancel was called between the worker queueing
        // this completion and us draining the batch, suppress the callback.
        // cancelled.erase() also tidies the set so it doesn't leak entries.
        bool fire = true;
        {
            std::lock_guard lk(impl_->reqMu);
            if (impl_->cancelled.erase(c.id)) {
                fire = false;
                impl_->alive.erase(c.id);
            }
        }
        if (!fire)
            continue;
        if (c.cb)
            c.cb(std::move(c.result));
        // The id leaves `alive` only once its callback has returned: a Wait on
        // another thread reads what the callback wrote as soon as it sees the
        // id gone. A Cancel during the callback is too late to matter.
        std::lock_guard lk(impl_->reqMu);
        impl_->alive.erase(c.id);
        impl_->cancelled.erase(c.id);
    }
    impl_->doneCv.notify_all();
}

void FileContentProvider::Wait(RequestId id) {
    if (id == kInvalidRequestId)
        return;

    // Treat the calling thread as the Pump thread when none has registered
    // yet — covers init-time sync ReadFile() before the host's per-frame
    // Pump loop has started.
    std::thread::id expected{};
    impl_->pumpThread.compare_exchange_strong(expected, std::this_thread::get_id());

    const auto myThread = std::this_thread::get_id();
    if (impl_->pumpThread.load() == myThread) {
        // We're the Pump thread — drain completions ourselves while the
        // request is in flight. Callbacks fire on this thread (which is the
        // host's main thread by construction).
        while (true) {
            // Sampled before the Pump, so a completion queued after its drain
            // still reads as new.
            u64 seen = 0;
            {
                std::lock_guard lk(impl_->reqMu);
                seen = impl_->completionsQueued;
            }
            Pump();
            std::unique_lock lk(impl_->reqMu);
            if (impl_->alive.count(id) == 0)
                return;
            // Any completion, not just this id's, is worth waking for: only
            // this thread can deliver it. The 10ms cap is a backstop.
            impl_->doneCv.wait_for(lk, std::chrono::milliseconds(10), [&] {
                return impl_->alive.count(id) == 0 || impl_->completionsQueued != seen;
            });
            if (impl_->alive.count(id) == 0)
                return;
        }
    }

    // Some other thread (background loader, etc.) is the Pump thread. Just
    // block on doneCv — Pump on that thread will erase from `alive` and
    // signal. This is the path that lets ModelTemplateManager::LoaderFunc
    // sync-read off the worker without firing main-thread callbacks
    // (texture stubs, etc.) on the wrong thread.
    std::unique_lock lk(impl_->reqMu);
    impl_->doneCv.wait(lk, [&] { return impl_->alive.count(id) == 0; });
}

std::vector<std::string> FileContentProvider::ListFiles(const std::string& directory,
                                                        bool recursive) {
    impl_->EnsureStorage();

    // An absolute directory is a question only the disk can answer, and it is
    // answered in the terms it was asked: absolute entries, which ReadFile
    // resolves without a base path. That is what lets a caller enumerate the
    // folder a model was opened from when the model itself was named
    // absolutely. Kept out of the listing normaliser, which exists to strip
    // CASC's `war3.w3mod:` prefixes and would eat the drive letter with them.
    const bool absolute = FsPathFromUtf8(directory).is_absolute();
    const std::string dir = absolute ? directory : NormalizeListingDir(directory);

    std::vector<std::string> out;
    auto consider = [&](std::string relPath) {
        if (MatchesListingDir(relPath, dir, recursive))
            out.push_back(std::move(relPath));
    };

    std::shared_lock sg(impl_->storageMu);

    // ---- Disk (the base path a host points at a loose asset tree) ----
    const fs::path base = impl_->resolver.BasePath();
    if (!base.empty() || absolute) {
        const fs::path root = dir.empty() ? base : base / FsPathFromUtf8(dir);
        std::error_code ec;
        if (fs::is_directory(root, ec)) {
            auto add = [&](const fs::path& p) {
                if (absolute) {
                    std::string abs = PathToUtf8(p);
                    std::replace(abs.begin(), abs.end(), '\\', '/');
                    out.push_back(std::move(abs));
                    return;
                }
                std::error_code re;
                const std::string rel = PathToUtf8(fs::relative(p, base, re));
                if (!re && !rel.empty())
                    consider(ToListingPath(rel));
            };
            // Skip-on-error so one unreadable subdirectory doesn't abort the
            // walk, as StorageBrowser::OpenFolder does.
            if (recursive) {
                fs::recursive_directory_iterator it(
                    root, fs::directory_options::skip_permission_denied, ec);
                if (!ec) {
                    for (const auto& entry : it) {
                        std::error_code fe;
                        if (entry.is_regular_file(fe) && !fe)
                            add(entry.path());
                    }
                }
            } else {
                fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
                if (!ec) {
                    for (const auto& entry : it) {
                        std::error_code fe;
                        if (entry.is_regular_file(fe) && !fe)
                            add(entry.path());
                    }
                }
            }
        }
    }

    // ---- Archives ----
    // Skipped for an absolute directory: nothing in an archive has one.
    if (const auto& storage = impl_->Slot().storage; storage && !absolute)
        storage->List(consider);

    // Ordered + deduped: the same logical file usually exists under several
    // CASC mod prefixes, and disk copies shadow archive ones. Sorted at the end:
    // an Overwatch install lists a million files.
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

void FileContentProvider::ForEachStoredFile(const std::function<void(std::string_view)>& each) const {
    impl_->EnsureStorage();
    std::shared_lock sg(impl_->storageMu);
    if (const auto& storage = impl_->Slot().storage)
        storage->ForEach(each);
}

bool FileContentProvider::ReadsDirect() const {
#if defined(__EMSCRIPTEN__)
    return false; // Its files come through FetchContentProvider.
#else
    return true;
#endif
}

bool FileContentProvider::ReadsAtOnce() const {
    const auto settled = [&](ProductId game) {
        const StorageState state = impl_->games[static_cast<usize>(game)].state.load(std::memory_order_acquire);
        return state != StorageState::Dirty && state != StorageState::Opening;
    };
    const ProductId other = impl_->fallback.load(std::memory_order_acquire);
    return settled(impl_->active.load(std::memory_order_acquire)) && (other == ProductId::Neutral || settled(other));
}

RequestResult FileContentProvider::ReadDirect(const ContentRef& ref, Wc3ArtTier tier) {
    return ref.Empty() ? RequestResult{} : impl_->Answer(ref, tier);
}

std::string FileContentProvider::InstallStamp() const {
    std::vector<u8> build, keys;
    if (!ReadDiskFile(FsPathFromUtf8(InstallPath()) / ".build.info", build))
        return {};
    // A key more is a file more that can be read.
    ReadDiskFile(FsPathFromUtf8(TactKeyPath()), keys);
    u64 hash = 0xCBF29CE484222325ull; // FNV-1a
    for (const auto* bytes : {&build, &keys}) {
        for (const u8 byte : *bytes)
            hash = (hash ^ byte) * 0x100000001B3ull;
        hash = (hash ^ 0xFF) * 0x100000001B3ull;
    }
    char text[24];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
    return text;
}

std::string FileContentProvider::InstallKey() const {
    std::shared_lock sg(impl_->storageMu);
    const StorageConfig& c = impl_->Slot().config;
    const std::string second = c.game == ProductId::Sc2 ? impl_->hotsInstallPath : std::string{};
    if (c.installPath.empty() && second.empty())
        return {};
    std::string key = std::to_string(static_cast<int>(c.game));
    const auto add = [&](std::string_view text) {
        while (text.ends_with('/') || text.ends_with('\\'))
            text.remove_suffix(1);
        key += '|';
        for (const char ch : text)
            key += ch == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    };
    // Overwatch's listfile changes no file and no path (SetListfilePath).
    const std::string listfile = c.game == ProductId::Overwatch ? std::string{} : c.listfilePath;
    for (const std::string* text : {&c.installPath, &second, &listfile, &c.tactKeyPath, &c.productCode})
        add(*text);
    add(c.ignoreCasc ? "no casc" : "");
    if (!c.ignoreArchives)
        for (const std::string& archive : c.archives)
            add(archive);
    return key;
}

u32 FileContentProvider::FileIdForPath(const std::string& path) const {
    if (path.empty())
        return 0;
    // Same reasoning as HasCasc(): the question cannot be answered without the
    // manifest that answers it, so asking is what opens the install.
    impl_->EnsureStorage();
    std::shared_lock sg(impl_->storageMu);
    const auto& storage = impl_->Slot().storage;
    return storage ? storage->FileIdForPath(path) : 0;
}

std::string FileContentProvider::PathForFileId(u32 fileId) const {
    if (fileId == 0)
        return {};
    impl_->EnsureStorage();
    std::shared_lock sg(impl_->storageMu);
    const auto& storage = impl_->Slot().storage;
    return storage ? storage->PathForFileId(fileId) : std::string{};
}

bool FileContentProvider::IsGameFile(ProductId game, const std::string& path) const {
    return !GameStoredPath(game, path).empty();
}

std::string FileContentProvider::GameStoredPath(ProductId game, const std::string& path) const {
    if (path.empty() || game != impl_->active.load(std::memory_order_acquire))
        return {};
    impl_->EnsureStorage();
    std::shared_lock sg(impl_->storageMu);
    const auto& storage = impl_->Slot().storage;
    SourceRead shipped;
    if (!storage || !storage->Read(path, ArtTier(), shipped))
        return {};
    // A loose file is read before the storage's (see ReadDisk), so the path is
    // the game's only while that file is a copy of it.
    RequestResult loose;
    impl_->ReadDisk(path, loose);
    if (loose.ok && loose.data != shipped.data)
        return {};
    return shipped.storedPath;
}

bool FileContentProvider::VariesByTileset(const std::string& path) const {
    if (path.empty() || impl_->active.load(std::memory_order_acquire) != ProductId::Wc3)
        return false;
    impl_->EnsureStorage();
    std::shared_lock sg(impl_->storageMu);
    const auto& storage = impl_->Slot().storage;
    return storage && storage->VariesByTileset(path);
}

IContentProvider::StorageView FileContentProvider::ViewStorage(ProductId game) {
    // Warcraft III's sources read this provider's art tier: none outlives it.
    if (game == ProductId::Wc3 || game == ProductId::Neutral)
        return {};
    Impl::GameSlot& slot = impl_->games[static_cast<usize>(game)];
    if (slot.state.load(std::memory_order_acquire) != StorageState::Open) {
        {
            std::unique_lock sg(impl_->storageMu);
            impl_->Configure(game);
        }
        impl_->EnsureStorage(false, nullptr, game);
    }
    std::shared_lock sg(impl_->storageMu);
    const std::shared_ptr<const IStorageSource> source = slot.storage ? slot.storage->OnlySource() : nullptr;
    StorageView view;
    if (!source || !(view.id = source->Identity()))
        return {};
    view.read = [source](const std::string& path) -> std::optional<std::vector<u8>> {
        SourceRead read;
        if (!source->Read(path, Wc3ArtTier::Classic, read))
            return std::nullopt;
        return std::move(read.data);
    };
    view.readLocale = [source](const std::string& path, const std::string& locale) -> std::optional<std::vector<u8>> {
        SourceRead read;
        if (!source->ReadLocale(path, locale, read))
            return std::nullopt;
        return std::move(read.data);
    };
    view.readId = [source](u32 fileId) -> std::optional<std::vector<u8>> {
        SourceRead read;
        if (!source->ReadById(fileId, read))
            return std::nullopt;
        return std::move(read.data);
    };
    return view;
}

std::string FileContentProvider::RootOf(const std::string& path) const {
    if (path.empty())
        return {};
    impl_->EnsureStorage();
    std::shared_lock sg(impl_->storageMu);
    const auto& storage = impl_->Slot().storage;
    SourceRead hit;
    std::string root;
    return storage && storage->Read(path, ArtTier(), hit, &root) ? root : std::string();
}

bool FileContentProvider::IsGameFileIn(const std::string& root, const std::string& path) const {
    if (path.empty() || root.empty())
        return false;
    impl_->EnsureStorage();
    std::shared_lock sg(impl_->storageMu);
    const auto& storage = impl_->Slot().storage;
    SourceRead shipped;
    if (!storage || !storage->ReadFrom(root, path, ArtTier(), shipped))
        return false;
    // As `IsGameFile`: a loose copy is the game's only while it is the same file.
    RequestResult loose;
    impl_->ReadDisk(path, loose);
    return !loose.ok || loose.data == shipped.data;
}

bool FileContentProvider::IsHeroesRoot(const std::string& root) const {
    const std::string heroes = HotsInstallPath();
    return !root.empty() && !heroes.empty() && NormalizeStorageRoot(root) == NormalizeStorageRoot(heroes);
}

// ---- Storage observers / configuration --------------------------------------

bool FileContentProvider::HasCasc() const {
    // "Is a storage open" cannot be answered without opening it. Callers that
    // only want to know whether one is *pending* ask StoragesPending().
    impl_->EnsureStorage();
    std::shared_lock sg(impl_->storageMu);
    const auto& storage = impl_->Slot().storage;
    return storage && storage->HasCasc();
}

bool FileContentProvider::HasMpq() const {
    impl_->EnsureStorage();
    std::shared_lock sg(impl_->storageMu);
    const auto& storage = impl_->Slot().storage;
    return storage && storage->HasArchives();
}

bool FileContentProvider::StoragesPending() const {
    return StoragesState() == StorageState::Dirty;
}

bool FileContentProvider::StoragesOpening() const {
    return StoragesState() == StorageState::Opening;
}

StorageState FileContentProvider::StoragesState() const {
    return impl_->Slot().state.load(std::memory_order_acquire);
}

bool FileContentProvider::OpenStorages(ProgressMonitor* progress) {
    impl_->EnsureStorage(/*demanded=*/true, progress);
    return StoragesState() == StorageState::Open;
}

const std::string& FileContentProvider::Wc3Path() const {
    // Discovered once at construction and never written again; safe to return
    // by reference without taking storageMu.
    return impl_->installs.Wc3();
}

const std::string& FileContentProvider::HotsPath() const {
    return impl_->installs.Hots();
}

std::string FileContentProvider::HotsInstallPath() const {
    std::shared_lock sg(impl_->storageMu);
    return impl_->hotsInstallPath;
}

void FileContentProvider::SetHotsInstallPath(const std::string& path) {
    std::unique_lock sg(impl_->storageMu);
    const std::string next = path.empty() ? impl_->installs.Hots() : path;
    if (impl_->hotsInstallPath == next)
        return;
    impl_->hotsInstallPath = next;
    // Only the Sc2 product reads this root, so for anything else the change
    // cannot invalidate what is open.
    impl_->Invalidate(ProductId::Sc2);
}

std::vector<std::string> FileContentProvider::OpenCascRoots() const {
    impl_->EnsureStorage();
    std::shared_lock sg(impl_->storageMu);
    const auto& storage = impl_->Slot().storage;
    return storage ? storage->CascRoots() : std::vector<std::string>{};
}

std::string FileContentProvider::GamePath(ProductId game) const {
    return impl_->installs.PathFor(game);
}

ProductId FileContentProvider::Game() const {
    std::shared_lock sg(impl_->storageMu);
    return impl_->active;
}

void FileContentProvider::SetFallbackGame(ProductId game) {
    std::unique_lock sg(impl_->storageMu);
    if (game != ProductId::Neutral)
        impl_->Configure(game);
    impl_->fallback = game;
}

void FileContentProvider::SetGame(ProductId game) {
    std::unique_lock sg(impl_->storageMu);
    impl_->fallback = ProductId::Neutral;
    if (impl_->active == game)
        return;
    // Nothing is invalidated and nothing is opened. Each product's install
    // root, archive list and open storage live in its own slot, so switching
    // is a pointer move: the game being left keeps what it had open for when
    // the host comes back, and the one being entered opens on its first read.
    impl_->Configure(game);
    impl_->active = game;
    impl_->StampBuild();
}

void FileContentProvider::SetListfilePath(const std::filesystem::path& csv) {
    std::unique_lock sg(impl_->storageMu);
    auto& s = impl_->Slot();
    std::string next = PathToUtf8(csv);
    if (s.config.listfilePath == next)
        return;
    s.config.listfilePath = std::move(next);
    if (s.config.game != ProductId::Overwatch)
        impl_->Invalidate(s.config.game);
}

std::string FileContentProvider::ListfilePath() const {
    std::shared_lock sg(impl_->storageMu);
    return impl_->Slot().config.listfilePath;
}

std::shared_ptr<const OwNames> FileContentProvider::OverwatchNames() const {
#if WDX_ENABLE_OVERWATCH
    std::string root, listfile;
    {
        std::shared_lock sg(impl_->storageMu);
        const StorageConfig& config = impl_->Slot().config;
        if (config.game != ProductId::Overwatch)
            return nullptr;
        root = config.installPath;
        listfile = config.listfilePath;
    }
    return AcquireOwNames(ResolveOwListfile(root, listfile));
#else
    return nullptr;
#endif
}

bool FileContentProvider::HasListfile() const {
    if (Game() == ProductId::Overwatch)
        return OverwatchNames() != nullptr;
    std::shared_lock sg(impl_->storageMu);
    const auto& storage = impl_->Slot().storage;
    return storage && storage->HasListfile();
}

void FileContentProvider::SetTactKeyPath(const std::filesystem::path& keyList) {
    std::unique_lock sg(impl_->storageMu);
    auto& s = impl_->Slot();
    std::string next = PathToUtf8(keyList);
    if (s.config.tactKeyPath == next)
        return;
    s.config.tactKeyPath = std::move(next);
    impl_->Invalidate(s.config.game);
}

std::string FileContentProvider::TactKeyPath() const {
    std::shared_lock sg(impl_->storageMu);
    return impl_->Slot().config.tactKeyPath;
}

void FileContentProvider::SetCascProductCode(const std::string& code) {
    std::unique_lock sg(impl_->storageMu);
    auto& s = impl_->Slot();
    if (s.config.productCode == code)
        return;
    s.config.productCode = code;
    impl_->StampBuild();
    impl_->Invalidate(s.config.game);
}

u64 FileContentProvider::BuildStamp() const {
    return impl_->buildStamp;
}

std::string FileContentProvider::CascProductCode() const {
    std::shared_lock sg(impl_->storageMu);
    return impl_->Slot().config.productCode;
}

std::vector<std::string> FileContentProvider::ScanMpqList() const {
    std::shared_lock sg(impl_->storageMu);
    const auto& cfg = impl_->Slot().config;
    return ScanArchives(cfg.game, cfg.installPath);
}

std::string FileContentProvider::InstallPath() const {
    std::shared_lock sg(impl_->storageMu);
    return impl_->Slot().config.installPath;
}

void FileContentProvider::SetInstallPath(const std::string& path) {
    std::unique_lock sg(impl_->storageMu);
    auto& s = impl_->Slot();
    // Empty reverts to the active product's discovered root, not always
    // Warcraft III's — otherwise clearing the override on a WoW scene would
    // silently point it at a WC3 install.
    const std::string next = path.empty() ? impl_->installs.PathFor(s.config.game) : path;
    if (s.config.installPath == next)
        return;
    s.config.installPath = next;
    impl_->Invalidate(s.config.game);
}

bool FileContentProvider::IgnoreCasc() const {
    std::shared_lock sg(impl_->storageMu);
    return impl_->Slot().config.ignoreCasc;
}

bool FileContentProvider::IgnoreMpq() const {
    std::shared_lock sg(impl_->storageMu);
    return impl_->Slot().config.ignoreArchives;
}

void FileContentProvider::SetArtTier(Wc3ArtTier tier) {
    impl_->artTier.store(tier, std::memory_order_relaxed);
}

Wc3ArtTier FileContentProvider::ArtTier() const {
    return impl_->artTier.load(std::memory_order_relaxed);
}

void FileContentProvider::SetIgnoreCasc(bool ignore) {
    std::unique_lock sg(impl_->storageMu);
    auto& s = impl_->Slot();
    if (s.config.ignoreCasc == ignore)
        return;
    s.config.ignoreCasc = ignore;
    impl_->Invalidate(s.config.game);
}

void FileContentProvider::SetIgnoreMpq(bool ignore) {
    std::unique_lock sg(impl_->storageMu);
    auto& s = impl_->Slot();
    if (s.config.ignoreArchives == ignore)
        return;
    s.config.ignoreArchives = ignore;
    impl_->Invalidate(s.config.game);
}

std::vector<std::string> FileContentProvider::MpqList() const {
    std::shared_lock sg(impl_->storageMu);
    return impl_->Slot().config.archives;
}

void FileContentProvider::SetMpqList(std::vector<std::string> list) {
    std::unique_lock sg(impl_->storageMu);
    auto& s = impl_->Slot();
    if (s.config.archives == list)
        return;
    s.config.archives = std::move(list);
    impl_->Invalidate(s.config.game);
}

std::vector<std::string> FileContentProvider::DefaultMpqList() {
    return DefaultArchives(ProductId::Wc3);
}

std::vector<std::string> FileContentProvider::DefaultMpqList(ProductId game) {
    return DefaultArchives(game);
}

} // namespace whiteout::flakes::io

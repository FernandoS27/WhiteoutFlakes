#include "io/storage_open.h"

#include "io/d2r/d2r_paths.h"
#include "io/d4/d4_paths.h"
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_heroes.h"
#include "io/ow/ow_names.h"
#include "io/ow/ow_paths.h"
#endif
#include "io/product_detect.h"
#include "io/progress.h"
#include "io/storage/storage_paths.h"
#include "whiteout/flakes/util/path_utf8.h"

#if WHITEOUT_HAS_MPQ
#include <whiteout/storages/mpq/storage.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <system_error>

namespace whiteout::flakes::io {

namespace {

std::string ToLower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c + ('a' - 'A'));
    return s;
}

} // namespace

StorageKind ClassifyStorage(const std::string& path) {
    std::error_code ec;
    const std::filesystem::path p = FsPathFromUtf8(path);
    if (!std::filesystem::is_directory(p, ec))
        return StorageKind::Mpq; // a file is one archive

    // One walk, two questions: are there archives at the root, and is this a
    // downgraded install? War3LegacyInstaller is the marker for the second,
    // and the only thing that separates the generations — a classic install
    // laid back over a Reforged one keeps the Data/ tree and the .build.info
    // of what it replaced. Match on the stem; the extension varies.
    bool anyMpq = false;
    bool legacy = false;
    for (const auto& entry : std::filesystem::directory_iterator(
             p, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (!entry.is_regular_file(ec))
            continue;
        const std::string name = ToLower(PathToUtf8(entry.path().filename()));
        if (name.size() > 4 && name.compare(name.size() - 4, 4, ".mpq") == 0)
            anyMpq = true;
        else if (name.compare(0, 19, "war3legacyinstaller") == 0)
            legacy = true;
    }

    // Checking Data/ as well as the root matches what OpenCasc itself accepts.
    const bool casc = std::filesystem::exists(p / ".build.info", ec) ||
                      std::filesystem::exists(p / "Data" / ".build.info", ec);

    // A real CASC install owns its content; .mpq files beside one are leftovers
    // of an older patch and are ignored. This is the Reforged answer, and also
    // World of Warcraft's — its archives live one level down in Data/ and were
    // never seen by the walk above.
    if (casc && !legacy)
        return StorageKind::Casc;
    // Classic, where the archives ARE the game.
    if (anyMpq)
        return StorageKind::MpqSet;
    // A downgraded install whose archives have been moved away is still a CASC
    // directory; better to open it and show what it has than to walk it as a
    // folder of loose files it does not have.
    if (casc)
        return StorageKind::Casc;
    return StorageKind::Folder;
}

StorageListPtr ShareStorageList(StorageListPtr list) {
    static std::mutex mutex;
    static std::vector<std::weak_ptr<const StorageList>> shared;
    if (!list)
        return list;
    std::lock_guard lock(mutex);
    std::erase_if(shared, [](const auto& entry) { return entry.expired(); });
    for (const auto& entry : shared)
        // The hash leaves the info out, and two installs may hold the same.
        if (auto held = entry.lock(); held && held->hash == list->hash &&
                                      held->info.root == list->info.root && held->info.build == list->info.build)
            return held;
    shared.push_back(list);
    return list;
}

namespace {

// Display form of an archive folder: drop the leading "war3.w3mod:" mod root and
// treat ':' as a folder separator like '\', so each overlay browses as a
// top-level folder ("_de.w3mod\units\...") instead of being flattened away.
// Flattening them would collapse three different files into one entry.
// Diablo II Resurrected's `data:` root drops too: every name carries it, and so
// does Diablo IV's `base:`.
std::string CascToDisplay(std::string_view archivePath, ProductId product) {
    if (product == ProductId::D2r && archivePath.starts_with(kD2rCascRoot))
        archivePath.remove_prefix(kD2rCascRoot.size());
    if (product == ProductId::D4 && D4IsCascPath(archivePath))
        archivePath.remove_prefix(kD4CascRoot.size());
    std::string p(StripWc3ModRoot(archivePath));
    for (char& c : p)
        if (c == ':' || c == '/')
            c = '\\';
    return p;
}

u64 KeyOf(const storages::casc::EnumerateEntry& e) {
    u64 key = 0;
    static_assert(sizeof(e.cKey) >= sizeof(key));
    std::memcpy(&key, e.cKey.data(), sizeof(key));
    return key;
}

/// What the storage itself says it is.
///
/// The only place a product is genuinely *detected*. `product()` can be nullopt
/// (a storage that carries no build config), and an unrecognised build-product
/// string normalises to Neutral — both mean "we don't know", which is a better
/// answer than a confident wrong one.
StorageInfo InfoOf(const SharedCasc& casc) {
    StorageInfo info;
    info.kind = StorageKind::Casc;
    info.root = casc.Root();
    info.hasListfile = casc.HasListfile();
    if (const auto product = casc.Storage().product()) {
        info.product = ProductIdFromBuildProduct(product->name);
        info.heroes = IsHeroesBuildProduct(product->name);
        info.build = !product->version.empty() ? product->version : product->buildId;
    }
    return info;
}

/// Adds the files of @p casc to @p out. False when cancelled.
bool WalkCasc(const SharedCasc& casc, const StorageInfo& info, const StorageRequest& request,
              StorageListBuilder& out, ProgressMonitor& walk) {
    const BrowseType wanted = BrowseTypesFor(info.product);
    const ProductId product = info.product;
#if WDX_ENABLE_OVERWATCH
    std::vector<ow::Guid> heroes;
    std::string locale;
    std::shared_ptr<const OwNames> names;
    if (product == ProductId::Overwatch)
        names = AcquireOwNames(ResolveOwListfile(casc.Root(), request.listfilePath));
#else
    (void)request;
#endif
    // entryCount() is what makes this a bar rather than a marquee. It is also
    // the only reason the library grew an accessor for it.
    walk.Begin("Indexing storage", casc.Storage().entryCount());
    // Batched: at three quarters of a million entries a per-entry report would
    // cost more than the classification it is reporting on, and 4096 entries is
    // far below one frame's worth of walk.
    u64 seen = 0;
    bool cancelled = false;
    // Files of a folder mostly come together.
    std::string folderPath;
    bool sameFolder = false;
    u32 folder = 0, archiveFolder = 0;
    bool chained = false;
    casc.Storage().enumerate([&](const storages::casc::EnumerateEntry& e) {
        const std::string_view path = e.path;
        const BrowseType type = BrowseTypeOfFile(path) & wanted;
        const u64 id = product == ProductId::Wow && e.fileDataId > 0 ? static_cast<u64>(e.fileDataId) : 0;
        if (id != 0)
            out.AddPresent(id);
#if WDX_ENABLE_OVERWATCH
        if (product == ProductId::Overwatch) {
            if (Any(type)) {
                const ow::Guid guid = ow::guidOfPath(path);
                // A listfile's name first, as World of Warcraft's is all it has.
                if (const std::string_view named = names ? names->PathOf(guid) : std::string_view(); !named.empty())
                    out.Add(path, named, type, true, KeyOf(e), guid);
                else if (ow::assetType(guid) == ow::AssetType::Hero)
                    heroes.push_back(guid);
                else
                    out.Add(path, OwDisplayPath(guid), type, true, KeyOf(e), guid);
            }
            if (locale.empty())
                locale = OwLocaleOfPath(path);
        } else
#endif
            if (Any(type)) {
            const usize cut = path.find_last_of("\\/:");
            const usize name = cut == std::string_view::npos ? 0 : cut + 1;
            if (!sameFolder || path.substr(0, name) != folderPath) {
                folderPath.assign(path.substr(0, name));
                sameFolder = true;
                folder = out.Folder(CascToDisplay(folderPath, product));
                archiveFolder = out.ArchiveFolder(folderPath);
                // Reforged's root listed most of its content twice: once per mod
                // ("war3.w3mod:units\human\footman\footman.mdx" for the classic
                // model, "war3.w3mod:_hd.w3mod:..." for the Reforged one) and once
                // under a bare name that was the chain already resolved. 3.0.0
                // dropped the bare spelling — five entries in the whole root still
                // have one — and nothing here changes for that: the chained
                // spelling was always the one worth keeping, because it is the
                // only one that says which mod the bytes came from, and it is what
                // a picker hands back. No other product spells a mod chain at all,
                // which makes every one of its entries equal here.
                chained = HasWc3ModChain(folderPath);
            }
            out.Add(folder, path.substr(name), archiveFolder, path.substr(name), type, chained, KeyOf(e), id);
        }
        if ((++seen & 0xFFF) == 0) {
            walk.Worked(0x1000);
            cancelled = walk.Cancelled();
        }
        return !cancelled;
    });
    if (cancelled)
        return false;
#if WDX_ENABLE_OVERWATCH
    const auto read = [&](const std::string& path) {
        auto bytes = casc.Storage().readFile(std::string(OwLookupPath(path)));
        return bytes ? std::move(*bytes) : std::vector<u8>{};
    };
    for (const OwHeroEntry& hero : OwListHeroes(heroes, locale, read))
        out.Add(OwAssetPath(hero.guid), (hero.playable ? "Heroes\\" : "Heroes\\Other\\") + hero.name,
                BrowseType::OwHero, true, 0, hero.guid);
#endif
    return true;
}

} // namespace

namespace {

/// Adds the browsable entries of one MPQ. MPQ paths are already '\'-separated
/// and carry no mod prefix, so the display form is the stored form.
void WalkMpq(const std::string& file, StorageListBuilder& out, std::string& error) {
#if WHITEOUT_HAS_MPQ
    std::string err;
    std::optional<storages::mpq::Storage> storage = storages::mpq::Storage::open(file, &err);
    if (!storage) {
        error = err.empty() ? "could not open MPQ: " + file : err;
        return;
    }
    const BrowseType wanted = BrowseTypesFor(ProductId::Wc3);
    for (const std::string& name : storage->listFiles())
        if (const BrowseType type = BrowseTypeOfFile(name) & wanted; Any(type))
            out.Add(name, name, type, true);
#else
    (void)out;
    error = "this build has no MPQ support (enable the `mpq` feature)";
#endif
}

/// The archives of one directory, lowest priority first: the Warcraft III
/// archives in the order the game itself layers them, then anything else the
/// directory holds — a mod's archive, a renamed patch — so an install that does
/// not look like a retail one still browses. A name that is not present is
/// simply skipped; which of these ship depends on the version and on whether the
/// install is Reign of Chaos or The Frozen Throne.
std::vector<std::string> ArchivesIn(const std::filesystem::path& directory) {
    static const char* const kKnownOrder[] = {"deprecated.mpq", "war3.mpq",       "war3x.mpq",
                                              "war3local.mpq",  "war3xlocal.mpq", "war3patch.mpq"};
    std::vector<std::filesystem::path> known(std::size(kKnownOrder)), extra;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(
             directory, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (!entry.is_regular_file(ec))
            continue;
        const std::string name = ToLower(PathToUtf8(entry.path().filename()));
        if (name.size() < 5 || !name.ends_with(".mpq"))
            continue;
        const auto it = std::find_if(std::begin(kKnownOrder), std::end(kKnownOrder),
                                     [&](const char* k) { return name == k; });
        if (it != std::end(kKnownOrder))
            known[static_cast<usize>(it - std::begin(kKnownOrder))] = entry.path();
        else
            extra.push_back(entry.path());
    }
    std::sort(extra.begin(), extra.end());
    std::vector<std::string> out;
    for (const auto* paths : {&known, &extra})
        for (const std::filesystem::path& path : *paths)
            if (!path.empty())
                out.push_back(PathToUtf8(path));
    return out;
}

/// Every .mpq of a list, merged: what a pre-Reforged Warcraft III install is.
/// War3.mpq holds the base game, War3x.mpq the expansion, War3Patch.mpq whatever
/// a patch replaced — and no single one of them is a browsable game.
///
/// A path present in two archives collapses to one entry, and which archive was
/// read first does not matter: an MPQ stores no mod prefix, so both spell it
/// identically and the list records the same string either way. Which COPY a
/// reader gets is decided when it reads, by whatever load order it walks the
/// archives in — not here.
bool WalkArchives(const std::vector<std::string>& files, StorageListBuilder& out, std::string& error) {
    usize opened = 0;
    for (const std::string& file : files) {
        std::string err;
        WalkMpq(file, out, err);
        if (err.empty()) {
            ++opened;
            continue;
        }
        // One unreadable archive costs that archive, not the browse: a saved
        // list outlives the files it names, and a stale entry should not turn an
        // install the user can still browse into an error box.
        std::printf("[StorageBrowser] skipping archive '%s': %s\n", file.c_str(), err.c_str());
        error = std::move(err);
    }
    return opened > 0;
}

/// Whether @p path has a UTF-8 form. Windows allows a name that is not valid
/// UTF-16, and PathToUtf8 throws on one.
bool HasUtf8Form(const std::filesystem::path& path) {
    if constexpr (sizeof(std::filesystem::path::value_type) > 1) {
        const auto& name = path.native();
        for (usize i = 0; i < name.size(); ++i) {
            const u32 unit = static_cast<u32>(name[i]);
            if (unit < 0xD800 || unit > 0xDFFF)
                continue;
            if (unit > 0xDBFF || i + 1 == name.size() || (static_cast<u32>(name[i + 1]) & 0xFC00u) != 0xDC00)
                return false;
            ++i;
        }
    }
    return true;
}

bool WalkFolder(const std::string& path, StorageListBuilder& out, std::string& error) {
    std::error_code ec;
    const std::filesystem::path base = FsPathFromUtf8(path);
    if (!std::filesystem::is_directory(base, ec)) {
        error = "not a directory: " + path;
        return false;
    }
    const BrowseType wanted = BrowseTypesFor(ProductId::Neutral);
    // Skip-on-error so one unreadable subdirectory does not abort the walk —
    // a system folder the user pointed at may well contain some.
    std::filesystem::recursive_directory_iterator it(
        base, std::filesystem::directory_options::skip_permission_denied, ec);
    if (ec) {
        error = "could not walk " + path + ": " + ec.message();
        return false;
    }
    // One bad entry must not cost the whole tree: a name that cannot be shown is
    // skipped, and the walk is advanced with the non-throwing overload — a
    // range-for would throw out of operator++.
    const std::filesystem::recursive_directory_iterator end;
    while (it != end) {
        const std::filesystem::directory_entry& entry = *it;
        std::error_code fe;
        if (entry.is_regular_file(fe) && !fe && HasUtf8Form(entry.path())) {
            // The whole path: a unit file is told by its folder. The file is
            // shown relative to the root and kept absolute, so a provider can
            // open it directly.
            const std::string full = PathToUtf8(entry.path());
            if (const BrowseType type = BrowseTypeOfFile(full) & wanted; Any(type))
                if (const auto shown = std::filesystem::relative(entry.path(), base, fe);
                    !fe && !shown.empty() && HasUtf8Form(shown))
                    out.Add(full, PathToUtf8(shown), type, true);
        }
        it.increment(ec);
        if (ec)
            // The iterator cannot say where it stopped, so continuing risks
            // looping on the same failure. Keep what was found.
            break;
    }
    return true;
}

} // namespace

StorageListPtr ListWithArchives(const StorageList& base, const std::vector<std::string>& archives, usize& added) {
    StorageListBuilder builder(base);
    const usize before = builder.Count();
    std::string ignored;
    WalkArchives(archives, builder, ignored);
    added = builder.Count() - before;
    return ShareStorageList(builder.Finish(base.info));
}

std::shared_ptr<const SharedCasc> OpenStorageCasc(const StorageRequest& request, std::string& error,
                                                  ProgressMonitor* progress) {
    CascOpenKey key;
    key.root = request.root;
    key.productCode = request.productCode;
    key.listfilePath = request.listfilePath;
    key.tactKeyFile = request.tactKeyPath;
    // Always on, matching StorageBuilder::Build — and it has to match, or the
    // browser would key a *second* storage of the same install out of the
    // registry. See the note there for why it is not tied to the key list.
    key.zeroFillEncrypted = true;
    std::string err;
    auto casc = AcquireSharedCasc(key, err, progress);
    if (!casc && !(progress && progress->Cancelled())) {
        std::string inData;
        key.root = request.root + "/Data";
        casc = AcquireSharedCasc(key, inData, progress);
        if (!casc && err.empty())
            err = std::move(inData);
    }
    if (!casc)
        error = progress && progress->Cancelled() ? "Open cancelled" : err;
    return casc;
}

StorageListPtr ListCasc(const std::shared_ptr<const SharedCasc>& casc, const StorageRequest& request,
                        const StorageList* before, ProgressMonitor* progress) {
    ProgressMonitor inert;
    ProgressMonitor& m = progress ? *progress : inert;
    StorageInfo info = InfoOf(*casc);
    std::string names;
    for (const std::string& archive : request.archives)
        names += archive + '\n';
#if WDX_ENABLE_OVERWATCH
    if (info.product == ProductId::Overwatch) {
        const auto listfile = AcquireOwNames(ResolveOwListfile(casc->Root(), request.listfilePath));
        info.hasListfile = listfile != nullptr;
        names += std::to_string(listfile ? listfile->Hash() : 0);
    }
#endif

    struct Listed {
        std::weak_ptr<const SharedCasc> casc;
        std::string names;
        std::weak_ptr<const StorageList> list;
    };
    static std::mutex mutex;
    static std::vector<Listed> listed;
    {
        std::lock_guard lock(mutex);
        std::erase_if(listed, [](const Listed& e) { return e.casc.expired() || e.list.expired(); });
        for (const Listed& entry : listed)
            // One made without `before` does not say what has changed since.
            if (auto list = entry.list.lock(); list && entry.casc.lock() == casc && entry.names == names)
                if (!before || list->hash == before->hash || !list->info.since.empty())
                    return list;
    }

    StorageListBuilder builder;
    if (!WalkCasc(*casc, info, request, builder, m))
        return nullptr;
    // A mod ships an .mpq beside the install that its CASC knows nothing about.
    // Additive: what the install names stays where both have a file.
    if (std::string ignored; !request.archives.empty())
        WalkArchives(request.archives, builder, ignored);
    StorageListPtr list = ShareStorageList(builder.Finish(std::move(info), before));
    std::lock_guard lock(mutex);
    listed.push_back({casc, std::move(names), list});
    return list;
}

StorageListPtr ListFiles(const StorageRequest& request, StorageKind kind, std::string& error) {
    StorageListBuilder builder;
    StorageInfo info;
    info.kind = kind;
    info.root = request.root;
    // MPQ has no build config and therefore no product record at all, but the
    // only games that ship MPQs we can browse are Warcraft III and its maps.
    // Reporting Wc3 unconditionally is a statement about the format, not a guess
    // about this particular archive. A loose directory has none either, and
    // cannot be assumed to be Warcraft III's: Neutral is the honest answer, and
    // BrowseTypesFor turns it into "show everything" — which is what a directory
    // of mixed content deserves.
    info.product = kind == StorageKind::Folder ? ProductId::Neutral : ProductId::Wc3;
    switch (kind) {
    case StorageKind::Folder:
        if (!WalkFolder(request.root, builder, error))
            return nullptr;
        break;
    case StorageKind::MpqSet: {
        std::vector<std::string> archives = request.archives;
        if (archives.empty()) {
            std::error_code ec;
            const std::filesystem::path directory = FsPathFromUtf8(request.root);
            if (!std::filesystem::is_directory(directory, ec)) {
                error = "not a directory: " + request.root;
                return nullptr;
            }
            archives = ArchivesIn(directory);
        }
        if (!WalkArchives(archives, builder, error)) {
            if (error.empty())
                error = "no readable .mpq archives in " + request.root;
            return nullptr;
        }
        break;
    }
    default: {
        // An archive that opened and held nothing browsable is still an open
        // archive — a map with no models in it is a legitimate answer, and the
        // empty-tree hint a host draws is a better one than a failure box.
        std::string err;
        WalkMpq(request.root, builder, err);
        if (!err.empty()) {
            error = std::move(err);
            return nullptr;
        }
        break;
    }
    }
    return ShareStorageList(builder.Finish(std::move(info)));
}

} // namespace whiteout::flakes::io

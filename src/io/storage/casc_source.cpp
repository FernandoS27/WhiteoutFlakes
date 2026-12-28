#include "casc_source.h"

#if WHITEOUT_HAS_CASC

#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_paths.h"
#endif
#include "io/progress.h"
#include "io/wc3/replaceable_resolver.h" // TilesetLetter
#include "storage_paths.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/gltf/json.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <optional>
#include <set>
#include <span>

namespace whiteout::flakes::io {

namespace {

namespace casc = whiteout::storages::casc;

// The one prefix a product without a mod chain gets. Prefixing a bare-path
// root would turn each read into a run of guaranteed misses before the one
// that was always going to work.
const std::array<std::string, 1> kNoChain = {std::string()};

// One `|`-separated cell of a `.build.info` line.
std::string_view BuildInfoCell(std::string_view line, usize index) {
    for (usize i = 0; i < index; ++i) {
        const usize sep = line.find('|');
        if (sep == std::string_view::npos)
            return {};
        line.remove_prefix(sep + 1);
    }
    line = line.substr(0, line.find('|'));
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
        line.remove_suffix(1);
    return line;
}

} // namespace

std::string CascSpeechLocale(const std::string& root, const std::string& product) {
    std::ifstream in(FsPathFromUtf8(root) / ".build.info");
    std::string header;
    if (!in || !std::getline(in, header))
        return {};
    usize active = SIZE_MAX, tags = SIZE_MAX, productCol = SIZE_MAX;
    for (usize i = 0;; ++i) {
        const std::string_view cell = BuildInfoCell(header, i);
        if (cell.empty())
            break;
        const std::string_view name = cell.substr(0, cell.find('!'));
        if (name == "Active")
            active = i;
        else if (name == "Tags")
            tags = i;
        else if (name == "Product")
            productCol = i;
    }
    if (tags == SIZE_MAX)
        return {};
    std::string found;
    for (std::string line; std::getline(in, line);) {
        if (active != SIZE_MAX && BuildInfoCell(line, active) != "1")
            continue;
        const bool named = !product.empty() && productCol != SIZE_MAX && BuildInfoCell(line, productCol) == product;
        if (!found.empty() && !named)
            continue;
        const std::string_view cell = BuildInfoCell(line, tags);
        const usize at = cell.find(" speech?");
        if (at == std::string_view::npos)
            continue;
        const usize start = cell.find_last_of(' ', at - 1);
        found = std::string(cell.substr(start == std::string_view::npos ? 0 : start + 1,
                                        at - (start == std::string_view::npos ? 0 : start + 1)));
        if (named)
            break;
    }
    return found;
}

u32 CascLocaleMask(std::string_view locale) {
    namespace L = casc::LocaleMasks;
    static constexpr std::pair<std::string_view, u32> kMasks[] = {
        {"enUS", L::enUS}, {"enGB", L::enGB}, {"deDE", L::deDE}, {"frFR", L::frFR}, {"esES", L::esES},
        {"esMX", L::esMX}, {"ruRU", L::ruRU}, {"ptBR", L::ptBR}, {"ptPT", L::ptPT}, {"itIT", L::itIT},
        {"plPL", L::plPL}, {"koKR", L::koKR}, {"zhCN", L::zhCN}, {"zhTW", L::zhTW}, {"jaJP", L::jaJP},
        {"thTH", L::thTH}, {"trTR", L::trTR},
    };
    const auto mask = std::find_if(std::begin(kMasks), std::end(kMasks), [&](const auto& m) { return m.first == locale; });
    return mask == std::end(kMasks) ? 0 : mask->second;
}

CascSource::CascSource(std::shared_ptr<const SharedCasc> shared, const CascSourceOptions& opts,
                       std::string_view speechLocale)
    : shared_(std::move(shared)), modChain_(opts.modChain), fileIds_(opts.fileIds),
      frameSuffixFallback_(opts.frameSuffixFallback),
      assetPrefixFallback_(opts.assetPrefixFallback) {
    if (!modChain_)
        return;
    constexpr std::array<Wc3ArtTier, 3> kTiers = {Wc3ArtTier::Classic, Wc3ArtTier::Reforged,
                                                  Wc3ArtTier::Definitive};
    for (usize t = 0; t < kTiers.size(); ++t)
        for (usize ts = 0; ts < chains_[t].size(); ++ts)
            chains_[t][ts] = Wc3ModChain(kTiers[t], speechLocale, TilesetLetter(static_cast<Tileset>(ts)));
}

// Warcraft III's chain for @p tier; one empty prefix for
// every other product. The chains themselves live in storage_paths.h, which is
// what everything else that has an opinion about them reads too.
std::span<const std::string> CascSource::Prefixes(Wc3ArtTier tier) const {
    if (!modChain_)
        return kNoChain;
    const auto t = static_cast<usize>(tier);
    return chains_[t < chains_.size() ? t : 0][static_cast<usize>(GetCurrentTileset())];
}

std::unique_ptr<CascSource> CascSource::Open(std::string root, const CascSourceOptions& opts,
                                             std::string& error, ProgressMonitor* progress) {
    CascOpenKey key;
    key.root = std::move(root);
    key.productCode = opts.productCode;
    key.listfilePath = opts.listfilePath;
    key.tactKeyFile = opts.tactKeyFile;
    key.zeroFillEncrypted = opts.zeroFillEncrypted;

    ProgressMonitor inert;
    ProgressMonitor& m = progress ? *progress : inert;
    // The open dominates; the mod-root walk below is a few percent of it.
    m.Begin(key.root, opts.assetPrefixFallback ? 20u : 19u);

    std::shared_ptr<const SharedCasc> shared;
    {
        ProgressMonitor step = m.Split(19);
        shared = AcquireSharedCasc(key, error, &step);
    }
    if (!shared)
        return nullptr;
    const std::string locale = opts.modChain ? CascSpeechLocale(key.root, opts.productCode) : std::string();
    auto source = std::unique_ptr<CascSource>(new CascSource(std::move(shared), opts, locale));

    // Built here, inside the bar, rather than on the first missed `assets/...`
    // read. It is a second full walk of the root manifest — three quarters of a
    // million entries on StarCraft II — and lazily it lands mid-model-load on
    // whichever thread took the miss, as a hitch nothing explains.
    if (opts.assetPrefixFallback && progress) {
        ProgressMonitor step = m.Split(1);
        step.Begin("Indexing mod roots");
        source->AssetPrefixes();
    }
    return source;
}

bool CascSource::ReadPrefixed(const std::string& prefix, const std::string& stem,
                              const std::string& ext, SourceRead& out) const {
    auto [altExts, altCount] = AltExtensionsFor(ext);
    if (!ext.empty()) {
        auto data = storage_().readFile(prefix + stem + ext);
        if (data && !data->empty()) {
            out.actualExt = ext;
            out.data = std::move(*data);
            out.storedPath = prefix + stem + ext;
            return true;
        }
    }
    for (usize i = 0; i < altCount; ++i) {
        if (altExts[i] == ext)
            continue;
        auto data = storage_().readFile(prefix + stem + altExts[i]);
        if (data && !data->empty()) {
            out.actualExt = altExts[i];
            out.data = std::move(*data);
            out.storedPath = prefix + stem + altExts[i];
            return true;
        }
    }
    return false;
}

bool CascSource::ReadStem(const std::string& stem, const std::string& ext,
                          std::span<const std::string> prefixes, SourceRead& out) const {
    for (const std::string& prefix : prefixes) {
        if (ReadPrefixed(prefix, stem, ext, out))
            return true;
    }
    return false;
}

bool CascSource::ReadNamed(const std::string& stem, const std::string& ext, std::span<const std::string> prefixes,
                           SourceRead& out) const {
    if (ReadStem(stem, ext, prefixes, out))
        return true;
    if (!frameSuffixFallback_)
        return false;
    const auto dash = stem.rfind('-');
    return dash != std::string::npos && dash + 1 < stem.size() &&
           std::all_of(stem.begin() + dash + 1, stem.end(),
                       [](unsigned char ch) { return std::isdigit(ch) != 0; }) &&
           ReadStem(stem.substr(0, dash), ext, prefixes, out);
}

const std::string* CascSource::AliasOf(const std::string& stem) const {
    std::call_once(aliasesOnce_, [this] {
        const auto data = storage_().readFile("war3.w3mod:filealiases.json");
        if (!data)
            return;
        std::string_view text(reinterpret_cast<const char*>(data->data()), data->size());
        if (text.starts_with("\xEF\xBB\xBF"))
            text.remove_prefix(3);
        const auto parsed = whiteout::models::gltf::json::Parse(text);
        if (!parsed.ok()) {
            std::fprintf(stderr, "[casc] FileAliases.json: %s at byte %zu\n", parsed.error.c_str(), parsed.offset);
            return;
        }
        for (usize i = 0; i < parsed.value->size(); ++i) {
            const auto& row = parsed.value->at(i);
            const std::string from = NormalizeCascPath(row.stringOf("src"));
            const std::string to = NormalizeCascPath(row.stringOf("dest"));
            if (!from.empty() && !to.empty())
                aliases_.emplace(StripExtension(from), to);
        }
    });
    const auto it = aliases_.find(stem);
    return it == aliases_.end() ? nullptr : &it->second;
}

bool CascSource::VariesByTileset(const std::string& path) const {
    if (!modChain_)
        return false;
    std::call_once(tilesetStemsOnce_, [this] {
        storage_().enumerate([&](const casc::EnumerateEntry& e) {
            if (const std::string_view entry = Wc3TilesetEntry(e.path); !entry.empty())
                tilesetStems_.insert(StripExtension(NormalizeCascPath(entry)));
            return true;
        });
    });
    const std::string norm = NormalizeCascPath(path);
    return !HasWc3ModChain(norm) && tilesetStems_.contains(StripExtension(norm));
}

bool CascSource::Read(const std::string& path, Wc3ArtTier tier, SourceRead& out) const {
    const std::string norm = NormalizeCascPath(path);
    const std::string stem = StripExtension(norm);
    const std::string ext = GetLowerExtension(norm);

#if WDX_ENABLE_OVERWATCH
    if (OwIsCascPath(norm)) {
        std::string lookup(OwLookupPath(norm));
        auto data = storage_().readFile(lookup);
        if (!data || data->empty())
            return false;
        out.data = std::move(*data);
        out.actualExt = ext;
        out.storedPath = std::move(lookup);
        return true;
    }
#endif

    // A path that already names its own mod chain is answered by that chain and
    // by no other, so it gets the one empty prefix. Prefixing it would spell
    // "war3.w3mod:war3.w3mod:_de.w3mod:..." and miss; until 3.0.0 the empty
    // prefix on the end of every chain rescued that, after every real prefix
    // had missed first. The browser hands back exactly these paths, so that
    // was the cost of opening a model from it.
    const bool ownChain = modChain_ && HasWc3ModChain(norm);
    const std::span<const std::string> prefixes = ownChain ? std::span<const std::string>(kNoChain) : Prefixes(tier);

    if (ReadNamed(stem, ext, prefixes, out))
        return true;

    if (modChain_ && !ownChain) {
        if (const std::string* alias = AliasOf(stem))
            return ReadNamed(StripExtension(*alias), GetLowerExtension(*alias), prefixes, out);
        return false;
    }

    // StarCraft II / Heroes: an `.m3` names its textures relative to whichever
    // mod root the model shipped in ("assets/textures/foo.dds"), and the
    // storage stores only the full path. Retry under every mod root the
    // listing carries. Gated on the "assets/" head so an absolute path that
    // simply is not there does not pay for a storage enumeration.
    // NormalizeCascPath is backslash-separated — CascLib's own convention.
    if (assetPrefixFallback_ && norm.rfind("assets\\", 0) == 0) {
        for (const std::string& prefix : AssetPrefixes()) {
            if (ReadPrefixed(prefix, stem, ext, out))
                return true;
        }
    }
    return false;
}

// Ranked to mirror the game's dependency chain, most-derived first: void
// overrides swarm overrides liberty overrides core, melee mods override
// campaigns. Coarser than the real per-document dependency list (a viewer has
// no document), but it resolves the shadowing cases that matter — a texture
// present in two mods reads from the one the game would use for the newest
// content.
const std::vector<std::string>& CascSource::AssetPrefixes() const {
    std::lock_guard lk(assetPrefixMu_);
    if (assetPrefixesBuilt_)
        return assetPrefixes_;
    assetPrefixesBuilt_ = true;

    std::set<std::string> found;
    storage_().enumerate([&](const casc::EnumerateEntry& e) {
        const std::string p = NormalizeCascPath(e.path);
        // "mods\liberty.sc2mod\base.sc2assets\assets\textures\x.dds" — keep
        // everything up to the separator before "assets\". The ".sc2assets"
        // mod suffix cannot false-match: it is never preceded by a separator.
        const auto at = p.find("\\assets\\");
        if (at != std::string::npos)
            found.insert(p.substr(0, at + 1));
        return true;
    });

    auto rank = [](const std::string& p) {
        if (p.rfind("mods\\", 0) == 0) {
            if (p.find("void.sc2mod") != std::string::npos)
                return 0;
            if (p.find("swarm.sc2mod") != std::string::npos)
                return 1;
            if (p.find("liberty.sc2mod") != std::string::npos)
                return 2;
            if (p.find("core.sc2mod") != std::string::npos)
                return 3;
            return 4;
        }
        if (p.rfind("campaigns\\", 0) == 0)
            return 5;
        return 6;
    };
    assetPrefixes_.assign(found.begin(), found.end());
    std::stable_sort(assetPrefixes_.begin(), assetPrefixes_.end(),
                     [&](const std::string& a, const std::string& b) { return rank(a) < rank(b); });
    std::printf("[casc] %zu asset prefixes learned for relative reads (%s)\n",
                assetPrefixes_.size(), shared_->Root().c_str());
    return assetPrefixes_;
}

bool CascSource::ReadLocale(const std::string& path, std::string_view locale, SourceRead& out) const {
    const u32 mask = CascLocaleMask(locale);
    if (mask == 0)
        return false;
    std::string norm = NormalizeCascPath(path);
    auto data = storage_().readFile(norm, mask);
    if (!data || data->empty())
        return false;
    out.data = std::move(*data);
    out.actualExt = GetLowerExtension(norm);
    out.storedPath = std::move(norm);
    return true;
}

// The locale walk is not belt-and-braces. A WoW fileDataID resolves to one
// root entry PER LOCALE — 13 of them for a stock localised file — and only the
// installed locale's data is actually on disk. `readFile(id)` with no locale
// mask takes whichever entry the root manifest happens to list first, which is
// the wrong one on any install that is not the manifest's first locale, and
// returns a miss because that archive was never downloaded. Worse, the order
// is not stable: opening with a worker pool (which this always does) parses
// the manifest in parallel and lists them differently, so the same id reads
// fine single-threaded and misses through the provider.
//
// Asking for a specific locale sidesteps all of it — the storage then selects
// by mask rather than by position. The unmasked attempt comes first because it
// is right and free whenever an id has a single entry, which is the case for
// models and textures; the walk only runs after a miss, and only one locale
// can have data.
bool CascSource::ReadById(u32 fileId, SourceRead& out) const {
    if (!fileIds_)
        return false;
    namespace L = casc::LocaleMasks;
    // Fixed order, so one machine always answers the same way. Which entry
    // wins still varies BETWEEN machines, and correctly so — that is what a
    // locale is.
    static constexpr u32 kLocales[] = {
        L::enUS, L::enGB, L::deDE, L::frFR, L::esES, L::esMX, L::ruRU, L::ptBR, L::ptPT, L::itIT,
        L::plPL, L::koKR, L::zhCN, L::zhTW, L::enCN, L::enTW, L::jaJP, L::thTH, L::trTR,
    };
    const i32 id = static_cast<i32>(fileId);
    std::optional<std::vector<u8>> data = storage_().readFile(id);
    for (u32 locale : kLocales) {
        if (data && !data->empty())
            break;
        data = storage_().readFile(id, locale);
    }
    if (!data || data->empty())
        return false;
    out.data = std::move(*data);
    // Deliberately empty: the root manifest is id-keyed, so there is no name
    // to take an extension from. Consumers that decode by extension must know
    // the kind from the reference that produced the id (an M2's `.skin` slot,
    // a texture slot), which is exactly how the formats that use ids work.
    out.actualExt.clear();
    return true;
}

// Longest suffix wins, and that is the whole subtlety. A listfile names files
// relative to the storage root, but a model can perfectly well be opened from a
// loose extraction of that same install — an absolute Windows path with the
// storage-relative part on the end. Trying successive suffixes finds it; trying
// the *longest* one first is what stops a bare `cow.m2` from matching a
// different creature's file of the same name.
u32 CascSource::FileIdForPath(const std::string& path) const {
    if (!fileIds_)
        return 0;
    const std::string norm = NormalizeCascPath(path);
    for (usize at = 0; at < norm.size();) {
        auto info = storage_().fileInfo(norm.substr(at));
        if (info && info->fileDataId > 0)
            return static_cast<u32>(info->fileDataId);
        const usize sep = norm.find_first_of("/\\", at);
        if (sep == std::string::npos)
            break;
        at = sep + 1;
    }
    return 0;
}

// No suffix walk and no listfile in the way: the root manifest either holds an
// entry for the id or it does not. The path comes back in the manifest's own
// spelling, which for a D3 install is the CoreTOC name — the point of asking.
std::string CascSource::PathForFileId(u32 fileId) const {
    auto info = storage_().fileInfo(static_cast<i32>(fileId));
    if (!info || info->path.empty())
        return {};
    return info->path;
}

void CascSource::ForEach(const std::function<void(std::string_view)>& each) const {
    storage_().enumerate([&](const casc::EnumerateEntry& e) {
        each(e.path);
        return true;
    });
}

} // namespace whiteout::flakes::io

#endif // WHITEOUT_HAS_CASC

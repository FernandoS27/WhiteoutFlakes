#pragma once

// ============================================================================
// The set of storages one game reads from, and the builder that assembles it.
//
// A GameStorage is immutable once built: changing what should be open means
// building a new one. That is what makes reconfiguration a value-level
// operation (see FileContentProvider's deferred rebuild) instead of a
// sequence of reopen calls that can half-fail.
//
// Sources are searched in the order they were added, and each one answers
// fully before the next is asked.
// ============================================================================

#include "storage_source.h"
#include "whiteout/flakes/enums.h" // ProductId

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes::io {

class ProgressMonitor;

class GameStorage {
public:
    ~GameStorage();
    GameStorage(const GameStorage&) = delete;
    GameStorage& operator=(const GameStorage&) = delete;

    ProductId Game() const {
        return game_;
    }

    // First hit wins. False leaves `out` untouched. @p root, when given,
    // receives the root of the source that answered.
    bool Read(const std::string& path, SourceRead& out, std::string* root = nullptr) const;
    // The source opened at @p root alone, however it is spelled.
    bool ReadFrom(const std::string& root, const std::string& path, SourceRead& out) const;
    bool ReadById(u32 fileId, SourceRead& out) const;
    // First source that recognises the name wins, 0 when none does.
    u32 FileIdForPath(const std::string& path) const;
    std::string PathForFileId(u32 fileId) const;
    // Every entry as it is stored: see IStorageSource.
    void ForEach(const std::function<void(std::string_view)>& each) const;
    // The same in listing form (see ToListingPath).
    void List(const std::function<void(std::string)>& emit) const;

    bool HasCasc() const {
        return cascCount_ > 0;
    }
    bool HasArchives() const {
        return sources_.size() > cascCount_;
    }
    // Roots of the CASC installs that actually opened, in search order. Two
    // are offered for StarCraft II / Heroes and either can fail on its own,
    // which a bare HasCasc() cannot express.
    std::vector<std::string> CascRoots() const;

    // The one source, for a reader that outlives this set; null when there are
    // several, or none.
    std::shared_ptr<const IStorageSource> OnlySource() const {
        return sources_.size() == 1 ? sources_.front() : nullptr;
    }

    // True when a listfile was configured and read. A World of Warcraft root
    // is id-keyed and carries no names, so this is the difference between a
    // storage that can be browsed and one that can only be read by id.
    //
    // Asked of the sources rather than remembered here: the bytes belong to
    // the shared CASC entry, which is also what knows whether they loaded.
    bool HasListfile() const;

private:
    friend class StorageBuilder;
    explicit GameStorage(ProductId game);

    ProductId game_;
    std::vector<std::shared_ptr<IStorageSource>> sources_;
    // CASC sources lead, so this also splits `sources_` into its two halves.
    usize cascCount_ = 0;
};

// Assembles a GameStorage a piece at a time. Each game's rules are one
// function that calls only the pieces that game has (see game_rules.h) — a
// product with no archives never mentions archives, and pays for none.
class StorageBuilder {
public:
    explicit StorageBuilder(ProductId game) : game_(game) {}

    // Warcraft III's TVFS mod chain, led by the overlay that the tier
    // `artTier` points at selects. Only this product has one.
    StorageBuilder& ModChain(const std::atomic<Wc3ArtTier>* artTier);

    // Read by fileDataID. World of Warcraft's root is keyed that way.
    StorageBuilder& FileIds();

    // Retry a texture miss with a trailing "-<digits>" stripped, for the
    // Reforged rename of the classic frame-suffixed sets.
    StorageBuilder& FrameSuffixFallback();

    // Retry a missed `assets/...` path under the storage's mod roots, for the
    // StarCraft II / Heroes convention of naming M3 assets relative to the mod
    // that ships them. See CascSourceOptions::assetPrefixFallback.
    StorageBuilder& AssetPrefixes();

    // Which build the roots below open, for an install that holds several —
    // see CascOpenKey::productCode. Empty is the first active one.
    StorageBuilder& ProductCode(std::string code);

    // Community `id;path` CSV that makes an id-keyed root browsable. Loaded
    // and owned by the shared CASC entry, so two storages naming the same one
    // read it once; a path that does not exist is reported and ignored.
    StorageBuilder& Listfile(std::string csvPath);

    // Community `keyName keyHex` list, plus the policy for a frame whose key is
    // still unknown: zeros for that frame rather than nothing for the file.
    // Both are World of Warcraft's — see CascSourceOptions.
    StorageBuilder& TactKeys(std::string keyPath);

    // A CASC install root. Empty is skipped, so callers can pass a path that
    // may not have been discovered. Add order is search order.
    StorageBuilder& Casc(std::string root);

    // MPQ archives, named relative to `installRoot`, in load order. A name
    // that is not on disk is reported and skipped — WoW's archive set varies
    // by expansion, so a missing one is expected rather than an error.
    StorageBuilder& Archives(const std::string& installRoot, const std::vector<std::string>& names);

    // @param progress Optional. Split across the CASC roots, so a product
    //        with two installs walks one bar instead of restarting it.
    std::unique_ptr<GameStorage> Build(ProgressMonitor* progress = nullptr);

private:
    ProductId game_;
    const std::atomic<Wc3ArtTier>* artTier_ = nullptr;
    bool fileIds_ = false;
    bool frameSuffixFallback_ = false;
    bool assetPrefixes_ = false;
    std::string productCode_;
    std::string listfilePath_;
    std::string tactKeyPath_;
    std::vector<std::string> cascRoots_;
    std::vector<std::string> archiveFiles_;
};

} // namespace whiteout::flakes::io

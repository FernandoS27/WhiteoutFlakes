#pragma once

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/enums.h" // ProductId
#include "whiteout/flakes/types.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

class OwNames;
class ProgressMonitor;

/// Where the active game's storages are in their life.
///
/// Only Open and Failed are answers a read acts on. The other three exist for
/// the host: Dirty and Opening are the difference between "nothing has needed
/// one yet" and "one is being opened right now", which a status display must
/// tell apart or it reports "pending" for the whole of a forty-second open;
/// and Cancelled is what makes a cancelled open retryable when a failed one
/// is not.
enum class StorageState : u8 {
    Dirty,     ///< Configured but not built. The next demand opens it.
    Opening,   ///< A build is in flight, on some thread.
    Open,      ///< Built, with at least one source.
    Failed,    ///< Built and empty, or the open errored. Not retried on reads.
    Cancelled, ///< A caller stopped the open. Retried only when asked explicitly.
};

class FileContentProvider : public IContentProvider {
public:
    FileContentProvider();
    ~FileContentProvider();

    FileContentProvider(FileContentProvider&&) noexcept;
    FileContentProvider& operator=(FileContentProvider&&) noexcept;

    FileContentProvider(const FileContentProvider&) = delete;
    FileContentProvider& operator=(const FileContentProvider&) = delete;

    void SetBasePath(const std::filesystem::path& basePath);
    // The folder a relative path is read beside first: the model's. Empty
    // when none was set, and then only the program's folder is looked in.
    std::filesystem::path BasePath() const;
    // The loose file a read of @p path takes, as the read finds it (beside
    // the model, its folder's tails, then the program's; another extension of
    // its kind where the named one is not there). Empty when none is on disk,
    // and the read goes on to the storages.
    std::filesystem::path LooseFileFor(const std::string& path) const;

    // Root for engine-shipped assets (the BLS `shaders/` pack, pso_trace.bin).
    // The ctor defaults it to the executable's directory, which is only right
    // when the host IS an executable shipped beside those files. Hosts loaded
    // as a shared library — language bindings, plugins — have to point this
    // somewhere real themselves.
    void SetSystemBasePath(const std::filesystem::path& root);

    // ---- IContentProvider async surface ----
    // The only provider that can resolve a fileDataID: it owns the
    // casc::Storage handle, and readFile(i32, FileIdHint) is already there.
    RequestId Request(const ContentRef& ref, CompletionCallback cb) override;
    using IContentProvider::Request;
    void Wait(RequestId id) override;
    void Cancel(RequestId id) override;
    void Pump() override;
    bool ReadsDirect() const override;
    bool ReadsAtOnce() const override;
    RequestResult ReadDirect(const ContentRef& ref, Wc3ArtTier tier) override;
    std::vector<std::string> ListFiles(const std::string& directory, bool recursive) override;
    // What a question about a whole install asks in place of ListFiles, which
    // makes a sorted list of all its names: every file of the active game's
    // storage as it is spelled there, in no order, the view good for the call.
    // Opens the storage; safe from any thread.
    void ForEachStoredFile(const std::function<void(std::string_view)>& each) const;
    // What the active game's install is a build of, for a cache of what was read
    // from it: another text after an update, a language added or a key list
    // changed. Empty when the install does not say.
    std::string InstallStamp() const;
    // The active game and everything configured for it, as text: two providers
    // that agree here read the same files (see InstallRef). Empty without an
    // install.
    std::string InstallKey() const;
    // Needs the same listfile ListFiles does — see IContentProvider.
    u32 FileIdForPath(const std::string& path) const override;
    std::string PathForFileId(u32 fileId) const override;
    // Answered for the game this provider is set to, and false for any other.
    bool IsGameFile(ProductId game, const std::string& path) const override;
    std::string GameStoredPath(ProductId game, const std::string& path) const override;
    StorageView ViewStorage(ProductId game) override;
    bool VariesByTileset(const std::string& path) const override;
    // The root of the storage that answers @p path, as its source spells it;
    // empty when none does. StarCraft II's product reads two installs, and this
    // says which one a file is (EDIT_MODE_SC2_PROFILE_PLAN.md P8).
    std::string RootOf(const std::string& path) const;
    // `IsGameFile` asked of the storage opened at @p root alone: a texture
    // Heroes ships is not one a StarCraft II map has (P9).
    bool IsGameFileIn(const std::string& root, const std::string& path) const;
    // Whether @p root is the Heroes of the Storm install, however it is spelled.
    bool IsHeroesRoot(const std::string& root) const;

    // Both open the current game's storages if a reconfiguration left them
    // deferred — the question they answer cannot be answered otherwise.
    bool HasCasc() const;

    bool HasMpq() const;

    // True when configuration changed and nothing has needed a storage since,
    // so none is open *yet*. Distinguishes that from "opening failed", which
    // HasCasc() alone reports identically. A status display should ask this
    // first; asking HasCasc() is what forces the open it is reporting on.
    bool StoragesPending() const;

    // True while a build is in flight. What is configured can be read
    // meanwhile; a question about what is open (HasCasc, HasMpq) waits for the
    // build, so a host drawing storage status checks this (and
    // StoragesPending) before it asks one.
    bool StoragesOpening() const;

    // The full state, for a host that wants to say *why* nothing is open.
    StorageState StoragesState() const;

    // Open the active game's storages now, reporting through @p progress.
    //
    // This is the operation StoragesPending() has always been describing, made
    // callable: hosts run it as a background task so the seconds of index and
    // manifest parsing happen off the thread that draws. Safe from any thread.
    // Returns true when the storages ended up usable.
    //
    // Unlike a read, this retries a Cancelled open — asking explicitly is what
    // distinguishes "the user wants to try again" from "the load that was
    // waiting behind the cancel would restart it immediately", which would
    // make Cancel mean nothing.
    bool OpenStorages(ProgressMonitor* progress = nullptr);

    // ---- Which game's content layout this provider serves ----
    //
    // Three products with genuinely different storage rules, so this selects
    // more than a search path:
    //
    //   Wc3  CASC (war3.w3mod mod-prefix chain) + the three War3*.mpq archives.
    //   Wow  CASC, optionally enriched by a listfile because a WoW root is
    //        id-keyed and carries no readable paths; fileDataID reads; and for
    //        pre-Warlords installs a Data/ MPQ set whose names vary by version.
    //   Sc2  CASC only — and up to *two* of them, because StarCraft II and
    //        Heroes of the Storm are separate installs sharing one render
    //        profile (see ProductIdFromBuildProduct, where `hero` maps to Sc2).
    //
    // Defaults to Wc3, which is what keeps every existing host unchanged.
    //
    // Every product has its own install root, archive list, listfile, ignore
    // switches and open storages, so setting this closes nothing and opens
    // nothing: it selects which set the reads and the settings below apply to.
    // A game that has been visited keeps what it opened until its own
    // configuration changes or the provider is destroyed, which is what makes
    // clicking through a settings panel — or a scene following the game a
    // loaded model turned out to belong to — free after the first visit.
    ProductId Game() const;
    void SetGame(ProductId game);

    // The game a path the active one misses is read from next, `Neutral` for
    // none, and `SetGame` clears it. A model drawn as one game but authored in
    // another reads its own maps from the active game and the drawn game's
    // stock maps, replaceables and light rig from this one.
    void SetFallbackGame(ProductId game);

    // Auto-detected install root for @p game, from the ctor's game-finder scan.
    // Empty when that product was not found. Read-only; never reflects user
    // overrides. `Heroes` is reached through @ref HotsPath, not here — it
    // shares ProductId::Sc2 with StarCraft II and both can be installed.
    std::string GamePath(ProductId game) const;
    const std::string& HotsPath() const;

    // Heroes of the Storm's *active* root — what HotsPath is to Wc3Path,
    // this is to InstallPath. It gets its own override because ProductId::Sc2
    // covers two separate installs, so one install path cannot name both.
    // Empty reverts to the discovered path. Read by the Sc2 product only.
    std::string HotsInstallPath() const;
    void SetHotsInstallPath(const std::string& path);

    // Roots of the CASC storages that actually opened, in search order.
    // HasCasc() answers "any", which is enough when there is only ever one;
    // StarCraft II offers two roots of which either may fail, and a bool
    // cannot say which one did.
    std::vector<std::string> OpenCascRoots() const;

    // Auto-detected Warcraft III install root from the ctor's blizzard_game_finder
    // scan. Read-only; never reflects user overrides.
    const std::string& Wc3Path() const;

    // ---- Listfile (WoW) ----
    //
    // A WoW CASC root names files by fileDataID and a name hash, not by path,
    // so nothing can browse or path-read it without an external mapping.
    // Community listfiles are `id;path` CSV. Loading one is what turns a WoW
    // storage from "id reads only" into something ListFiles() can walk.
    //
    // Belongs to the current game and is applied on its next storage open, so
    // set it after SetGame. Empty path clears it.
    //
    // Overwatch's (ow/ow_names.h) names files its storage serves without one, so
    // it is read on demand, and another reopens nothing.
    void SetListfilePath(const std::filesystem::path& csv);
    std::string ListfilePath() const;
    bool HasListfile() const;
    /// Overwatch's names for its files; null for another game, or without a listfile.
    std::shared_ptr<const OwNames> OverwatchNames() const;

    // ---- TACT keys (WoW) ----
    //
    // The listfile's twin, one layer down. Blizzard encrypts individual frames
    // of shipped files with per-content keys, and there is no error a caller
    // can see: the encoding lives inside the container, so a file with one
    // encrypted frame reads back as *missing*. Community key lists are
    // `keyName keyHex` per line.
    //
    // Supplying one also turns on zero-fill for the frames whose keys are still
    // unpublished (unreleased content), because a client database that is 99%
    // readable beats none of it. Same slot rules as the listfile: belongs to
    // the current game, applied on its next storage open.
    void SetTactKeyPath(const std::filesystem::path& keyList);
    std::string TactKeyPath() const;

    // ---- Build (Warcraft III, World of Warcraft) ----
    //
    // One install can hold several builds behind a single `.build.info` —
    // Warcraft III's PTR (`w3t`) lives in the same directory as retail (`w3`),
    // World of Warcraft's test realms and Classic beside its own (`wow`)
    // — and this names the one its CASC opens, by its product code there.
    // Empty takes the first active build. A code the install does not list
    // opens no CASC at all, so asking for a PTR that is not installed never
    // quietly reads retail.
    //
    // Same slot rules as the listfile: belongs to the current game, applied on
    // its next storage open.
    void SetCascProductCode(const std::string& code);
    std::string CascProductCode() const;
    // 0 without a code, else a hash of it (see BuildStampOf). Takes no lock.
    u64 BuildStamp() const;

    // Currently-active install root. Both CASC and the MPQ list search from
    // this directory. Defaults to Wc3Path(); pass an empty string to revert.
    // Returned by value because reconfiguration from another thread could
    // invalidate the underlying string between getter call and use.
    std::string InstallPath() const;
    void SetInstallPath(const std::string& path);

    // Per-storage enable switches. When set true, the corresponding storage
    // is closed and ReadFile() skips that fallback branch entirely.
    bool IgnoreCasc() const;
    bool IgnoreMpq() const;
    void SetIgnoreCasc(bool ignore);
    void SetIgnoreMpq(bool ignore);

    // MPQ load order. Each entry is a filename looked up under InstallPath().
    // Earlier entries are searched first when ReadFile() walks the chain.
    // Empty list = no MPQs loaded. Returned by value for the same reason as
    // InstallPath().
    std::vector<std::string> MpqList() const;
    void SetMpqList(std::vector<std::string> list);

    // Built-in MPQ load order used when no user override is set. Exposed so
    // the host UI can wire a "reset to defaults" button. The no-argument form
    // is Warcraft III's, kept because every existing caller means that.
    static std::vector<std::string> DefaultMpqList();
    static std::vector<std::string> DefaultMpqList(ProductId game);

    // What is actually on disk under InstallPath() for the current game, in
    // load order. WoW is why this exists: its archive names change with every
    // expansion (common/patch-N → art/expansionN/wow-update-base-N) and are
    // split across `Data/` and a per-locale subdirectory, so a hardcoded list
    // is wrong for most installs. Scanning reports what is there instead of
    // asserting what should be. Returns the static default for products whose
    // names genuinely are fixed.
    std::vector<std::string> ScanMpqList() const;

    // ---- HD mod overlay ----
    // Picks which of Warcraft III's mod overlays leads the CASC prefix
    // chain. Classic by default; the host calls this when the user picks a
    // tier, or when it opens a model out of a known overlay.
    void SetArtTier(Wc3ArtTier tier) override;
    Wc3ArtTier ArtTier() const override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace whiteout::flakes::io

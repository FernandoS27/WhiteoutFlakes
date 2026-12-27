#pragma once

// ============================================================================
// Opening files as documents: models, standalone effects, WEM/glTF
// interchange documents and paths inside a storage the Storage Explorer browses.
//
// Each open is a new tab on its own scene. The render mode is decided before
// the spawn (every SLK, splat and shader-path cache the spawn primes reads it),
// the provider follows the game the file belongs to, and a load that would wait
// on an install goes behind the progress modal first.
// ============================================================================

#include "whiteout/flakes/enums.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/interchange.h>
#include <whiteout/models/wem/profile.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes::io {
class FileContentProvider;
class IContentProvider;
class LoadTaskRunner;
struct D4PlayerDesc;
struct WemDocument;
} // namespace whiteout::flakes::io
namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes {

class DocumentManager;
class PlaybackController;
class StorageSession;
struct Document;

class DocumentLoader {
public:
    DocumentLoader(renderer::RenderService& service, DocumentManager& documents,
                   PlaybackController& playback, StorageSession& session,
                   io::LoadTaskRunner& tasks);

    /// Synchronous open into a new tab: what the command line and the gates use,
    /// since their work follows immediately. `.pkb`/`.pkfx` go to LoadEffect, and
    /// a `.wem` opens at its own default profile. A Diablo IV player, mount or
    /// NPC opens in @p d4Outfit (null: bare), which stays its tab's.
    bool LoadModel(const std::filesystem::path& path, std::shared_ptr<const io::D4PlayerDesc> d4Outfit = nullptr);
    /// File > Open: LoadModel when nothing needs waiting for, otherwise the
    /// storage open and client tables first, behind the modal. False only for a
    /// path that cannot be opened at all.
    bool OpenModelAsync(const std::filesystem::path& path);
    bool LoadEffect(const std::filesystem::path& path);

    /// The command line is read before any frame exists, so its paths wait for
    /// the frame loop and open one per frame behind their own bar.
    void QueueInitialOpen(const std::filesystem::path& path);
    /// The next queued path, when nothing else is loading.
    void OpenNextQueued(bool tasksBusy);

    // ---- WEM interchange ----
    /// Parse @p path far enough to ask what profiles it offers. Null when it is
    /// not a WEM or glTF file, or a damaged one, which @p why then says. Hand
    /// the result to OpenWemAs to read it once.
    std::shared_ptr<io::WemDocument> PeekWemDocument(const std::filesystem::path& path,
                                                     std::string* why = nullptr);
    /// The same behind the progress modal, off the window's thread. @p then is
    /// called back on it, with null when the file was not read: refused, which
    /// is said here, or cancelled.
    void ReadWemDocumentAsync(const std::filesystem::path& path,
                              std::function<void(std::shared_ptr<io::WemDocument>)> then);
    /// `--wem-profile`: the profile a `.wem` opens as when nobody picks one.
    void SetPreferredWemProfile(::whiteout::models::wem::ProfileId profile) {
        preferredWemProfile_ = profile;
    }
    /// `--import-units`: what an FBX, OBJ or glTF's numbers are read as in
    /// place of what the file says (FBX_OBJ_DESIGN §16). Unset, the file's own.
    void SetImportUnits(std::optional<::whiteout::models::wem::LengthUnit> units) {
        importUnits_ = units;
    }
    /// Open @p document as @p profile; `Count` means the preferred profile, and
    /// failing that the document's own default.
    bool OpenWemAs(const std::filesystem::path& path, std::shared_ptr<io::WemDocument> document,
                   ::whiteout::models::wem::ProfileId profile);
    /// The same, behind the progress window first where the storage of
    /// @p profile's game has yet to open.
    void OpenWemWhenReady(const std::filesystem::path& path, std::shared_ptr<io::WemDocument> document,
                          ::whiteout::models::wem::ProfileId profile);
    /// File ▸ New (EDIT_MODE_DESIGN.md §1.3): @p document opens in its own tab
    /// labelled @p title with NO FILE behind it — so the first Save asks where
    /// — and the interchange callback below takes it straight into Edit Mode.
    /// @p profile is the one it is DRAWN as, which for a Generic model is the
    /// Reforged derive (`edit::DrawnProfile`).
    bool OpenNewWemDocument(std::shared_ptr<io::WemDocument> document,
                            ::whiteout::models::wem::ProfileId profile, std::string title);
    /// Called while a WEM or glTF file opens into a new tab, before anything
    /// draws it — never for a reload, which is how Close Editor leaves Edit
    /// Mode. The host enters Edit Mode from here (EDIT_MODE_DESIGN.md §1.1) and
    /// says whether it did: the actor is then its own.
    void SetOnInterchangeOpened(std::function<bool()> callback) {
        onInterchangeOpened_ = std::move(callback);
    }
    /// Called when such a file is not opened because it could not be read, with
    /// what was wrong when the reader said (English, as the log has it).
    void SetOnOpenRefused(std::function<void(const std::filesystem::path&, const std::string&)> callback) {
        onOpenRefused_ = std::move(callback);
    }

    /// A path inside @p provider's storage (CASC `:` / `\` separators), as the
    /// Storage Explorer hands it over. Waits behind a bar when that storage is
    /// still to open. @p heroes is the explorer's word on which StarCraft
    /// install it browsed; without it the storage that answers the read says.
    /// @p title is what it lists the file as; empty takes TitleOf the path.
    /// @p d4Outfit are the words of what a Diablo IV character wears (D4PlayerDesc::Parse).
    bool OpenStorageDocument(const std::string& archivePath, bool effect,
                             std::shared_ptr<io::IContentProvider> provider,
                             std::optional<bool> heroes = std::nullopt, std::string title = {},
                             std::string d4Outfit = {});

    // ---- Render mode ----
    /// "Reforged Graphics": HD for every model, whatever it would be detected as.
    /// Reloads the active document so it re-resolves under the new overlay.
    bool ForceHd() const {
        return forceHd_;
    }
    void SetForceHd(bool on);
    /// The Warcraft III art overlay reads resolve through; empty follows the
    /// render mode. Reloads the active document for the same reason.
    void SetArtTier(std::optional<Wc3ArtTier> tier);
    /// Point the active scene and the shared settings at @p wanted, running the
    /// splat and event-data hand-over only when the mode actually changes.
    void ApplyRenderMode(RenderMode wanted);

    /// Reload the active document's model in place — the fallback when a
    /// restyle cannot be done where the actor stands.
    bool ReloadActiveModel();
    /// Re-dress the active document's focus actor where it stands, and reload
    /// only when @p restyle says it cannot: a reload throws away the pose and
    /// the camera framing, and neither is a function of what the model wears.
    void RestyleOrReload(const std::function<bool(u32 focusActor)>& restyle);

private:
    /// Logs that @p path could not be read and tells the host.
    void Refuse(const std::filesystem::path& path, const std::string& why);
    /// What a file's tab is called: its stem, or for an Overwatch file, which is
    /// called by an id, the name @p from's listfile gives it or its hero's.
    std::string TitleOf(const std::filesystem::path& path, const io::FileContentProvider& from) const;
    /// @p title labels the tab; empty takes TitleOf the file, which is what
    /// every open but New has.
    bool OpenDocument(const std::filesystem::path& path, bool effect, std::string title = {});
    bool OpenStorageDocumentNow(const std::string& archivePath, bool effect,
                                std::shared_ptr<io::IContentProvider> provider, std::optional<bool> heroes,
                                std::string title, const std::string& d4Outfit);
    /// @p opening asks `SetOnInterchangeOpened` first who draws the document.
    bool LoadModelInto(Document& doc, const std::filesystem::path& path, bool opening = false);
    /// The profile @p document opens as when @p profile names none.
    ::whiteout::models::wem::ProfileId SettledProfile(const io::WemDocument& document,
                                                      ::whiteout::models::wem::ProfileId profile) const;
    bool LoadEffectInto(Document& doc, const std::filesystem::path& path);
    /// Whether a Warcraft III model has any HD layer, from a parse of the file.
    RenderMode ProbeWc3RenderMode(const std::filesystem::path& path) const;
    /// The same, for a model inside a storage.
    RenderMode ProbeWc3RenderMode(io::IContentProvider& provider, const std::string& archivePath) const;

    renderer::RenderService& service_;
    DocumentManager& documents_;
    PlaybackController& playback_;
    StorageSession& session_;
    io::LoadTaskRunner& tasks_;

    bool forceHd_ = false;
    std::vector<std::filesystem::path> pendingInitialOpens_;
    /// The WEM document the next open spawns and the profile it was picked at —
    /// set before the game follow runs, because the profile is what tells it
    /// which game's storage to point at.
    std::shared_ptr<io::WemDocument> pendingWemDocument_;
    /// LoadModel's, for the document it opens.
    std::shared_ptr<const io::D4PlayerDesc> pendingD4Outfit_;
    ::whiteout::models::wem::ProfileId pendingWemProfile_ = ::whiteout::models::wem::ProfileId::Count;
    ::whiteout::models::wem::ProfileId preferredWemProfile_ = ::whiteout::models::wem::ProfileId::Count;
    std::optional<::whiteout::models::wem::LengthUnit> importUnits_;
    std::function<bool()> onInterchangeOpened_;
    std::function<void(const std::filesystem::path&, const std::string&)> onOpenRefused_;
};

} // namespace whiteout::flakes

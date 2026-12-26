#pragma once

// StorageBrowser — a storage's model, effect and texture files as a navigable
// folder tree: the open list, the folders shown over it, where the user is in
// them, and what the type boxes and the filter box let through.
//
// The files and their folders are a StorageList (storage_list.h), made on any
// thread and shared by everyone who shows the same storage. What is here belongs
// to the one who shows it, and is used from one thread.

#include "io/name_filter.h"
#include "io/storage/casc_registry.h"
#include "io/storage_list.h"
#include "io/storage_open.h"
#include "io/storage_sieve.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

class ProgressMonitor;
class StorageBrowser;

// Open @p root into @p browser, honouring a host's own archive list.
//
// The one place that rule lives, because two hosts need it and disagreeing
// about it is not a difference anyone could debug. What it says:
//
//   - a DIRECTORY OF MPQS is its archive set, so the list REPLACES the
//     directory scan. A browse then shows exactly what a reader walking the
//     same list can produce - and an archive the user took out of the order
//     stays out of both. The alternative puts files in the picker that the
//     extractor behind it will not hand over.
//   - a CASC INSTALL owns its content through CASC and ignores any .mpq beside
//     it, so there the list is ADDITIVE: what it names is a mod's archive,
//     sitting on top of the install.
//   - ONE ARCHIVE or A LOOSE FOLDER ignores the list entirely. The caller
//     named exactly what it wanted to see, and folding a list into that would
//     be answering a different question.
//
// An empty @p archives is the plain Open/OpenAuto this wraps. @p kind is the
// kind to force, or nullopt for OpenAuto's "work out what this path is".
bool OpenWithArchives(StorageBrowser& browser, const std::string& root,
                      std::optional<StorageKind> kind,
                      const std::vector<std::string>& archives, std::string* error,
                      ProgressMonitor* progress = nullptr);

/// Which folders a storage's files are shown in.
enum class StorageLook : u32 {
    Raw,   ///< Those the storage has.
    Smart, ///< Those Smart Explore sorts them into.
};

/// The rows of one folder that show, as ids into the shown view.
struct StorageRows {
    std::vector<u32> folders;
    std::vector<u32> items;
    // What the folder holds before the text filter (but after the type filter) —
    // the denominator for a host's "12 of 340 shown".
    usize folderTotal = 0;
    usize itemTotal = 0;
};

class StorageBrowser {
public:
    struct Listing {
        std::vector<std::string> folders;    // immediate subfolder names
        std::vector<std::string> modelFiles; // model/effect file names in this folder
        std::size_t folderTotal = 0; // as StorageRows
        std::size_t fileTotal = 0;
    };

    // Open `root` as `kind` and list it. For Casc, `root` is
    // the directory holding .build.info (or its Data subdir); for Mpq, the
    // archive file; for Folder, the directory to walk. Returns false and
    // fills `error` on failure.
    // @param progress Optional. Covers both halves of an open — the CASC
    //        open itself and the manifest walk that follows it. Also carries
    //        cancellation: a cancelled open leaves the browser closed.
    bool Open(const std::string& root, StorageKind kind, std::string* error,
              ProgressMonitor* progress = nullptr);

    // Open an explicit list of .mpq files as one merged tree.
    //
    // Same result as Open(dir, MpqSet) when the list happens to be every
    // archive in `dir`, and what a host with a user-ordered archive list uses
    // instead: there, the list decides what is in the browse, not what a
    // directory happens to hold - so an archive living somewhere else is
    // browsable and one the user removed from the order is not.
    //
    // Order does not matter here and is not remembered. An MPQ stores no mod
    // prefix, so a path present in two archives spells the same either way and
    // collapses to one entry; which COPY a reader gets is decided when it
    // reads, by the load order it walks. Pass the list in priority order
    // anyway - the reader that follows will want it, and a caller keeping two
    // orders straight is a caller with a bug.
    //
    // `root` is only what Root() reports back: the directory the list is
    // conceptually rooted at, for the host's own bookkeeping. Fails only when
    // not one archive could be read.
    bool OpenArchives(const std::string& root, const std::vector<std::string>& archiveFiles,
                      std::string* error);

    // Merge more archives into the tree of an already-open storage, and
    // returns how many entries that added.
    //
    // The CASC half of the same setting: a Reforged install owns its content
    // through CASC, and a mod ships an .mpq beside it that the CASC knows
    // nothing about. Opening the install and then adding the mod is how both
    // end up in one browse. A closed browser ignores the call; an archive that
    // will not open is skipped with a log line rather than failing the others.
    std::size_t AddArchives(const std::vector<std::string>& archiveFiles);

    // Show a list somebody else made: LoadStorageList's, or that of a storage
    // opened on another thread. A browser that already shows one keeps its place,
    // its filter and its boxes, so a newer list of the same storage can take over
    // under the user's hands. @p smart is the same files as Smart Explore sorts
    // them, or null when that is not known (yet); @p casc is kept open.
    void Show(StorageListPtr list, StorageViewPtr smart = nullptr,
              std::shared_ptr<const SharedCasc> casc = nullptr);
    void Close();

    // Listfile and TACT key list to open a CASC with. Only World of Warcraft
    // needs either — its root is id-keyed, so without a listfile a browse of it
    // is empty rather than merely unnamed — and passing the *same* paths the
    // rest of the process uses is what makes this share its storage instead of
    // opening a second copy (see casc_registry.h). Overwatch takes a listfile too
    // (ow_names.h). Set before Open.
    void SetCascKeys(std::string listfilePath, std::string tactKeyPath);

    // Which build to open from a CASC install that holds several — see
    // CascOpenKey::productCode — and for the same reason as the keys above:
    // another build is another storage. Empty (the default) is the first
    // active one, which is what a root nobody configured should get. Set
    // before Open.
    void SetCascProductCode(std::string code);

    // Open `path` as whatever ClassifyStorage says it is: a Reforged install
    // is CASC, a classic one is the directory of MPQs beside its (misleading)
    // .build.info, a file is a single archive, anything else is a folder.
    // Convenience for a dialog that just received a drop or a path from the
    // user, and the one call a host should make when "the Warcraft III
    // install" may be either generation.
    bool OpenAuto(const std::string& path, std::string* error);

    bool IsOpen() const {
        return list_ != nullptr;
    }
    StorageKind Kind() const {
        return list_ ? list_->info.kind : StorageKind::Casc;
    }
    const std::string& Root() const {
        return Info().root;
    }
    // Which game this storage holds, resolved once at Open. Neutral when the
    // storage is closed or its build-product string isn't one we know.
    ProductId Product() const {
        return Info().product;
    }
    // Heroes of the Storm rather than StarCraft II, for a storage whose
    // Product() is Sc2 — the two games share a ProductId because they share a
    // render profile, and are separate installs that share no paths at all.
    // Read off the build config, so a hand-picked install answers as a detected
    // one does. False for every other product.
    bool IsHeroes() const {
        return Info().heroes;
    }
    // Whether the open CASC storage actually read a listfile — asked of the
    // storage, not of SetCascKeys: an empty configured path can still resolve
    // to a discovered CSV inside the registry (see casc_registry.h), and a
    // host explaining an empty World of Warcraft tree must not blame a setting
    // the open no longer depends on. False for MPQ and folder opens.
    bool HasListfile() const {
        return Info().hasListfile;
    }

    // Narrow what is shown to @p types, within what the game ships: a picker,
    // whose caller already said which kind it wants, offers no other. Applies from
    // the next Open or Show.
    //
    // None (the default) means "everything the game ships", which is what a
    // general browser with a type row wants. A mask the game has none of is
    // ignored rather than obeyed: an empty tree is never the useful reading.
    void SetOpenTypes(BrowseType types) {
        openTypes_ = types;
    }
    BrowseType OpenTypes() const {
        return openTypes_;
    }

    // The types on offer — the open game's set narrowed by SetOpenTypes, and the
    // menu a host's checkboxes should show.
    BrowseType AvailableTypes() const {
        return available_;
    }
    // The subset currently listed. Defaults to DefaultEnabledTypes at Open -
    // AvailableTypes without the images.
    BrowseType EnabledTypes() const {
        return enabled_;
    }
    void SetEnabledTypes(BrowseType types);

    // Free-text filter: name_filter.h has the syntax. In Raw, Current() is
    // narrowed by the entries' own names, folders and files alike, and is not
    // recursive; TreeChildren matches whole paths. In Smart both do the latter.
    // "" (the default) shows everything.
    void SetFilter(std::string pattern);
    const std::string& Filter() const {
        return filter_;
    }

    // Current directory in display form ('\\'-separated, "" at the root).
    const std::string& CurrentPath() const {
        return currentPath_;
    }
    const std::vector<std::string>& Breadcrumb() const {
        return breadcrumb_;
    }
    const Listing& Current() const;

    void Descend(const std::string& folderName);
    void Ascend();
    void NavigateTo(const std::string& displayPath);

    // Original archive path (native ':' / '\\' separators) for a model file in
    // the current folder — what the content provider reads. Empty if unknown.
    std::string ChildPath(const std::string& fileName) const;

    // ---- Whole-tree browsing (a host that shows every level at once) ----
    //
    // Everything above is a folder at a time: one current directory, one
    // listing, a filter matched against entry NAMES. A tree shows all levels
    // together, where that filter rule reads wrong - a folder whose own name
    // misses the pattern is usually the only way to reach the files that hit
    // it. So here the filter is matched against each file's full display path,
    // and a folder is kept exactly when some file under it survived. That
    // prunes subtrees rather than levels, and it leaves the current folder,
    // the breadcrumb and Current() untouched: a host can drive both views off
    // one open browser.
    struct TreeListing {
        std::vector<std::string> folders; // subfolder display names to show
        std::vector<std::string> files;   // model/effect display names to show
    };

    // Children of @p displayPath ("" = the root) under the rule above.
    TreeListing TreeChildren(const std::string& displayPath) const;

    // Original archive path for @p fileName inside @p displayPath - ChildPath
    // for a folder that is not the current one.
    std::string ChildPathAt(const std::string& displayPath,
                            const std::string& fileName) const;

    // How many folders anywhere in the tree the filter (or ShowChangedOnly) left standing. A host
    // that wants to expand to the matches needs the count BEFORE it expands
    // anything: auto-expanding a pattern that matched half a World of Warcraft
    // install is not a search result, it is the tree again. 0 when no filter is
    // set - nothing was pruned, so there is nothing to count.
    std::size_t TreeVisibleFolderCount() const;

    // Files anywhere in the tree the filter left standing. 0 when no filter is
    // set, for the same reason.
    std::size_t TreeMatchCount() const;

    // ---- The same by id, for a host that draws many rows ----
    //
    // Folder and item ids are into View(), and last until Revision() changes: by
    // another list, another look, filter, box or folder.

    const StorageListPtr& List() const {
        return list_;
    }
    /// @brief The folders shown. Only while open.
    const StorageView& View() const {
        return look_ == StorageLook::Smart ? *smart_ : list_->raw;
    }
    u64 Revision() const {
        return revision_;
    }

    /// @brief Whether the open storage has a Smart look.
    bool HasSmart() const {
        return smart_ != nullptr;
    }
    /// @brief Smart when it is asked for and there is one. The wish outlasts the
    ///        storage: a Smart view that comes later is shown when it does.
    StorageLook Look() const {
        return look_;
    }
    void SetLook(StorageLook look);
    void ShowPlaceholders(bool show);
    bool ShowsPlaceholders() const {
        return placeholders_;
    }

    /// @brief Only what is new or changed since the build before this one, over
    ///        the whole storage and in either look. Outlasts neither the storage
    ///        nor a list that says of no file that it is.
    void ShowChangedOnly(bool only);
    bool ShowsChangedOnly() const {
        return changedOnly_;
    }
    /// @brief Whether the list knows any such file.
    bool HasChanges() const {
        return hasChanges_;
    }
    /// @brief Whether the filter box or ShowChangedOnly leaves something out.
    bool Narrowed() const {
        return changedOnly_ || !terms_.Empty();
    }

    /// @brief The folder CurrentPath names; kNoIndex when this storage has none.
    u32 CurrentFolder() const {
        return current_;
    }
    void GoTo(u32 folder);
    /// @brief What the current folder shows, as Current() has it in names.
    const StorageRows& CurrentRows() const;
    /// @brief What @p folder shows, as TreeChildren has it.
    StorageRows TreeRows(u32 folder) const;
    /// @brief How many files show in @p folder and below. Smart only, and under a
    ///        filter.
    u32 Below(u32 folder) const;
    /// @brief The item of the shown view that stands for @p file, on its own or
    ///        as a variant; kNoIndex when none does.
    /// @param folder A file can be in several: the item in this one, if any is.
    u32 ItemOfFile(u32 file, u32 folder = kNoIndex) const;

private:
    const StorageInfo& Info() const;
    bool Finish(StorageListPtr list, std::string* error, const std::string& err);
    const StorageSieve& Sieve() const;
    void Changed();
    void SetPath(std::string_view path);
    u32 FolderAt(const std::string& displayPath) const;

    StorageListPtr list_;
    StorageViewPtr smart_;
    // Kept open for whoever reads what is picked here. Shared with every scene
    // reading the same install — see casc_registry.h.
    std::shared_ptr<const SharedCasc> casc_;
    StorageLook look_ = StorageLook::Raw, wanted_ = StorageLook::Raw;
    bool placeholders_ = false, changedOnly_ = false, hasChanges_ = false;
    BrowseType available_ = BrowseType::None;
    BrowseType enabled_ = BrowseType::None;
    BrowseType openTypes_ = BrowseType::None; // see SetOpenTypes
    std::string filter_;
    NameFilter terms_; // of filter_
    std::string listfilePath_;
    std::string tactKeyPath_;
    std::string cascProductCode_;

    std::string currentPath_; // display form, '\\'-separated
    std::string otherPath_;   // where the look that is not shown was left
    std::vector<std::string> breadcrumb_;
    u32 current_ = 0;
    u64 revision_ = 0;

    // Worked out when first asked for: a host sets a filter on every keystroke.
    mutable StorageSieve sieve_;
    mutable u64 sieveAt_ = ~0ull;
    mutable StorageRows rows_;
    mutable u64 rowsAt_ = ~0ull;
    mutable Listing listing_;
    mutable u64 listingAt_ = ~0ull;
    mutable std::vector<u32> itemOfFile_; // of the smart view
};

} // namespace whiteout::flakes::io

#pragma once

// StorageList — what a storage holds that is worth browsing, as flat tables.
//
// An install lists up to a million files, and a tree of maps over them took
// seconds to make and 300 MB to keep. So there is one block of text, one row for
// each file and one for each folder. The files of a folder lie together, sorted
// by name, and so do the folders in a folder: a folder is a range of each.
//
// The same shape carries another arrangement of the same files (StorageView): the
// folders a storage has, and those Smart Explore sorts its files into, are two
// sets of folders over one list.
//
// A list never changes once it is made. Whoever shows one holds a pointer to it
// and takes another when there is a newer one, so no reader needs a lock.

#include "io/browse_type.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {

// Where a list's entries come from.
enum class StorageKind : u32 {
    Casc,   // an installed game's CASC storage
    Mpq,    // a single .mpq / .w3x / .w3m archive
    Folder, // a directory on disk, walked recursively
    // Every .mpq in one directory, merged into a single tree — a pre-Reforged
    // Warcraft III install, whose content is split across War3.mpq /
    // War3x.mpq / War3xlocal.mpq / War3Patch.mpq and is only whole when all
    // four are read together. `root` is the directory, not an archive.
    MpqSet,
};

/// No file, no folder, no row.
inline constexpr u32 kNoIndex = 0xFFFFFFFFu;

/// What a file is since the build before this one.
enum class StorageChange : u32 { None, New, Changed };

/// One file. 20 bytes: a World of Warcraft install has a million of them.
struct StorageFile {
    u32 keyLow = 0; ///< The first 8 bytes of its content key; 0 from a storage without them.
    u32 keyHigh = 0;
    u32 name = 0;        ///< As shown: into StorageList::text.
    u32 archiveName = 0; ///< As stored, without its folder: `name` when that is the same.
    u32 packed = 0;      ///< Archive folder, type, change, and whether it names its mod.

    u64 Key() const {
        return static_cast<u64>(keyHigh) << 32 | keyLow;
    }
    u32 ArchiveFolder() const {
        return packed & 0xFFFFFFu;
    }
    BrowseType Type() const {
        return static_cast<BrowseType>(1u << (packed >> 24 & 31u));
    }
    StorageChange Change() const {
        return static_cast<StorageChange>(packed >> 29 & 3u);
    }
    /// The stored path identifies the file rather than merely reaching it
    /// (StorageListBuilder::Add).
    bool Authoritative() const {
        return packed >> 31 != 0;
    }
};
static_assert(sizeof(StorageFile) == 20);

/// One folder of a view.
struct StorageFolder {
    enum Flags : u32 {
        kMade = 1u << 0,         ///< Made from names: the storage has no such folder.
        kPlaceholders = 1u << 1, ///< Of files hidden until they are asked for.
        kUnit = 1u << 2,         ///< Of one thing in its looks: the first row is a picture of it all.
    };
    u32 name = 0; ///< Into StorageView::text.
    u32 parent = 0;
    u32 firstFolder = 0, folderCount = 0;
    u32 firstItem = 0, itemCount = 0;
    BrowseType types = BrowseType::None; ///< Of every file here and below.
    u32 flags = 0;
};
static_assert(sizeof(StorageFolder) == 32);

struct StorageList;

/// Folders over a list's files. Folder 0 is the root, and a folder comes after
/// its parent. An item is one row: a file, or several that are one thing.
struct StorageView {
    /// One of the files an item stands for, under its own name.
    struct Variant {
        u32 file = 0;
        u32 title = 0; ///< 0 for the file's name.
    };

    std::vector<char> text{'\0'}; ///< NUL-ended strings; 0 is the empty one.
    std::vector<StorageFolder> folders;
    /// The file of each item. Empty: item i is file i.
    std::vector<u32> itemFile;
    /// What an item is called, 0 for its file's name. Empty: no item has one.
    std::vector<u32> itemTitle;
    /// A short mark beside the name (the mods a file is in). Empty as above.
    std::vector<u32> itemNote;
    /// The line an item stands under in its folder: items of one heading lie
    /// together. Empty as above.
    std::vector<u32> itemHeading;
    /// What else finds an item, a line each: names its files go by elsewhere in
    /// the game. Never shown. Empty as above.
    std::vector<u32> itemWords;
    /// Item i stands for variants [variantStart[i], variantStart[i + 1]); empty
    /// range for the most. Empty as above.
    std::vector<u32> variantStart;
    std::vector<Variant> variants;
    /// What a variant opens instead of its file, 0 for the file: the path of a Diablo
    /// IV character and, after a line end, the outfit it wears. Empty as above.
    std::vector<u32> variantDressed;

    std::string_view Text(u32 at) const {
        return text.data() + at;
    }
    std::string_view FolderName(u32 folder) const {
        return Text(folders[folder].name);
    }
    u32 FileOf(u32 item) const {
        return itemFile.empty() ? item : itemFile[item];
    }
    usize ItemCount(const StorageList& list) const;
    std::string_view Title(u32 item) const {
        return itemTitle.empty() ? std::string_view() : Text(itemTitle[item]);
    }
    std::string_view Note(u32 item) const {
        return itemNote.empty() ? std::string_view() : Text(itemNote[item]);
    }
    std::string_view Heading(u32 item) const {
        return itemHeading.empty() ? std::string_view() : Text(itemHeading[item]);
    }
    u32 VariantCount(u32 item) const {
        return variantStart.empty() ? 0 : variantStart[item + 1] - variantStart[item];
    }
    std::string_view Dressed(u32 variant) const {
        return variant < variantDressed.size() ? Text(variantDressed[variant]) : std::string_view();
    }
    /// The name an item is shown and sorted by.
    std::string_view ShownName(const StorageList& list, u32 item) const;

    /// @brief The folder an item is in.
    u32 FolderOfItem(u32 item) const;
    /// @brief `units\human\footman`; empty for the root.
    std::string PathOf(u32 folder) const;
    /// @brief The folder of a path as PathOf gives it, in any case and with
    ///        either separator; kNoIndex when there is none.
    u32 FindFolder(std::string_view path) const;
    u32 FindFolderIn(u32 parent, std::string_view name) const;
};

/// What the storage is, beside its files.
struct StorageInfo {
    StorageKind kind = StorageKind::Casc;
    ProductId product = ProductId::Neutral;
    bool heroes = false;      ///< Heroes of the Storm, whose product is Sc2.
    bool hasListfile = false; ///< A CASC that took its names from one.
    std::string root;
    std::string build; ///< What `.build.info` calls it; empty when nothing does.
    std::string since; ///< The build StorageChange compares with.
};

/// One of the builds a list is joined of (storage_join.h).
struct StorageBuild {
    std::string product;        ///< CascOpenKey::productCode.
    std::string name;           ///< The folder its files are in; empty for the build at the root.
    u32 firstArchiveFolder = 0; ///< Its own are those up to the next build's.
};

struct StorageList {
    StorageInfo info;
    std::vector<char> text{'\0'};
    /// Archive paths up to and with the last separator: text offsets.
    std::vector<u32> archiveFolders;
    std::vector<StorageFile> files; ///< By folder of `raw`, then by name.
    /// The folders the storage has; its item i is file i.
    StorageView raw;
    /// What the storage knows each file by where its name is people's work, and
    /// changes with theirs: World of Warcraft's and Overwatch's. Empty for the rest.
    std::vector<u64> ids;
    /// A bit for every id the storage has, named or not, and for those it had as of
    /// `info.since`. World of Warcraft's only: what has no name yet is not listed.
    std::vector<u64> present, presentBefore;
    /// Of all the above but `info`: two lists with one hash hold the same.
    u64 hash = 0;
    /// The builds of the install its files are of, that of the root first. Empty for
    /// a list of one build alone.
    std::vector<StorageBuild> builds;

    std::string_view Text(u32 at) const {
        return text.data() + at;
    }
    std::string_view Name(u32 file) const {
        return Text(files[file].name);
    }
    std::string_view ArchiveName(u32 file) const {
        return Text(files[file].archiveName);
    }
    /// @brief The path a content provider reads @p file by, one of its build's.
    std::string ArchivePath(u32 file) const;
    /// @brief Which of `builds` @p file is of; 0 without any.
    u32 BuildOf(u32 file) const;
    /// @brief The same of a path in either look; and the path without its build's folder.
    u32 BuildOfPath(std::string_view path) const;
    std::string_view PathInBuild(std::string_view path) const;
    /// @brief Where @p file is in `raw`: its identity in any view.
    std::string PathOf(u32 file) const;
    /// @brief The file of such a path, or kNoIndex.
    u32 Find(std::string_view path) const;
    /// @brief The file with that id, whatever its path; by the path where @p id is 0.
    u32 Find(std::string_view path, u64 id) const;
    u32 FindIn(u32 folder, std::string_view name) const;
    u64 IdOf(u32 file) const {
        return ids.empty() ? 0 : ids[file];
    }
    /// @brief The file that is @p file of @p other, another list of this storage,
    ///        whatever it is called there; or kNoIndex.
    u32 FindSame(const StorageList& other, u32 file) const;

    /// @brief Work `hash` out again.
    u64 ComputeHash() const;
};

using StorageListPtr = std::shared_ptr<const StorageList>;
using StorageViewPtr = std::shared_ptr<const StorageView>;

/// Collects a storage's files in any order and makes the list of them.
class StorageListBuilder {
public:
    StorageListBuilder();
    /// Starts with what @p base holds, for a storage with more laid over it.
    explicit StorageListBuilder(const StorageList& base);

    /// @brief The folder shown as @p path, made when new; and the archive folder
    ///        spelled @p path, with its last separator.
    u32 Folder(std::string_view path);
    u32 ArchiveFolder(std::string_view path);

    /// @brief One file: what a provider reads it by, and where the user finds it.
    /// @param authoritative This spelling is the one to keep when the storage
    ///        names the same file twice. Warcraft III's does, once through its
    ///        mod chain and once bare, and only the first says which mod the
    ///        bytes come from. Such an entry replaces one that is not, never the
    ///        reverse; between two of equal standing the first added stays.
    /// @param id See StorageList::ids; 0 for a file its path is enough for.
    void Add(u32 folder, std::string_view name, u32 archiveFolder, std::string_view archiveName,
             BrowseType type, bool authoritative, u64 key = 0, u64 id = 0);
    void Add(std::string_view archivePath, std::string_view shownPath, BrowseType type,
             bool authoritative, u64 key = 0, u64 id = 0);
    /// @brief The storage has a file of this id, whether or not it is added
    ///        (StorageList::present).
    void AddPresent(u64 id);

    usize Count() const {
        return rows_.size();
    }

    /// @brief The list of everything added.
    /// @param before The list of this storage kept from last time, or null: what
    ///        StorageFile::Change is told from.
    StorageListPtr Finish(StorageInfo info, const StorageList* before = nullptr);

private:
    struct Row {
        StorageFile file;
        u32 folder = 0;
        u64 id = 0;
    };
    struct Made {
        u32 name = 0;
        u32 parent = 0;
    };
    u32 Put(std::string_view s);

    std::vector<char> text_{'\0'};
    std::vector<Row> rows_;
    std::vector<Made> folders_{Made{}};
    std::unordered_map<u64, u32> folderAt_; ///< By parent and name.
    std::vector<u32> archiveFolders_;
    std::unordered_map<std::string, u32> archiveFolderAt_;
    std::vector<u64> present_;
};

/// @brief Compares two names as every storage here sorts them: without case.
///        Below 0, 0 or above 0.
int CompareNames(std::string_view a, std::string_view b);

/// @brief A quick 64-bit hash of @p size bytes, going on from @p hash.
u64 HashBytes(const void* bytes, usize size, u64 hash = 0xCBF29CE484222325ull);

} // namespace whiteout::flakes::io

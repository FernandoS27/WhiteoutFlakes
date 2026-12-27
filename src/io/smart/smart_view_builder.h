#pragma once

// Puts a list's files into other folders than the storage has, and makes the
// view of them: finds or makes folders, lets several files share a row, lifts
// lone files out of folders of their own, and cuts up what is too long to look
// through (name_folders.h).

#include "io/smart/smart_words.h"
#include "io/storage_list.h"

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {

class SmartViewBuilder {
public:
    // Where a folder comes among its neighbours: those of a lower rank first, and
    // by name within one.
    static constexpr u32 kByName = 1000;
    static constexpr u32 kLast = 2000;

    /// @p list and @p words have to outlive the builder.
    SmartViewBuilder(const StorageList& list, const SmartWords& words);

    /// @brief The folder @p name in @p parent, made when new. 0 is the root.
    u32 Folder(u32 parent, std::string_view name, u32 rank = kByName);
    u32 Folder(u32 parent, SmartWord word, u32 rank = kByName) {
        return Folder(parent, words_[word], rank);
    }
    /// @brief The same for a path of them.
    u32 Folders(u32 parent, std::string_view path);
    /// @brief Set StorageFolder flags.
    void Mark(u32 folder, u32 flags) {
        folders_[folder].flags |= flags;
    }
    /// @brief Never lift the one file of @p folder out of it.
    void Keep(u32 folder) {
        folders_[folder].keep = true;
    }

    /// @brief A row in @p folder, with no files yet.
    /// @param title What it is called; empty for its first file's name.
    /// @param note A mark beside the name.
    /// @param rank Where it comes among the rows, as for folders.
    u32 Row(u32 folder, std::string_view title = {}, std::string_view note = {}, u32 rank = kByName);
    /// @brief The row in @p folder for files called @p name: the same one for the
    ///        same name.
    u32 RowNamed(u32 folder, std::string_view name);
    /// @brief One more file for @p row. The first is the one the row opens; under
    ///        several, each is a variant called @p title, or by its own name.
    /// @param dressed What it opens instead of @p file (StorageView::variantDressed).
    void Put(u32 row, u32 file, std::string_view title = {}, std::string_view dressed = {});
    /// @brief A row of one file.
    void Add(u32 folder, u32 file, std::string_view title = {}, std::string_view note = {}) {
        Put(Row(folder, title, note), file);
    }
    /// @brief Cut @p row's folder up as if the row were called @p name.
    void SortAs(u32 row, std::string_view name) {
        items_[row].sortAs = Text(name);
    }
    /// @brief Put @p row under the line @p heading. All rows of a folder have one or
    ///        none has, and those of one share a rank.
    void SetHeading(u32 row, std::string_view heading) {
        items_[row].heading = Text(heading);
    }
    /// @brief Let the filter find @p row by @p words too, a line each.
    void SetWords(u32 row, std::string_view words) {
        items_[row].words = Text(words);
    }
    /// @brief Make each row's note of what its variants are called.
    void NoteVariants();

    /// @brief The view of it all.
    /// @param lift Whether to lift lone files.
    StorageViewPtr Finish(bool lift);

private:
    struct FolderRow {
        u32 name = 0;
        u32 parent = 0;
        u32 rank = kByName;
        u32 flags = 0;
        bool keep = false;
    };
    struct ItemRow {
        u32 folder = 0;
        u32 title = 0;
        u32 note = 0;
        u32 heading = 0;
        u32 words = 0;
        u32 rank = kByName;
        u32 sortAs = 0; ///< Empty for its own name.
        u32 first = kNoIndex, last = kNoIndex; ///< Into puts_.
    };
    struct PutRow {
        u32 file = 0;
        u32 title = 0;
        u32 dressed = 0;
        u32 next = kNoIndex;
    };
    /// What is in each folder: ranges of rows, by folder.
    struct Contents {
        std::vector<u32> folderStart, folders, itemStart, items;
    };

    u32 Text(std::string_view s); ///< Each string once.
    std::string_view View(u32 at) const {
        return view_->text.data() + at;
    }
    std::string_view ShownName(const ItemRow& item) const;
    bool Drawable(const ItemRow& item) const;
    Contents Sorted() const;
    void Lift();
    void PartTextures();
    void SplitLong();
    void Emit();

    const StorageList& list_;
    const SmartWords& words_;
    std::shared_ptr<StorageView> view_ = std::make_shared<StorageView>();
    std::vector<FolderRow> folders_{FolderRow{}};
    std::vector<ItemRow> items_;
    std::vector<PutRow> puts_;
    std::unordered_map<u64, u32> folderAt_, itemAt_;
    std::unordered_map<std::string, u32> textAt_;
};

} // namespace whiteout::flakes::io

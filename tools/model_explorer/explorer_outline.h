#pragma once

// The rows of the tree view: the folders that are open, flattened. A row is an
// id into the shown view, 12 bytes, and what it says is looked up when it is
// drawn, so an outline of a million files is built in milliseconds and has no
// limit.
//
// What is open is remembered by path, for each look on its own: ids last only as
// long as the list they are of, and a newer list of the same storage leaves the
// folders the user opened open.

#include "io/storage_browser.h"

#include <set>
#include <string>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::tools {

struct OutlineRow {
    enum class Kind : u8 { Folder, Heading, Item, Variant };
    u32 id = 0;   // folder, item (of a heading: the first below it), or index into StorageView::variants
    u32 item = 0; // of a variant: the item it belongs to
    u16 depth = 0;
    Kind kind = Kind::Folder;
    bool open = false; // a folder, or an item whose variants are listed
};
static_assert(sizeof(OutlineRow) == 12);

class ExplorerOutline {
public:
    // Bring the rows up to what @p browser shows; true when they changed.
    //
    // A filter that leaves few folders opens them all: an outline that hid its
    // own matches behind closed folders would be a search that shows nothing.
    // One that leaves more (one letter over World of Warcraft matches most of
    // it) only prunes, and the user's own folders stay open.
    bool Update(const io::StorageBrowser& browser);
    const std::vector<OutlineRow>& Rows() const {
        return rows_;
    }
    // The filter, and not the user, says what is open.
    bool OpenedByFilter() const {
        return byFilter_;
    }

    // Open or close a row: a folder, or an item with variants.
    void Toggle(const io::StorageBrowser& browser, const OutlineRow& row);
    // Open the folder @p folder of the shown view and every one above it.
    void OpenTo(const io::StorageBrowser& browser, u32 folder);
    // Another storage: nothing is open.
    void Clear();

    // The row of an item or folder of the shown view; rows_.size() when it is
    // not listed.
    std::size_t Find(OutlineRow::Kind kind, u32 id) const;
    // The row of the folder @p row is in; @p row itself at the top.
    std::size_t ParentOf(std::size_t row) const;

    // Folders a filter may leave and still open them all.
    static constexpr std::size_t kOpenAllMax = 400;

private:
    void Append(const io::StorageBrowser& browser, u32 folder, u16 depth);
    std::set<std::string>& OpenPaths(const io::StorageBrowser& browser) {
        return open_[browser.Look() == io::StorageLook::Smart ? 1 : 0];
    }

    std::vector<OutlineRow> rows_;
    std::set<std::string> open_[2]; // lower-case folder paths, and `*folder*file` of an item
    // The same as ids, of the revision the rows are of.
    std::unordered_set<u32> openFolders_, openItems_;
    u64 revision_ = ~0ull;
    bool dirty_ = true;
    bool byFilter_ = false;
};

} // namespace whiteout::flakes::tools

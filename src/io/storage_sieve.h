#pragma once

// Which rows of a view show under the ticked types and the filter box, over the
// whole storage at once: a million names in a few milliseconds, so that the
// outline can prune to what matches as soon as the typing stops.

#include "io/name_filter.h"
#include "io/storage_list.h"

#include <vector>

namespace whiteout::flakes::io {

class StorageSieve {
public:
    struct Ask {
        BrowseType types = BrowseType::None;
        const NameFilter* filter = nullptr;
        bool placeholders = false; ///< Show the folders of placeholders.
        bool changed = false;      ///< Only files that are new or changed since the last build.
        bool counts = false;       ///< Count the rows of every folder though nothing is filtered.
    };

    /// @brief Work out what shows of @p view. The filter is matched against an
    ///        item's whole path, its names and those of its variants, so a
    ///        folder stays exactly when something under it does.
    void Run(const StorageList& list, const StorageView& view, const Ask& ask);

    bool ShowsItem(const StorageList& list, const StorageView& view, u32 item) const {
        return Any(list.files[view.FileOf(item)].Type() & types_) &&
               (shown_.empty() || (shown_[item >> 6] >> (item & 63) & 1) != 0);
    }
    bool ShowsFolder(const StorageView& view, u32 folder) const {
        if (!below_.empty())
            return below_[folder] != 0;
        const StorageFolder& f = view.folders[folder];
        return Any(f.types & types_) && (placeholders_ || (f.flags & StorageFolder::kPlaceholders) == 0);
    }
    /// @brief The rows that show in @p folder and below; 0 when Ask::counts was
    ///        not set and nothing is filtered.
    u32 Below(u32 folder) const {
        return below_.empty() ? 0 : below_[folder];
    }
    /// @brief Under a filter or Ask::changed, how many items it left, and how many folders but
    ///        the root. 0 without one.
    usize Matches() const {
        return matches_;
    }
    usize Folders() const {
        return folders_;
    }

private:
    BrowseType types_ = BrowseType::None;
    bool placeholders_ = false;
    std::vector<u64> shown_; ///< A bit an item; empty when nothing is filtered.
    std::vector<u32> below_;
    usize matches_ = 0;
    usize folders_ = 0;
};

} // namespace whiteout::flakes::io

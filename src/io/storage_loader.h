#pragma once

// Opens a storage in the background and hands over what there is to show as soon
// as there is something: the list kept from last time (storage_keep.h), then the
// storage's own, then Smart Explore's folders as they are worked out.

#include "io/progress.h"
#include "io/smart/smart_words.h"
#include "io/storage_open.h"

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes::io {

class LoadTaskRunner;

struct StorageLoadRequest {
    /// Another build of the same install to show with it (storage_join.h).
    struct Build {
        std::string product; ///< CascOpenKey::productCode.
        std::string name;    ///< The folder it gets.
    };

    StorageRequest storage;
    std::vector<Build> builds;
    bool own = true;    ///< Show the build `storage` names; if not, `builds` alone.
    bool whole = false; ///< Nothing is shown until all of it is there.
    bool smart = false; ///< Make Smart Explore's folders too, where there are any.
    SmartWords words;   ///< For those.
};

/// What there is to show so far. A later one takes the place of an earlier one.
struct StorageContents {
    StorageListPtr list;
    StorageViewPtr smart;
    /// The storage, once it is open: before that the list is last time's, and
    /// nothing can be read. Always null for one that is no CASC.
    std::shared_ptr<const SharedCasc> casc;
    /// The same of every build of `list` that has a folder, in the list's order. Those
    /// are shown once they are open, all at once.
    std::vector<std::shared_ptr<const SharedCasc>> buildCascs;
    std::vector<std::string> failed; ///< The names of builds that did not open.
    bool opened = false;
    /// The list is the opened storage's own, not last time's: every file in it is
    /// there to be read.
    bool checked = false;
    bool complete = false; ///< Nothing more comes.
};

/// @brief The whole load, on the calling thread. @p show is called each time
///        there is more. False with @p error said when the storage does not open.
bool LoadStorage(const StorageLoadRequest& request, const std::function<void(StorageContents)>& show,
                 std::string& error, ProgressMonitor* progress = nullptr);

class StorageLoader {
public:
    StorageLoader();
    ~StorageLoader();

    /// @brief Load @p request; whatever is still loading is given up.
    void Start(StorageLoadRequest request);
    void Cancel();

    bool Busy() const;
    ProgressSnapshot Progress() const;
    /// @brief The newest contents, once each.
    std::optional<StorageContents> Take();
    /// @brief Why the last load failed, once.
    std::optional<std::string> TakeError();

private:
    // Shared with the task, which may outlast its request's welcome.
    struct Mailbox {
        std::mutex mutex;
        u64 turn = 0; ///< Of the newest request: an older one's word is not taken.
        bool busy = false;
        std::optional<StorageContents> contents;
        std::optional<std::string> error;
    };
    std::shared_ptr<Mailbox> box_ = std::make_shared<Mailbox>();
    std::unique_ptr<LoadTaskRunner> tasks_; ///< Made on the first Start.
};

} // namespace whiteout::flakes::io

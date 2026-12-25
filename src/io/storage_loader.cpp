#include "io/storage_loader.h"

#include "io/load_task.h"
#include "io/smart/smart_view.h"
#include "io/storage_keep.h"

namespace whiteout::flakes::io {

namespace {

/// The folders Smart Explore gives @p list, from what it kept, from the game, or
/// from the names. @p show gets those of the names while the game is read.
StorageViewPtr MakeSmart(const StorageListPtr& list, const std::shared_ptr<const SharedCasc>& casc,
                         const StorageLoadRequest& request, const StorageKeepPaths& keep, bool showEarly,
                         const std::function<void(StorageViewPtr)>& show, ProgressMonitor& progress) {
    const std::string stamp = SmartViewStamp(request.words);
    if (StorageViewPtr kept = keep.smart.empty() ? nullptr : LoadStorageView(keep.smart, list->hash, stamp))
        return kept;
    StorageViewPtr view;
    if (SmartReadsGame(list->info) && casc) {
        if (showEarly)
            show(view = SmartViewByName(*list, request.words));
        // Of the files, whatever the words.
        constexpr std::string_view kFactsStamp = "1";
        std::vector<u8> facts = keep.facts.empty() ? std::vector<u8>{} : LoadStorageFacts(keep.facts, kFactsStamp);
        const u64 had = HashBytes(facts.data(), facts.size());
        StorageViewPtr game = SmartViewOfGame(*list, *casc, request.words, facts, &progress);
        if (progress.Cancelled())
            return view;
        if (!game)
            return view ? view : SmartViewByName(*list, request.words);
        view = std::move(game);
        if (!keep.facts.empty() && !facts.empty() && HashBytes(facts.data(), facts.size()) != had)
            KeepStorageFacts(keep.facts, facts, kFactsStamp);
    } else {
        view = SmartViewByName(*list, request.words);
    }
    if (view && !keep.smart.empty())
        KeepStorageView(keep.smart, *view, list->hash, stamp);
    return view;
}

} // namespace

bool LoadStorage(const StorageLoadRequest& request, const std::function<void(StorageContents)>& show,
                 std::string& error, ProgressMonitor* progress) {
    ProgressMonitor inert;
    ProgressMonitor& m = progress ? *progress : inert;
    StorageRequest storage = request.storage;
    const StorageKind kind = storage.kind.value_or(ClassifyStorage(storage.root));
    m.Begin("Opening storage", 20);

    StorageContents now;
    if (kind != StorageKind::Casc) {
        now.list = ListFiles(storage, kind, error);
        if (!now.list)
            return false;
        if (request.smart)
            now.smart = SmartViewByName(*now.list, request.words);
        now.opened = now.checked = now.complete = true;
        show(now);
        return true;
    }

    const StorageKeepPaths keep = StorageKeepPathsOf(storage.root, storage.productCode);
    const StorageListPtr kept = keep.list.empty() ? nullptr : ShareStorageList(LoadStorageList(keep.list));
    if (kept) {
        now.list = kept;
        // Last time's words are better than none until these are made.
        if (request.smart) {
            now.smart = LoadStorageView(keep.smart, kept->hash, SmartViewStamp(request.words));
            if (!now.smart)
                now.smart = SmartViewByName(*kept, request.words);
        }
        show(now);
    }

    {
        ProgressMonitor step = m.Split(12);
        now.casc = OpenStorageCasc(storage, error, &step);
    }
    if (!now.casc)
        return false;
    StorageListPtr list;
    {
        ProgressMonitor step = m.Split(3);
        list = ListCasc(now.casc, storage, kept.get(), &step);
    }
    if (!list) {
        error = "Open cancelled";
        return false;
    }
    const bool same = kept && list->hash == kept->hash;
    now.opened = true;
    if (!same && !keep.list.empty())
        KeepStorageList(keep.list, *list);
    if (!request.smart || !HasSmartView(list->info)) {
        now.list = std::move(list);
        now.smart = nullptr;
        now.checked = now.complete = true;
        show(now);
        return true;
    }
    now.checked = same;
    if (kept)
        // What is shown already can be opened now; it stays until its folders and
        // the new files' can change places in one go.
        show(now);
    ProgressMonitor step = m.Split(5);
    step.Begin("Sorting models", 1);
    StorageContents next = now;
    next.list = list;
    next.checked = true;
    next.smart = MakeSmart(
        list, now.casc, request, keep, !kept,
        [&](StorageViewPtr early) {
            next.smart = std::move(early);
            show(next);
        },
        step);
    if (step.Cancelled())
        return true;
    next.complete = true;
    show(next);
    return true;
}

StorageLoader::StorageLoader() = default;

StorageLoader::~StorageLoader() {
    Cancel();
}

void StorageLoader::Cancel() {
    std::lock_guard lock(box_->mutex);
    ++box_->turn;
    box_->busy = false;
    box_->contents.reset();
    box_->error.reset();
    if (tasks_)
        tasks_->RequestCancel();
}

void StorageLoader::Start(StorageLoadRequest request) {
    Cancel();
    if (!tasks_)
        tasks_ = std::make_unique<LoadTaskRunner>();
    u64 turn = 0;
    {
        std::lock_guard lock(box_->mutex);
        turn = box_->turn;
        box_->busy = true;
    }
    const std::string title = "Opening " + request.storage.root;
    tasks_->Run(
        title,
        [box = box_, turn, request = std::move(request)](ProgressMonitor& progress) {
            const auto ours = [&] { return box->turn == turn; };
            {
                std::lock_guard lock(box->mutex);
                if (!ours())
                    return TaskResult::Ok();
            }
            std::string error;
            const bool ok = LoadStorage(
                request,
                [&](StorageContents contents) {
                    std::lock_guard lock(box->mutex);
                    if (ours())
                        box->contents = std::move(contents);
                },
                error, &progress);
            std::lock_guard lock(box->mutex);
            if (ours()) {
                box->busy = false;
                if (!ok)
                    box->error = error.empty() ? "open failed" : error;
            }
            return TaskResult::Ok();
        },
        {}, /*cancellable=*/true, /*modal=*/false);
}

bool StorageLoader::Busy() const {
    std::lock_guard lock(box_->mutex);
    return box_->busy;
}

ProgressSnapshot StorageLoader::Progress() const {
    return tasks_ ? tasks_->Poll() : ProgressSnapshot{};
}

std::optional<StorageContents> StorageLoader::Take() {
    std::lock_guard lock(box_->mutex);
    return std::exchange(box_->contents, std::nullopt);
}

std::optional<std::string> StorageLoader::TakeError() {
    std::lock_guard lock(box_->mutex);
    return std::exchange(box_->error, std::nullopt);
}

} // namespace whiteout::flakes::io

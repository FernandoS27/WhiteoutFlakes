#include "io/storage_browser.h"

#include "io/progress.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <filesystem>
#include <system_error>

namespace whiteout::flakes::io {

namespace {

void SplitSegments(std::string_view path, std::vector<std::string>& out) {
    out.clear();
    for (usize from = 0; from < path.size();) {
        const usize to = std::min(path.find_first_of("\\/", from), path.size());
        if (to > from)
            out.emplace_back(path.substr(from, to - from));
        from = to + 1;
    }
}

std::string JoinSegments(const std::vector<std::string>& segs) {
    std::string out;
    for (const auto& s : segs) {
        if (!out.empty())
            out.push_back('\\');
        out += s;
    }
    return out;
}

} // namespace

const StorageInfo& StorageBrowser::Info() const {
    static const StorageInfo none;
    return list_ ? list_->info : none;
}

void StorageBrowser::Changed() {
    ++revision_;
}

void StorageBrowser::Close() {
    list_.reset();
    smart_.reset();
    casc_.reset();
    look_ = StorageLook::Raw;
    itemOfFile_.clear();
    available_ = enabled_ = BrowseType::None;
    currentPath_.clear();
    otherPath_.clear();
    breadcrumb_.clear();
    current_ = 0;
    changedOnly_ = hasChanges_ = false;
    Changed();
}

void StorageBrowser::Show(StorageListPtr list, StorageViewPtr smart, std::shared_ptr<const SharedCasc> casc) {
    if (!list) {
        Close();
        return;
    }
    const bool fresh = !list_;
    const BrowseType all = BrowseTypesFor(list->info.product);
    // A mask naming nothing this game has is a host asking for a type that was
    // never on offer here — a texture picker pointed at a product with no
    // images, say. Falling back to the full set says "not narrowed" rather
    // than handing back an empty tree that reads as an empty install.
    const BrowseType offered = Any(all & openTypes_) ? all & openTypes_ : all;
    if (fresh || offered != available_)
        // Everything the game offers except its images, until the host says
        // otherwise (DefaultEnabledTypes).
        enabled_ = DefaultEnabledTypes(offered);
    available_ = offered;
    list_ = std::move(list);
    smart_ = std::move(smart);
    if (casc || fresh)
        casc_ = std::move(casc);
    itemOfFile_.clear();
    hasChanges_ = std::any_of(list_->files.begin(), list_->files.end(),
                              [](const StorageFile& f) { return f.Change() != StorageChange::None; });
    changedOnly_ = changedOnly_ && hasChanges_;
    const StorageLook look = smart_ ? wanted_ : StorageLook::Raw;
    if (look != look_) {
        look_ = look;
        std::swap(currentPath_, otherPath_);
    }
    SetPath(currentPath_);
    // A newer list may no longer have the folder the user is in; the one above
    // it is the nearest thing to staying put.
    while (!fresh && current_ == kNoIndex)
        Ascend();
}

void StorageBrowser::SetLook(StorageLook look) {
    wanted_ = look;
    if (look == look_ || !smart_)
        return;
    look_ = look;
    std::swap(currentPath_, otherPath_);
    SetPath(currentPath_);
    if (current_ == kNoIndex)
        SetPath({});
}

void StorageBrowser::ShowPlaceholders(bool show) {
    if (placeholders_ == show)
        return;
    placeholders_ = show;
    Changed();
}

void StorageBrowser::ShowChangedOnly(bool only) {
    only = only && hasChanges_;
    if (changedOnly_ == only)
        return;
    changedOnly_ = only;
    Changed();
}

bool StorageBrowser::Finish(StorageListPtr list, std::string* error, const std::string& err) {
    if (!list) {
        if (error)
            *error = err;
        return false;
    }
    Show(std::move(list), nullptr, std::move(casc_));
    return true;
}

bool StorageBrowser::Open(const std::string& root, StorageKind kind, std::string* error,
                          ProgressMonitor* progress) {
    Close();
    StorageRequest request;
    request.root = root;
    std::string err;
    if (kind != StorageKind::Casc)
        return Finish(ListFiles(request, kind, err), error, err);

    request.productCode = cascProductCode_;
    request.listfilePath = listfilePath_;
    request.tactKeyPath = tactKeyPath_;
    ProgressMonitor inert;
    ProgressMonitor& m = progress ? *progress : inert;
    m.Begin("Opening storage", 4);
    {
        ProgressMonitor step = m.Split(3);
        casc_ = OpenStorageCasc(request, err, &step);
    }
    if (!casc_)
        return Finish(nullptr, error, err);
    ProgressMonitor walk = m.Split(1);
    StorageListPtr list = ListCasc(casc_, request, nullptr, &walk);
    if (!list)
        casc_.reset();
    return Finish(std::move(list), error, "Open cancelled");
}

bool OpenWithArchives(StorageBrowser& browser, const std::string& root,
                      std::optional<StorageKind> kind,
                      const std::vector<std::string>& archives, std::string* error,
                      ProgressMonitor* progress) {
    // Resolve the kind up front - the same call OpenAuto would have made - so
    // the decision below is about what `root` IS rather than about what the
    // caller happened to pass.
    const StorageKind resolved = kind ? *kind : ClassifyStorage(root);

    if (!archives.empty() && resolved == StorageKind::MpqSet)
        return browser.OpenArchives(root, archives, error);

    const bool ok = kind ? browser.Open(root, *kind, error, progress)
                         : browser.OpenAuto(root, error);
    if (ok && !archives.empty() && browser.Kind() == StorageKind::Casc)
        browser.AddArchives(archives);
    return ok;
}

bool StorageBrowser::OpenArchives(const std::string& root,
                                  const std::vector<std::string>& archiveFiles,
                                  std::string* error) {
    Close();
    StorageRequest request;
    request.root = root;
    request.archives = archiveFiles;
    std::string err;
    // An empty list is not "the directory's own": the host's order names none.
    StorageListPtr list = archiveFiles.empty() ? nullptr : ListFiles(request, StorageKind::MpqSet, err);
    return Finish(std::move(list), error, err.empty() ? "none of the listed .mpq archives could be read" : err);
}

std::size_t StorageBrowser::AddArchives(const std::vector<std::string>& archiveFiles) {
    if (!list_)
        return 0;
    usize added = 0;
    StorageListPtr more = ListWithArchives(*list_, archiveFiles, added);
    if (added > 0)
        Show(std::move(more), nullptr, nullptr);
    return added;
}

void StorageBrowser::SetCascKeys(std::string listfilePath, std::string tactKeyPath) {
    listfilePath_ = std::move(listfilePath);
    tactKeyPath_ = std::move(tactKeyPath);
}

void StorageBrowser::SetCascProductCode(std::string code) {
    cascProductCode_ = std::move(code);
}

void StorageBrowser::SetEnabledTypes(BrowseType types) {
    // Only what the open storage actually has: a host that offers a stale
    // checkbox must not be able to ask for a type nothing was walked for.
    types = types & available_;
    if (types == enabled_)
        return;
    enabled_ = types;
    Changed();
}

void StorageBrowser::SetFilter(std::string pattern) {
    if (pattern == filter_)
        return;
    filter_ = std::move(pattern);
    terms_ = NameFilter(filter_);
    Changed();
}

bool StorageBrowser::OpenAuto(const std::string& path, std::string* error) {
    std::error_code ec;
    if (!std::filesystem::exists(FsPathFromUtf8(path), ec)) {
        if (error)
            *error = "no such file or directory: " + path;
        return false;
    }
    return Open(path, ClassifyStorage(path), error);
}

u32 StorageBrowser::FolderAt(const std::string& displayPath) const {
    return list_ ? View().FindFolder(displayPath) : kNoIndex;
}

void StorageBrowser::SetPath(std::string_view path) {
    SplitSegments(path, breadcrumb_);
    currentPath_ = JoinSegments(breadcrumb_);
    current_ = FolderAt(currentPath_);
    // Found whatever its case: Smart and Raw may spell one folder differently.
    if (current_ != kNoIndex) {
        currentPath_ = View().PathOf(current_);
        SplitSegments(currentPath_, breadcrumb_);
    }
    Changed();
}

void StorageBrowser::Descend(const std::string& folderName) {
    if (!folderName.empty())
        SetPath(currentPath_ + '\\' + folderName);
}

void StorageBrowser::Ascend() {
    if (breadcrumb_.empty())
        return;
    const usize cut = currentPath_.size() - breadcrumb_.back().size();
    SetPath(std::string(currentPath_, 0, cut));
}

void StorageBrowser::NavigateTo(const std::string& displayPath) {
    SetPath(std::string(displayPath));
}

void StorageBrowser::GoTo(u32 folder) {
    if (list_ && folder < View().folders.size())
        SetPath(View().PathOf(folder));
}

const StorageSieve& StorageBrowser::Sieve() const {
    if (sieveAt_ != revision_) {
        sieveAt_ = revision_;
        sieve_.Run(*list_, View(), {enabled_, &terms_, placeholders_, changedOnly_, look_ == StorageLook::Smart});
    }
    return sieve_;
}

StorageRows StorageBrowser::TreeRows(u32 folder) const {
    StorageRows out;
    if (!list_ || folder >= View().folders.size())
        return out;
    const StorageView& view = View();
    const StorageSieve& sieve = Sieve();
    const StorageFolder& f = view.folders[folder];
    for (u32 i = f.firstFolder; i < f.firstFolder + f.folderCount; ++i) {
        if (Any(view.folders[i].types & enabled_))
            ++out.folderTotal;
        if (sieve.ShowsFolder(view, i))
            out.folders.push_back(i);
    }
    for (u32 i = f.firstItem; i < f.firstItem + f.itemCount; ++i) {
        if (Any(list_->files[view.FileOf(i)].Type() & enabled_))
            ++out.itemTotal;
        if (sieve.ShowsItem(*list_, view, i))
            out.items.push_back(i);
    }
    return out;
}

const StorageRows& StorageBrowser::CurrentRows() const {
    if (rowsAt_ == revision_)
        return rows_;
    rowsAt_ = revision_;
    if (look_ == StorageLook::Smart || changedOnly_ || !list_ || current_ == kNoIndex) {
        rows_ = TreeRows(current_);
        return rows_;
    }
    // The storage's own folders keep the plain rule: the box narrows what is on
    // screen, by the names on it.
    rows_ = {};
    const StorageView& view = View();
    const StorageFolder& f = view.folders[current_];
    for (u32 i = f.firstFolder; i < f.firstFolder + f.folderCount; ++i) {
        if (!Any(view.folders[i].types & enabled_))
            continue;
        ++rows_.folderTotal;
        if (terms_.Empty() || terms_.Matches(view.FolderName(i)))
            rows_.folders.push_back(i);
    }
    for (u32 i = f.firstItem; i < f.firstItem + f.itemCount; ++i) {
        if (!Any(list_->files[view.FileOf(i)].Type() & enabled_))
            continue;
        ++rows_.itemTotal;
        if (terms_.Empty() || terms_.Matches(view.ShownName(*list_, i)))
            rows_.items.push_back(i);
    }
    return rows_;
}

const StorageBrowser::Listing& StorageBrowser::Current() const {
    if (listingAt_ == revision_)
        return listing_;
    listingAt_ = revision_;
    listing_ = {};
    if (!list_)
        return listing_;
    const StorageRows& rows = CurrentRows();
    listing_.folderTotal = rows.folderTotal;
    listing_.fileTotal = rows.itemTotal;
    for (const u32 folder : rows.folders)
        listing_.folders.emplace_back(View().FolderName(folder));
    for (const u32 item : rows.items)
        listing_.modelFiles.emplace_back(View().ShownName(*list_, item));
    return listing_;
}

StorageBrowser::TreeListing StorageBrowser::TreeChildren(const std::string& displayPath) const {
    TreeListing out;
    const StorageRows rows = TreeRows(FolderAt(displayPath));
    out.folders.reserve(rows.folders.size());
    for (const u32 folder : rows.folders)
        out.folders.emplace_back(View().FolderName(folder));
    out.files.reserve(rows.items.size());
    for (const u32 item : rows.items)
        out.files.emplace_back(View().ShownName(*list_, item));
    return out;
}

std::string StorageBrowser::ChildPathAt(const std::string& displayPath,
                                        const std::string& fileName) const {
    const u32 folder = FolderAt(displayPath);
    if (folder == kNoIndex)
        return {};
    if (look_ == StorageLook::Raw) {
        const u32 file = list_->FindIn(folder, fileName);
        return file == kNoIndex ? std::string() : list_->ArchivePath(file);
    }
    const StorageView& view = View();
    const StorageFolder& f = view.folders[folder];
    for (u32 i = f.firstItem; i < f.firstItem + f.itemCount; ++i)
        if (CompareNames(view.ShownName(*list_, i), fileName) == 0)
            return list_->ArchivePath(view.FileOf(i));
    return {};
}

std::string StorageBrowser::ChildPath(const std::string& fileName) const {
    return ChildPathAt(currentPath_, fileName);
}

std::size_t StorageBrowser::TreeVisibleFolderCount() const {
    return list_ && Narrowed() ? Sieve().Folders() : 0;
}

std::size_t StorageBrowser::TreeMatchCount() const {
    return list_ && Narrowed() ? Sieve().Matches() : 0;
}

u32 StorageBrowser::Below(u32 folder) const {
    return list_ && folder < View().folders.size() ? Sieve().Below(folder) : 0;
}

u32 StorageBrowser::ItemOfFile(u32 file, u32 folder) const {
    if (!list_ || file >= list_->files.size())
        return kNoIndex;
    if (look_ == StorageLook::Raw)
        return file;
    if (folder < smart_->folders.size()) {
        const StorageFolder& in = smart_->folders[folder];
        for (u32 i = in.firstItem; i < in.firstItem + in.itemCount; ++i) {
            if (smart_->FileOf(i) == file)
                return i;
            if (smart_->VariantCount(i) > 0)
                for (u32 v = smart_->variantStart[i]; v < smart_->variantStart[i + 1]; ++v)
                    if (smart_->variants[v].file == file)
                        return i;
        }
    }
    if (itemOfFile_.empty()) {
        itemOfFile_.assign(list_->files.size(), kNoIndex);
        const u32 items = static_cast<u32>(smart_->ItemCount(*list_));
        for (u32 i = 0; i < items; ++i) {
            const auto take = [&](u32 f) {
                if (itemOfFile_[f] == kNoIndex)
                    itemOfFile_[f] = i;
            };
            take(smart_->FileOf(i));
            if (smart_->VariantCount(i) > 0)
                for (u32 v = smart_->variantStart[i]; v < smart_->variantStart[i + 1]; ++v)
                    take(smart_->variants[v].file);
        }
    }
    return itemOfFile_[file];
}

} // namespace whiteout::flakes::io

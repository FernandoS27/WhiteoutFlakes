#include "explorer_outline.h"

#include "string_util.h"

namespace whiteout::flakes::tools {

namespace {

// Of an item whose variants are open: its folder, as a file can be in several, and
// its file, which a newer list has too.
std::string ItemKey(const io::StorageBrowser& browser, u32 item) {
    const io::StorageView& view = browser.View();
    return '*' + ToLowerAscii(view.PathOf(view.FolderOfItem(item))) + '*' +
           ToLowerAscii(browser.List()->PathOf(view.FileOf(item)));
}

} // namespace

bool ExplorerOutline::Update(const io::StorageBrowser& browser) {
    if (!dirty_ && revision_ == browser.Revision())
        return false;
    dirty_ = false;
    revision_ = browser.Revision();
    rows_.clear();
    openFolders_.clear();
    openItems_.clear();
    byFilter_ = false;
    if (!browser.IsOpen())
        return true;
    byFilter_ = browser.Narrowed() && browser.TreeVisibleFolderCount() <= kOpenAllMax;
    for (const std::string& path : OpenPaths(browser)) {
        if (path[0] != '*') {
            if (const u32 folder = browser.View().FindFolder(path); folder != io::kNoIndex)
                openFolders_.insert(folder);
            continue;
        }
        const std::size_t cut = path.find('*', 1);
        if (const u32 file = browser.List()->Find(std::string_view(path).substr(cut + 1)); file != io::kNoIndex) {
            // Where its folder is no more, wherever it is now.
            const u32 folder = browser.View().FindFolder(std::string_view(path).substr(1, cut - 1));
            if (const u32 item = browser.ItemOfFile(file, folder); item != io::kNoIndex)
                openItems_.insert(item);
        }
    }
    Append(browser, 0, 0);
    return true;
}

void ExplorerOutline::Append(const io::StorageBrowser& browser, u32 folder, u16 depth) {
    const io::StorageView& view = browser.View();
    const io::StorageRows shown = browser.TreeRows(folder);
    for (const u32 each : shown.folders) {
        const bool open = byFilter_ || openFolders_.count(each) != 0;
        rows_.push_back({each, 0, depth, OutlineRow::Kind::Folder, open});
        if (open)
            Append(browser, each, static_cast<u16>(depth + 1));
    }
    std::string_view heading;
    for (const u32 item : shown.items) {
        if (const std::string_view of = view.Heading(item); of != heading) {
            heading = of;
            rows_.push_back({item, item, depth, OutlineRow::Kind::Heading, false});
        }
        const u32 variants = view.VariantCount(item);
        const bool open = variants > 0 && openItems_.count(item) != 0;
        rows_.push_back({item, item, depth, OutlineRow::Kind::Item, open});
        for (u32 v = 0; open && v < variants; ++v)
            rows_.push_back({view.variantStart[item] + v, item, static_cast<u16>(depth + 1), OutlineRow::Kind::Variant,
                             false});
    }
}

void ExplorerOutline::Toggle(const io::StorageBrowser& browser, const OutlineRow& row) {
    std::set<std::string>& open = OpenPaths(browser);
    std::string key;
    if (row.kind == OutlineRow::Kind::Folder && !byFilter_)
        key = ToLowerAscii(browser.View().PathOf(row.id));
    else if (row.kind == OutlineRow::Kind::Item && browser.View().VariantCount(row.id) > 0)
        key = ItemKey(browser, row.id);
    if (key.empty())
        return;
    if (!open.insert(key).second)
        open.erase(key);
    dirty_ = true;
}

void ExplorerOutline::OpenTo(const io::StorageBrowser& browser, u32 folder) {
    if (!browser.IsOpen() || folder >= browser.View().folders.size())
        return;
    // The root is always open, and has no row.
    for (; folder != 0; folder = browser.View().folders[folder].parent)
        OpenPaths(browser).insert(ToLowerAscii(browser.View().PathOf(folder)));
    dirty_ = true;
}

void ExplorerOutline::Clear() {
    rows_.clear();
    open_[0].clear();
    open_[1].clear();
    openFolders_.clear();
    openItems_.clear();
    dirty_ = true;
}

std::size_t ExplorerOutline::Find(OutlineRow::Kind kind, u32 id) const {
    for (std::size_t i = 0; i < rows_.size(); ++i)
        if (rows_[i].kind == kind && rows_[i].id == id)
            return i;
    return rows_.size();
}

std::size_t ExplorerOutline::ParentOf(std::size_t row) const {
    if (row >= rows_.size())
        return row;
    for (std::size_t i = row; i-- > 0;)
        if (rows_[i].depth < rows_[row].depth)
            return i;
    return row;
}

} // namespace whiteout::flakes::tools

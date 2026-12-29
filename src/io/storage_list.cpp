#include "io/storage_list.h"

#include "io/name_filter.h" // LowerAscii

#include <algorithm>
#include <bit>
#include <cstring>

namespace whiteout::flakes::io {

namespace {

constexpr u64 kHashStep = 0x100000001B3ull;
constexpr usize kMaxArchiveFolders = 1u << 24;
constexpr u64 kMaxPresent = 1u << 27; ///< World of Warcraft is at 7 million; a damaged id may be anything.

bool IsSeparator(char c) {
    return c == '\\' || c == '/';
}

u32 PackType(BrowseType type) {
    return static_cast<u32>(std::countr_zero(static_cast<u32>(type))) << 24;
}

/// The first eight letters, so that most names are told apart without their text.
u64 SortKey(std::string_view name) {
    u64 key = 0;
    for (usize i = 0; i < 8; ++i)
        key = key << 8 | (i < name.size() ? static_cast<u8>(LowerAscii(name[i])) : 0);
    return key;
}

u32 Append(std::vector<char>& text, std::string_view s) {
    const u32 at = static_cast<u32>(text.size());
    text.insert(text.end(), s.begin(), s.end());
    text.push_back('\0');
    return at;
}

bool HasBit(const std::vector<u64>& bits, u64 id) {
    return id / 64 < bits.size() && (bits[id / 64] >> (id % 64) & 1u) != 0;
}

/// The file of @p before each file of @p now is, or kNoIndex.
std::vector<u32> MatchFiles(const StorageList& now, const StorageList& before) {
    std::vector<u32> out(now.files.size(), kNoIndex);
    std::vector<u32> match(now.raw.folders.size(), kNoIndex);
    match[0] = 0;
    for (usize f = 0; f < now.raw.folders.size(); ++f) {
        if (match[f] == kNoIndex)
            continue;
        const StorageFolder& folder = now.raw.folders[f];
        const StorageFolder& old = before.raw.folders[match[f]];
        u32 at = old.firstFolder;
        for (u32 c = folder.firstFolder; c < folder.firstFolder + folder.folderCount; ++c) {
            while (at < old.firstFolder + old.folderCount &&
                   CompareNames(before.raw.FolderName(at), now.raw.FolderName(c)) < 0)
                ++at;
            if (at < old.firstFolder + old.folderCount &&
                CompareNames(before.raw.FolderName(at), now.raw.FolderName(c)) == 0)
                match[c] = at;
        }
        at = old.firstItem;
        for (u32 i = folder.firstItem; i < folder.firstItem + folder.itemCount; ++i) {
            while (at < old.firstItem + old.itemCount && CompareNames(before.Name(at), now.Name(i)) < 0)
                ++at;
            if (at < old.firstItem + old.itemCount && CompareNames(before.Name(at), now.Name(i)) == 0 &&
                before.IdOf(at) == now.IdOf(i))
                out[i] = at;
        }
    }
    // Under another name than last time: few, or none.
    std::unordered_map<u64, u32> renamed;
    for (u32 i = 0; i < now.ids.size(); ++i)
        if (out[i] == kNoIndex && now.ids[i] != 0)
            renamed.emplace(now.ids[i], i);
    if (!renamed.empty())
        for (u32 b = 0; b < before.ids.size(); ++b)
            if (const auto it = renamed.find(before.ids[b]); it != renamed.end())
                out[it->second] = b;
    return out;
}

/// Marks what is new or changed in @p now since @p before.
void MarkChanges(StorageList& now, const StorageList& before) {
    const bool sameBuild = now.info.build == before.info.build;
    now.info.since = sameBuild ? before.info.since : before.info.build;
    if (now.info.since.empty())
        return;
    now.presentBefore = sameBuild ? before.presentBefore : before.present;
    const std::vector<u32> match = MatchFiles(now, before);
    // Of a file that was not listed. One that got its name since may be old.
    const auto isNew = [&](u32 file) {
        if (now.present.empty())
            return !sameBuild;
        const u64 id = now.IdOf(file);
        return sameBuild ? HasBit(before.present, id) && !HasBit(before.presentBefore, id)
                         : !HasBit(before.present, id);
    };
    for (u32 i = 0; i < now.files.size(); ++i) {
        StorageFile& file = now.files[i];
        StorageChange change = StorageChange::None;
        if (match[i] == kNoIndex) {
            if (isNew(i))
                change = StorageChange::New;
        } else if (const StorageFile& was = before.files[match[i]]; sameBuild) {
            change = was.Change();
        } else if (was.Key() != file.Key() && was.Key() != 0 && file.Key() != 0) {
            change = StorageChange::Changed;
        }
        file.packed |= static_cast<u32>(change) << 29;
    }
}

} // namespace

int CompareNames(std::string_view a, std::string_view b) {
    const usize n = std::min(a.size(), b.size());
    for (usize i = 0; i < n; ++i) {
        const int d = static_cast<int>(static_cast<u8>(LowerAscii(a[i]))) -
                      static_cast<int>(static_cast<u8>(LowerAscii(b[i])));
        if (d != 0)
            return d;
    }
    return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
}

u64 HashBytes(const void* bytes, usize size, u64 hash) {
    const u8* p = static_cast<const u8*>(bytes);
    usize i = 0;
    for (; i + 8 <= size; i += 8) {
        u64 word;
        std::memcpy(&word, p + i, 8);
        hash = (hash ^ word) * kHashStep;
        hash ^= hash >> 32;
    }
    for (; i < size; ++i)
        hash = (hash ^ p[i]) * kHashStep;
    return hash ^ hash >> 29;
}

// ---- StorageView -----------------------------------------------------------

usize StorageView::ItemCount(const StorageList& list) const {
    return itemFile.empty() ? list.files.size() : itemFile.size();
}

std::string_view StorageView::ShownName(const StorageList& list, u32 item) const {
    const std::string_view title = Title(item);
    return title.empty() ? list.Name(FileOf(item)) : title;
}

u32 StorageView::FolderOfItem(u32 item) const {
    // Items lie in the order of their folders. An empty folder starts where the
    // next one does, and is before it.
    const auto after = std::upper_bound(
        folders.begin(), folders.end(), item,
        [](u32 at, const StorageFolder& folder) { return at < folder.firstItem; });
    return static_cast<u32>(after - folders.begin()) - 1;
}

std::string StorageView::PathOf(u32 folder) const {
    std::string out;
    std::vector<u32> chain;
    for (; folder != 0; folder = folders[folder].parent)
        chain.push_back(folder);
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        if (!out.empty())
            out.push_back('\\');
        out += FolderName(*it);
    }
    return out;
}

u32 StorageView::FindFolderIn(u32 parent, std::string_view name) const {
    const StorageFolder& in = folders[parent];
    for (u32 c = in.firstFolder; c < in.firstFolder + in.folderCount; ++c)
        if (CompareNames(FolderName(c), name) == 0)
            return c;
    return kNoIndex;
}

u32 StorageView::FindFolder(std::string_view path) const {
    if (folders.empty())
        return kNoIndex;
    u32 at = 0;
    while (!path.empty() && at != kNoIndex) {
        const usize cut = path.find_first_of("\\/");
        const std::string_view name = path.substr(0, cut);
        path = cut == std::string_view::npos ? std::string_view() : path.substr(cut + 1);
        if (!name.empty())
            at = FindFolderIn(at, name);
    }
    return at;
}

// ---- StorageList -----------------------------------------------------------

std::string StorageList::ArchivePath(u32 file) const {
    std::string out(Text(archiveFolders[files[file].ArchiveFolder()]));
    return out += ArchiveName(file);
}

u32 StorageList::BuildOf(u32 file) const {
    u32 build = 0;
    while (build + 1 < builds.size() && files[file].ArchiveFolder() >= builds[build + 1].firstArchiveFolder)
        ++build;
    return build;
}

u32 StorageList::BuildOfPath(std::string_view path) const {
    const std::string_view top = path.substr(0, path.find_first_of("\\/"));
    for (u32 build = 1; build < builds.size(); ++build)
        if (CompareNames(builds[build].name, top) == 0)
            return build;
    return 0;
}

std::string_view StorageList::PathInBuild(std::string_view path) const {
    if (const u32 build = BuildOfPath(path); build != 0)
        path.remove_prefix(std::min(builds[build].name.size() + 1, path.size()));
    return path;
}

std::string StorageList::PathOf(u32 file) const {
    std::string out = raw.PathOf(raw.FolderOfItem(file));
    if (!out.empty())
        out.push_back('\\');
    return out += Name(file);
}

u32 StorageList::FindIn(u32 folder, std::string_view name) const {
    if (folder >= raw.folders.size())
        return kNoIndex;
    const StorageFolder& in = raw.folders[folder];
    const auto first = files.begin() + in.firstItem;
    const auto last = first + in.itemCount;
    const auto it = std::lower_bound(first, last, name, [&](const StorageFile& a, std::string_view b) {
        return CompareNames(Text(a.name), b) < 0;
    });
    return it != last && CompareNames(Text(it->name), name) == 0
               ? static_cast<u32>(it - files.begin())
               : kNoIndex;
}

u32 StorageList::Find(std::string_view path) const {
    const usize cut = path.find_last_of("\\/");
    const std::string_view name = cut == std::string_view::npos ? path : path.substr(cut + 1);
    const u32 folder = cut == std::string_view::npos ? 0 : raw.FindFolder(path.substr(0, cut));
    return folder == kNoIndex || raw.folders.empty() ? kNoIndex : FindIn(folder, name);
}

u32 StorageList::Find(std::string_view path, u64 id) const {
    const u32 named = Find(path);
    if (id == 0 || (named != kNoIndex && IdOf(named) == id))
        return named;
    const auto it = std::find(ids.begin(), ids.end(), id);
    return it == ids.end() ? kNoIndex : static_cast<u32>(it - ids.begin());
}

u32 StorageList::FindSame(const StorageList& other, u32 file) const {
    return Find(other.PathOf(file), other.IdOf(file));
}

u64 StorageList::ComputeHash() const {
    u64 h = HashBytes(text.data(), text.size());
    h = HashBytes(archiveFolders.data(), archiveFolders.size() * sizeof(u32), h);
    h = HashBytes(files.data(), files.size() * sizeof(StorageFile), h);
    h = HashBytes(raw.text.data(), raw.text.size(), h);
    for (const std::vector<u64>* each : {&ids, &present, &presentBefore})
        h = HashBytes(each->data(), each->size() * sizeof(u64), h);
    return HashBytes(raw.folders.data(), raw.folders.size() * sizeof(StorageFolder), h);
}

// ---- StorageListBuilder ----------------------------------------------------

StorageListBuilder::StorageListBuilder() = default;

StorageListBuilder::StorageListBuilder(const StorageList& base) : present_(base.present) {
    rows_.reserve(base.files.size());
    std::vector<u32> dirs;
    dirs.reserve(base.archiveFolders.size());
    for (const u32 at : base.archiveFolders)
        dirs.push_back(ArchiveFolder(base.Text(at)));
    for (usize f = 0; f < base.raw.folders.size(); ++f) {
        const StorageFolder& in = base.raw.folders[f];
        const u32 folder = Folder(base.raw.PathOf(static_cast<u32>(f)));
        for (u32 i = in.firstItem; i < in.firstItem + in.itemCount; ++i) {
            const StorageFile& file = base.files[i];
            Add(folder, base.Name(i), dirs[file.ArchiveFolder()], base.ArchiveName(i), file.Type(),
                file.Authoritative(), file.Key(), base.IdOf(i));
        }
    }
}

u32 StorageListBuilder::Put(std::string_view s) {
    return Append(text_, s);
}

u32 StorageListBuilder::Folder(std::string_view path) {
    u32 at = 0;
    for (usize i = 0; i < path.size();) {
        usize end = i;
        u64 hash = (0xCBF29CE484222325ull ^ at) * 0x9E3779B97F4A7C15ull;
        for (; end < path.size() && !IsSeparator(path[end]); ++end)
            hash = (hash ^ static_cast<u8>(LowerAscii(path[end]))) * kHashStep;
        const std::string_view name = path.substr(i, end - i);
        i = end + 1;
        if (name.empty())
            continue;
        // On to the next key when two names share one.
        for (;; ++hash) {
            const auto [it, fresh] = folderAt_.try_emplace(hash, static_cast<u32>(folders_.size()));
            if (fresh)
                folders_.push_back({Put(name), at});
            else if (folders_[it->second].parent != at ||
                     CompareNames(text_.data() + folders_[it->second].name, name) != 0)
                continue;
            at = it->second;
            break;
        }
    }
    return at;
}

u32 StorageListBuilder::ArchiveFolder(std::string_view path) {
    const auto [it, fresh] =
        archiveFolderAt_.try_emplace(std::string(path), static_cast<u32>(archiveFolders_.size()));
    if (fresh)
        archiveFolders_.push_back(Put(path));
    return it->second;
}

void StorageListBuilder::Add(u32 folder, std::string_view name, u32 archiveFolder,
                             std::string_view archiveName, BrowseType type, bool authoritative, u64 key,
                             u64 id) {
    if (name.empty() || !Any(type) || archiveFolder >= kMaxArchiveFolders)
        return;
    Row row;
    row.folder = folder;
    row.id = id;
    row.file.keyLow = static_cast<u32>(key);
    row.file.keyHigh = static_cast<u32>(key >> 32);
    row.file.name = Put(name);
    row.file.archiveName = archiveName == name ? row.file.name : Put(archiveName);
    row.file.packed = archiveFolder | PackType(type) | (authoritative ? 1u << 31 : 0u);
    rows_.push_back(row);
}

void StorageListBuilder::Add(std::string_view archivePath, std::string_view shownPath, BrowseType type,
                             bool authoritative, u64 key, u64 id) {
    const auto split = [](std::string_view path) {
        const usize cut = path.find_last_of("\\/:");
        return cut == std::string_view::npos ? usize{0} : cut + 1;
    };
    while (!shownPath.empty() && IsSeparator(shownPath.back()))
        shownPath.remove_suffix(1);
    const usize a = split(archivePath), s = split(shownPath);
    Add(Folder(shownPath.substr(0, s)), shownPath.substr(s), ArchiveFolder(archivePath.substr(0, a)),
        archivePath.substr(a), type, authoritative, key, id);
}

void StorageListBuilder::AddPresent(u64 id) {
    if (id >= kMaxPresent)
        return;
    if (id / 64 >= present_.size())
        present_.resize(static_cast<usize>(id / 64 + 1));
    present_[id / 64] |= u64{1} << (id % 64);
}

StorageListPtr StorageListBuilder::Finish(StorageInfo info, const StorageList* before) {
    auto out = std::make_shared<StorageList>();
    out->info = std::move(info);

    // Folders: each after its parent, and those of one parent together by name.
    const u32 folderCount = static_cast<u32>(folders_.size());
    std::vector<u32> childStart(folderCount + 1, 0);
    for (u32 f = 1; f < folderCount; ++f)
        ++childStart[folders_[f].parent + 1];
    for (u32 f = 0; f < folderCount; ++f)
        childStart[f + 1] += childStart[f];
    std::vector<u32> children(folderCount), at(childStart.begin(), childStart.end() - 1);
    for (u32 f = 1; f < folderCount; ++f)
        children[at[folders_[f].parent]++] = f;
    for (u32 f = 0; f < folderCount; ++f)
        std::sort(children.begin() + childStart[f], children.begin() + childStart[f + 1], [&](u32 a, u32 b) {
            return CompareNames(text_.data() + folders_[a].name, text_.data() + folders_[b].name) < 0;
        });

    std::vector<u32> placeOf(folderCount, 0);
    std::vector<u32> order{0};
    order.reserve(folderCount);
    StorageView& raw = out->raw;
    raw.folders.reserve(folderCount);
    raw.folders.push_back({});
    for (u32 i = 0; i < order.size(); ++i) {
        const u32 f = order[i];
        raw.folders[i].firstFolder = static_cast<u32>(order.size());
        raw.folders[i].folderCount = childStart[f + 1] - childStart[f];
        for (u32 c = childStart[f]; c < childStart[f + 1]; ++c) {
            StorageFolder made;
            made.name = Append(raw.text, text_.data() + folders_[children[c]].name);
            made.parent = i;
            placeOf[children[c]] = static_cast<u32>(order.size());
            order.push_back(children[c]);
            raw.folders.push_back(made);
        }
    }

    // Files: by folder, then by name, then as they were added.
    std::vector<u32> rowStart(folderCount + 1, 0);
    for (const Row& row : rows_)
        ++rowStart[placeOf[row.folder] + 1];
    for (u32 f = 0; f < folderCount; ++f)
        rowStart[f + 1] += rowStart[f];
    struct Sorted {
        u64 key;
        u32 row;
    };
    std::vector<Sorted> sorted(rows_.size());
    at.assign(rowStart.begin(), rowStart.end() - 1);
    for (u32 r = 0; r < rows_.size(); ++r)
        sorted[at[placeOf[rows_[r].folder]]++] = {SortKey(text_.data() + rows_[r].file.name), r};

    const auto nameOf = [&](const Sorted& s) { return std::string_view(text_.data() + rows_[s.row].file.name); };
    out->files.reserve(rows_.size());
    out->text.reserve(text_.size());
    const bool hasIds = std::any_of(rows_.begin(), rows_.end(), [](const Row& row) { return row.id != 0; });
    if (hasIds)
        out->ids.reserve(rows_.size());
    for (u32 f = 0; f < folderCount; ++f) {
        const auto first = sorted.begin() + rowStart[f], last = sorted.begin() + rowStart[f + 1];
        std::sort(first, last, [&](const Sorted& a, const Sorted& b) {
            if (a.key != b.key)
                return a.key < b.key;
            const int d = CompareNames(nameOf(a), nameOf(b));
            return d != 0 ? d < 0 : a.row < b.row;
        });
        raw.folders[f].firstItem = static_cast<u32>(out->files.size());
        for (auto it = first; it != last;) {
            // One name, one file: the first that says which it is, else the first.
            const Row* best = &rows_[it->row];
            auto next = it + 1;
            for (; next != last && next->key == it->key && CompareNames(nameOf(*next), nameOf(*it)) == 0; ++next)
                if (!best->file.Authoritative() && rows_[next->row].file.Authoritative())
                    best = &rows_[next->row];
            it = next;
            StorageFile file = best->file;
            file.name = Append(out->text, text_.data() + best->file.name);
            file.archiveName = best->file.archiveName == best->file.name
                                   ? file.name
                                   : Append(out->text, text_.data() + best->file.archiveName);
            raw.folders[f].types = raw.folders[f].types | file.Type();
            out->files.push_back(file);
            if (hasIds)
                out->ids.push_back(best->id);
        }
        raw.folders[f].itemCount = static_cast<u32>(out->files.size()) - raw.folders[f].firstItem;
    }
    for (u32 f = folderCount - 1; f > 0; --f) {
        StorageFolder& parent = raw.folders[raw.folders[f].parent];
        parent.types = parent.types | raw.folders[f].types;
    }
    // Archive folders last: a search reads the names alone.
    out->archiveFolders.reserve(archiveFolders_.size());
    for (const u32 dir : archiveFolders_)
        out->archiveFolders.push_back(Append(out->text, text_.data() + dir));

    out->present = std::move(present_);
    if (before)
        MarkChanges(*out, *before);
    out->text.shrink_to_fit();
    out->files.shrink_to_fit();
    out->ids.shrink_to_fit();
    out->hash = out->ComputeHash();
    return out;
}

} // namespace whiteout::flakes::io

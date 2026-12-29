#include "io/storage_join.h"

#include <utility>
#include <vector>

namespace whiteout::flakes::io {

namespace {

/// A folder of the joined view, as its part has it.
struct Source {
    u32 part = 0;
    u32 folder = 0;
};

/// Folders whose items are still to be added, in their order.
struct Folders {
    StorageView view;
    std::vector<Source> sources; ///< Of each folder.
    std::vector<u32> textAt;     ///< Where each part's text went.
};

/// The folders of @p views as one tree, the first's root for its root.
Folders JoinFolders(std::span<const StorageBuildPart> parts, std::span<const StorageView* const> views) {
    Folders made;
    StorageView& out = made.view;
    std::vector<Source>& sources = made.sources;
    std::vector<u32>& textAt = made.textAt;
    textAt.assign(views.size(), 0);
    usize folders = 0, letters = 1;
    for (const StorageView* view : views) {
        folders += view ? view->folders.size() : 1;
        letters += view ? view->text.size() : 0;
    }
    out.folders.reserve(folders);
    out.text.reserve(letters + parts.size() * 32);
    sources.reserve(folders);
    for (usize p = 0; p < views.size(); ++p)
        if (views[p]) {
            textAt[p] = static_cast<u32>(out.text.size());
            out.text.insert(out.text.end(), views[p]->text.begin(), views[p]->text.end());
        }

    const auto add = [&](u32 parent, Source from) {
        const StorageFolder& was = views[from.part]->folders[from.folder];
        StorageFolder folder;
        folder.name = textAt[from.part] + was.name;
        folder.parent = parent;
        folder.types = was.types;
        folder.flags = was.flags;
        out.folders.push_back(folder);
        sources.push_back(from);
    };
    out.folders.push_back({});
    sources.push_back({});
    if (views[0])
        out.folders[0].types = views[0]->folders[0].types;
    for (u32 i = 0; i < out.folders.size(); ++i) {
        const Source from = sources[i];
        const u32 first = static_cast<u32>(out.folders.size());
        if (i == 0)
            // Before the game's own folders, where one just ticked is seen.
            for (u32 p = 1; p < views.size(); ++p) {
                if (!views[p])
                    continue;
                add(0, {p, 0});
                StorageFolder& folder = out.folders.back();
                folder.name = static_cast<u32>(out.text.size());
                folder.flags = StorageFolder::kMade;
                out.text.insert(out.text.end(), parts[p].name.begin(), parts[p].name.end());
                out.text.push_back('\0');
                out.folders[0].types = out.folders[0].types | folder.types;
            }
        if (const StorageView* view = views[from.part]) {
            const StorageFolder& was = view->folders[from.folder];
            for (u32 c = was.firstFolder; c < was.firstFolder + was.folderCount; ++c)
                add(i, {from.part, c});
        }
        out.folders[i].firstFolder = first;
        out.folders[i].folderCount = static_cast<u32>(out.folders.size()) - first;
    }
    return made;
}

/// The files of @p parts as one list, and where each of a part's went.
std::shared_ptr<StorageList> JoinFiles(std::span<const StorageBuildPart> parts, std::vector<std::vector<u32>>& fileOf) {
    auto out = std::make_shared<StorageList>();
    std::vector<const StorageView*> views(parts.size(), nullptr);
    usize files = 0, letters = 1;
    bool ids = false;
    u32 archiveFolders = 0;
    fileOf.assign(parts.size(), {});
    for (usize p = 0; p < parts.size(); ++p) {
        out->builds.push_back({parts[p].product, p == 0 ? std::string() : parts[p].name, archiveFolders});
        const StorageList* list = parts[p].list.get();
        if (!list)
            continue;
        if (out->info.root.empty())
            out->info = list->info;
        if (out->info.since.empty())
            out->info.since = list->info.since;
        views[p] = &list->raw;
        files += list->files.size();
        letters += list->text.size();
        ids = ids || !list->ids.empty();
        archiveFolders += static_cast<u32>(list->archiveFolders.size());
        fileOf[p].resize(list->files.size());
    }

    Folders made = JoinFolders(parts, views);
    out->raw = std::move(made.view);
    const std::vector<Source>& sources = made.sources;
    out->text.reserve(letters);
    out->files.reserve(files);
    out->archiveFolders.reserve(archiveFolders);
    if (ids)
        out->ids.reserve(files);
    const auto put = [&](std::string_view s) {
        const u32 at = static_cast<u32>(out->text.size());
        out->text.insert(out->text.end(), s.begin(), s.end());
        out->text.push_back('\0');
        return at;
    };
    // One file has one id in every build, and is another file in each.
    std::vector<u64> salt(parts.size(), 0);
    for (usize p = 1; p < parts.size(); ++p)
        salt[p] = HashBytes(parts[p].product.data(), parts[p].product.size());

    // As StorageListBuilder has them: by folder, their names in their order, and
    // after all of those the archive folders.
    for (usize f = 0; f < sources.size(); ++f) {
        const Source from = sources[f];
        StorageFolder& folder = out->raw.folders[f];
        folder.firstItem = static_cast<u32>(out->files.size());
        if (!views[from.part])
            continue;
        const StorageList& list = *parts[from.part].list;
        const StorageFolder& was = list.raw.folders[from.folder];
        folder.itemCount = was.itemCount;
        for (u32 i = was.firstItem; i < was.firstItem + was.itemCount; ++i) {
            fileOf[from.part][i] = static_cast<u32>(out->files.size());
            StorageFile file = list.files[i];
            const bool same = file.archiveName == file.name;
            file.name = put(list.Name(i));
            file.archiveName = same ? file.name : put(list.ArchiveName(i));
            file.packed += out->builds[from.part].firstArchiveFolder;
            out->files.push_back(file);
            if (ids) {
                const u64 id = list.IdOf(i);
                out->ids.push_back(id == 0 ? 0 : id ^ salt[from.part]);
            }
        }
    }
    u64 hash = HashBytes(nullptr, 0);
    for (const StorageBuildPart& part : parts) {
        if (part.list)
            for (const u32 at : part.list->archiveFolders)
                out->archiveFolders.push_back(put(part.list->Text(at)));
        const u64 of = part.list ? part.list->hash : 0;
        hash = HashBytes(&of, sizeof(of), HashBytes(part.product.data(), part.product.size(), hash));
    }
    out->hash = hash;
    return out;
}

/// The Smart folders of @p parts over their joined files. A part without any shows
/// the folders its storage has.
StorageViewPtr JoinSmart(std::span<const StorageBuildPart> parts, const std::vector<std::vector<u32>>& fileOf) {
    std::vector<const StorageView*> views(parts.size(), nullptr);
    usize items = 0, variants = 0;
    bool any = false, titles = false, notes = false, headings = false, words = false, dressed = false;
    for (usize p = 0; p < parts.size(); ++p) {
        if (!parts[p].list)
            continue;
        views[p] = parts[p].smart ? parts[p].smart.get() : &parts[p].list->raw;
        any = any || parts[p].smart;
        items += views[p]->ItemCount(*parts[p].list);
        variants += views[p]->variants.size();
        titles = titles || !views[p]->itemTitle.empty();
        notes = notes || !views[p]->itemNote.empty();
        headings = headings || !views[p]->itemHeading.empty();
        words = words || !views[p]->itemWords.empty();
        dressed = dressed || !views[p]->variantDressed.empty();
    }
    if (!any)
        return nullptr;

    Folders made = JoinFolders(parts, views);
    auto out = std::make_shared<StorageView>(std::move(made.view));
    const std::vector<Source>& sources = made.sources;
    const std::vector<u32>& textAt = made.textAt;
    out->itemFile.reserve(items);
    const std::pair<bool, std::vector<u32> StorageView::*> columns[] = {
        {titles, &StorageView::itemTitle},
        {notes, &StorageView::itemNote},
        {headings, &StorageView::itemHeading},
        {words, &StorageView::itemWords},
    };
    for (const auto& [has, column] : columns)
        if (has)
            ((*out).*column).reserve(items);
    if (variants != 0) {
        out->variantStart.reserve(items + 1);
        out->variants.reserve(variants);
    }
    for (usize f = 0; f < sources.size(); ++f) {
        const Source from = sources[f];
        StorageFolder& folder = out->folders[f];
        folder.firstItem = static_cast<u32>(out->itemFile.size());
        const StorageView* view = views[from.part];
        if (!view)
            continue;
        const auto text = [&](u32 was) { return was == 0 ? 0 : textAt[from.part] + was; };
        const StorageFolder& was = view->folders[from.folder];
        folder.itemCount = was.itemCount;
        for (u32 i = was.firstItem; i < was.firstItem + was.itemCount; ++i) {
            out->itemFile.push_back(fileOf[from.part][view->FileOf(i)]);
            for (const auto& [has, column] : columns)
                if (has)
                    ((*out).*column).push_back((view->*column).empty() ? 0 : text((view->*column)[i]));
            if (variants == 0)
                continue;
            out->variantStart.push_back(static_cast<u32>(out->variants.size()));
            const u32 count = view->VariantCount(i);
            for (u32 v = count == 0 ? 0 : view->variantStart[i], end = v + count; v < end; ++v) {
                out->variants.push_back({fileOf[from.part][view->variants[v].file], text(view->variants[v].title)});
                if (dressed)
                    out->variantDressed.push_back(v < view->variantDressed.size() ? text(view->variantDressed[v]) : 0);
            }
        }
    }
    if (variants != 0)
        out->variantStart.push_back(static_cast<u32>(out->variants.size()));
    return out;
}

} // namespace

JoinedStorage JoinBuilds(std::span<const StorageBuildPart> parts) {
    std::vector<std::vector<u32>> fileOf;
    JoinedStorage out;
    out.list = JoinFiles(parts, fileOf);
    out.smart = JoinSmart(parts, fileOf);
    return out;
}

} // namespace whiteout::flakes::io

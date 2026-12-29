#include "io/smart/smart_view_builder.h"

#include "io/name_filter.h" // LowerAscii
#include "io/smart/name_folders.h"

#include <algorithm>

namespace whiteout::flakes::io {

namespace {

constexpr BrowseType kNotDrawn = BrowseType::Textures | BrowseType::FaceFx | BrowseType::M3Anims;

u64 NameKey(u32 parent, std::string_view name) {
    u64 hash = (0xCBF29CE484222325ull ^ parent) * 0x9E3779B97F4A7C15ull;
    for (const char c : name)
        hash = (hash ^ static_cast<u8>(LowerAscii(c))) * 0x100000001B3ull;
    return hash;
}

bool ContainsName(std::string_view s, std::string_view name) {
    return std::search(s.begin(), s.end(), name.begin(), name.end(), [](char a, char b) {
               return LowerAscii(a) == LowerAscii(b);
           }) != s.end();
}

/// Row numbers 0..@p count by @p keyOf, as ranges: @p start gets @p keys + 1.
template <typename F>
void SortInto(u32 count, u32 keys, F&& keyOf, std::vector<u32>& start, std::vector<u32>& out) {
    start.assign(keys + 1, 0);
    for (u32 i = 0; i < count; ++i)
        if (const u32 key = keyOf(i); key != kNoIndex)
            ++start[key + 1];
    for (u32 k = 0; k < keys; ++k)
        start[k + 1] += start[k];
    std::vector<u32> at(start.begin(), start.end() - 1);
    out.resize(start[keys]);
    for (u32 i = 0; i < count; ++i)
        if (const u32 key = keyOf(i); key != kNoIndex)
            out[at[key]++] = i;
}

} // namespace

SmartViewBuilder::SmartViewBuilder(const StorageList& list, const SmartWords& words) : list_(list), words_(words) {}

u32 SmartViewBuilder::Text(std::string_view s) {
    if (s.empty())
        return 0;
    const auto [it, fresh] = textAt_.try_emplace(std::string(s), static_cast<u32>(view_->text.size()));
    if (fresh) {
        view_->text.insert(view_->text.end(), s.begin(), s.end());
        view_->text.push_back('\0');
    }
    return it->second;
}

u32 SmartViewBuilder::Folder(u32 parent, std::string_view name, u32 rank) {
    // A game's own name may hold what parts a path's folders.
    std::string clean;
    if (name.find_first_of("\\/") != std::string_view::npos) {
        clean = name;
        for (char& c : clean)
            if (c == '\\' || c == '/')
                c = '-';
        name = clean;
    }
    for (u64 key = NameKey(parent, name);; ++key) {
        const auto [it, fresh] = folderAt_.try_emplace(key, static_cast<u32>(folders_.size()));
        if (fresh) {
            FolderRow row;
            row.name = Text(name);
            row.parent = parent;
            row.rank = rank;
            folders_.push_back(row);
        } else if (folders_[it->second].parent != parent || CompareNames(View(folders_[it->second].name), name) != 0) {
            continue;
        }
        return it->second;
    }
}

u32 SmartViewBuilder::Folders(u32 parent, std::string_view path) {
    while (!path.empty()) {
        const usize cut = path.find('\\');
        if (const std::string_view name = path.substr(0, cut); !name.empty())
            parent = Folder(parent, name);
        path = cut == std::string_view::npos ? std::string_view() : path.substr(cut + 1);
    }
    return parent;
}

u32 SmartViewBuilder::Row(u32 folder, std::string_view title, std::string_view note, u32 rank) {
    ItemRow item;
    item.folder = folder;
    item.title = Text(title);
    item.note = Text(note);
    item.rank = rank;
    items_.push_back(item);
    return static_cast<u32>(items_.size()) - 1;
}

u32 SmartViewBuilder::RowNamed(u32 folder, std::string_view name) {
    for (u64 key = NameKey(folder, name);; ++key) {
        const auto [it, fresh] = itemAt_.try_emplace(key, static_cast<u32>(items_.size()));
        if (fresh)
            return Row(folder);
        const ItemRow& item = items_[it->second];
        // One without a file yet was made for a name only its caller knows.
        if (item.folder == folder && item.first != kNoIndex &&
            CompareNames(list_.Name(puts_[item.first].file), name) == 0)
            return it->second;
    }
}

void SmartViewBuilder::Put(u32 row, u32 file, std::string_view title, std::string_view dressed) {
    const u32 at = static_cast<u32>(puts_.size());
    puts_.push_back({file, Text(title), Text(dressed), kNoIndex});
    ItemRow& item = items_[row];
    if (item.first == kNoIndex)
        item.first = at;
    else
        puts_[item.last].next = at;
    item.last = at;
}

void SmartViewBuilder::NoteVariants() {
    std::vector<u32> titles;
    std::string note;
    for (ItemRow& item : items_) {
        titles.clear();
        for (u32 p = item.first; p != kNoIndex; p = puts_[p].next)
            if (puts_[p].title != 0 && std::find(titles.begin(), titles.end(), puts_[p].title) == titles.end())
                titles.push_back(puts_[p].title);
        if (titles.size() == 1) {
            item.note = titles[0];
            continue;
        }
        note.clear();
        for (const u32 title : titles) {
            if (!note.empty())
                note += ", ";
            note += View(title);
        }
        item.note = Text(note);
    }
}

std::string_view SmartViewBuilder::ShownName(const ItemRow& item) const {
    return item.title != 0 ? View(item.title) : list_.Name(puts_[item.first].file);
}

bool SmartViewBuilder::Drawable(const ItemRow& item) const {
    return !Any(list_.files[puts_[item.first].file].Type() & kNotDrawn);
}

SmartViewBuilder::Contents SmartViewBuilder::Sorted() const {
    Contents in;
    const u32 folders = static_cast<u32>(folders_.size());
    SortInto(folders, folders, [&](u32 f) { return f == 0 ? kNoIndex : folders_[f].parent; }, in.folderStart,
             in.folders);
    SortInto(static_cast<u32>(items_.size()), folders, [&](u32 i) { return items_[i].folder; }, in.itemStart,
             in.items);
    return in;
}

// `marine\marine.m3` is one thing, and so it is one row. Images stay where they
// are: they are only seen when asked for. One folder is all a file leaves: the one
// above says what kind of thing it is.
void SmartViewBuilder::Lift() {
    struct Count {
        u32 drawables = 0;
        u32 folders = 0; ///< With drawables in them.
        u32 item = 0;    ///< One of the drawables.
    };
    std::vector<Count> counts(folders_.size());
    for (u32 i = 0; i < items_.size(); ++i)
        if (Drawable(items_[i])) {
            Count& in = counts[items_[i].folder];
            if (in.drawables++ == 0)
                // The folders above have something in one below them.
                for (u32 f = items_[i].folder; f != 0 && counts[folders_[f].parent].folders++ == 0; f = folders_[f].parent) {
                }
            in.item = i;
        }
    for (u32 f = 1; f < counts.size(); ++f) {
        const FolderRow& folder = folders_[f];
        if (counts[f].drawables != 1 || counts[f].folders != 0 || folder.parent == 0 || folder.keep)
            continue;
        ItemRow& item = items_[counts[f].item];
        // `bloodlust\target.mdx` says what it is by its folder.
        if (const std::string_view name = View(folder.name); !ContainsName(ShownName(item), name))
            item.title = Text(std::string(name) + " / " + std::string(ShownName(item)));
        item.folder = folder.parent;
    }
}

// Among more images than a folder is good for, nothing else would be found.
void SmartViewBuilder::PartTextures() {
    const Contents in = Sorted();
    const u32 count = static_cast<u32>(folders_.size());
    for (u32 f = 0; f < count; ++f) {
        const u32 folders = in.folderStart[f + 1] - in.folderStart[f], items = in.itemStart[f + 1] - in.itemStart[f];
        if (folders + items <= kLongFolder)
            continue;
        const auto first = in.items.begin() + in.itemStart[f], last = first + items;
        const usize drawables =
            static_cast<usize>(std::count_if(first, last, [&](u32 i) { return Drawable(items_[i]); }));
        if (folders + drawables == 0 || drawables == items)
            continue;
        const u32 textures = Folder(f, SmartWord::Textures, kLast);
        folders_[textures].flags |= StorageFolder::kMade;
        for (auto it = first; it != last; ++it)
            if (!Drawable(items_[*it]))
                items_[*it].folder = textures;
    }
}

void SmartViewBuilder::SplitLong() {
    const Contents in = Sorted();
    const u32 count = static_cast<u32>(folders_.size());
    std::vector<std::string_view> names;
    std::vector<u32> kids;
    for (u32 f = 0; f < count; ++f) {
        // A folder with a place of its own keeps it.
        kids.clear();
        for (u32 c = in.folderStart[f]; c < in.folderStart[f + 1]; ++c)
            if (folders_[in.folders[c]].rank == kByName)
                kids.push_back(in.folders[c]);
        const u32 folders = static_cast<u32>(kids.size()), items = in.itemStart[f + 1] - in.itemStart[f];
        if (folders + items <= kLongFolder)
            continue;
        // The text may move under the names while folders are made, so those come
        // after all of the sorting.
        names.clear();
        for (const u32 kid : kids)
            names.push_back(View(folders_[kid].name));
        for (u32 i = 0; i < items; ++i) {
            const ItemRow& item = items_[in.items[in.itemStart[f] + i]];
            names.push_back(item.sortAs != 0 ? View(item.sortAs) : NameStem(ShownName(item)));
        }
        const NameGroup all = GroupByName(names);
        const auto place = [&](auto&& self, const NameGroup& group, u32 folder) -> void {
            for (const NameGroup& each : group.groups) {
                // Always a new one: a folder already called so is among the rows.
                const bool other = each.name.empty();
                const u32 made = static_cast<u32>(folders_.size());
                folders_.push_back({Text(other ? words_[SmartWord::Other] : each.name), folder,
                                    other ? kLast : kByName, StorageFolder::kMade});
                self(self, each, made);
            }
            if (folder != f)
                for (const u32 row : group.rows) {
                    if (row < folders)
                        folders_[kids[row]].parent = folder;
                    else
                        items_[in.items[in.itemStart[f] + row - folders]].folder = folder;
                }
        };
        place(place, all, f);
    }
}

void SmartViewBuilder::Emit() {
    const Contents in = Sorted();
    std::vector<u8> live(folders_.size(), 0);
    live[0] = 1;
    for (const ItemRow& item : items_)
        for (u32 f = item.folder; live[f] == 0; f = folders_[f].parent)
            live[f] = 1;

    StorageView& view = *view_;
    struct Next {
        u32 folder;
        u32 flags;
    };
    std::vector<Next> order{{0, 0}};
    std::vector<u32> rows;
    std::vector<std::pair<std::string_view, u32>> named;
    view.folders.push_back({});
    view.itemFile.reserve(items_.size());
    const auto byName = [&](const auto& a, const auto& b) {
        if (items_[a.second].rank != items_[b.second].rank)
            return items_[a.second].rank < items_[b.second].rank;
        const int d = CompareNames(a.first, b.first);
        return d != 0 ? d < 0 : a.second < b.second;
    };
    bool titles = false, notes = false, headings = false, words = false, variants = false;
    for (const ItemRow& item : items_) {
        titles |= item.title != 0;
        notes |= item.note != 0;
        headings |= item.heading != 0;
        words |= item.words != 0;
        variants |= item.first != item.last;
    }
    if (variants)
        view.variantStart.reserve(items_.size() + 1);
    const bool dressed = std::any_of(puts_.begin(), puts_.end(), [](const PutRow& put) { return put.dressed != 0; });
    for (u32 at = 0; at < order.size(); ++at) {
        const auto [f, flags] = order[at];
        rows.clear();
        for (u32 c = in.folderStart[f]; c < in.folderStart[f + 1]; ++c)
            if (live[in.folders[c]] != 0)
                rows.push_back(in.folders[c]);
        std::sort(rows.begin(), rows.end(), [&](u32 a, u32 b) {
            const FolderRow &x = folders_[a], &y = folders_[b];
            return x.rank != y.rank ? x.rank < y.rank : CompareNames(View(x.name), View(y.name)) < 0;
        });
        view.folders[at].firstFolder = static_cast<u32>(order.size());
        view.folders[at].folderCount = static_cast<u32>(rows.size());
        for (const u32 child : rows) {
            StorageFolder made;
            made.name = folders_[child].name;
            made.parent = at;
            made.flags = folders_[child].flags | (flags & StorageFolder::kPlaceholders);
            view.folders.push_back(made);
            order.push_back({child, made.flags});
        }

        named.clear();
        for (u32 i = in.itemStart[f]; i < in.itemStart[f + 1]; ++i)
            named.emplace_back(ShownName(items_[in.items[i]]), in.items[i]);
        // Files the storage already had in this order mostly still are.
        if (!std::is_sorted(named.begin(), named.end(), byName))
            std::sort(named.begin(), named.end(), byName);
        view.folders[at].firstItem = static_cast<u32>(view.itemFile.size());
        view.folders[at].itemCount = static_cast<u32>(named.size());
        BrowseType types = BrowseType::None;
        for (const auto& [name, i] : named) {
            const ItemRow& item = items_[i];
            view.itemFile.push_back(puts_[item.first].file);
            if (titles)
                view.itemTitle.push_back(item.title);
            if (notes)
                view.itemNote.push_back(item.note);
            if (headings)
                view.itemHeading.push_back(item.heading);
            if (words)
                view.itemWords.push_back(item.words);
            types = types | list_.files[puts_[item.first].file].Type();
            if (!variants)
                continue;
            view.variantStart.push_back(static_cast<u32>(view.variants.size()));
            if (item.first != item.last)
                for (u32 p = item.first; p != kNoIndex; p = puts_[p].next) {
                    view.variants.push_back({puts_[p].file, puts_[p].title});
                    if (dressed)
                        view.variantDressed.push_back(puts_[p].dressed);
                }
        }
        view.folders[at].types = types;
    }
    if (variants)
        view.variantStart.push_back(static_cast<u32>(view.variants.size()));
    for (usize f = view.folders.size() - 1; f > 0; --f) {
        StorageFolder& parent = view.folders[view.folders[f].parent];
        parent.types = parent.types | view.folders[f].types;
    }
}

StorageViewPtr SmartViewBuilder::Finish(bool lift) {
    std::erase_if(items_, [](const ItemRow& item) { return item.first == kNoIndex; });
    if (lift)
        Lift();
    PartTextures();
    SplitLong();
    Emit();
    return std::move(view_);
}

} // namespace whiteout::flakes::io

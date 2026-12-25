#pragma once

// Which of its variants each card of the grid shows (Warcraft III's Classic,
// Reforged and Definitive files of one model): the first, until the user turns
// the card to another. Kept apart from the panel so it can be tested without a
// frame.

#include "io/storage_list.h"

#include <unordered_map>
#include <utility>

namespace whiteout::flakes::tools {

class ExplorerCards {
public:
    // The place, among the variants of @p item, of the one its card shows.
    u32 VariantOf(const io::StorageView& view, u32 item) const {
        const u32 count = view.VariantCount(item);
        const auto it = count == 0 || turned_.empty() ? turned_.end() : turned_.find(view.FileOf(item));
        if (it == turned_.end())
            return 0;
        const io::StorageView::Variant* variants = &view.variants[view.variantStart[item]];
        // A file may be there twice, under two names; and a newer list may have
        // it in another place.
        if (it->second.variant < count && variants[it->second.variant].file == it->second.file)
            return it->second.variant;
        for (u32 v = 0; v < count; ++v)
            if (variants[v].file == it->second.file)
                return v;
        return 0;
    }
    // The file the card of @p item shows.
    u32 FileOf(const io::StorageView& view, u32 item) const {
        return view.VariantCount(item) == 0 ? view.FileOf(item)
                                            : view.variants[view.variantStart[item] + VariantOf(view, item)].file;
    }

    void Turn(const io::StorageView& view, u32 item, u32 variant) {
        turned_[view.FileOf(item)] = {view.variants[view.variantStart[item] + variant].file, variant};
    }
    // Turn the card of @p item to @p file, when it is one of its variants.
    void TurnTo(const io::StorageView& view, u32 item, u32 file) {
        if (FileOf(view, item) == file)
            return;
        for (u32 v = 0; v < view.VariantCount(item); ++v)
            if (view.variants[view.variantStart[item] + v].file == file)
                return Turn(view, item, v);
    }

    // A newer list has the same files under other numbers: @p again gives them,
    // kNoIndex for one that is gone.
    template <typename F>
    void Renumber(F&& again) {
        for (auto& [file, shown] : std::exchange(turned_, {}))
            if (const u32 key = again(file), now = again(shown.file); key != io::kNoIndex && now != io::kNoIndex)
                turned_[key] = {now, shown.variant};
    }
    void Clear() {
        turned_.clear();
    }

private:
    struct Shown {
        u32 file = 0;
        u32 variant = 0;
    };
    std::unordered_map<u32, Shown> turned_; // by the item's own file
};

} // namespace whiteout::flakes::tools

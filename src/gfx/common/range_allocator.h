#pragma once

// ============================================================================
// Ranges of one large allocation: which bytes of [0, capacity) are taken.
//
// The smallest free range that fits is used, and a range given back joins its
// free neighbours, so a block emptied by one model is whole for the next.
// Nothing here touches a graphics API or waits for the card: the owner gives a
// range back once the card is done with it.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <iterator>
#include <map>
#include <set>
#include <utility>

namespace whiteout::flakes::gfx {

class RangeAllocator {
public:
    static constexpr u64 kNone = ~u64{0};

    explicit RangeAllocator(u64 capacity) : capacity_(capacity) {
        Add(0, capacity);
    }

    /// Where @p size bytes, a multiple of @p alignment from the start, were
    /// taken; kNone when no free range holds them.
    u64 Take(u64 size, u64 alignment) {
        for (auto it = bySize_.lower_bound({size, 0}); it != bySize_.end(); ++it) {
            const auto [free, offset] = *it;
            const u64 at = (offset + alignment - 1) / alignment * alignment;
            if (at + size > offset + free)
                continue;
            Remove(offset, free);
            if (at > offset)
                Add(offset, at - offset);
            if (at + size < offset + free)
                Add(at + size, offset + free - at - size);
            return at;
        }
        return kNone;
    }

    /// Gives back what Take(@p size, ...) answered with @p offset.
    void Give(u64 offset, u64 size) {
        auto next = byOffset_.lower_bound(offset);
        if (next != byOffset_.begin()) {
            const auto [before, length] = *std::prev(next);
            if (before + length == offset) {
                Remove(before, length);
                offset = before;
                size += length;
            }
        }
        next = byOffset_.lower_bound(offset);
        if (next != byOffset_.end() && next->first == offset + size) {
            const auto [after, length] = *next;
            Remove(after, length);
            size += length;
        }
        Add(offset, size);
    }

    /// Nothing is taken.
    bool Empty() const {
        return byOffset_.size() == 1 && byOffset_.begin()->second == capacity_;
    }

private:
    void Add(u64 offset, u64 size) {
        byOffset_.emplace(offset, size);
        bySize_.emplace(size, offset);
    }
    void Remove(u64 offset, u64 size) {
        byOffset_.erase(offset);
        bySize_.erase({size, offset});
    }

    u64 capacity_ = 0;
    std::map<u64, u64> byOffset_;           ///< The free ranges: offset, size.
    std::set<std::pair<u64, u64>> bySize_; ///< The same: size, offset.
};

} // namespace whiteout::flakes::gfx

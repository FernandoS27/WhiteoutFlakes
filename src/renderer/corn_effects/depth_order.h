#pragma once

#include "whiteout/flakes/types.h"

#include <algorithm>
#include <array>
#include <bit>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::renderer::corn_effects {

/// The particles of an effect from the farthest to the nearest, those at one
/// depth in the order they were added. A radix sort over the depth's bits: an
/// effect may put tens of thousands in order every frame.
class DepthOrder {
public:
    struct Item {
        u32 key; ///< Grows as the depth falls.
        u32 packet;
        u32 particle;
    };

    void Clear() {
        items_.clear();
    }
    bool Empty() const {
        return items_.empty();
    }

    void Add(f32 depth, u32 packet, u32 particle) {
        // Adding 0 makes -0 a 0. A float's bits grow with it, or against it
        // where it is negative.
        const u32 bits = std::bit_cast<u32>(depth + 0.0f);
        items_.push_back({(bits >> 31) != 0 ? bits : ~(bits | 0x80000000u), packet, particle});
    }

    std::span<const Item> Sorted() {
        constexpr std::size_t kFewItems = 512;
        if (items_.size() < kFewItems) {
            std::stable_sort(items_.begin(), items_.end(), [](const Item& a, const Item& b) { return a.key < b.key; });
            return items_;
        }
        constexpr u32 kBits = 11, kBuckets = 1u << kBits, kPasses = 3;
        std::array<std::array<u32, kBuckets>, kPasses> counts{};
        for (const Item& item : items_)
            for (u32 pass = 0; pass < kPasses; ++pass)
                ++counts[pass][(item.key >> (pass * kBits)) % kBuckets];
        other_.resize(items_.size());
        for (u32 pass = 0; pass < kPasses; ++pass) {
            u32 at = 0;
            for (u32& count : counts[pass])
                at += std::exchange(count, at);
            for (const Item& item : items_)
                other_[counts[pass][(item.key >> (pass * kBits)) % kBuckets]++] = item;
            items_.swap(other_);
        }
        return items_;
    }

private:
    std::vector<Item> items_;
    std::vector<Item> other_;
};

} // namespace whiteout::flakes::renderer::corn_effects

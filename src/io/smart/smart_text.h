#pragma once

// Words, counts and spare hands: what the rules of several games' Smart views
// (d4/, d2r/) are written with.

#include "whiteout/flakes/types.h"

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes::io::smart_text {

/// Counts by key, remembering which came first: that one leads among equals.
template <typename Key>
class Tally {
public:
    void Add(const Key& key, u32 n = 1) {
        for (auto& [known, count] : counts_)
            if (known == key) {
                count += n;
                return;
            }
        counts_.emplace_back(key, n);
    }
    bool Empty() const {
        return counts_.empty();
    }
    /// @brief The most common key; not of an empty one.
    const Key& Most() const {
        return Best().first;
    }
    u32 MostCount() const {
        return counts_.empty() ? 0 : Best().second;
    }
    u32 Of(const Key& key) const {
        for (const auto& [known, count] : counts_)
            if (known == key)
                return count;
        return 0;
    }
    u32 Total() const {
        u32 sum = 0;
        for (const auto& each : counts_)
            sum += each.second;
        return sum;
    }
    const std::vector<std::pair<Key, u32>>& All() const {
        return counts_;
    }

private:
    const std::pair<Key, u32>& Best() const {
        usize best = 0;
        for (usize i = 1; i < counts_.size(); ++i)
            if (counts_[i].second > counts_[best].second)
                best = i;
        return counts_[best];
    }
    std::vector<std::pair<Key, u32>> counts_;
};

/// @brief The parts of @p s between any of @p marks, without the empty ones.
std::vector<std::string_view> SplitAt(std::string_view s, std::string_view marks);
std::string Join(std::span<const std::string> words, std::string_view between = " ");
std::string Join(std::span<const std::string_view> words, std::string_view between = " ");
/// @brief @p s with a capital first letter; the others stay as they are.
std::string Capital(std::string_view s);
/// @brief The letters and digits of @p s alone, in lower case.
std::string Fold(std::string_view s);
/// @brief @p s with every run of blanks as one, and none at its ends.
std::string Tidy(std::string_view s);
inline bool IsDigits(std::string_view s) {
    return !s.empty() && s.find_first_not_of("0123456789") == std::string_view::npos;
}

/// @brief @p s with its ASCII letters in lower case.
std::string Lower(std::string_view s);

/// @brief Call @p each with every index below @p count, several at a time.
void InParallel(usize count, const std::function<void(usize)>& each);

} // namespace whiteout::flakes::io::smart_text

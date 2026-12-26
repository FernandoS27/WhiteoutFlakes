#pragma once

// Splits the file name of a creature into words. They are written as one there,
// `viciouswarfoxalliance`, and in English in every install.

#include "io/smart/wow/word_cutter.h"

#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::io::wow::smart {

using WordList = std::vector<std::string_view>;
using WordSpan = std::span<const std::string_view>;

/// @brief Whether @p word is one of @p list, words with a space between them.
bool IsOneOf(std::string_view word, std::string_view list);
/// @brief Calls @p each with every word of @p list.
template <typename F>
void EachWord(std::string_view list, F&& each) {
    while (!list.empty()) {
        const usize end = list.find(' ');
        if (end != 0)
            each(list.substr(0, end));
        list = end == std::string_view::npos ? std::string_view() : list.substr(end + 1);
    }
}
inline bool IsNumber(std::string_view word) {
    return !word.empty() && word.front() >= '0' && word.front() <= '9';
}
/// @brief Whether a file has no name in the list, only its id or `encrypted21`.
bool IsNameless(std::string_view stem);

class CreatureWords {
public:
    CreatureWords();
    CreatureWords(const CreatureWords&) = delete;
    CreatureWords& operator=(const CreatureWords&) = delete;

    /// @brief Know the words of @p name, a creature's: a new patch has words that our
    ///        own list has not. Before the first Of().
    void Learn(std::string_view name);
    /// @brief `bearmount2` as `bear`, `mount`, `2`, all parts of @p stem.
    WordList Of(std::string_view stem) const;

private:
    struct Hash {
        using is_transparent = void;
        usize operator()(std::string_view text) const {
            return std::hash<std::string_view>{}(text);
        }
    };
    double Cost(std::string_view word) const;

    std::unordered_set<std::string_view> own_;
    std::unordered_set<std::string, Hash, std::equal_to<>> learned_;
    WordCutter cutter_;
};

} // namespace whiteout::flakes::io::wow::smart

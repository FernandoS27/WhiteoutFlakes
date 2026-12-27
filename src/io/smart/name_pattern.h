#pragma once

// Regular expressions over file names, for rules that are asked of a hundred
// thousand names: compiled once, and a name is only looked at where a match can
// begin. The syntax is Python's as far as the rules use it: groups, `(?:)`,
// `(?i:)`, classes, \d \w \s \b, greedy and lazy counts, and looking ahead and
// back. It works on bytes: a letter beyond ASCII can stand by itself in a pattern
// but not in a class. Groups after the ninth keep nothing.

#include "whiteout/flakes/types.h"

#include <array>
#include <bitset>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

class NamePattern {
public:
    static constexpr usize kGroups = 10;
    enum class Letters { Exact, AnyCase };

    /// @brief A mistake in @p pattern makes one that matches nothing (Valid).
    explicit NamePattern(std::string_view pattern, Letters letters = Letters::Exact);

    bool Valid() const {
        return valid_;
    }

    /// Where a match is, and its groups.
    struct Match {
        std::array<i32, 2 * kGroups> at{};
        std::string_view of;

        usize Begin() const {
            return static_cast<usize>(at[0]);
        }
        usize End() const {
            return static_cast<usize>(at[1]);
        }
        bool Has(usize group) const {
            return at[2 * group + 1] >= 0;
        }
        /// @brief Group @p group, empty when it took no part. 0 is the match.
        std::string_view operator[](usize group) const {
            return Has(group) ? of.substr(static_cast<usize>(at[2 * group]),
                                          static_cast<usize>(at[2 * group + 1] - at[2 * group]))
                              : std::string_view();
        }
    };

    /// @brief The first match in @p s from @p from on.
    std::optional<Match> Find(std::string_view s, usize from = 0) const;
    /// @brief The match that begins where @p s does.
    std::optional<Match> FindAtStart(std::string_view s) const;
    bool In(std::string_view s) const {
        return Find(s).has_value();
    }
    bool Starts(std::string_view s) const {
        return FindAtStart(s).has_value();
    }
    /// @brief Whether it can match @p s from end to end.
    bool Whole(std::string_view s) const;

    /// @brief @p s with @p with in the place of every match, or of the first
    ///        @p most. `\1` in it is a group.
    std::string Replace(std::string_view s, std::string_view with, usize most = 0) const;
    /// @brief Every match.
    std::vector<std::string_view> All(std::string_view s) const;
    /// @brief What stands between the matches, empty parts too.
    std::vector<std::string_view> Split(std::string_view s) const;

private:
    using Bytes = std::bitset<256>;
    enum class Op : u8 {
        Byte,
        Set,
        Count, ///< One set, several times.
        Split,
        Switch, ///< Many branches: those the next byte allows.
        Jump,
        Save,
        Moved, ///< A round of a loop that took nothing ends the loop.
        Begin,
        End,
        Edge,
        NoEdge,
        Look,
        Done,
    };
    struct Step {
        Op op = Op::Done;
        bool greedy = true; ///< Of Count; of Look whether it has to be found.
        u8 byte = 0;
        u32 x = 0, y = 0; ///< Where to go on; Set and Count: the set.
        u32 least = 0, most = 0;
    };
    struct Branches {
        std::array<u16, 258> start{}; ///< Into order, by the next byte; 256 is the end of the name.
        std::vector<u32> order;
    };
    struct Node;
    class Parser;
    class Compiler;
    class Run;

    static constexpr usize kSlots = 2 * kGroups + 6; ///< Groups, then loops.

    std::vector<Step> steps_;
    std::vector<Bytes> sets_;
    std::vector<Branches> branches_;
    Bytes first_;            ///< What a match can begin with.
    bool anywhere_ = false;  ///< It can match nothing at all, so first_ does not help.
    bool atStart_ = false;   ///< Only at the start.
    bool valid_ = false;
};

} // namespace whiteout::flakes::io

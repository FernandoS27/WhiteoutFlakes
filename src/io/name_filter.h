#pragma once

// The text a filter box holds, split once and asked of many names.
//
//   peasant        case-insensitive substring
//   *.mdx, foot?an `*` / `?` make the term a glob matched against the WHOLE name
//   a,b            comma-separated terms are OR'd (spaces around them are trimmed,
//                  so a term may itself contain spaces)
//   -portrait      a leading '-' excludes; an exclusion beats every include
//
// An empty pattern — or one with only exclusions — passes everything not
// excluded.

#include "whiteout/flakes/types.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

/// ASCII lower case, as every storage here compares its names.
constexpr char LowerAscii(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

class NameFilter {
public:
    struct Term {
        std::string text; ///< Lower case.
        bool exclude = false;
        bool glob = false;
    };

    NameFilter() = default;
    explicit NameFilter(std::string_view pattern);

    bool Empty() const {
        return terms_.empty();
    }
    std::span<const Term> Terms() const {
        return terms_;
    }
    /// Whether any term must hit, rather than none.
    bool HasInclude() const {
        return include_;
    }
    bool Matches(std::string_view name) const;

    /// @p term against the whole of @p name, already in lower case.
    static bool Hits(const Term& term, std::string_view name);

private:
    std::vector<Term> terms_;
    bool include_ = false;
};

/// @brief Does @p name pass the filter box's @p pattern? For one name; a list
///        is asked through a NameFilter.
bool MatchesFilter(std::string_view name, std::string_view pattern);

} // namespace whiteout::flakes::io

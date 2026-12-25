#include "io/name_filter.h"

namespace whiteout::flakes::io {

namespace {

// `*` (any run) / `?` (any one char) against the whole string, both already
// lowercased. Iterative with one backtrack point, so a pattern of nothing but
// stars can't blow the stack on a long name.
bool GlobMatch(std::string_view pat, std::string_view s) {
    usize pi = 0, si = 0, star = std::string_view::npos, mark = 0;
    while (si < s.size()) {
        if (pi < pat.size() && pat[pi] == '*') {
            star = pi++;
            mark = si;
        } else if (pi < pat.size() && (pat[pi] == '?' || pat[pi] == s[si])) {
            ++pi;
            ++si;
        } else if (star != std::string_view::npos) {
            pi = star + 1;
            si = ++mark;
        } else {
            return false;
        }
    }
    while (pi < pat.size() && pat[pi] == '*')
        ++pi;
    return pi == pat.size();
}

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
        s.remove_suffix(1);
    return s;
}

std::string Lowered(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        c = LowerAscii(c);
    return out;
}

} // namespace

NameFilter::NameFilter(std::string_view pattern) {
    for (usize i = 0; i <= pattern.size();) {
        const usize comma = pattern.find(',', i);
        std::string_view term = Trim(pattern.substr(i, comma - i));
        i = comma == std::string_view::npos ? pattern.size() + 1 : comma + 1;
        const bool exclude = !term.empty() && term.front() == '-';
        if (exclude)
            term.remove_prefix(1);
        if (term.empty())
            continue;
        terms_.push_back({Lowered(term), exclude, term.find_first_of("*?") != std::string_view::npos});
        include_ = include_ || !exclude;
    }
}

bool NameFilter::Hits(const Term& term, std::string_view name) {
    return term.glob ? GlobMatch(term.text, name) : name.find(term.text) != std::string_view::npos;
}

bool NameFilter::Matches(std::string_view name) const {
    const std::string hay = Lowered(name);
    bool included = !include_;
    for (const Term& term : terms_) {
        if (term.exclude ? Hits(term, hay) : !included && Hits(term, hay)) {
            if (term.exclude)
                return false; // an exclusion beats every include
            included = true;
        }
    }
    return included;
}

bool MatchesFilter(std::string_view name, std::string_view pattern) {
    return NameFilter(pattern).Matches(name);
}

} // namespace whiteout::flakes::io

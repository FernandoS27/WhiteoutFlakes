#include "io/smart/wow/word_cutter.h"

#include "io/name_filter.h" // LowerAscii

#include <algorithm>
#include <limits>

namespace whiteout::flakes::io::wow::smart {

namespace {

bool IsDigit(char c) {
    return c >= '0' && c <= '9';
}
bool IsLower(char c) {
    return c >= 'a' && c <= 'z';
}

} // namespace

const std::vector<std::string>& WordCutter::Cut(std::string_view run) const {
    const auto [it, fresh] = cut_.try_emplace(std::string(run));
    std::vector<std::string>& out = it->second;
    if (!fresh)
        return out;
    struct Best {
        double cost = std::numeric_limits<double>::infinity();
        usize from = 0;
    };
    std::vector<Best> best(run.size() + 1);
    best[0].cost = 0.0;
    for (usize end = 1; end <= run.size(); ++end)
        for (usize from = end - std::min(end, longest_); from < end; ++from)
            // A hair less is not less: sums in another order differ by that.
            if (const double cost = best[from].cost + cost_(run.substr(from, end - from));
                cost < best[end].cost - 1e-9)
                best[end] = {cost, from};
    for (usize end = run.size(); end > 0; end = best[end].from)
        out.emplace_back(run.substr(best[end].from, end - best[end].from));
    std::reverse(out.begin(), out.end());
    return out;
}

std::vector<std::string_view> RunsOf(std::string_view stem) {
    std::vector<std::string_view> out;
    for (usize i = 0; i < stem.size();) {
        const auto same = IsLower(stem[i]) ? IsLower : IsDigit(stem[i]) ? IsDigit : nullptr;
        if (!same) {
            ++i;
            continue;
        }
        usize end = i + 1;
        while (end < stem.size() && same(stem[end]))
            ++end;
        out.push_back(stem.substr(i, end - i));
        i = end;
    }
    return out;
}

std::string Squeezed(std::string_view text) {
    std::string out;
    for (const char each : text)
        if (const char c = static_cast<char>(LowerAscii(each)); IsLower(c) || IsDigit(c))
            out.push_back(c);
    return out;
}

} // namespace whiteout::flakes::io::wow::smart

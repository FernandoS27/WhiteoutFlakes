#pragma once

// The lines of Warcraft III's text tables, read the one way for all of them.

#include "whiteout/flakes/types.h"

#include <algorithm>
#include <cctype>
#include <span>
#include <string_view>

namespace whiteout::flakes::io {

inline char LowerAscii(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

inline bool SameNoCase(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return LowerAscii(x) == LowerAscii(y); });
}

inline std::string_view TrimEnd(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.remove_suffix(1);
    return text;
}

/// Each line that is neither blank nor a `//` comment, its end trimmed.
template <class Each>
void ForEachLine(std::span<const u8> bytes, const Each& each) {
    std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (text.starts_with("\xEF\xBB\xBF"))
        text.remove_prefix(3);
    while (!text.empty()) {
        const auto end = text.find('\n');
        const std::string_view line = TrimEnd(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (!line.empty() && !line.starts_with("//"))
            each(line);
    }
}

} // namespace whiteout::flakes::io

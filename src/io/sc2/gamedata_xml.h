#pragma once

// ============================================================================
// A tag scanner for StarCraft II's and Heroes' GameData catalogs: machine-
// written XML, every attribute double-quoted, no entities in the values read.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <optional>
#include <string>
#include <string_view>

namespace whiteout::flakes::io::gamedata {

inline constexpr usize kNpos = std::string_view::npos;

inline bool IsNameChar(char c) {
    return c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '/' && c != '>';
}

// One element: its name, the attribute text after the name, and its body
// (empty when self-closing). It spans [begin, end).
struct Tag {
    std::string_view name;
    std::string_view attrs;
    std::string_view body;
    usize begin = kNpos;
    usize end = kNpos;
};

// The next element at or after @p from, skipping declarations, comments and
// closing tags. None of the elements read here nests in one of its own name.
inline std::optional<Tag> NextTag(std::string_view s, usize from) {
    while (from < s.size()) {
        const usize lt = s.find('<', from);
        if (lt == kNpos || lt + 1 >= s.size())
            return std::nullopt;
        if (s.compare(lt, 4, "<!--") == 0) {
            const usize e = s.find("-->", lt);
            if (e == kNpos)
                return std::nullopt;
            from = e + 3;
            continue;
        }
        if (s[lt + 1] == '?' || s[lt + 1] == '/' || s[lt + 1] == '!') {
            const usize e = s.find('>', lt);
            if (e == kNpos)
                return std::nullopt;
            from = e + 1;
            continue;
        }
        usize nameEnd = lt + 1;
        while (nameEnd < s.size() && IsNameChar(s[nameEnd]))
            ++nameEnd;
        usize gt = nameEnd;
        for (bool quoted = false; gt < s.size() && (quoted || s[gt] != '>'); ++gt)
            quoted = (s[gt] == '"') ? !quoted : quoted;
        if (gt >= s.size())
            return std::nullopt;
        Tag t;
        t.begin = lt;
        t.name = s.substr(lt + 1, nameEnd - lt - 1);
        const bool selfClosing = s[gt - 1] == '/';
        t.attrs = s.substr(nameEnd, (selfClosing ? gt - 1 : gt) - nameEnd);
        if (selfClosing) {
            t.end = gt + 1;
            return t;
        }
        std::string close = "</";
        close.append(t.name);
        usize c = s.find(close, gt + 1);
        while (c != kNpos && c + close.size() < s.size() && IsNameChar(s[c + close.size()]))
            c = s.find(close, c + 1);
        if (c == kNpos) {
            t.body = s.substr(gt + 1);
            t.end = s.size();
            return t;
        }
        t.body = s.substr(gt + 1, c - gt - 1);
        const usize e = s.find('>', c);
        t.end = (e == kNpos) ? s.size() : e + 1;
        return t;
    }
    return std::nullopt;
}

template <class Fn>
void ForEachAttr(std::string_view attrs, Fn&& fn) {
    usize p = 0;
    while (p < attrs.size()) {
        const usize eq = attrs.find('=', p);
        if (eq == kNpos)
            return;
        usize k = p;
        while (k < eq && !IsNameChar(attrs[k]))
            ++k;
        usize kEnd = eq;
        while (kEnd > k && (attrs[kEnd - 1] == ' ' || attrs[kEnd - 1] == '\t'))
            --kEnd;
        const usize open = attrs.find('"', eq);
        if (open == kNpos)
            return;
        const usize close = attrs.find('"', open + 1);
        if (close == kNpos)
            return;
        fn(attrs.substr(k, kEnd - k), attrs.substr(open + 1, close - open - 1));
        p = close + 1;
    }
}

inline std::optional<std::string_view> Attr(std::string_view attrs, std::string_view name) {
    std::optional<std::string_view> out;
    ForEachAttr(attrs, [&](std::string_view k, std::string_view v) {
        if (!out && k == name)
            out = v;
    });
    return out;
}

} // namespace whiteout::flakes::io::gamedata

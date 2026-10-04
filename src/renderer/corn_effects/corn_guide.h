#pragma once

// ============================================================================
// A PopcornFX emitter's visibility guide (`animVisibilityGuide`), read as the
// game reads it: `ParseAnimationStates` (0x14031C610) splits comma tokens,
// `always[=on|off]` the default (on unless a value other than "on" follows),
// `name` or `name=on` the on-list, `name=<anything else>` the off-list; and
// `SetCurrentAnimationName` (0x14031CAC0) flips the default when the playing
// animation's name holds, case ignored, a name from the list opposite it. So a
// bare name does nothing without `always=off`.
//
// Header-only and free of the effect runtime, so the editor asks the same
// question the emitter does.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <cctype>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer::corn_effects {

struct CornGuide {
    bool defaultOn = true;
    std::vector<std::string> on;
    std::vector<std::string> off;

    static CornGuide Parse(const std::string& guide) {
        CornGuide out;
        usize at = 0;
        while (at <= guide.size()) {
            const usize comma = guide.find(',', at);
            std::string token = Trim(guide.substr(at, comma == std::string::npos ? std::string::npos : comma - at));
            at = comma == std::string::npos ? guide.size() + 1 : comma + 1;
            if (token.empty())
                continue;
            bool enabled = true;
            const usize eq = token.find('=');
            if (eq != std::string::npos) {
                enabled = Same(Trim(token.substr(eq + 1)), "on");
                token = Trim(token.substr(0, eq));
            }
            if (Same(token, "always"))
                out.defaultOn = enabled;
            else
                (enabled ? out.on : out.off).push_back(token);
        }
        return out;
    }

    /// Whether the effect plays under the animation named @p name.
    bool Allows(const std::string& name) const {
        for (const std::string& s : defaultOn ? off : on)
            if (Contains(name, s))
                return !defaultOn;
        return defaultOn;
    }

    static bool Same(const std::string& a, const std::string& b) {
        if (a.size() != b.size())
            return false;
        for (usize i = 0; i < a.size(); ++i)
            if (Lower(a[i]) != Lower(b[i]))
                return false;
        return true;
    }
    static bool Contains(const std::string& haystack, const std::string& needle) {
        if (needle.empty())
            return true;
        for (usize i = 0; i + needle.size() <= haystack.size(); ++i) {
            bool match = true;
            for (usize j = 0; j < needle.size() && match; ++j)
                match = Lower(haystack[i + j]) == Lower(needle[j]);
            if (match)
                return true;
        }
        return false;
    }

private:
    static char Lower(char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    static std::string Trim(std::string s) {
        usize lo = 0;
        while (lo < s.size() && std::isspace(static_cast<unsigned char>(s[lo])))
            ++lo;
        s.erase(0, lo);
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
            s.pop_back();
        return s;
    }
};

} // namespace whiteout::flakes::renderer::corn_effects

#include "edit/corn_guide.h"

#include <algorithm>
#include <cctype>

namespace whiteout::flakes::edit {

namespace {

std::string_view Trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return s;
}

char Lower(char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

bool SameText(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return Lower(x) == Lower(y); });
}

} // namespace

CornGuide DecodeCornGuide(std::string_view guide) {
    CornGuide out;
    // Every name with its state first: the default can come after them.
    std::vector<std::pair<std::string, bool>> named;
    while (!guide.empty()) {
        const std::size_t comma = guide.find(',');
        std::string_view token = Trim(guide.substr(0, comma));
        guide = comma == std::string_view::npos ? std::string_view{} : guide.substr(comma + 1);
        if (token.empty())
            continue;
        bool on = true;
        if (const std::size_t eq = token.find('='); eq != std::string_view::npos) {
            on = SameText(Trim(token.substr(eq + 1)), "on");
            token = Trim(token.substr(0, eq));
        }
        if (SameText(token, "always"))
            out.alwaysOn = on;
        else if (!token.empty())
            named.emplace_back(std::string(token), on);
    }
    for (const auto& [name, on] : named) {
        const bool repeat = std::any_of(out.exceptions.begin(), out.exceptions.end(),
                                        [&](const std::string& e) { return SameText(e, name); });
        if (on != out.alwaysOn && !repeat)
            out.exceptions.push_back(name);
    }
    return out;
}

std::string EncodeCornGuide(const CornGuide& guide) {
    std::string out = guide.alwaysOn ? "Always=On" : "Always=Off";
    const char* state = guide.alwaysOn ? "=Off" : "=On";
    for (const std::string& name : guide.exceptions)
        out += ", " + name + state;
    return out;
}

bool CornGuideMatches(std::string_view exception, std::string_view animation) {
    if (exception.empty())
        return false;
    const auto hit = std::search(animation.begin(), animation.end(), exception.begin(), exception.end(),
                                 [](char a, char b) { return Lower(a) == Lower(b); });
    return hit != animation.end();
}

bool CornGuideShows(const CornGuide& guide, std::string_view animation) {
    for (const std::string& name : guide.exceptions)
        if (CornGuideMatches(name, animation))
            return !guide.alwaysOn;
    return guide.alwaysOn;
}

} // namespace whiteout::flakes::edit

#include "io/d4/d4_paths.h"

#include <cctype>

namespace whiteout::flakes::io {

namespace {

bool EqualsIgnoringCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    return true;
}

bool IsSlash(char c) {
    return c == '/' || c == '\\';
}

} // namespace

bool D4IsCascPath(std::string_view path) {
    return path.size() >= kD4CascRoot.size() && EqualsIgnoringCase(path.substr(0, kD4CascRoot.size()), kD4CascRoot);
}

sno::SnoGroup D4GroupOfPath(std::string_view path) {
    if (!D4IsCascPath(path))
        return sno::SnoGroup::None;
    // tier / group / name.ext, after the root
    std::string_view rest = path.substr(kD4CascRoot.size());
    std::size_t const tierEnd = rest.find_first_of("/\\");
    if (tierEnd == std::string_view::npos)
        return sno::SnoGroup::None;
    rest = rest.substr(tierEnd + 1);
    std::size_t const groupEnd = rest.find_first_of("/\\");
    if (groupEnd == std::string_view::npos)
        return sno::SnoGroup::None;
    std::string_view const folder = rest.substr(0, groupEnd);
    std::size_t const dot = rest.rfind('.');
    std::string_view const ext = dot == std::string_view::npos ? std::string_view{} : rest.substr(dot + 1);
    for (int i = 1; i < 256; ++i) {
        auto const g = static_cast<sno::SnoGroup>(i);
        const char* gext = sno::snoGroupExtension(g);
        if (gext && EqualsIgnoringCase(folder, sno::snoGroupDir(g)) && EqualsIgnoringCase(ext, gext))
            return g;
    }
    return sno::SnoGroup::None;
}

std::string D4NameOfPath(std::string_view path) {
    std::size_t start = 0;
    for (std::size_t i = 0; i < path.size(); ++i)
        if (IsSlash(path[i]) || path[i] == ':')
            start = i + 1;
    std::string_view name = path.substr(start);
    if (std::size_t const dot = name.rfind('.'); dot != std::string_view::npos)
        name = name.substr(0, dot);
    return std::string(name);
}

std::string D4TierPath(std::string_view path, std::string_view tier) {
    if (!D4IsCascPath(path))
        return {};
    std::string_view const rest = path.substr(kD4CascRoot.size());
    std::size_t const tierEnd = rest.find_first_of("/\\");
    if (tierEnd == std::string_view::npos)
        return {};
    std::string out(path.substr(0, kD4CascRoot.size()));
    out += tier;
    out += rest.substr(tierEnd);
    return out;
}

} // namespace whiteout::flakes::io

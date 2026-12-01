#include "io/d2r/d2r_paths.h"

#include <cctype>

namespace whiteout::flakes::io {

namespace {

bool HasCascRoot(std::string_view path) {
    if (path.size() < kD2rCascRoot.size())
        return false;
    for (std::size_t i = 0; i < kD2rCascRoot.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(path[i])) != kD2rCascRoot[i])
            return false;
    return true;
}

bool EndsWithIgnoringCase(std::string_view s, std::string_view suffix) {
    if (s.size() < suffix.size())
        return false;
    const std::string_view tail = s.substr(s.size() - suffix.size());
    for (std::size_t i = 0; i < suffix.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(tail[i])) != suffix[i])
            return false;
    return true;
}

// Whether the stem ends in `_lod` and digits.
bool HasLodSuffix(std::string_view stem) {
    std::size_t i = stem.size();
    while (i > 0 && std::isdigit(static_cast<unsigned char>(stem[i - 1])))
        --i;
    return i < stem.size() && EndsWithIgnoringCase(stem.substr(0, i), "_lod");
}

} // namespace

bool D2rIsCascPath(std::string_view path) {
    return HasCascRoot(path);
}

std::string D2rCascPath(std::string_view gamePath) {
    if (HasCascRoot(gamePath))
        return std::string(gamePath);
    std::string out;
    out.reserve(kD2rCascRoot.size() + gamePath.size());
    out += kD2rCascRoot;
    out += gamePath;
    return out;
}

std::string D2rGamePathKey(std::string_view path) {
    if (HasCascRoot(path))
        path.remove_prefix(kD2rCascRoot.size());
    std::string out(path);
    for (char& c : out)
        c = (c == '\\') ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool D2rIsModelPath(std::string_view path) {
    return EndsWithIgnoringCase(path, ".model");
}

bool D2rIsUnitFilePath(std::string_view path) {
    const std::string key = D2rGamePathKey(path);
    return key.rfind("data/", 0) == 0 && EndsWithIgnoringCase(key, ".json");
}

std::vector<std::string> D2rModelCandidates(std::string_view path) {
    std::vector<std::string> out;
    if (!D2rIsModelPath(path))
        return out;
    out.push_back(D2rCascPath(path));
    const std::string_view stem = path.substr(0, path.size() - std::string_view(".model").size());
    if (!HasLodSuffix(stem))
        out.push_back(D2rCascPath(std::string(stem) + "_lod0.model"));
    return out;
}

} // namespace whiteout::flakes::io

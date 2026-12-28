#include "io/ow/ow_paths.h"

#include <cstdio>

namespace whiteout::flakes::io {

namespace {

constexpr std::string_view kManifestFolder = "contentmanifestfiles/windows-";
constexpr std::string_view kTextFolder = "/text/";

/// Files a folder of the browser holds at most, as a shift of the index.
constexpr u32 kFolderShift = 12;
/// Indices past this are hashes, not counted up from zero.
constexpr u64 kCountedIndices = 1ull << 24;

char Plain(char c) {
    // By hand: a listing asks this of two million paths.
    return c == '\\' ? '/' : c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool StartsWithFolder(std::string_view path, std::string_view folder) {
    if (path.size() < folder.size())
        return false;
    for (usize i = 0; i < folder.size(); ++i)
        if (Plain(path[i]) != folder[i])
            return false;
    return true;
}

const char* ExtensionOf(ow::AssetType type) {
    switch (type) {
    case ow::AssetType::Model:
    case ow::AssetType::HeroModel:
        return ".model";
    case ow::AssetType::Texture:
    case ow::AssetType::LocalizedTexture:
        return ".txtr";
    default:
        return ".stu";
    }
}

} // namespace

bool OwIsCascPath(std::string_view path) {
    return StartsWithFolder(path, kManifestFolder);
}

bool OwIsOfRegion(std::string_view path, std::string_view region) {
    if (!OwIsCascPath(path))
        return false;
    path.remove_prefix(kManifestFolder.size());
    return path.size() > region.size() && StartsWithFolder(path, region) &&
           Plain(path[region.size()]) == '/';
}

ow::Guid OwGuidOfPath(std::string_view path) {
    return OwIsCascPath(path) ? ow::guidOfPath(path) : 0;
}

std::string_view OwLookupPath(std::string_view path) {
    const usize dot = path.find_last_of(".\\/");
    return dot != std::string_view::npos && path[dot] == '.' ? path.substr(0, dot) : path;
}

std::string OwAssetPath(ow::Guid guid) {
    return ow::assetPath(guid, kOwRegion) + ExtensionOf(ow::assetType(guid));
}

const char* OwExtensionOf(ow::Guid guid) {
    return ExtensionOf(ow::assetType(guid));
}

std::string OwTextPath(ow::Guid guid, std::string_view locale) {
    return ow::textPath(guid, locale, kOwRegion) + ExtensionOf(ow::assetType(guid));
}

std::string OwLocaleOfPath(std::string_view path) {
    if (!OwIsCascPath(path))
        return {};
    std::string plain(path.substr(kManifestFolder.size()));
    for (char& c : plain)
        c = Plain(c);
    const usize region = plain.find('/');
    const usize text = plain.find(kTextFolder);
    if (region == std::string::npos || text == std::string::npos || text <= region)
        return {};
    return plain.substr(region + 1, text - region - 1);
}

std::string OwDisplayPath(ow::Guid guid) {
    const char* kind = nullptr;
    switch (ow::assetType(guid)) {
    case ow::AssetType::Model:
        kind = "Models";
        break;
    case ow::AssetType::HeroModel:
        kind = "Hero models";
        break;
    case ow::AssetType::Skin:
        kind = "Skins";
        break;
    case ow::AssetType::Texture:
        kind = "Textures";
        break;
    default:
        return {};
    }
    const u64 index = ow::assetIndex(guid);
    char text[96];
    if (index < kCountedIndices)
        std::snprintf(text, sizeof(text), "%s\\%03llX", kind,
                      static_cast<unsigned long long>(index >> kFolderShift));
    else
        std::snprintf(text, sizeof(text), "%s\\Other\\%02llX", kind,
                      static_cast<unsigned long long>(index >> 40));
    std::string out = text;
    std::snprintf(text, sizeof(text), "\\%016llx%s", static_cast<unsigned long long>(guid),
                  ExtensionOf(ow::assetType(guid)));
    return out + text;
}

} // namespace whiteout::flakes::io

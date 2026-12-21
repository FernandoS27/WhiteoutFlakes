#include "ui/file_dialogs.h"

#include "documents/model_formats.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <nfd.hpp>

#include <vector>

namespace whiteout::flakes {

std::optional<std::filesystem::path> PickModelToOpen() {
    const std::vector<FileFilter> filters = OpenDialogFilters();
    std::vector<nfdu8filteritem_t> items;
    items.reserve(filters.size());
    for (const FileFilter& f : filters)
        items.push_back({f.name.c_str(), f.extensions.c_str()});
    // The UTF-8 entry points keep the specs plain `char` on every platform.
    NFD::UniquePathU8 outPath;
    if (NFD::OpenDialog(outPath, items.data(), static_cast<nfdfiltersize_t>(items.size())) !=
        NFD_OKAY)
        return std::nullopt;
    return io::FsPathFromUtf8(outPath.get());
}

std::optional<std::filesystem::path> PickTextureFile(const std::filesystem::path& folder) {
    const nfdu8filteritem_t filters[] = {{"Textures", "blp,dds,tga,png"}};
    const std::string start = io::PathToUtf8(folder);
    NFD::UniquePathU8 outPath;
    if (NFD::OpenDialog(outPath, filters, 1, start.empty() ? nullptr : start.c_str()) != NFD_OKAY)
        return std::nullopt;
    return io::FsPathFromUtf8(outPath.get());
}

std::optional<std::filesystem::path> PickReferenceImage(const std::filesystem::path& folder) {
    const nfdu8filteritem_t filters[] = {{"Images", "png,jpg,jpeg,bmp,tga,tif,tiff,blp,dds"}};
    const std::string start = io::PathToUtf8(folder);
    NFD::UniquePathU8 outPath;
    if (NFD::OpenDialog(outPath, filters, 1, start.empty() ? nullptr : start.c_str()) != NFD_OKAY)
        return std::nullopt;
    return io::FsPathFromUtf8(outPath.get());
}

std::vector<std::filesystem::path> PickTextureFiles(const std::filesystem::path& folder) {
    const nfdu8filteritem_t filters[] = {{"Textures", "blp,dds,tga,png"}};
    const std::string start = io::PathToUtf8(folder);
    std::vector<std::filesystem::path> picked;
    NFD::UniquePathSet set;
    if (NFD::OpenDialogMultiple(set, filters, 1, start.empty() ? nullptr : start.c_str()) != NFD_OKAY)
        return picked;
    nfdpathsetsize_t count = 0;
    if (NFD::PathSet::Count(set, count) != NFD_OKAY)
        return picked;
    for (nfdpathsetsize_t i = 0; i < count; ++i) {
        NFD::UniquePathSetPathU8 path;
        if (NFD::PathSet::GetPath(set, i, path) == NFD_OKAY)
            picked.push_back(io::FsPathFromUtf8(path.get()));
    }
    return picked;
}

std::optional<std::filesystem::path> PickEffectFile(const std::filesystem::path& folder) {
    const nfdu8filteritem_t filters[] = {{"PopcornFX effects", "pkb"}};
    const std::string start = io::PathToUtf8(folder);
    NFD::UniquePathU8 outPath;
    if (NFD::OpenDialog(outPath, filters, 1, start.empty() ? nullptr : start.c_str()) != NFD_OKAY)
        return std::nullopt;
    return io::FsPathFromUtf8(outPath.get());
}

std::optional<std::filesystem::path> PickModelFile(const std::filesystem::path& folder) {
    const nfdu8filteritem_t filters[] = {{"Warcraft III models", "mdx,mdl"}};
    const std::string start = io::PathToUtf8(folder);
    NFD::UniquePathU8 outPath;
    if (NFD::OpenDialog(outPath, filters, 1, start.empty() ? nullptr : start.c_str()) != NFD_OKAY)
        return std::nullopt;
    return io::FsPathFromUtf8(outPath.get());
}

std::optional<std::filesystem::path> PickFaceFxFile(const std::filesystem::path& folder) {
    const nfdu8filteritem_t filters[] = {{"Faces", "facefx,facefx_ingame,wfd,json"}};
    const std::string start = io::PathToUtf8(folder);
    NFD::UniquePathU8 outPath;
    if (NFD::OpenDialog(outPath, filters, 1, start.empty() ? nullptr : start.c_str()) != NFD_OKAY)
        return std::nullopt;
    return io::FsPathFromUtf8(outPath.get());
}

std::optional<std::filesystem::path> PickFaceSetFile(const std::filesystem::path& folder) {
    const nfdu8filteritem_t filters[] = {{"Face lines", "animset,animset_ingame,fxe,fxa,wfd,json"}};
    const std::string start = io::PathToUtf8(folder);
    NFD::UniquePathU8 outPath;
    if (NFD::OpenDialog(outPath, filters, 1, start.empty() ? nullptr : start.c_str()) != NFD_OKAY)
        return std::nullopt;
    return io::FsPathFromUtf8(outPath.get());
}

std::optional<std::filesystem::path> PickWfdFile(const std::filesystem::path& folder) {
    const nfdu8filteritem_t filters[] = {{"Face documents", "wfd,json"}};
    const std::string start = io::PathToUtf8(folder);
    NFD::UniquePathU8 outPath;
    if (NFD::OpenDialog(outPath, filters, 1, start.empty() ? nullptr : start.c_str()) != NFD_OKAY)
        return std::nullopt;
    return io::FsPathFromUtf8(outPath.get());
}

} // namespace whiteout::flakes

#include "file_resolver.h"
#include "io/storage/storage_paths.h"
#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <cctype>

namespace whiteout::flakes::io {
namespace fs = std::filesystem;

namespace {

// Model paths mix case freely, and so do the folders they are extracted to.
bool SameName(const fs::path& a, const fs::path& b) {
    const std::string x = PathToUtf8(a);
    const std::string y = PathToUtf8(b);
    return std::equal(x.begin(), x.end(), y.begin(), y.end(), [](char l, char r) {
        return std::tolower(static_cast<unsigned char>(l)) ==
               std::tolower(static_cast<unsigned char>(r));
    });
}

} // namespace

FileResolver::FileResolver(const fs::path& basePath) : basePath_(basePath) {}

std::string FileResolver::NormalizeSeparators(const std::string& path) {
    std::string out = path;
    for (auto& c : out)
        if (c == '\\')
            c = '/';
    return out;
}

fs::path FileResolver::Resolve(const std::string& relativePath,
                               std::span<const char* const> extensions) const {
    std::string norm = NormalizeSeparators(relativePath);

    fs::path relPath = FsPathFromUtf8(norm);
    fs::path filename = relPath.filename();

    auto probe = [&](const fs::path& base) -> fs::path {
        if (fs::exists(base))
            return base;

        for (const char* ext : extensions) {
            fs::path alt = base;
            alt.replace_extension(ext);
            if (fs::exists(alt))
                return alt;
        }
        return {};
    };

    if (!basePath_.empty()) {
        if (fs::path hit = probe(basePath_ / relPath); !hit.empty())
            return hit;

        // A path that starts at a folder the model sits in names a file in
        // that folder: `Assets/Textures/a.blp` read from `C:/tmp/Assets/Units`
        // is `C:/tmp/Assets/Textures/a.blp`. Nearest such folder first.
        auto part = relPath.begin();
        if (!relPath.has_root_path() && part != relPath.end() && *part != "." && *part != "..") {
            const fs::path head = *part;
            fs::path rest;
            while (++part != relPath.end())
                rest /= *part;
            if (!rest.empty()) {
                for (fs::path dir = basePath_; dir.has_relative_path(); dir = dir.parent_path()) {
                    if (!SameName(dir.filename(), head))
                        continue;
                    if (fs::path hit = probe(dir / rest); !hit.empty())
                        return hit;
                }
            }
        }

        // Then the path's tails beside the model, longest first and down to the
        // bare filename: `Assets/Textures/a.dds` is also `<model>/Textures/a.dds`,
        // the folder a model is shared with its textures in.
        const fs::path rel = relPath.relative_path();
        auto from = rel.begin();
        while (from != rel.end() && ++from != rel.end()) {
            fs::path tail;
            for (auto it = from; it != rel.end(); ++it)
                tail /= *it;
            if (fs::path hit = probe(basePath_ / tail); !hit.empty())
                return hit;
        }
    }
    if (!systemBasePath_.empty()) {
        if (fs::path hit = probe(systemBasePath_ / relPath); !hit.empty())
            return hit;
        if (fs::path hit = probe(systemBasePath_ / filename); !hit.empty())
            return hit;
    }

    return {};
}

fs::path FileResolver::ResolveTexture(const std::string& relativePath) const {
    return Resolve(relativePath, ExtensionsOf(AssetKind::Texture));
}

fs::path FileResolver::ResolveModel(const std::string& relativePath) const {
    return Resolve(relativePath, ExtensionsOf(AssetKind::Model));
}

fs::path FileResolver::ResolveSound(const std::string& relativePath) const {
    return Resolve(relativePath, ExtensionsOf(AssetKind::Sound));
}

} // namespace whiteout::flakes::io

#include "io/wem/reference_paths.h"

#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <system_error>

namespace whiteout::flakes::io {

namespace wem = ::whiteout::models::wem;
namespace fs = std::filesystem;

namespace {

bool IsDriveLetter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/// Whether @p path names its file without a folder to start from, by this
/// system's rules or another's: a `C:\` path stays one on Linux.
bool IsWhole(std::string_view path) {
    if (path.empty())
        return false;
    return path[0] == '/' || path[0] == '\\' || (path.size() >= 2 && IsDriveLetter(path[0]) && path[1] == ':');
}

/// @p path from the drive down with no `.` or `..` left in it. Its drive in
/// capitals: `lexically_relative` compares it letter for letter.
fs::path Whole(const fs::path& path) {
    std::error_code ec;
    fs::path whole = fs::absolute(path.empty() ? fs::path(".") : path, ec);
    if (ec)
        whole = path;
    std::string text = PathToUtf8(whole.lexically_normal());
    if (text.size() >= 2 && text[0] >= 'a' && text[0] <= 'z' && text[1] == ':')
        text[0] = static_cast<char>(text[0] - 'a' + 'A');
    return FsPathFromUtf8(text);
}

template <class Enum>
void KeepNamed(Enum& value, Enum otherwise) {
    if (value >= Enum::Count)
        value = otherwise;
}

void KeepFinite(f32& value, f32 otherwise) {
    if (!std::isfinite(value))
        value = otherwise;
}

void KeepPositive(f32& value, f32 otherwise) {
    KeepFinite(value, otherwise);
    value = std::max(value, 1.0e-3f);
}

} // namespace

std::string SavedReferenceImage(const wem::ReferencePlane& plane, const fs::path& folder) {
    if (!plane.relative || plane.image.empty())
        return plane.image;
    const fs::path image = FsPathFromUtf8(plane.image);
    // One this system cannot place is another's, or came out of a storage.
    if (!image.is_absolute())
        return plane.image;
    const fs::path from = Whole(image).lexically_relative(Whole(folder));
    if (from.empty() || from.is_absolute())
        return plane.image;
    std::string text = PathToUtf8(from);
#if defined(_WIN32)
    std::replace(text.begin(), text.end(), '\\', '/');
#endif
    return text;
}

void RelateReferenceImages(wem::ReferenceSetup& setup, const fs::path& folder) {
    for (wem::ReferencePlane& plane : setup.planes)
        plane.image = SavedReferenceImage(plane, folder);
}

void ResolveReferenceImages(wem::ReferenceSetup& setup, const fs::path& folder) {
    for (wem::ReferencePlane& plane : setup.planes) {
        if (plane.image.empty() || IsWhole(plane.image))
            continue;
        plane.image = PathToUtf8(Whole(folder / FsPathFromUtf8(plane.image)));
        plane.relative = true;
    }
}

void SanitizeReferences(wem::ReferenceSetup& setup) {
    const wem::ReferencePlane plain;
    for (wem::ReferencePlane& plane : setup.planes) {
        KeepNamed(plane.view, plain.view);
        KeepNamed(plane.anchor, plain.anchor);
        KeepNamed(plane.draw, plain.draw);
        plane.turns &= 3u;
        for (f32* value : {&plane.cropX, &plane.cropY, &plane.cropW, &plane.cropH, &plane.right, &plane.up,
                           &plane.distance, &plane.boxX, &plane.boxY, &plane.boxW, &plane.boxH})
            KeepFinite(*value, 0.0f);
        KeepPositive(plane.width, plain.width);
        KeepPositive(plane.height, plain.height);
        KeepPositive(plane.gridStep, plain.gridStep);
        KeepFinite(plane.opacity, plain.opacity);
        plane.opacity = std::clamp(plane.opacity, 0.0f, 1.0f);
        for (f32* value : {&plane.gridColor.x, &plane.gridColor.y, &plane.gridColor.z, &plane.gridColor.w}) {
            KeepFinite(*value, 1.0f);
            *value = std::clamp(*value, 0.0f, 1.0f);
        }
    }
    for (f32* value : {&setup.object.size.x, &setup.object.size.y, &setup.object.size.z})
        KeepPositive(*value, 100.0f);
    setup.object.keep = std::min<u8>(setup.object.keep, 2);
}

} // namespace whiteout::flakes::io

#include "platform/update_package.h"

#include "platform/update_release.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/zip.h>

#include <algorithm>
#include <fstream>
#include <optional>
#include <set>
#include <string_view>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace whiteout::flakes::update {

namespace fs = std::filesystem;

namespace {

std::string LowerAscii(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return out;
}

/// Moves @p from to @p to, over what is there when @p replace; false with
/// the system's @p code. Windows tries again for a while when the file is
/// held: a virus scanner reading a file it was just shown holds it a moment.
bool Move(const fs::path& from, const fs::path& to, bool replace, u32& code) {
#if defined(_WIN32)
    constexpr u32 kAttempts = 20;
    constexpr DWORD kRetryMs = 250;
    for (u32 attempt = 0; attempt < kAttempts; ++attempt) {
        if (::MoveFileExW(from.c_str(), to.c_str(), replace ? MOVEFILE_REPLACE_EXISTING : 0))
            return true;
        code = ::GetLastError();
        if (code != ERROR_SHARING_VIOLATION && code != ERROR_ACCESS_DENIED && code != ERROR_LOCK_VIOLATION)
            break;
        ::Sleep(kRetryMs);
    }
    return false;
#else
    std::error_code ec;
    if (!replace && fs::exists(to, ec)) {
        code = static_cast<u32>(std::make_error_code(std::errc::file_exists).value());
        return false;
    }
    fs::rename(from, to, ec);
    code = static_cast<u32>(ec.value());
    return !ec;
#endif
}

/// When a file goes in: the exe last and the libraries beside it just before,
/// so the exe on disk matches its libraries but for a moment.
i32 InstallOrder(std::string_view entry) {
    const std::string lower = LowerAscii(entry);
    if (lower == LowerAscii(kPackageExe))
        return 2;
    return lower.find('/') == std::string::npos && lower.ends_with(".dll") ? 1 : 0;
}

/// The files below @p folder, as paths from it.
std::vector<fs::path> FilesBelow(const fs::path& folder) {
    std::vector<fs::path> files;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec))
            files.push_back(it->path().lexically_relative(folder));
    return files;
}

} // namespace

Unpacked UnpackPackage(std::span<const u8> package, const fs::path& files, std::string& manifest,
                       std::string& error, const std::atomic<bool>& cancel) {
    const std::optional<zip::Reader> reader = zip::Reader::Open(package, &error);
    if (!reader)
        return Unpacked::Damaged;
    bool hasExe = false;
    std::set<std::string> seen;
    for (const zip::EntryInfo& entry : reader->entries()) {
        if (cancel)
            return Unpacked::Ok;
        // A folder's own entry: its files name it again.
        if (entry.name.empty() || entry.name.back() == '/' || entry.name.back() == '\\')
            continue;
        const std::optional<std::string> path = SafeEntryPath(entry.name);
        // Nothing the package holds lands in the staging folder itself.
        if (!path || LowerAscii(path->substr(0, path->find('/'))) == kStagingName) {
            error = "unsafe name " + entry.name;
            return Unpacked::Damaged;
        }
        // Twice in the manifest, the install would move its own new file
        // aside as the old one, and lose the old one.
        const std::string lower = LowerAscii(*path);
        if (!seen.insert(lower).second) {
            error = "duplicate name " + entry.name;
            return Unpacked::Damaged;
        }
        const std::optional<std::vector<u8>> bytes = reader->read(entry, &error);
        if (!bytes)
            return Unpacked::Damaged;
        const fs::path out = files / io::FsPathFromUtf8(*path);
        std::error_code ec;
        fs::create_directories(out.parent_path(), ec);
        std::ofstream file(out, std::ios::binary);
        file.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
        file.close();
        if (ec || !file) {
            error = io::PathToUtf8(out);
            return Unpacked::Disk;
        }
        manifest += *path;
        manifest += '\n';
        hasExe = hasExe || lower == LowerAscii(kPackageExe);
    }
    if (!hasExe) {
        error = std::string("no ") + kPackageExe + " at the package's root";
        return Unpacked::Damaged;
    }
    return Unpacked::Ok;
}

std::vector<std::string> ReadManifest(const fs::path& file) {
    std::vector<std::string> entries;
    std::set<std::string> seen;
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty())
            continue;
        if (!SafeEntryPath(line) || !seen.insert(LowerAscii(line)).second)
            return {};
        entries.push_back(line);
    }
    return entries;
}

std::string MoveIntoInstall(const fs::path& files, const fs::path& kept, const fs::path& install,
                            const std::vector<std::string>& manifest) {
    std::vector<std::string> ordered = manifest;
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const std::string& a, const std::string& b) { return InstallOrder(a) < InstallOrder(b); });
    // All there before the first is moved: a missing one would stop it halfway.
    std::error_code ec;
    for (const std::string& entry : ordered)
        if (!fs::is_regular_file(files / io::FsPathFromUtf8(entry), ec))
            return "the staged update is incomplete: " + entry;

    struct Moved {
        fs::path from;
        fs::path to;
        bool aside; ///< The install's own file, moved out of the way.
    };
    std::vector<Moved> moved;
    std::string failure;
    u32 code = 0;
    const auto move = [&](const fs::path& from, const fs::path& to, bool replace) {
        if (!Move(from, to, replace, code))
            return false;
        moved.push_back({from, to, !replace});
        return true;
    };
    for (const std::string& entry : ordered) {
        const fs::path relative = io::FsPathFromUtf8(entry).make_preferred();
        const fs::path target = install / relative;
        fs::create_directories(target.parent_path(), ec);
        bool aside = true;
        if (fs::exists(target, ec)) {
            fs::create_directories((kept / relative).parent_path(), ec);
            // Never over a file already kept: that one is the install's own.
            aside = move(target, kept / relative, /*replace=*/false);
        }
        if (!aside || !move(files / relative, target, /*replace=*/true)) {
            // The install's file either way: it is the one in the way.
            failure = io::PathToUtf8(target) + ": error " + std::to_string(code);
            break;
        }
    }
    if (failure.empty())
        return {};
    // A new file that will not go back is written over by the old one after
    // it; an old one that will not is the caller's to keep.
    for (auto it = moved.rbegin(); it != moved.rend(); ++it)
        if (!Move(it->to, it->from, /*replace=*/true, code) && it->aside)
            failure += "; not put back: " + io::PathToUtf8(it->from);
    return failure;
}

std::string RestoreKept(const fs::path& kept, const fs::path& install, const fs::path& aside) {
    std::string failure;
    std::error_code ec;
    u32 code = 0;
    for (const fs::path& relative : FilesBelow(kept)) {
        const fs::path target = install / relative;
        fs::create_directories(target.parent_path(), ec);
        // Moved, not written over: the exe that is running can be renamed
        // but not replaced.
        if (fs::exists(target, ec)) {
            fs::create_directories((aside / relative).parent_path(), ec);
            Move(target, aside / relative, /*replace=*/true, code);
        }
        if (!Move(kept / relative, target, /*replace=*/true, code) && failure.empty())
            failure = "not put back: " + io::PathToUtf8(target) + ": error " + std::to_string(code);
    }
    return failure;
}

Settled SettleStaging(const fs::path& staging, const fs::path& install) {
    Settled settled;
    std::error_code ec;
    const fs::path kept = staging / kKeptFiles;
    if (!fs::exists(staging / kInstalledMark, ec) && !FilesBelow(kept).empty()) {
        settled.failure = RestoreKept(kept, install, staging / "undone");
        settled.restored = settled.failure.empty();
    }
    if (settled.failure.empty())
        fs::remove_all(staging, ec);
    return settled;
}

} // namespace whiteout::flakes::update

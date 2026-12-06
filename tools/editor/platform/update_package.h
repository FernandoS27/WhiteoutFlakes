#pragma once

// ============================================================================
// An update's package on disk: unpacking it into the staging folder, moving
// what was unpacked over the install, and putting the install back when that
// did not finish. Files and nothing else, so the tests run it; the fetching
// and the hand-over are platform/app_update.h's.
//
// The staging folder, `.update/` beside the exe:
//   files/        the package, unpacked
//   manifest.txt  its files, one a line; written last, so its presence says
//                 the unpacking finished
//   old/          the install's own files, each moved here as its new one
//                 goes in
//   installed     written once every file is in: `old/` is then the version
//                 before, to delete. Without it `old/` is the install's own
//                 and goes back, which an install that failed does itself
//                 and the next launch does for one that was cut short.
//   failed.txt    why the last install failed, for the next launch to show
// A viewer of one version leaves this for the exe of another, so the layout
// stays as it is.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <atomic>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::update {

/// The staging folder's name; nothing a package holds may land in it.
inline constexpr const char* kStagingName = ".update";
inline constexpr const char* kStagedFiles = "files";
inline constexpr const char* kKeptFiles = "old";
inline constexpr const char* kManifest = "manifest.txt";
inline constexpr const char* kInstalledMark = "installed";
inline constexpr const char* kFailure = "failed.txt";
/// The viewer's exe, which a package holds at its root.
inline constexpr const char* kPackageExe = "WhiteoutFlakes.exe";

enum class Unpacked : u8 {
    Ok,
    Damaged, ///< No zip, an entry that does not read, an unsafe or repeated name, no exe.
    Disk,    ///< A file could not be written.
};

/// Unpacks the zip @p package into @p files, adding each file's path to
/// @p manifest, one a line. Every name is checked before anything is written
/// under it. @p error says what was wrong. Stops early, with Ok, once
/// @p cancel is set: the caller looks at it.
Unpacked UnpackPackage(std::span<const u8> package, const std::filesystem::path& files, std::string& manifest,
                       std::string& error, const std::atomic<bool>& cancel);

/// The staged files a manifest lists; empty when it is missing, names a path
/// unpacking would have refused, or names one twice.
std::vector<std::string> ReadManifest(const std::filesystem::path& file);

/// Moves each of @p manifest's files from @p files over @p install, the file
/// it replaces into @p kept first; the exe and the libraries beside it go
/// last, so an install cut short leaves an exe that starts and can undo it.
/// When a move fails every one done is undone, in reverse, and the reason
/// returned, with the files that could not be put back (they stay in
/// @p kept); empty once all are in.
std::string MoveIntoInstall(const std::filesystem::path& files, const std::filesystem::path& kept,
                            const std::filesystem::path& install, const std::vector<std::string>& manifest);

/// Puts every file under @p kept back over @p install. A file in its way,
/// the running exe among them, goes to @p aside first. Empty once all are
/// back; otherwise the first that is not, which stays in @p kept.
std::string RestoreKept(const std::filesystem::path& kept, const std::filesystem::path& install,
                        const std::filesystem::path& aside);

struct Settled {
    bool restored = false; ///< An install had not finished, and its files went back.
    std::string failure;   ///< Why one did not; the folder is then left for the next try.
};
/// A launch's, or a new download's, way with a staging folder no process is
/// using: what an unfinished install left in `old/` goes back, and the folder
/// goes.
Settled SettleStaging(const std::filesystem::path& staging, const std::filesystem::path& install);

} // namespace whiteout::flakes::update

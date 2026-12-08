#pragma once

// ============================================================================
// What the updater reads off GitHub, as pure functions: the releases list cut
// to what it weighs, whether a release is newer than this build, and a zip
// entry's name as a path that stays inside the install. The fetching and the
// installing are platform/app_update.h's.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::update {

/// The tail of each platform's package's name: windows.yml's Package step,
/// macos-dmg.yml's and linux-appimage.yml's.
inline constexpr std::string_view kWindowsPackage = "-windows-x64.zip";
inline constexpr std::string_view kMacPackage = "-macos-universal.dmg";
inline constexpr std::string_view kLinuxPackage = "-linux-x86_64.AppImage";
#if defined(_WIN32)
inline constexpr std::string_view kPlatformPackage = kWindowsPackage;
#elif defined(__APPLE__)
inline constexpr std::string_view kPlatformPackage = kMacPackage;
#else
inline constexpr std::string_view kPlatformPackage = kLinuxPackage;
#endif
/// Where a release's files are fetched from; an address elsewhere is no package.
inline constexpr std::string_view kDownloadHost = "https://github.com/";

/// A release as the updater weighs it.
struct Release {
    std::string tag;       ///< `v3.3.0`, or a rolling `nightly`.
    std::string page;      ///< The release's page, with its notes.
    std::string commit;    ///< What it was built from, lower-case hex; empty when unknown.
    std::string published; ///< ISO 8601 in UTC, as GitHub writes it.
    bool prerelease = false;
    /// The package the list was read for (`ParseReleases`); the name is
    /// empty when the release has none.
    std::string packageName;
    std::string packageUrl; ///< Empty unless it is under `kDownloadHost`.
    u64 packageSize = 0;
    /// Lower-case hex, where GitHub lists a digest; a package without one is
    /// not installed.
    std::string packageSha256;
};

/// GitHub's `GET /repos/{owner}/{repo}/releases`, newest published first, its
/// drafts left out, each with its asset whose name ends in @p package.
/// Nullopt, with @p error, when @p json is not that list.
std::optional<std::vector<Release>> ParseReleases(std::string_view json, std::string* error = nullptr,
                                                  std::string_view package = kWindowsPackage);

/// A version as resources/version_header.cmake writes it: `3.2.0` at its tag,
/// `3.2.0-gabc1234` on the way to it, `3.2.0-12-gabc1234` past it. A tag's
/// leading `v` is skipped.
struct Version {
    std::array<u32, 4> parts{};
    /// -1 before the number (on the way to it, or a `-rc1`), 0 at it, 1 past it.
    i32 stage = 0;
};
std::optional<Version> ParseVersion(std::string_view text);

/// Whether @p release is newer than the build that is @p version at
/// @p commit. A numbered tag is compared by its number; a rolling one
/// (`nightly`) is newer when it was built from another commit. Never the
/// release this build came out of, whatever the two read as.
bool IsNewer(const Release& release, std::string_view version, std::string_view commit);

/// What the channel offers (stable releases, prereleases too when
/// @p nightly): its highest numbered release, or a rolling one published
/// after that, when it is newer than this build; null otherwise.
const Release* PickUpdate(std::span<const Release> releases, bool nightly, std::string_view version,
                          std::string_view commit);

/// A file entry's name as a `/`-separated path below the install. Nullopt for
/// one that would land outside it (absolute, a drive, `..`) or that Windows
/// would write under another name or to a device (`NUL`, `COM1`, an 8.3
/// alias). A folder's entry (a trailing slash) is the caller's to skip.
std::optional<std::string> SafeEntryPath(std::string_view name);

} // namespace whiteout::flakes::update

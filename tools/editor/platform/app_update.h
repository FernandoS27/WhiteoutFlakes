#pragma once

// ============================================================================
// Updating the viewer from its GitHub releases (Help ▸ Check for Updates).
//
// Windows installs a release itself. The newest one on the channel is found,
// its package downloaded, checked against GitHub's digest and unpacked into
// `.update/` beside the exe. When the viewer closes it starts the NEW exe from
// there with `--apply-update <pid>`, which waits for this process to be gone,
// moves its files over the install (the old ones kept until the last has
// moved, and put back if one fails) and starts the viewer again when asked,
// on the files that were open. So `--apply-update <pid> [--relaunch [files]]`
// is a contract between versions: an older viewer starts a newer exe with it.
//
// macOS and Linux are sent to the releases page instead. There the startup
// check only reads the list, with `curl`, and the menu strip says when a
// release with this platform's package is newer.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <filesystem>
#include <memory>
#include <span>
#include <string>

namespace whiteout::flakes::update {

inline constexpr const char* kReleasesPage = "https://github.com/FernandoS27/WhiteoutFlakes/releases";

/// Whether this platform installs an update itself.
#if defined(_WIN32)
inline constexpr bool kInstalls = true;
#else
inline constexpr bool kInstalls = false;
#endif

enum class Phase : u8 {
    Idle,
    Checking,
    UpToDate,
    /// Found; `Problem` says why it cannot be installed here, if it cannot.
    Available,
    Downloading,
    Unpacking,
    /// Unpacked: installed when the viewer closes.
    Ready,
    Failed,
};

/// Why an update stopped, or cannot be installed here.
enum class Problem : u8 {
    None,
    Network,   ///< GitHub could not be reached, or answered with an error.
    Answer,    ///< Its answer was not a releases list.
    NoPackage, ///< The release has no Windows package.
    Damaged,   ///< The package's size, digest or archive is wrong.
    Disk,      ///< The staging folder could not be written.
    ReadOnly,  ///< The install's folder cannot be written to.
    DevBuild,  ///< An exe in a build tree, which is never updated in place.
    /// Another process runs this install's exe; its files are not swapped
    /// under it, and the staging folder may be its own.
    OtherViewer,
    Install, ///< The last install failed and was undone.
};

struct Status {
    Phase phase = Phase::Idle;
    Problem problem = Problem::None;
    /// What the system said (`HTTP 403`, `WinHTTP 12007`, a file), untranslated.
    std::string detail;
    std::string version; ///< The release's tag.
    std::string page;    ///< The release's notes.
    u64 received = 0;
    u64 total = 0;
};

struct UpdateState; // app_update.cpp

/// The process's one updater: there is one install, and one staging folder.
class Updater {
public:
    static Updater& Instance();

    /// An interactive launch: shows why the last install failed if it did,
    /// clears the staging folder, and checks when @p check, downloading what
    /// it finds. Nothing while another process runs this install's exe: the
    /// folder is that viewer's, or the install's that is under way. On macOS
    /// and Linux the check only finds a release (`Phase::Available`), which
    /// the menu strip announces.
    void Startup(bool check, bool nightly);
    /// The check `Startup` held while the welcome wizard asked about it,
    /// run as it would have run then. Nothing while the last install's
    /// failure is shown.
    void CheckAfterWelcome(bool nightly);
    /// Asks GitHub for the channel's newest release, in the background.
    /// Nothing while a check or a download runs, or an update is ready.
    void Check(bool nightly);
    /// Downloads and unpacks the release the check found, in the background.
    void Download();
    /// Stops a download; the release stays available.
    void Cancel();
    Status Snapshot() const;

    /// Start the viewer again once the update is in.
    void SetRelaunch(bool relaunch);
    /// Once the window is gone: hands a ready update to its own exe to
    /// install, which opens @p reopen again when it restarts the viewer.
    /// Nothing when none is ready.
    void InstallOnExit(std::span<const std::filesystem::path> reopen);

private:
    Updater();
    /// Shared with the worker thread, which a quit mid-download leaves running.
    std::shared_ptr<UpdateState> state_;
};

/// `--apply-update <pid>`, run as the staged exe: waits for process
/// @p parentPid to exit, moves the staged files over the install, and starts
/// the viewer again on @p reopen when @p relaunch. 0 once installed.
i32 ApplyStagedUpdate(i32 parentPid, bool relaunch, std::span<const std::filesystem::path> reopen);

} // namespace whiteout::flakes::update

#pragma once

// ============================================================================
// Running a console tool from the export, without a console window.
//
// The one caller today is the CORN effect build (`cornsyrup.exe build`), which
// runs a few at a time from worker threads, so a call shares nothing with
// another: its own temp files for stdout and stderr (read back once the tool
// has exited, so no pipe can fill and deadlock), and a child that inherits
// only those. Windows only — cornsyrup is a Windows program; elsewhere the
// call reports that it could not start.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <filesystem>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct ProcessResult {
    /// Empty when the tool ran; otherwise why it could not start.
    std::string startError;
    i32 exitCode = -1;
    /// Killed at the timeout; `exitCode` is then meaningless.
    bool timedOut = false;
    std::string out;
    std::string err;

    bool Started() const {
        return startError.empty();
    }
    bool Succeeded() const {
        return Started() && !timedOut && exitCode == 0;
    }
};

/// Runs @p exe with @p args (UTF-8, each quoted as the C runtime parses it) in
/// @p cwd (empty: ours), waits at most @p timeoutMs, and returns its exit code
/// and output. Never opens a window.
ProcessResult RunProcess(const std::filesystem::path& exe, const std::vector<std::string>& args,
                         const std::filesystem::path& cwd, u32 timeoutMs);

/// The command line @p args make after @p exe, quoted as `CommandLineToArgvW`
/// and the C runtime split it back (UTF-8).
std::string QuoteCommandLine(const std::vector<std::string>& args);

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// `--mcp-stdio`'s private protocol descriptors (MCP_SERVER_PLAN.md M0.4).
//
// The Log Console takes fds 1 and 2 on main's first line and ECHOES every byte
// it captures to the saved stdout. Under `--mcp-stdio` that stdout is the
// client's pipe, so duplicating fd 1 alone would still interleave the log with
// the protocol. TakeStdioFds therefore runs before LogConsole::Begin(): it
// keeps copies of fds 0 and 1 for the protocol, then points fd 1 at stderr and
// fd 0 at the null device. Begin() then saves stderr as "stdout", its echo
// lands on the client's stderr, and every printf still reaches the console.
// ============================================================================

namespace whiteout::flakes::mcp {

struct StdioFds {
    int in = -1;
    int out = -1;
    bool Taken() const {
        return in >= 0 && out >= 0;
    }
};

/// Takes the protocol fds when argv holds `--mcp-stdio`; a no-op otherwise.
/// Must run before LogConsole::Begin().
void TakeStdioFds(int argc, char** argv);

/// What TakeStdioFds took; both -1 when it did not run or failed.
StdioFds TakenStdioFds();

} // namespace whiteout::flakes::mcp

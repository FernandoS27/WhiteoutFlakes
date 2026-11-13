#include "mcp/stdio_fds.h"

#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace whiteout::flakes::mcp {

namespace {

StdioFds g_fds;

#if defined(_WIN32)
int Dup(int fd) {
    return _dup(fd);
}
int Dup2(int from, int to) {
    return _dup2(from, to);
}
int OpenNull(bool write) {
    int fd = -1;
    _sopen_s(&fd, "NUL", write ? _O_WRONLY : _O_RDONLY, _SH_DENYNO, 0);
    return fd;
}
void Close(int fd) {
    _close(fd);
}
#else
int Dup(int fd) {
    return dup(fd);
}
int Dup2(int from, int to) {
    return dup2(from, to);
}
int OpenNull(bool write) {
    return open("/dev/null", write ? O_WRONLY : O_RDONLY);
}
void Close(int fd) {
    close(fd);
}
#endif

/// Whether @p fd has an OS handle behind it: a GUI-subsystem exe started with
/// no redirected handles has fds 0-2 with nothing behind them.
bool Open(int fd) {
#if defined(_WIN32)
    const intptr_t handle = _get_osfhandle(fd);
    return handle != -1 && handle != -2;
#else
    return fcntl(fd, F_GETFD) != -1;
#endif
}

} // namespace

void TakeStdioFds(int argc, char** argv) {
    bool asked = false;
    for (int i = 1; i < argc && !asked; ++i)
        asked = std::strcmp(argv[i], "--mcp-stdio") == 0;
    if (!asked || g_fds.Taken())
        return;
    if (!Open(0) || !Open(1)) {
        std::fprintf(stderr, "[mcp] --mcp-stdio: stdin or stdout is not open\n");
        return;
    }
    // The CRT may hold buffered bytes for fd 1 already; they belong to nobody.
    std::fflush(stdout);
    StdioFds fds;
    fds.in = Dup(0);
    fds.out = Dup(1);
    if (fds.in < 0 || fds.out < 0) {
        std::fprintf(stderr, "[mcp] --mcp-stdio: cannot duplicate the protocol fds\n");
        return;
    }
#if defined(_WIN32)
    // Lines end in LF on the wire, whatever the CRT's text mode would add.
    _setmode(fds.in, _O_BINARY);
    _setmode(fds.out, _O_BINARY);
#endif

    // fd 1 becomes stderr (or the null device), so the Log Console's echo and
    // any stray write to stdout can never reach the protocol stream.
    if (Open(2)) {
        Dup2(2, 1);
    } else if (const int nul = OpenNull(true); nul >= 0) {
        Dup2(nul, 1);
        Close(nul);
    }
    if (const int nul = OpenNull(false); nul >= 0) {
        Dup2(nul, 0);
        Close(nul);
    }
#if defined(_WIN32)
    // A GUI-subsystem CRT does not update the process's standard handles on
    // _dup2, and a library that writes through GetStdHandle (or a child that
    // inherits it) would still reach the client's pipe.
    SetStdHandle(STD_OUTPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(1)));
    SetStdHandle(STD_INPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(0)));
#endif
    g_fds = fds;
}

StdioFds TakenStdioFds() {
    return g_fds;
}

} // namespace whiteout::flakes::mcp

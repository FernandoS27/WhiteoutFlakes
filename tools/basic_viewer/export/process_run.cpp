#include "process_run.h"

#include "whiteout/flakes/util/path_utf8.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace whiteout::flakes {

namespace {

// One argument as the C runtime splits a command line back: quoted when it is
// empty or holds a space, tab or quote; a quote escaped; the backslashes
// before a quote, and before the closing one, doubled.
void AppendQuoted(std::string& line, const std::string& arg) {
    if (!arg.empty() && arg.find_first_of(" \t\"") == std::string::npos) {
        line += arg;
        return;
    }
    line += '"';
    std::size_t slashes = 0;
    for (const char c : arg) {
        if (c == '\\') {
            ++slashes;
            continue;
        }
        if (c == '"') {
            line.append(slashes * 2 + 1, '\\');
        } else {
            line.append(slashes, '\\');
        }
        slashes = 0;
        line += c;
    }
    line.append(slashes * 2, '\\');
    line += '"';
}

} // namespace

std::string QuoteCommandLine(const std::vector<std::string>& args) {
    std::string line;
    for (std::size_t k = 0; k < args.size(); ++k) {
        if (k != 0) {
            line += ' ';
        }
        AppendQuoted(line, args[k]);
    }
    return line;
}

#ifdef _WIN32

namespace {

std::wstring Widen(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                                      nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) {
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    }
    return out;
}

std::string LastError(const char* what) {
    return std::string(what) + " failed (error " + std::to_string(GetLastError()) + ")";
}

/// An inheritable handle that closes itself.
struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    Handle() = default;
    explicit Handle(HANDLE handle) : h(handle) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() {
        if (h != INVALID_HANDLE_VALUE && h != nullptr) {
            CloseHandle(h);
        }
    }
    bool Valid() const {
        return h != INVALID_HANDLE_VALUE && h != nullptr;
    }
};

/// A temp file the child writes and the file system deletes once the last
/// handle to it closes.
HANDLE OpenCapture() {
    wchar_t dir[MAX_PATH + 1] = {};
    if (GetTempPathW(MAX_PATH, dir) == 0) {
        return INVALID_HANDLE_VALUE;
    }
    wchar_t name[MAX_PATH + 1] = {};
    if (GetTempFileNameW(dir, L"wfp", 0, name) == 0) {
        return INVALID_HANDLE_VALUE;
    }
    SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    return CreateFileW(name, GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &sa, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
}

std::string ReadCapture(HANDLE h) {
    std::string text;
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(h, zero, nullptr, FILE_BEGIN)) {
        return text;
    }
    char buffer[16384];
    DWORD got = 0;
    while (ReadFile(h, buffer, sizeof(buffer), &got, nullptr) && got != 0) {
        text.append(buffer, got);
    }
    return text;
}

} // namespace

ProcessResult RunProcess(const std::filesystem::path& exe, const std::vector<std::string>& args,
                         const std::filesystem::path& cwd, u32 timeoutMs) {
    ProcessResult result;

    const Handle out(OpenCapture());
    const Handle err(OpenCapture());
    SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    const Handle in(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                                OPEN_EXISTING, 0, nullptr));
    if (!out.Valid() || !err.Valid() || !in.Valid()) {
        result.startError = LastError("creating the output files");
        return result;
    }

    // Only these three reach the child: builds run side by side, and one must
    // not hold another's files open.
    HANDLE inherited[3] = {in.h, out.h, err.h};
    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<unsigned char> attrStorage(attrSize);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrStorage.data());
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize)) {
        result.startError = LastError("InitializeProcThreadAttributeList");
        return result;
    }
    if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                   sizeof(inherited), nullptr, nullptr)) {
        result.startError = LastError("UpdateProcThreadAttribute");
        DeleteProcThreadAttributeList(attrs);
        return result;
    }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in.h;
    si.StartupInfo.hStdOutput = out.h;
    si.StartupInfo.hStdError = err.h;
    si.lpAttributeList = attrs;

    std::vector<std::string> argv;
    argv.reserve(args.size() + 1);
    argv.push_back(PathToUtf8(exe));
    argv.insert(argv.end(), args.begin(), args.end());
    std::wstring commandLine = Widen(QuoteCommandLine(argv));
    const std::wstring exeWide = exe.wstring();
    const std::wstring cwdWide = cwd.wstring();

    PROCESS_INFORMATION pi{};
    const BOOL started = CreateProcessW(
        exeWide.c_str(), commandLine.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
        cwdWide.empty() ? nullptr : cwdWide.c_str(), &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(attrs);
    if (!started) {
        result.startError = LastError("CreateProcess");
        return result;
    }
    const Handle process(pi.hProcess);
    const Handle thread(pi.hThread);

    if (WaitForSingleObject(pi.hProcess, timeoutMs) == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
        result.timedOut = true;
    }
    DWORD code = 0;
    if (GetExitCodeProcess(pi.hProcess, &code)) {
        result.exitCode = static_cast<i32>(code);
    }
    result.out = ReadCapture(out.h);
    result.err = ReadCapture(err.h);
    return result;
}

#else

ProcessResult RunProcess(const std::filesystem::path&, const std::vector<std::string>&,
                         const std::filesystem::path&, u32) {
    ProcessResult result;
    result.startError = "running a tool is only supported on Windows";
    return result;
}

#endif

} // namespace whiteout::flakes

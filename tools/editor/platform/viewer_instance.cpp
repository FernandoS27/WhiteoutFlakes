#include "platform/viewer_instance.h"

#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/path_utf8.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <system_error>

namespace whiteout::flakes::platform {

namespace fs = std::filesystem;

namespace {

std::vector<std::string>& Handed() {
    static std::vector<std::string> paths;
    return paths;
}

#if defined(_WIN32)

/// A WM_COPYDATA that carries documents: NUL-terminated UTF-8 paths.
constexpr ULONG_PTR kHandOff = 0x5746444F; // 'WFDO'

/// Named after the exe's own path, so two builds side by side are two viewers.
std::wstring InstanceName() {
    std::wstring exe(32768, L'\0');
    const DWORD length = ::GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    u64 hash = 14695981039346656037ull; // FNV-1a
    for (DWORD i = 0; i < length; ++i) {
        hash ^= static_cast<u64>(std::towlower(exe[i]));
        hash *= 1099511628211ull;
    }
    wchar_t name[64];
    std::swprintf(name, std::size(name), L"WhiteoutFlakes.Viewer.%016llx", static_cast<unsigned long long>(hash));
    return name;
}

LRESULT CALLBACK ReceiveProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lparam);
    if (message != WM_COPYDATA || !data || data->dwData != kHandOff)
        return ::DefWindowProcW(hwnd, message, wparam, lparam);
    const char* at = static_cast<const char*>(data->lpData);
    const char* end = at + data->cbData;
    while (at < end) {
        const char* stop = std::find(at, end, '\0');
        if (stop > at)
            Handed().emplace_back(at, stop);
        at = stop + 1;
    }
    return TRUE;
}

/// A message-only window on this thread, which the window's event poll
/// dispatches to like any other.
void Listen(const std::wstring& name) {
    WNDCLASSW type{};
    type.lpfnWndProc = &ReceiveProc;
    type.hInstance = ::GetModuleHandleW(nullptr);
    type.lpszClassName = name.c_str();
    ::RegisterClassW(&type);
    ::CreateWindowExW(0, name.c_str(), L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, nullptr);
}

bool Deliver(const std::wstring& name, std::span<const fs::path> documents) {
    // A viewer starting at the same moment, as one launch per file of a
    // selection is, has its window moments after its name.
    HWND viewer = nullptr;
    for (i32 tries = 0; tries < 50 && !viewer; ++tries) {
        viewer = ::FindWindowExW(HWND_MESSAGE, nullptr, name.c_str(), nullptr);
        if (!viewer)
            ::Sleep(100);
    }
    if (!viewer)
        return false;

    // Its working directory is not this launch's.
    std::string payload;
    for (const fs::path& document : documents) {
        std::error_code ec;
        const fs::path full = fs::absolute(document, ec);
        payload += io::PathToUtf8(ec ? document : full);
        payload += '\0';
    }
    // The shell let this launch come forward; the viewer needs that to.
    DWORD pid = 0;
    ::GetWindowThreadProcessId(viewer, &pid);
    ::AllowSetForegroundWindow(pid);

    // One still loading answers when its frame loop next polls.
    COPYDATASTRUCT data{kHandOff, static_cast<DWORD>(payload.size()), payload.data()};
    DWORD_PTR taken = 0;
    return ::SendMessageTimeoutW(viewer, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_NORMAL, 15000,
                                 &taken) != 0 &&
           taken == TRUE;
}

#endif

} // namespace

bool JoinOpenViewer(std::span<const fs::path> documents) {
#if defined(_WIN32)
    const std::wstring name = InstanceName();
    // Never closed: the name exists for as long as any viewer of this exe runs.
    ::CreateMutexW(nullptr, FALSE, (L"Local\\" + name).c_str());
    const bool another = ::GetLastError() == ERROR_ALREADY_EXISTS;
    if (another && !documents.empty() && Deliver(name, documents))
        return true;
    Listen(name);
#else
    (void)documents;
#endif
    return false;
}

std::vector<std::string> TakeHandedDocuments() {
    std::vector<std::string> out;
    out.swap(Handed());
    return out;
}

} // namespace whiteout::flakes::platform

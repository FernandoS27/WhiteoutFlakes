#include "platform/app_update.h"

#include "platform/update_package.h"
#include "platform/update_release.h"
#include "wdx_version.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <optional>
#include <span>
#include <sstream>
#include <string_view>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// clang-format off
#include <windows.h> // before the rest, which use its types
#include <bcrypt.h>
#include <tlhelp32.h>
#include <versionhelpers.h>
#include <winhttp.h>
// clang-format on
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

namespace whiteout::flakes::update {

namespace fs = std::filesystem;

struct UpdateState {
    mutable std::mutex mutex;
    Status status; ///< Its `received` is the counter below.
    Release release;
    std::atomic<u64> received{0};
    std::atomic<bool> cancel{false};
    bool relaunch = false; ///< The main thread's alone.
};

namespace {

constexpr const char* kReleasesApi = "https://api.github.com/repos/FernandoS27/WhiteoutFlakes/releases?per_page=20";
/// A releases list is a few kilobytes a release.
constexpr usize kMaxAnswer = usize{8} << 20;
constexpr i32 kConnectSeconds = 15;
constexpr i32 kTransferSeconds = 30;

void Set(UpdateState& state, Phase phase, Problem problem = Problem::None, std::string detail = {}) {
    std::lock_guard lock(state.mutex);
    state.status.phase = phase;
    state.status.problem = problem;
    state.status.detail = std::move(detail);
}

#if defined(_WIN32)

constexpr const wchar_t* kExeName = L"WhiteoutFlakes.exe";
constexpr usize kChunk = usize{256} << 10;
constexpr DWORD kConnectMs = kConnectSeconds * 1000;
constexpr DWORD kTransferMs = kTransferSeconds * 1000;
constexpr DWORD kParentWaitMs = 30000;
/// Room for the files a restart reopens: a command line holds 32767 characters.
constexpr usize kMaxReopenChars = 30000;

fs::path InstallDir() {
    return io::ExecutableDirectory();
}

fs::path StagingDir() {
    return InstallDir() / kStagingName;
}

std::wstring Widen(std::string_view text) {
    if (text.empty())
        return {};
    const int size = static_cast<int>(text.size());
    const int length = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), size, nullptr, 0);
    std::wstring out(static_cast<usize>(length), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, text.data(), size, out.data(), length);
    return out;
}

std::string SystemError(const char* what, DWORD code) {
    return std::string(what) + " " + std::to_string(code);
}

class HttpHandle {
public:
    explicit HttpHandle(HINTERNET handle) : handle_(handle) {}
    ~HttpHandle() {
        if (handle_)
            ::WinHttpCloseHandle(handle_);
    }
    HttpHandle(const HttpHandle&) = delete;
    HttpHandle& operator=(const HttpHandle&) = delete;
    HINTERNET get() const {
        return handle_;
    }
    explicit operator bool() const {
        return handle_ != nullptr;
    }

private:
    HINTERNET handle_;
};

/// GETs @p url, handing the body to @p sink as it arrives; @p sink returns
/// false to stop. False, with @p error, on a failure or any status but 200;
/// with @p error empty when @p sink stopped it. Redirects are followed: a
/// release's package is served from GitHub's storage.
bool HttpGet(const std::string& url, bool api, const std::function<bool(std::span<const u8>)>& sink,
             std::string& error) {
    const std::wstring agent = Widen(std::string("WhiteoutFlakes/") + WDX_VERSION);
    // The system's proxy settings: the automatic kind needs Windows 8.1.
    HINTERNET opened = ::WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!opened)
        opened = ::WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                               WINHTTP_NO_PROXY_BYPASS, 0);
    const HttpHandle session(opened);
    if (!session) {
        error = SystemError("WinHTTP", ::GetLastError());
        return false;
    }
    ::WinHttpSetTimeouts(session.get(), 0, kConnectMs, kTransferMs, kTransferMs);
    // Windows 7 and 8 offer nothing past TLS 1.0 unless asked, and GitHub
    // takes nothing older than 1.2. A later system keeps its own choice.
    if (!::IsWindows8Point1OrGreater()) {
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        ::WinHttpSetOption(session.get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }

    const std::wstring wide = Widen(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!::WinHttpCrackUrl(wide.c_str(), 0, 0, &parts)) {
        error = SystemError("WinHTTP", ::GetLastError());
        return false;
    }
    // Nothing is fetched in the clear, whatever address a release names.
    // (WinHTTP refuses a redirect from https to http by itself.)
    if (parts.nScheme != INTERNET_SCHEME_HTTPS) {
        error = "not an https address";
        return false;
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    // The path and its query, which follow each other in the URL.
    const std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength + parts.dwExtraInfoLength);
    const HttpHandle connection(::WinHttpConnect(session.get(), host.c_str(), parts.nPort, 0));
    const HttpHandle request(connection ? ::WinHttpOpenRequest(connection.get(), L"GET", path.c_str(), nullptr,
                                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                               WINHTTP_FLAG_SECURE)
                                        : nullptr);
    const wchar_t* headers = api ? L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28"
                                 : WINHTTP_NO_ADDITIONAL_HEADERS;
    DWORD status = 0;
    DWORD size = sizeof(status);
    if (!request ||
        !::WinHttpSendRequest(request.get(), headers, api ? static_cast<DWORD>(-1L) : 0, WINHTTP_NO_REQUEST_DATA,
                              0, 0, 0) ||
        !::WinHttpReceiveResponse(request.get(), nullptr) ||
        !::WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                               WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
        error = SystemError("WinHTTP", ::GetLastError());
        return false;
    }
    if (status != 200) {
        error = "HTTP " + std::to_string(status);
        return false;
    }
    std::vector<u8> chunk(kChunk);
    for (;;) {
        DWORD read = 0;
        if (!::WinHttpReadData(request.get(), chunk.data(), static_cast<DWORD>(chunk.size()), &read)) {
            error = SystemError("WinHTTP", ::GetLastError());
            return false;
        }
        if (read == 0)
            return true;
        if (!sink(std::span<const u8>(chunk.data(), read)))
            return false;
    }
}

class Sha256 {
public:
    Sha256() {
        ok_ = BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
              BCRYPT_SUCCESS(::BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0));
    }
    ~Sha256() {
        if (hash_)
            ::BCryptDestroyHash(hash_);
        if (algorithm_)
            ::BCryptCloseAlgorithmProvider(algorithm_, 0);
    }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    void Add(std::span<const u8> bytes) {
        ok_ = ok_ && BCRYPT_SUCCESS(::BCryptHashData(hash_, const_cast<PUCHAR>(bytes.data()),
                                                     static_cast<ULONG>(bytes.size()), 0));
    }
    /// Lower-case hex; empty when hashing failed.
    std::string Hex() {
        UCHAR digest[32];
        if (!ok_ || !BCRYPT_SUCCESS(::BCryptFinishHash(hash_, digest, sizeof(digest), 0)))
            return {};
        constexpr std::string_view kDigits = "0123456789abcdef";
        std::string out;
        for (const UCHAR byte : digest) {
            out += kDigits[byte >> 4];
            out += kDigits[byte & 15];
        }
        return out;
    }

private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    bool ok_ = false;
};

/// A file mapped read-only: the package is read in place, not into memory.
class MappedFile {
public:
    explicit MappedFile(const fs::path& file) {
        file_ = ::CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
        LARGE_INTEGER size{};
        if (file_ == INVALID_HANDLE_VALUE || !::GetFileSizeEx(file_, &size) || size.QuadPart <= 0)
            return;
        mapping_ = ::CreateFileMappingW(file_, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (mapping_)
            data_ = static_cast<const u8*>(::MapViewOfFile(mapping_, FILE_MAP_READ, 0, 0, 0));
        if (data_)
            size_ = static_cast<usize>(size.QuadPart);
    }
    ~MappedFile() {
        if (data_)
            ::UnmapViewOfFile(data_);
        if (mapping_)
            ::CloseHandle(mapping_);
        if (file_ != INVALID_HANDLE_VALUE)
            ::CloseHandle(file_);
    }
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;

    std::span<const u8> Bytes() const {
        return {data_, size_};
    }

private:
    HANDLE file_ = INVALID_HANDLE_VALUE;
    HANDLE mapping_ = nullptr;
    const u8* data_ = nullptr;
    usize size_ = 0;
};

/// Whether another live process runs @p install's exe: a second viewer, or
/// the exe installing an update, which starts in the staging folder and moves
/// itself into place.
bool OtherViewerRunning(const fs::path& install) {
    const std::wstring installed = (install / kExeName).native();
    const std::wstring staged = (install / kStagingName / kStagedFiles / kExeName).native();
    const HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;
    const auto same = [](const std::wstring& a, const std::wstring& b) {
        return ::CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
    };
    bool found = false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = ::Process32FirstW(snapshot, &entry); more && !found; more = ::Process32NextW(snapshot, &entry)) {
        if (entry.th32ProcessID == ::GetCurrentProcessId() || !same(entry.szExeFile, kExeName))
            continue;
        const HANDLE process =
            ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, entry.th32ProcessID);
        if (!process)
            continue;
        std::wstring path(32768, L'\0');
        DWORD length = static_cast<DWORD>(path.size());
        // One that has exited stays listed while a handle to it is open.
        if (::WaitForSingleObject(process, 0) == WAIT_TIMEOUT &&
            ::QueryFullProcessImageNameW(process, 0, path.data(), &length)) {
            path.resize(length);
            found = same(path, installed) || same(path, staged);
        }
        ::CloseHandle(process);
    }
    ::CloseHandle(snapshot);
    return found;
}

/// An exe in a build tree: build/standalone beside its CMakeCache.txt.
bool InBuildTree() {
    std::error_code ec;
    return fs::exists(InstallDir().parent_path() / "CMakeCache.txt", ec);
}

/// Whether the install's folder takes a new file: one unpacked under Program
/// Files does not, without asking for an administrator.
bool Writable(std::string& detail) {
    const fs::path staging = StagingDir();
    std::error_code ec;
    const bool existed = fs::exists(staging, ec);
    fs::create_directories(staging, ec);
    const fs::path probe = staging / "probe";
    std::ofstream out(probe, std::ios::binary);
    const bool ok = !ec && out.is_open();
    out.close();
    fs::remove(probe, ec);
    if (!existed)
        fs::remove(staging, ec);
    if (!ok)
        detail = io::PathToUtf8(InstallDir());
    return ok;
}

/// Downloads the release the check found, checks it and unpacks it. The
/// caller has set the phase to Downloading.
void RunDownload(const std::shared_ptr<UpdateState>& state) {
    Release release;
    {
        std::lock_guard lock(state->mutex);
        release = state->release;
    }
    const fs::path staging = StagingDir();
    const fs::path package = staging / "package.zip";
    // Not wiped blind: an install that did not finish left the install's own
    // files in it.
    if (const Settled settled = SettleStaging(staging, InstallDir()); !settled.failure.empty())
        return Set(*state, Phase::Failed, Problem::Install, settled.failure);
    std::error_code ec;
    fs::create_directories(staging / kStagedFiles, ec);
    std::ofstream out(package, std::ios::binary);
    if (ec || !out.is_open()) {
        Set(*state, Phase::Failed, Problem::Disk, io::PathToUtf8(staging));
        return;
    }
    Sha256 hash;
    std::string error;
    const bool fetched = HttpGet(release.packageUrl, /*api=*/false,
                                 [&](std::span<const u8> bytes) {
                                     out.write(reinterpret_cast<const char*>(bytes.data()),
                                               static_cast<std::streamsize>(bytes.size()));
                                     hash.Add(bytes);
                                     state->received += bytes.size();
                                     return out.good() && !state->cancel;
                                 },
                                 error);
    out.close();
    const auto stop = [&](Phase phase, Problem problem, std::string detail) {
        fs::remove_all(staging, ec);
        Set(*state, phase, problem, std::move(detail));
    };
    if (state->cancel)
        return stop(Phase::Available, Problem::None, {});
    if (!fetched || !out)
        return error.empty() ? stop(Phase::Failed, Problem::Disk, io::PathToUtf8(package))
                             : stop(Phase::Failed, Problem::Network, error);
    const u64 received = state->received;
    if (release.packageSize != 0 && received != release.packageSize)
        return stop(Phase::Failed, Problem::Damaged,
                    std::to_string(received) + " of " + std::to_string(release.packageSize) + " bytes");
    if (release.packageSha256.empty() || hash.Hex() != release.packageSha256)
        return stop(Phase::Failed, Problem::Damaged, "SHA-256 mismatch");

    Set(*state, Phase::Unpacking);
    std::string manifest;
    Problem unpacked = Problem::Disk;
    {
        // Unmapped before the package is removed.
        const MappedFile mapped(package);
        if (mapped.Bytes().empty())
            error = io::PathToUtf8(package);
        else
            switch (UnpackPackage(mapped.Bytes(), staging / kStagedFiles, manifest, error, state->cancel)) {
            case Unpacked::Ok:
                unpacked = Problem::None;
                break;
            case Unpacked::Damaged:
                unpacked = Problem::Damaged;
                break;
            case Unpacked::Disk:
                break;
            }
    }
    fs::remove(package, ec);
    if (state->cancel)
        return stop(Phase::Available, Problem::None, {});
    if (unpacked != Problem::None)
        return stop(Phase::Failed, unpacked, error);
    std::ofstream list(staging / kManifest, std::ios::binary);
    list << manifest;
    list.close();
    if (!list)
        return stop(Phase::Failed, Problem::Disk, io::PathToUtf8(staging / kManifest));
    Set(*state, Phase::Ready);
}

/// Asks GitHub for the channel's newest release, and goes on to download it
/// when @p download and nothing stands in the way.
void RunCheck(const std::shared_ptr<UpdateState>& state, bool nightly, bool download) {
    std::string body;
    std::string error;
    const bool fetched = HttpGet(kReleasesApi, /*api=*/true,
                                 [&](std::span<const u8> bytes) {
                                     body.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                                     return body.size() <= kMaxAnswer;
                                 },
                                 error);
    if (!fetched)
        return error.empty() ? Set(*state, Phase::Failed, Problem::Answer, "too long")
                             : Set(*state, Phase::Failed, Problem::Network, error);
    const std::optional<std::vector<Release>> releases = ParseReleases(body, &error, kPlatformPackage);
    if (!releases)
        return Set(*state, Phase::Failed, Problem::Answer, error);
    const Release* found = PickUpdate(*releases, nightly, WDX_VERSION, WDX_COMMIT);
    if (!found)
        return Set(*state, Phase::UpToDate);

    Problem problem = Problem::None;
    std::string detail;
    if (found->packageUrl.empty()) {
        problem = Problem::NoPackage;
    } else if (found->packageSha256.empty()) {
        // Nothing to check the download against: not installed on trust.
        problem = Problem::NoPackage;
        detail = "the release lists no SHA-256 digest";
    }
    else if (InBuildTree())
        problem = Problem::DevBuild;
    else if (OtherViewerRunning(InstallDir()))
        problem = Problem::OtherViewer;
    else if (!Writable(detail))
        problem = Problem::ReadOnly;
    const bool start = download && problem == Problem::None;
    {
        std::lock_guard lock(state->mutex);
        state->release = *found;
        state->status = Status{start ? Phase::Downloading : Phase::Available, problem, detail, found->tag,
                               found->page, 0, found->packageSize};
        state->received = 0;
        state->cancel = false;
    }
    if (start)
        RunDownload(state);
}

void BeginCheck(const std::shared_ptr<UpdateState>& state, bool nightly, bool download) {
    {
        std::lock_guard lock(state->mutex);
        const Phase phase = state->status.phase;
        if (phase == Phase::Checking || phase == Phase::Downloading || phase == Phase::Unpacking ||
            phase == Phase::Ready)
            return;
        state->status = Status{};
        state->status.phase = Phase::Checking;
    }
    std::thread([state, nightly, download] { RunCheck(state, nightly, download); }).detach();
}

/// @p files as arguments, each quoted; those past the command line's room are left out.
std::wstring Quoted(std::span<const fs::path> files) {
    std::wstring out;
    for (const fs::path& file : files) {
        const std::wstring next = L" \"" + file.native() + L"\"";
        if (out.size() + next.size() > kMaxReopenChars)
            break;
        out += next;
    }
    return out;
}

/// Starts @p exe in @p folder with @p arguments after its quoted name.
bool StartProcess(const fs::path& exe, const std::wstring& arguments, const fs::path& folder, DWORD flags) {
    std::wstring command = L"\"" + exe.native() + L"\"" + arguments;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!::CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, flags, nullptr, folder.c_str(),
                          &startup, &process))
        return false;
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    return true;
}

#else

/// GETs the releases list into @p body with `curl`, run as a child with a
/// fixed argument list and no shell: no HTTP library is linked off Windows.
/// macOS ships it where it always is; Linux has it on the path, or no notice.
bool FetchReleases(std::string& body, std::string& error) {
#if defined(__APPLE__)
    const char* curl = "/usr/bin/curl";
#else
    const char* curl = "curl";
#endif
    const std::string agent = std::string("WhiteoutFlakes/") + WDX_VERSION;
    const std::string connect = std::to_string(kConnectSeconds);
    const std::string transfer = std::to_string(kTransferSeconds);
    const std::string most = std::to_string(kMaxAnswer);
    // https alone, a redirect too; an error status is a failure, not a body.
    const char* argv[] = {curl, "--silent", "--fail", "--location", "--proto", "=https", "--proto-redir", "=https",
                          "--connect-timeout", connect.c_str(), "--max-time", transfer.c_str(), "--max-filesize",
                          most.c_str(), "--user-agent", agent.c_str(), "--header",
                          "Accept: application/vnd.github+json", "--header", "X-GitHub-Api-Version: 2022-11-28",
                          kReleasesApi, nullptr};
    int ends[2];
    if (::pipe(ends) != 0) {
        error = std::string("pipe: ") + std::strerror(errno);
        return false;
    }
    // Neither end leaks into a process another thread starts meanwhile.
    ::fcntl(ends[0], F_SETFD, FD_CLOEXEC);
    ::fcntl(ends[1], F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t actions;
    ::posix_spawn_file_actions_init(&actions);
    ::posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
    ::posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    ::posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    pid_t child = 0;
    const int spawned = ::posix_spawnp(&child, curl, &actions, nullptr, const_cast<char* const*>(argv), environ);
    ::posix_spawn_file_actions_destroy(&actions);
    ::close(ends[1]);
    if (spawned != 0) {
        ::close(ends[0]);
        error = std::string("curl: ") + std::strerror(spawned);
        return false;
    }
    bool tooLong = false;
    char chunk[16384];
    for (;;) {
        const ssize_t got = ::read(ends[0], chunk, sizeof(chunk));
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            break;
        body.append(chunk, static_cast<usize>(got));
        if (body.size() > kMaxAnswer) {
            tooLong = true;
            ::kill(child, SIGTERM);
            break;
        }
    }
    ::close(ends[0]);
    int status = 0;
    while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
    if (tooLong)
        return false;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        error = "curl " + std::to_string(WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        return false;
    }
    return true;
}

/// Whether the channel has a release newer than this build that carries this
/// platform's package: what the menu strip's notice says.
void RunNotice(const std::shared_ptr<UpdateState>& state, bool nightly) {
    std::string body;
    std::string error;
    if (!FetchReleases(body, error))
        return error.empty() ? Set(*state, Phase::Failed, Problem::Answer, "too long")
                             : Set(*state, Phase::Failed, Problem::Network, error);
    const std::optional<std::vector<Release>> releases = ParseReleases(body, &error, kPlatformPackage);
    if (!releases)
        return Set(*state, Phase::Failed, Problem::Answer, error);
    std::vector<Release> packaged;
    for (const Release& release : *releases)
        if (!release.packageName.empty())
            packaged.push_back(release);
    const Release* found = PickUpdate(packaged, nightly, WDX_VERSION, WDX_COMMIT);
    if (!found)
        return Set(*state, Phase::UpToDate);
    std::lock_guard lock(state->mutex);
    state->release = *found;
    state->status = Status{Phase::Available, Problem::None, {}, found->tag, found->page, 0, found->packageSize};
}

#endif // _WIN32

/// The check at launch, in the background: on Windows it goes on to download
/// what it finds; elsewhere it only finds it. Nothing while one is under way.
void BeginLaunchCheck(const std::shared_ptr<UpdateState>& state, bool nightly) {
#if defined(_WIN32)
    BeginCheck(state, nightly, /*download=*/true);
#else
    {
        std::lock_guard lock(state->mutex);
        if (state->status.phase == Phase::Checking)
            return;
        state->status = Status{};
        state->status.phase = Phase::Checking;
    }
    std::thread([state, nightly] { RunNotice(state, nightly); }).detach();
#endif
}

} // namespace

Updater& Updater::Instance() {
    static Updater updater;
    return updater;
}

Updater::Updater() : state_(std::make_shared<UpdateState>()) {}

void Updater::Startup(bool check, bool nightly) {
#if defined(_WIN32)
    // A second viewer's update, or an install under way: the staging folder
    // is not this launch's to clear, and one viewer checking is enough.
    if (OtherViewerRunning(InstallDir()))
        return;
    const fs::path staging = StagingDir();
    std::string failure;
    if (std::ifstream in(staging / kFailure, std::ios::binary); in.is_open()) {
        std::ostringstream text;
        text << in.rdbuf();
        failure = text.str().empty() ? "?" : text.str();
    }
    // What an install that did not finish left aside goes back before the
    // folder goes; a file that will not is tried again at the next launch.
    const Settled settled = SettleStaging(staging, InstallDir());
    if (!settled.failure.empty())
        failure = settled.failure;
    else if (settled.restored && failure.empty())
        failure = "the install was interrupted";
    // The failure is the news: the next check waits for the user to ask.
    if (!failure.empty())
        Set(*state_, Phase::Failed, Problem::Install, failure);
    else if (check)
        BeginLaunchCheck(state_, nightly);
#else
    if (check)
        BeginLaunchCheck(state_, nightly);
#endif
}

void Updater::CheckAfterWelcome(bool nightly) {
#if defined(_WIN32)
    if (OtherViewerRunning(InstallDir()))
        return;
#endif
    {
        // The last install's failure, which Startup put up, stays the news.
        std::lock_guard lock(state_->mutex);
        if (state_->status.phase == Phase::Failed)
            return;
    }
    BeginLaunchCheck(state_, nightly);
}

void Updater::Check(bool nightly) {
#if defined(_WIN32)
    BeginCheck(state_, nightly, /*download=*/false);
#else
    (void)nightly;
#endif
}

void Updater::Download() {
#if defined(_WIN32)
    // One may have opened since the check.
    const bool other = OtherViewerRunning(InstallDir());
    {
        std::lock_guard lock(state_->mutex);
        if (state_->status.phase != Phase::Available || state_->status.problem != Problem::None)
            return;
        if (other) {
            state_->status.problem = Problem::OtherViewer;
            return;
        }
        state_->status.phase = Phase::Downloading;
        state_->status.detail.clear();
        state_->received = 0;
        state_->cancel = false;
    }
    std::thread([state = state_] { RunDownload(state); }).detach();
#endif
}

void Updater::Cancel() {
    state_->cancel = true;
}

Status Updater::Snapshot() const {
    std::lock_guard lock(state_->mutex);
    Status status = state_->status;
    status.received = state_->received;
    return status;
}

void Updater::SetRelaunch(bool relaunch) {
    state_->relaunch = relaunch;
}

void Updater::InstallOnExit(std::span<const fs::path> reopen) {
#if defined(_WIN32)
    if (Snapshot().phase != Phase::Ready)
        return;
    const fs::path exe = StagingDir() / kStagedFiles / kExeName;
    std::wstring arguments = L" --apply-update " + std::to_wstring(::GetCurrentProcessId());
    if (state_->relaunch)
        arguments += L" --relaunch" + Quoted(reopen);
    // No window: a Debug build's exe is a console program.
    // Out of a job that ends its processes with the viewer, where the job
    // lets one leave; inside it otherwise.
    if (!StartProcess(exe, arguments, InstallDir(), CREATE_NO_WINDOW | CREATE_BREAKAWAY_FROM_JOB) &&
        !StartProcess(exe, arguments, InstallDir(), CREATE_NO_WINDOW)) {
        std::cerr << "[update] the installer did not start: " << ::GetLastError() << "\n";
        // Restart Now restarts all the same, on the version that is here.
        if (state_->relaunch)
            StartProcess(InstallDir() / kExeName, Quoted(reopen), InstallDir(), 0);
    }
#else
    (void)reopen;
#endif
}

i32 ApplyStagedUpdate(i32 parentPid, bool relaunch, std::span<const fs::path> reopen) {
#if defined(_WIN32)
    const fs::path files = io::ExecutableDirectory();
    const fs::path staging = files.parent_path();
    const fs::path install = staging.parent_path();
    if (files.filename() != fs::path(kStagedFiles) || staging.filename() != fs::path(kStagingName)) {
        std::cerr << "--apply-update: not run from an update's staging folder\n";
        return 2;
    }
    std::string failure;
    // The viewer that started this holds the install's files until it is gone.
    if (HANDLE parent = ::OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(parentPid))) {
        if (::WaitForSingleObject(parent, kParentWaitMs) != WAIT_OBJECT_0)
            failure = "the viewer did not close";
        ::CloseHandle(parent);
    }
    // A viewer opened since the download would go on, its exe over files it
    // was not built for.
    if (failure.empty() && OtherViewerRunning(install))
        failure = "another viewer was open";
    const std::vector<std::string> manifest = ReadManifest(staging / kManifest);
    if (failure.empty() && manifest.empty())
        failure = "the staged update is incomplete";
    if (failure.empty())
        failure = MoveIntoInstall(files, staging / kKeptFiles, install, manifest);
    std::error_code ec;
    if (failure.empty()) {
        // From here the kept files are the old version's. They go first: a
        // launch that finds some without the mark would put them back.
        std::ofstream(staging / kInstalledMark, std::ios::binary) << "1";
        fs::remove_all(staging / kKeptFiles, ec);
        fs::remove_all(staging, ec);
    } else {
        std::ofstream(staging / kFailure, std::ios::binary) << failure;
        std::cerr << "--apply-update: " << failure << "\n";
    }
    if (relaunch)
        StartProcess(install / kExeName, Quoted(reopen), install, 0);
    return failure.empty() ? 0 : 1;
#else
    (void)parentPid;
    (void)relaunch;
    (void)reopen;
    return 2;
#endif
}

} // namespace whiteout::flakes::update

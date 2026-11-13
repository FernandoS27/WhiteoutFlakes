#include "mcp/mcp_token.h"

#include "settings_ini.h"

#include <cstdlib>
#include <fstream>
#include <random>
#include <system_error>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace whiteout::flakes::mcp {

namespace fs = std::filesystem;

namespace {

constexpr usize kTokenBytes = 32;

std::string NewToken() {
    // random_device is the OS's CSPRNG on the platforms this builds for
    // (rand_s / BCrypt on Windows, /dev/urandom elsewhere).
    std::random_device device;
    static constexpr char kHex[] = "0123456789abcdef";
    std::string token;
    token.reserve(kTokenBytes * 2);
    for (usize i = 0; i < kTokenBytes; i += 4) {
        const u32 word = device();
        for (usize b = 0; b < 4; ++b) {
            const u32 byte = (word >> (b * 8)) & 0xFF;
            token += kHex[byte >> 4];
            token += kHex[byte & 15];
        }
    }
    return token;
}

bool IsToken(const std::string& s) {
    return s.size() == kTokenBytes * 2 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}

std::string Write(const std::string& token) {
    const fs::path path = TokenPath();
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file || !(file << token))
            return {};
    }
#if !defined(_WIN32)
    chmod(path.c_str(), 0600);
#endif
    return token;
}

} // namespace

fs::path TokenPath() {
#if defined(_WIN32)
    // Wide, so a profile folder outside the ANSI code page still resolves.
    wchar_t* local = nullptr;
    usize length = 0;
    if (_wdupenv_s(&local, &length, L"LOCALAPPDATA") == 0 && local && *local) {
        const fs::path path = fs::path(local) / "WhiteoutFlakes" / "mcp-token";
        std::free(local);
        return path;
    }
    std::free(local);
#endif
    return SettingsIniPath().parent_path() / "mcp-token";
}

std::string LoadOrCreateToken() {
    std::ifstream file(TokenPath(), std::ios::binary);
    std::string token;
    if (file && std::getline(file, token)) {
        while (!token.empty() && (token.back() == '\r' || token.back() == ' '))
            token.pop_back();
        if (IsToken(token))
            return token;
    }
    return Write(NewToken());
}

std::string RegenerateToken() {
    return Write(NewToken());
}

} // namespace whiteout::flakes::mcp

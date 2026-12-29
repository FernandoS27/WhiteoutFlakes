#include "io/ow/ow_names.h"

#include "io/ow/ow_paths.h"
#include "io/storage/casc_registry.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <system_error>

namespace whiteout::flakes::io {

namespace {

namespace fs = std::filesystem;

std::string_view Trim(std::string_view s) {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '"'; };
    while (!s.empty() && blank(s.front()))
        s.remove_prefix(1);
    while (!s.empty() && blank(s.back()))
        s.remove_suffix(1);
    return s;
}

std::optional<u64> Hex(std::string_view s) {
    u64 out = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), out, 16);
    return ec == std::errc() && end == s.data() + s.size() && !s.empty() ? std::optional(out) : std::nullopt;
}

/// The type bits of a GUID, from its type id (models::ow::assetType the other way).
u64 TypeBits(u32 type) {
    u64 field = type - 1, reversed = 0;
    for (int i = 0; i < 12; ++i, field >>= 1)
        reversed = reversed << 1 | (field & 1);
    return reversed << 48;
}

/// The size of @p path (lower case) without the extension a file of the game is
/// written with: this program's, an image's, or the community's `.00c`. Another
/// dot belongs to the name: `Soldier.76`.
usize StemSize(std::string_view path) {
    const usize dot = path.find_last_of(".\\");
    if (dot == std::string_view::npos || path[dot] != '.')
        return path.size();
    const std::string_view end = path.substr(dot);
    for (const std::string_view known : {".model", ".txtr", ".stu", ".dds", ".tga", ".png"})
        if (end == known)
            return dot;
    return end == ".118" || (end.size() == 4 && end[1] == '0' && Hex(end.substr(1))) ? dot : path.size();
}

std::string Plain(std::string_view path) {
    std::string out;
    out.reserve(path.size());
    for (const char c : path) {
        const char p = c == '/' ? '\\' : c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
        if (p != '\\' || (!out.empty() && out.back() != '\\'))
            out.push_back(p);
    }
    return out;
}

} // namespace

ow::Guid OwGuidOfId(std::string_view id) {
    id = Trim(id);
    if (id.starts_with("0x") || id.starts_with("0X"))
        id.remove_prefix(2);
    if (const usize dot = id.find('.'); dot != std::string_view::npos) {
        const auto index = Hex(id.substr(0, dot)), type = Hex(id.substr(dot + 1));
        if (!index || !type || *type == 0 || *type > 0x1000 || *index >> 48 != 0)
            return 0;
        return TypeBits(static_cast<u32>(*type)) | *index;
    }
    return id.size() == 16 ? Hex(id).value_or(0) : 0;
}

OwNames OwNames::Parse(std::string_view csv) {
    OwNames out;
    if (csv.starts_with("\xEF\xBB\xBF"))
        csv.remove_prefix(3);
    while (!csv.empty()) {
        const usize end = csv.find('\n');
        const std::string_view line = Trim(csv.substr(0, end));
        csv = end == std::string_view::npos ? std::string_view() : csv.substr(end + 1);
        const usize cut = line.find_first_of(";,");
        if (line.empty() || line.front() == '#' || cut == std::string_view::npos)
            continue;
        const std::string_view id = line.substr(0, cut);
        const usize part = id.find('#');
        const Guid guid = OwGuidOfId(id.substr(0, part));
        const std::string_view given = Trim(line.substr(cut + 1));
        if (part != std::string_view::npos) {
            const auto number = Hex(Trim(id.substr(part + 1)));
            if (guid != 0 && number && *number <= ~u32{0} && !given.empty())
                out.parts_[guid][static_cast<u32>(*number)] = given;
            continue;
        }
        std::string path;
        for (const char c : given) {
            const char p = c == '/' ? '\\' : c;
            // No drive and no empty folder: it is an entry in a tree.
            if (p != ':' && static_cast<u8>(p) >= 0x20 && (p != '\\' || (!path.empty() && path.back() != '\\')))
                path.push_back(p);
        }
        while (!path.empty() && path.back() == '\\')
            path.pop_back();
        if (guid == 0 || path.empty())
            continue;
        // The kind's own extension, whatever the line says or leaves out: readers
        // are picked by it.
        std::string key = Plain(path);
        key.resize(StemSize(key));
        path.resize(key.size());
        path += OwExtensionOf(guid);
        if (const auto was = out.paths_.find(guid); was != out.paths_.end()) {
            std::string old = Plain(was->second);
            old.resize(StemSize(old));
            if (const auto of = out.guids_.find(old); of != out.guids_.end() && of->second == guid)
                out.guids_.erase(of);
        }
        out.guids_[std::move(key)] = guid;
        out.paths_[guid] = std::move(path);
    }
    // In no order, as the tables have none.
    const auto add = [&](u64 of, std::string_view name) {
        u64 h = 0xCBF29CE484222325ull ^ of;
        for (const char c : name)
            h = (h ^ static_cast<u8>(c)) * 0x100000001B3ull;
        out.hash_ += h ^ h >> 31;
    };
    for (const auto& [guid, path] : out.paths_)
        add(guid, path);
    for (const auto& [guid, parts] : out.parts_)
        for (const auto& [part, name] : parts)
            add(guid ^ (u64{part} + 1) * 0x9E3779B97F4A7C15ull, name);
    return out;
}

std::string_view OwNames::PathOf(Guid guid) const {
    const auto it = paths_.find(guid);
    return it == paths_.end() ? std::string_view() : std::string_view(it->second);
}

OwNames::Guid OwNames::GuidOf(std::string_view path) const {
    std::string key = Plain(path);
    key.resize(StemSize(key));
    const auto it = guids_.find(key);
    return it == guids_.end() ? 0 : it->second;
}

std::string_view OwNames::PartOf(Guid guid, u32 part) const {
    const auto model = parts_.find(guid);
    if (model == parts_.end())
        return {};
    const auto it = model->second.find(part);
    return it == model->second.end() ? std::string_view() : std::string_view(it->second);
}

std::string OwFileId(ow::Guid guid) {
    char id[24];
    std::snprintf(id, sizeof(id), "%016llX", static_cast<unsigned long long>(guid));
    return id;
}

std::string OwPartId(ow::Guid guid, u32 part) {
    char id[12];
    std::snprintf(id, sizeof(id), "#%X", part);
    return OwFileId(guid) + id;
}

std::string OwListfileLine(ow::Guid guid, std::string_view path) {
    std::string out = OwFileId(guid) + ";";
    for (const char c : path)
        out.push_back(c == '\\' ? '/' : c);
    return out;
}

std::string OwInstallRoot(const std::string& root) {
#if WHITEOUT_HAS_CASC
    return CascInstallRoot(root, "pro");
#else
    (void)root;
    return {};
#endif
}

std::string ResolveOwListfile(const std::string& root, const std::string& configured) {
    if (!configured.empty())
        return configured;
    const std::string install = OwInstallRoot(root);
    if (install.empty())
        return {};
    const fs::path folder = FsPathFromUtf8(install);
    std::error_code ec;
    for (const fs::path& file : {folder / "listfile.csv", folder / "overwatch-listfile.csv",
                                 ExecutableDirectory() / "overwatch-listfile.csv",
                                 ExecutableDirectory() / "listfiles" / "overwatch.csv"})
        if (fs::is_regular_file(file, ec))
            return PathToUtf8(file);
    return {};
}

u64 OwListfileStamp(const std::string& path) {
    if (path.empty())
        return 0;
    std::error_code ec;
    const fs::path file = FsPathFromUtf8(path);
    const auto time = fs::last_write_time(file, ec);
    const u64 size = ec ? 0 : fs::file_size(file, ec);
    return ec ? 0 : (static_cast<u64>(time.time_since_epoch().count()) ^ size * 0x9E3779B97F4A7C15ull) | 1;
}

std::shared_ptr<const OwNames> AcquireOwNames(const std::string& path) {
    static std::mutex mutex;
    static std::string heldPath;
    static u64 heldStamp = 0;
    static std::shared_ptr<const OwNames> held;
    const u64 stamp = OwListfileStamp(path);
    if (stamp == 0)
        return nullptr;
    std::lock_guard lock(mutex);
    if (held && heldPath == path && heldStamp == stamp)
        return held;
    std::ifstream in(FsPathFromUtf8(path), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    held = std::make_shared<const OwNames>(OwNames::Parse(text));
    heldPath = path;
    heldStamp = stamp;
    std::printf("[ow] listfile: %zu names from %s\n", held->size(), path.c_str());
    return held;
}

} // namespace whiteout::flakes::io

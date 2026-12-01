#include "archive_commit.h"

#include "whiteout/flakes/util/path_utf8.h"

#if WHITEOUT_HAS_MPQ
#include <whiteout/storages/mpq/storage.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>

namespace whiteout::flakes {

namespace fs = std::filesystem;

namespace {

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

/// The spelling two archive paths compare by: an MPQ hashes names upper-cased
/// with either slash, so `Textures/a.blp` and `TEXTURES\A.BLP` are one file.
std::string PathKey(std::string_view path) {
    std::string out = Lower(path);
    std::replace(out.begin(), out.end(), '/', '\\');
    return out;
}

/// The archive path @p entry names, as the World Editor reads one
/// (`CImportData::GetImportedFilePath`): bit 0 of the flag says the path is
/// complete, and without it the file is the path's leaf inside @p folder. 10
/// is the classic editor's custom path, complete as well.
std::string ImportedPath(const ImportList::Entry& entry, std::string_view folder) {
    if ((entry.flag & 1) != 0 || entry.flag == 10)
        return entry.path;
    const usize slash = entry.path.find_last_of("\\/");
    return std::string(folder) + (slash == std::string::npos ? entry.path : entry.path.substr(slash + 1));
}

std::optional<std::vector<u8>> ReadFileBytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return std::nullopt;
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad())
        return std::nullopt;
    return bytes;
}

bool WriteFileBytes(const fs::path& path, std::span<const u8> bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.flush();
    return out.good();
}

/// Every file under folder @p root, as the archive path it stands at.
std::vector<std::string> FolderFiles(const fs::path& root) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fileEc;
        if (!it->is_regular_file(fileEc))
            continue;
        std::string path = ArchivePath(io::PathToUtf8(it->path().lexically_relative(root)));
        if (!path.empty())
            out.push_back(std::move(path));
    }
    return out;
}

/// Where archive path @p path stands in folder @p root, each segment spelled
/// as the folder already spells it: an archive's names have no case, and a
/// disk that tells `Units` from `units` would otherwise end up holding both.
fs::path FolderPath(const fs::path& root, std::string_view path) {
    fs::path out = root;
    while (!path.empty()) {
        const usize slash = path.find('\\');
        const std::string segment(path.substr(0, slash));
        path.remove_prefix(slash == std::string_view::npos ? path.size() : slash + 1);
        fs::path next = out / io::FsPathFromUtf8(segment);
        std::error_code ec;
        if (!fs::exists(next, ec)) {
            const std::string want = Lower(segment);
            for (fs::directory_iterator it(out, ec), end; !ec && it != end; it.increment(ec)) {
                if (Lower(io::PathToUtf8(it->path().filename())) == want) {
                    next = it->path();
                    break;
                }
            }
        }
        out = std::move(next);
    }
    return out;
}

} // namespace

std::optional<ArchiveKind> ArchiveKindOf(const fs::path& archive, CommitGame game) {
    const std::string ext = Lower(io::PathToUtf8(archive.extension()));
    if (ext == ".mpq")
        return ArchiveKind::Mpq;
    if (game == CommitGame::Warcraft3) {
        if (ext == ".w3m" || ext == ".w3x")
            return ArchiveKind::Wc3Map;
        if (ext == ".w3n")
            return ArchiveKind::Wc3Campaign;
        return std::nullopt;
    }
    if (ext == ".sc2map")
        return ArchiveKind::Sc2Map;
    if (ext == ".sc2mod")
        return ArchiveKind::Sc2Mod;
    return std::nullopt;
}

const char* ImportListName(ArchiveKind kind) {
    switch (kind) {
    case ArchiveKind::Wc3Map:
        return "war3map.imp";
    case ArchiveKind::Wc3Campaign:
        return "war3campaign.imp";
    default:
        return nullptr;
    }
}

const char* ImportFolder(ArchiveKind kind) {
    switch (kind) {
    case ArchiveKind::Wc3Map:
        return "war3mapImported\\";
    case ArchiveKind::Wc3Campaign:
        return "war3campaignImported\\";
    default:
        return "";
    }
}

std::optional<ImportList> ParseImportList(std::span<const u8> bytes) {
    if (bytes.size() < 8)
        return std::nullopt;
    ImportList list;
    u32 count = 0;
    std::memcpy(&list.version, bytes.data(), 4);
    std::memcpy(&count, bytes.data() + 4, 4);
    usize at = 8;
    for (u32 i = 0; i < count; ++i) {
        if (at >= bytes.size())
            return std::nullopt;
        ImportList::Entry entry;
        entry.flag = bytes[at++];
        const auto end = std::find(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.end(), u8{0});
        if (end == bytes.end())
            return std::nullopt;
        entry.path.assign(bytes.begin() + static_cast<std::ptrdiff_t>(at), end);
        at = static_cast<usize>(end - bytes.begin()) + 1;
        list.entries.push_back(std::move(entry));
    }
    return list;
}

std::vector<u8> WriteImportList(const ImportList& list) {
    std::vector<u8> out(8);
    const u32 count = static_cast<u32>(list.entries.size());
    std::memcpy(out.data(), &list.version, 4);
    std::memcpy(out.data() + 4, &count, 4);
    for (const ImportList::Entry& entry : list.entries) {
        out.push_back(entry.flag);
        out.insert(out.end(), entry.path.begin(), entry.path.end());
        out.push_back(0);
    }
    return out;
}

usize AddImports(ImportList& list, std::span<const std::string> paths, std::string_view folder, u8 flag) {
    std::vector<std::string> listed;
    for (const ImportList::Entry& entry : list.entries)
        listed.push_back(PathKey(ImportedPath(entry, folder)));
    usize added = 0;
    for (const std::string& path : paths) {
        std::string key = PathKey(path);
        if (std::find(listed.begin(), listed.end(), key) != listed.end())
            continue;
        listed.push_back(std::move(key));
        list.entries.push_back({flag, path});
        ++added;
    }
    return added;
}

std::string ArchivePath(std::string_view path) {
    std::string out;
    std::string segment;
    const auto flush = [&]() {
        // Trailing spaces and dots are not part of a Windows name either.
        while (!segment.empty() && (segment.back() == ' ' || segment.back() == '.'))
            segment.pop_back();
        while (!segment.empty() && segment.front() == ' ')
            segment.erase(segment.begin());
        if (segment.empty())
            return true;
        if (segment.find(':') != std::string::npos)
            return false;
        if (!out.empty())
            out += '\\';
        out += segment;
        segment.clear();
        return true;
    };
    for (const char c : path) {
        if (c == '/' || c == '\\') {
            if (segment == ".." || !flush())
                return {};
            continue;
        }
        segment += c;
    }
    if (segment == ".." || !flush())
        return {};
    return out;
}

std::string ArchiveFolder(std::string_view path) {
    const usize slash = path.find_last_of("\\/");
    if (slash == std::string_view::npos)
        return {};
    const std::string folder = ArchivePath(path.substr(0, slash));
    return folder.empty() ? folder : folder + "\\";
}

std::string DefaultModelPath(ArchiveKind kind, CommitGame game, std::string_view stem, std::string_view mpqFolder) {
    std::string name(stem.empty() ? std::string_view("model") : stem);
    if (game == CommitGame::StarCraft2)
        return ArchivePath("Assets\\Models\\" + name + ".m3");
    const std::string folder = *ImportFolder(kind) != '\0' ? std::string(ImportFolder(kind)) : std::string(mpqFolder);
    return ArchivePath(folder + "\\" + name + ".mdx");
}

std::optional<std::string> ExistingModelPath(std::span<const std::string> archivePaths, std::string_view leaf) {
    const std::string want = PathKey(leaf);
    std::optional<std::string> found;
    for (const std::string& path : archivePaths) {
        const usize slash = path.find_last_of("\\/");
        if (PathKey(slash == std::string::npos ? path : path.substr(slash + 1)) != want)
            continue;
        if (found)
            return std::nullopt;
        found = ArchivePath(path);
    }
    return found;
}

std::string CommitModelPath(const fs::path& archive, ArchiveKind kind, CommitGame game, std::string_view stem,
                            std::string_view mpqFolder) {
    const std::string fallback = DefaultModelPath(kind, game, stem, mpqFolder);
    // Cut by hand: `fs::path::filename` does not split on `\` off Windows.
    const std::string leaf = fallback.substr(fallback.find_last_of("\\/") + 1);
    std::error_code ec;
    if (fs::is_directory(archive, ec))
        return ExistingModelPath(FolderFiles(archive), leaf).value_or(fallback);
#if WHITEOUT_HAS_MPQ
    // Found by the (listfile), the only names an MPQ keeps.
    const std::optional<::whiteout::storages::mpq::Storage> storage =
        ::whiteout::storages::mpq::Storage::open(io::PathToUtf8(archive));
    if (storage) {
        if (std::optional<std::string> existing = ExistingModelPath(storage->listFiles(), leaf))
            return *existing;
    }
#endif
    return fallback;
}

std::vector<StagedFile> CollectStagedFiles(const fs::path& stagingRoot, const fs::path& modelFile,
                                           const std::string& modelArchivePath) {
    std::vector<StagedFile> out;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(stagingRoot, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fileEc;
        if (!it->is_regular_file(fileEc))
            continue;
        const fs::path& file = it->path();
        if (fs::equivalent(file, modelFile, fileEc)) {
            out.insert(out.begin(), {file, modelArchivePath});
            continue;
        }
        const std::string archivePath = ArchivePath(io::PathToUtf8(file.lexically_relative(stagingRoot)));
        if (!archivePath.empty())
            out.push_back({file, archivePath});
    }
    const bool modelFirst = !out.empty() && out.front().archivePath == modelArchivePath;
    std::sort(out.begin() + (modelFirst ? 1 : 0), out.end(),
              [](const StagedFile& a, const StagedFile& b) { return PathKey(a.archivePath) < PathKey(b.archivePath); });
    return out;
}

namespace {

/// @p held, the import list as the archive has it (null when it has none),
/// with @p paths listed: @p out is what to write back, left empty when the
/// list already names them all. False for a list that cannot be read, which
/// is left alone and the commit refused: rewriting it would drop every import
/// the World Editor listed there.
bool GrowImportList(const CommitRequest& request, const std::vector<u8>* held, std::span<const std::string> paths,
                    CommitReport& report, std::vector<u8>& out) {
    ImportList list;
    if (held) {
        std::optional<ImportList> parsed = ParseImportList(*held);
        if (!parsed) {
            report.error = std::string("its ") + ImportListName(request.kind) + " could not be read";
            return false;
        }
        list = std::move(*parsed);
    }
    report.imported = AddImports(list, paths, ImportFolder(request.kind), request.importFlag);
    report.importListCreated = !held && report.imported != 0;
    if (report.imported != 0)
        out = WriteImportList(list);
    return true;
}

/// The commit into a map saved as a folder. Each file is written beside its
/// place and moved in only once all of them are, so a disk that fills or a
/// file that will not open leaves the folder as it was.
CommitReport CommitToFolder(const CommitRequest& request) {
    CommitReport report;
    struct Pending {
        fs::path target;
        std::vector<u8> bytes;
    };
    std::vector<Pending> pending;
    std::vector<std::string> paths;
    std::error_code ec;
    for (const StagedFile& file : request.files) {
        std::optional<std::vector<u8>> bytes = ReadFileBytes(file.source);
        if (!bytes) {
            report.error = "could not read '" + io::PathToUtf8(file.source) + "'";
            return report;
        }
        fs::path target = FolderPath(request.archive, file.archivePath);
        (fs::exists(target, ec) ? report.replaced : report.added).push_back(file.archivePath);
        paths.push_back(file.archivePath);
        pending.push_back({std::move(target), std::move(*bytes)});
    }

    if (const char* listName = ImportListName(request.kind)) {
        fs::path listFile = FolderPath(request.archive, listName);
        std::optional<std::vector<u8>> held;
        if (fs::exists(listFile, ec))
            held = ReadFileBytes(listFile).value_or(std::vector<u8>{});
        std::vector<u8> grown;
        if (!GrowImportList(request, held ? &*held : nullptr, paths, report, grown))
            return report;
        if (!grown.empty())
            pending.push_back({std::move(listFile), std::move(grown)});
    }

    const auto beside = [](fs::path path) {
        path += ".committing";
        return path;
    };
    const auto discard = [&] {
        for (const Pending& file : pending)
            fs::remove(beside(file.target), ec);
    };
    for (const Pending& file : pending) {
        fs::create_directories(file.target.parent_path(), ec);
        if (!WriteFileBytes(beside(file.target), file.bytes)) {
            report.error = "could not write '" + io::PathToUtf8(file.target) + "'";
            discard();
            return report;
        }
    }
    for (usize i = 0; i < pending.size(); ++i) {
        fs::rename(beside(pending[i].target), pending[i].target, ec);
        if (ec) {
            report.error = "could not replace '" + io::PathToUtf8(pending[i].target) + "'";
            report.partial = i != 0;
            if (report.partial)
                report.error += " (" + std::to_string(i) + " of " + std::to_string(pending.size()) +
                                " files were already written)";
            discard();
            return report;
        }
    }
    report.ok = true;
    return report;
}

} // namespace

CommitReport CommitToArchive(const CommitRequest& request) {
    std::error_code ec;
    if (fs::is_directory(request.archive, ec))
        return CommitToFolder(request);
    CommitReport report;
#if WHITEOUT_HAS_MPQ
    namespace mpq = ::whiteout::storages::mpq;
    std::string error;
    std::optional<mpq::Storage> storage = mpq::Storage::open(io::PathToUtf8(request.archive), &error);
    if (!storage) {
        report.error = "could not open the archive: " + error;
        return report;
    }

    std::vector<std::string> paths;
    for (const StagedFile& file : request.files) {
        const std::optional<std::vector<u8>> bytes = ReadFileBytes(file.source);
        if (!bytes) {
            report.error = "could not read '" + io::PathToUtf8(file.source) + "'";
            return report;
        }
        const bool held = storage->fileExists(file.archivePath);
        if (!storage->writeFile(file.archivePath, *bytes)) {
            report.error = "could not add '" + file.archivePath + "'";
            return report;
        }
        (held ? report.replaced : report.added).push_back(file.archivePath);
        paths.push_back(file.archivePath);
    }

    if (const char* listName = ImportListName(request.kind)) {
        std::optional<std::vector<u8>> held;
        if (storage->fileExists(listName))
            held = storage->readFile(listName).value_or(std::vector<u8>{});
        std::vector<u8> grown;
        if (!GrowImportList(request, held ? &*held : nullptr, paths, report, grown))
            return report;
        if (!grown.empty() && !storage->writeFile(listName, grown)) {
            report.error = std::string("could not write ") + listName;
            return report;
        }
    }

    if (!storage->save()) {
        report.error = storage->lastError();
        if (report.error.empty())
            report.error = "the archive could not be saved";
        return report;
    }
    report.ok = true;
#else
    (void)request;
    report.error = "this build reads no MPQ archives";
#endif
    return report;
}

} // namespace whiteout::flakes

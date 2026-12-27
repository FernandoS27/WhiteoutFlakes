#include "io/storage_keep.h"

#include "io/storage/storage_paths.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <system_error>

namespace whiteout::flakes::io {

namespace {

namespace fs = std::filesystem;

constexpr char kMagic[8] = {'W', 'F', 'S', 'T', 'L', 'I', 'S', 'T'};
/// Raised when a struct below, what a list holds, or how a game's files are sorted changes: a kept
/// sort is shown as it is until the install changes.
constexpr u32 kVersion = 6;
constexpr auto kKeepFor = std::chrono::hours(24 * 90);

enum class Kind : u32 { List = 1, View = 2, Facts = 3 };

struct Header {
    char magic[8];
    u32 version = kVersion;
    Kind kind = Kind::List;
    u64 size = 0; ///< Of everything after this header.
    u64 hash = 0;
};

std::mutex gFolderMutex;
fs::path gFolder;

/// Writes sections one after another: their count, then their bytes.
class Writer {
public:
    Writer(const fs::path& file, Kind kind) : file_(file) {
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        static std::atomic<u32> next{0};
        aside_ = file;
        aside_ += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                  std::to_string(next++) + ".new";
        out_.open(aside_, std::ios::binary | std::ios::trunc);
        std::memcpy(header_.magic, kMagic, sizeof(kMagic));
        header_.kind = kind;
        header_.hash = HashBytes(nullptr, 0);
        Raw(&header_, sizeof(header_));
        header_.size = 0;
    }
    ~Writer() {
        if (!done_) {
            out_.close();
            std::error_code ec;
            fs::remove(aside_, ec);
        }
    }
    template <typename T>
    void Section(const T* items, usize count) {
        const u64 n = count;
        Raw(&n, sizeof(n));
        Raw(items, count * sizeof(T));
        header_.hash = HashBytes(&n, sizeof(n), header_.hash);
        header_.hash = HashBytes(items, count * sizeof(T), header_.hash);
    }
    template <typename T>
    void Section(const std::vector<T>& items) {
        Section(items.data(), items.size());
    }
    void Section(std::string_view s) {
        Section(s.data(), s.size());
    }
    bool Finish() {
        out_.seekp(0);
        out_.write(reinterpret_cast<const char*>(&header_), sizeof(header_));
        out_.close();
        if (!out_)
            return false;
        std::error_code ec;
        fs::rename(aside_, file_, ec); // over the old one
        done_ = !ec;
        return done_;
    }

private:
    void Raw(const void* bytes, usize size) {
        if (size == 0)
            return;
        out_.write(static_cast<const char*>(bytes), static_cast<std::streamsize>(size));
        header_.size += size;
    }

    fs::path file_, aside_;
    std::ofstream out_;
    Header header_;
    bool done_ = false;
};

class Reader {
public:
    Reader(const fs::path& file, Kind kind) {
        in_.rdbuf()->pubsetbuf(nullptr, 0); // sections are read whole
        in_.open(file, std::ios::binary);
        std::error_code ec;
        const u64 size = in_ ? fs::file_size(file, ec) : 0;
        ok_ = in_ && !ec && in_.read(reinterpret_cast<char*>(&header_), sizeof(header_)) &&
              std::memcmp(header_.magic, kMagic, sizeof(kMagic)) == 0 && header_.version == kVersion &&
              header_.kind == kind && header_.size == size - sizeof(header_);
        left_ = header_.size;
        hash_ = HashBytes(nullptr, 0);
    }
    template <typename Container>
    void Section(Container& out) {
        using T = typename Container::value_type;
        u64 n = 0;
        if (!Raw(&n, sizeof(n)) || n > left_ / sizeof(T)) {
            ok_ = false;
            return;
        }
        hash_ = HashBytes(&n, sizeof(n), hash_);
        out.resize(static_cast<usize>(n));
        if (Raw(out.data(), out.size() * sizeof(T)))
            hash_ = HashBytes(out.data(), out.size() * sizeof(T), hash_);
    }
    /// Read whole, and as it was written.
    bool Good() const {
        return ok_ && left_ == 0 && hash_ == header_.hash;
    }
    explicit operator bool() const {
        return ok_;
    }

private:
    bool Raw(void* out, usize size) {
        if (!ok_ || size > left_)
            return ok_ = false;
        if (size != 0 && !in_.read(static_cast<char*>(out), static_cast<std::streamsize>(size)))
            return ok_ = false;
        left_ -= size;
        return true;
    }

    std::ifstream in_;
    Header header_;
    u64 left_ = 0;
    u64 hash_ = 0;
    bool ok_ = false;
};

struct InfoRow {
    StorageKind kind;
    u32 product;
    u32 heroes;
    u32 hasListfile;
};

/// Used today: DropOldStorageKeeps leaves it.
void Touch(const fs::path& file) {
    std::error_code ec;
    fs::last_write_time(file, fs::file_time_type::clock::now(), ec);
}

void WriteView(Writer& out, const StorageView& view) {
    out.Section(view.text);
    out.Section(view.folders);
    out.Section(view.itemFile);
    out.Section(view.itemTitle);
    out.Section(view.itemNote);
    out.Section(view.itemHeading);
    out.Section(view.itemWords);
    out.Section(view.variantStart);
    out.Section(view.variants);
    out.Section(view.variantDressed);
}

void ReadView(Reader& in, StorageView& view) {
    in.Section(view.text);
    in.Section(view.folders);
    in.Section(view.itemFile);
    in.Section(view.itemTitle);
    in.Section(view.itemNote);
    in.Section(view.itemHeading);
    in.Section(view.itemWords);
    in.Section(view.variantStart);
    in.Section(view.variants);
    in.Section(view.variantDressed);
}

} // namespace

void SetStorageKeepFolder(fs::path folder) {
    std::lock_guard lock(gFolderMutex);
    gFolder = std::move(folder);
}

fs::path StorageKeepFolder() {
    std::lock_guard lock(gFolderMutex);
    return gFolder;
}

StorageKeepPaths StorageKeepPathsOf(const std::string& root, std::string_view productCode) {
    const fs::path folder = StorageKeepFolder();
    if (folder.empty() || root.empty())
        return {};
    std::string key = NormalizeStorageRoot(root);
    key.push_back('\n');
    key += productCode;
    char name[24];
    std::snprintf(name, sizeof(name), "%016llx",
                  static_cast<unsigned long long>(HashBytes(key.data(), key.size())));
    return {folder / (std::string(name) + ".list"), folder / (std::string(name) + ".smart"),
            folder / (std::string(name) + ".facts")};
}

bool KeepStorageList(const fs::path& file, const StorageList& list) {
    if (file.empty())
        return false;
    Writer out(file, Kind::List);
    const InfoRow info{list.info.kind, static_cast<u32>(list.info.product), list.info.heroes ? 1u : 0u,
                       list.info.hasListfile ? 1u : 0u};
    out.Section(&info, 1);
    out.Section(list.info.root);
    out.Section(list.info.build);
    out.Section(list.info.since);
    out.Section(&list.hash, 1);
    out.Section(list.text);
    out.Section(list.archiveFolders);
    out.Section(list.files);
    out.Section(list.ids);
    out.Section(list.present);
    out.Section(list.presentBefore);
    WriteView(out, list.raw);
    return out.Finish();
}

StorageListPtr LoadStorageList(const fs::path& file) {
    if (file.empty())
        return nullptr;
    Reader in(file, Kind::List);
    auto list = std::make_shared<StorageList>();
    std::vector<InfoRow> info;
    std::vector<u64> hash;
    in.Section(info);
    in.Section(list->info.root);
    in.Section(list->info.build);
    in.Section(list->info.since);
    in.Section(hash);
    in.Section(list->text);
    in.Section(list->archiveFolders);
    in.Section(list->files);
    in.Section(list->ids);
    in.Section(list->present);
    in.Section(list->presentBefore);
    ReadView(in, list->raw);
    if (!in.Good() || info.size() != 1 || hash.size() != 1 || list->raw.folders.empty() ||
        (!list->ids.empty() && list->ids.size() != list->files.size()))
        return nullptr;
    list->info.kind = info[0].kind;
    list->info.product = static_cast<ProductId>(info[0].product);
    list->info.heroes = info[0].heroes != 0;
    list->info.hasListfile = info[0].hasListfile != 0;
    list->hash = hash[0];
    Touch(file);
    return list;
}

bool KeepStorageView(const fs::path& file, const StorageView& view, u64 listHash, std::string_view stamp) {
    if (file.empty())
        return false;
    Writer out(file, Kind::View);
    out.Section(&listHash, 1);
    out.Section(stamp);
    WriteView(out, view);
    return out.Finish();
}

StorageViewPtr LoadStorageView(const fs::path& file, u64 listHash, std::string_view stamp) {
    if (file.empty())
        return nullptr;
    Reader in(file, Kind::View);
    std::vector<u64> hash;
    std::string of;
    in.Section(hash);
    in.Section(of);
    if (!in || hash.size() != 1 || hash[0] != listHash || of != stamp)
        return nullptr;
    auto view = std::make_shared<StorageView>();
    ReadView(in, *view);
    if (!in.Good() || view->folders.empty())
        return nullptr;
    Touch(file);
    return view;
}

bool KeepStorageFacts(const fs::path& file, std::span<const u8> facts, std::string_view stamp) {
    if (file.empty())
        return false;
    Writer out(file, Kind::Facts);
    out.Section(stamp);
    out.Section(facts.data(), facts.size());
    return out.Finish();
}

std::vector<u8> LoadStorageFacts(const fs::path& file, std::string_view stamp) {
    if (file.empty())
        return {};
    Reader in(file, Kind::Facts);
    std::string of;
    std::vector<u8> facts;
    in.Section(of);
    if (!in || of != stamp)
        return {};
    in.Section(facts);
    if (!in.Good())
        return {};
    Touch(file);
    return facts;
}

void DropOldStorageKeeps() {
    const fs::path folder = StorageKeepFolder();
    if (folder.empty())
        return;
    std::error_code ec;
    const auto oldest = fs::file_time_type::clock::now() - kKeepFor;
    std::vector<fs::path> old;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path ext = it->path().extension();
        // Only what this file wrote. An unfinished `.new` is a run that ended.
        if (ext != ".list" && ext != ".smart" && ext != ".facts" && ext != ".new")
            continue;
        std::error_code at;
        if (const auto time = it->last_write_time(at); !at && time < oldest)
            old.push_back(it->path());
    }
    for (const fs::path& file : old)
        fs::remove(file, ec);
}

} // namespace whiteout::flakes::io

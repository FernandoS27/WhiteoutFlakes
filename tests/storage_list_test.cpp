// ============================================================================
// The Storage Explorer's flat list, and what is made of it: the same folders and
// files a plain tree of maps gives, the filter over whole paths, the lists kept
// between runs, and the folders Smart Explore makes from names alone.
//
// Every list here is made up in the test, so none of it needs an install.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "io/progress.h"
#include "io/smart/d3_names.h"
#include "io/smart/folder_levels.h"
#include "io/smart/name_folders.h"
#include "io/smart/name_pattern.h"
#include "io/smart/sc2_families.h"
#include "io/smart/smart_diablo.h"
#include "io/smart/smart_view.h"
#include "io/smart/smart_view_builder.h"
#include "io/smart/storm_names.h"
#include "io/storage_browser.h"
#include "io/storage_join.h"
#include "io/storage_keep.h"
#include "io/storage_sieve.h"
#if WDX_ENABLE_D2R
#include "io/smart/d2r/d2r_part.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_names.h"
#include "io/smart/ow/ow_kinds.h"
#include "io/smart/ow/ow_listed.h"
#endif
#if WDX_ENABLE_M2
#include "io/smart/wow/word_cutter.h"
#include "io/smart/wow/wow_part.h"
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace whiteout::flakes::io;

namespace {

StorageInfo InfoOf(ProductId product, StorageKind kind = StorageKind::Casc) {
    StorageInfo info;
    info.product = product;
    info.kind = kind;
    info.root = "C:/made/up";
    info.build = "1.0";
    return info;
}

StorageListPtr ListOf(const StorageInfo& info, const std::vector<std::string>& paths) {
    StorageListBuilder builder;
    for (const std::string& path : paths)
        builder.Add(path, path, BrowseTypeOfFile(path), true);
    return builder.Finish(info);
}

StorageListPtr ListOf(ProductId product, const std::vector<std::string>& paths,
                      StorageKind kind = StorageKind::Casc) {
    return ListOf(InfoOf(product, kind), paths);
}

std::string Lower(std::string s) {
    for (char& c : s)
        c = LowerAscii(c);
    return s;
}

/// Every row of a view, `folder\name`, and `folder\` for a folder.
std::vector<std::string> RowsOf(const StorageList& list, const StorageView& view) {
    std::vector<std::string> out;
    for (u32 f = 0; f < view.folders.size(); ++f) {
        const std::string path = view.PathOf(f);
        const std::string in = path.empty() ? "" : path + "\\";
        if (f != 0)
            out.push_back(in);
        const StorageFolder& folder = view.folders[f];
        for (u32 i = folder.firstItem; i < folder.firstItem + folder.itemCount; ++i)
            out.push_back(in + std::string(view.ShownName(list, i)));
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool Has(const std::vector<std::string>& rows, std::string_view row) {
    return std::find(rows.begin(), rows.end(), row) != rows.end();
}

/// The item shown as @p path; kNoIndex when there is none.
u32 ItemAt(const StorageList& list, const StorageView& view, const std::string& path) {
    const usize cut = path.rfind('\\');
    const u32 folder = cut == std::string::npos ? 0 : view.FindFolder(path.substr(0, cut));
    if (folder == kNoIndex)
        return kNoIndex;
    const std::string name = cut == std::string::npos ? path : path.substr(cut + 1);
    const StorageFolder& f = view.folders[folder];
    for (u32 i = f.firstItem; i < f.firstItem + f.itemCount; ++i)
        if (view.ShownName(list, i) == name)
            return i;
    return kNoIndex;
}

/// What the variants of the item shown as @p path are called; `none` without one.
std::string PartsOf(const StorageList& list, const StorageView& view, const std::string& path) {
    const u32 item = ItemAt(list, view, path);
    if (item == kNoIndex)
        return "none";
    std::string out;
    for (u32 v = 0; v < view.VariantCount(item); ++v)
        out += (v == 0 ? "" : ", ") + std::string(view.Text(view.variants[view.variantStart[item] + v].title));
    return out;
}

/// How many of the list's files the view shows somewhere.
usize FilesShown(const StorageList& list, const StorageView& view) {
    std::set<u32> files;
    for (u32 i = 0; i < view.ItemCount(list); ++i) {
        files.insert(view.FileOf(i));
        for (u32 v = 0; v < view.VariantCount(i); ++v)
            files.insert(view.variants[view.variantStart[i] + v].file);
    }
    return files.size();
}

std::vector<std::string> MadeUpPaths(usize count, u32 seed) {
    static const char* const kWords[] = {"Units", "human", "Footman", "orc", "Grunt", "peon_x", "a", "Hero-1", "zz top"};
    static const char* const kEndings[] = {".mdx", ".MDX", ".blp", ".pkb", ".dds"};
    std::mt19937 random(seed);
    std::vector<std::string> out;
    for (usize i = 0; i < count; ++i) {
        std::string path;
        for (u32 d = random() % 5; d > 0; --d) {
            path += kWords[random() % std::size(kWords)];
            path += '\\';
        }
        path += kWords[random() % std::size(kWords)];
        if (random() % 3 == 0)
            path += std::to_string(random() % 40);
        path += kEndings[random() % std::size(kEndings)];
        out.push_back(std::move(path));
    }
    return out;
}

double MsSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

struct ScratchFolder {
    std::filesystem::path path;
    explicit ScratchFolder(const char* name) : path(std::filesystem::temp_directory_path() / name) {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }
    ~ScratchFolder() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

} // namespace

TEST_CASE("A flat list holds the folders and files a tree would", "[storage-list]") {
    const std::vector<std::string> paths = MadeUpPaths(5000, 7);
    const StorageListPtr list = ListOf(ProductId::Wc3, paths);
    // Case does not tell two files apart, and the first spelling stays.
    std::map<std::string, std::string> files;
    std::set<std::string> folders;
    for (const std::string& path : paths) {
        files.emplace(Lower(path), path);
        for (usize cut = path.find('\\'); cut != std::string::npos; cut = path.find('\\', cut + 1))
            folders.insert(Lower(path.substr(0, cut)));
    }
    REQUIRE(list->files.size() == files.size());
    REQUIRE(list->raw.folders.size() == folders.size() + 1);
    usize wrong = 0;
    for (const auto& [key, path] : files) {
        const u32 file = list->Find(key);
        wrong += file == kNoIndex || list->ArchivePath(file) != path || Lower(list->PathOf(file)) != key ||
                         list->files[file].Type() != BrowseTypeOfFile(path)
                     ? 1
                     : 0;
    }
    CHECK(wrong == 0);
    for (u32 f = 1; f < list->raw.folders.size(); ++f) {
        const StorageFolder& folder = list->raw.folders[f];
        REQUIRE(folder.parent < f);
        CHECK(folders.count(Lower(list->raw.PathOf(f))) == 1);
        CHECK(list->raw.FindFolder(list->raw.PathOf(f)) == f);
        for (u32 i = folder.firstItem; i < folder.firstItem + folder.itemCount; ++i)
            REQUIRE(list->raw.FolderOfItem(i) == f);
    }
}

TEST_CASE("The sieve finds what matching each path finds", "[storage-list]") {
    const StorageListPtr list = ListOf(ProductId::Wc3, MadeUpPaths(4000, 11));
    const BrowseType types = BrowseType::Models | BrowseType::Effects;
    for (const char* pattern : {"foot", "*.mdx", "orc\\grunt", "human/foot", "*orc*grunt?.mdx", "grunt, peon -units",
                                "-orc", "hero-1", "TOP", "x", "*units*", "nothing like it", "*.m?x", "*\\footman.mdx"}) {
        INFO(pattern);
        const NameFilter filter(pattern);
        StorageSieve sieve;
        sieve.Run(*list, list->raw, {types, &filter, false, false});
        usize expected = 0, wrong = 0;
        std::vector<u8> live(list->raw.folders.size(), 0);
        // The storage's separator, whichever the box was given.
        std::string native = pattern;
        std::replace(native.begin(), native.end(), '/', '\\');
        for (u32 i = 0; i < list->files.size(); ++i) {
            const bool shows = Any(list->files[i].Type() & types) && MatchesFilter(list->PathOf(i), native);
            expected += shows ? 1 : 0;
            wrong += shows != sieve.ShowsItem(*list, list->raw, i) ? 1 : 0;
            if (shows)
                for (u32 f = list->raw.FolderOfItem(i); live[f] == 0; f = list->raw.folders[f].parent)
                    live[f] = 1;
        }
        CHECK(wrong == 0);
        CHECK(sieve.Matches() == expected);
        for (u32 f = 1; f < list->raw.folders.size(); ++f)
            REQUIRE(sieve.ShowsFolder(list->raw, f) == (live[f] != 0));
    }
}

TEST_CASE("A kept list comes back as it was, or not at all", "[storage-list]") {
    const ScratchFolder scratch("wf_storage_keep_test");
    SetStorageKeepFolder(scratch.path);
    const StorageKeepPaths keep = StorageKeepPathsOf("C:/Games/One", "w3");
    REQUIRE_FALSE(keep.list.empty());
    CHECK(StorageKeepPathsOf("c:\\games\\one\\", "w3").list == keep.list);
    CHECK(StorageKeepPathsOf("C:/Games/One", "w3t").list != keep.list);

    const StorageListPtr list = ListOf(ProductId::Wc3, MadeUpPaths(3000, 3));
    REQUIRE(KeepStorageList(keep.list, *list));
    const StorageListPtr back = LoadStorageList(keep.list);
    REQUIRE(back);
    CHECK(back->hash == list->hash);
    CHECK(back->ComputeHash() == list->hash);
    CHECK(back->info.root == list->info.root);
    CHECK(RowsOf(*back, back->raw) == RowsOf(*list, list->raw));

    const StorageViewPtr smart = SmartViewByName(*list, SmartWords());
    REQUIRE(smart);
    REQUIRE(KeepStorageView(keep.smart, *smart, list->hash, "one"));
    REQUIRE(LoadStorageView(keep.smart, list->hash, "one"));
    CHECK(RowsOf(*list, *LoadStorageView(keep.smart, list->hash, "one")) == RowsOf(*list, *smart));
    CHECK_FALSE(LoadStorageView(keep.smart, list->hash + 1, "one"));
    CHECK_FALSE(LoadStorageView(keep.smart, list->hash, "two"));
    CHECK_FALSE(LoadStorageList(keep.smart)); // a view is no list

    std::string bytes;
    {
        std::ifstream in(keep.list, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), {});
    }
    const auto write = [&](const std::string& what) {
        std::ofstream(keep.list, std::ios::binary | std::ios::trunc) << what;
    };
    for (const usize at : {usize{0}, usize{9}, bytes.size() / 2, bytes.size() - 1}) {
        std::string damaged = bytes;
        damaged[at] = static_cast<char>(damaged[at] ^ 0x10);
        write(damaged);
        INFO(at);
        CHECK_FALSE(LoadStorageList(keep.list));
    }
    for (const usize size : {usize{0}, usize{20}, bytes.size() / 3, bytes.size() - 1}) {
        write(bytes.substr(0, size));
        INFO(size);
        CHECK_FALSE(LoadStorageList(keep.list));
    }
    write(bytes + "x");
    CHECK_FALSE(LoadStorageList(keep.list));
    write(bytes);
    CHECK(LoadStorageList(keep.list));
    SetStorageKeepFolder({});
    CHECK(StorageKeepPathsOf("C:/Games/One", "w3").list.empty());
}

TEST_CASE("A list tells what an update brought", "[storage-list]") {
    const auto make = [](const char* build, const StorageList* before,
                         std::vector<std::pair<std::string, u64>> files) {
        StorageListBuilder builder;
        for (const auto& [path, key] : files)
            builder.Add(path, path, BrowseType::Models, true, key);
        StorageInfo info = InfoOf(ProductId::Wc3);
        info.build = build;
        return builder.Finish(std::move(info), before);
    };
    const StorageListPtr one = make("1.0", nullptr, {{"a\\one.mdx", 1}, {"a\\two.mdx", 2}, {"b\\gone.mdx", 3}});
    CHECK(one->info.since.empty());
    const StorageListPtr two =
        make("1.1", one.get(), {{"a\\one.mdx", 1}, {"a\\two.mdx", 9}, {"a\\zero.mdx", 4}, {"c\\far.mdx", 5}});
    const auto change = [&](const StorageList& list, const char* path) { return list.files[list.Find(path)].Change(); };
    CHECK(two->info.since == "1.0");
    CHECK(change(*two, "a\\one.mdx") == StorageChange::None);
    CHECK(change(*two, "a\\two.mdx") == StorageChange::Changed);
    CHECK(change(*two, "a\\zero.mdx") == StorageChange::New);
    CHECK(change(*two, "c\\far.mdx") == StorageChange::New);
    // The next start finds the same build: what was new still is.
    const StorageListPtr again =
        make("1.1", two.get(), {{"a\\one.mdx", 1}, {"a\\two.mdx", 9}, {"a\\zero.mdx", 4}, {"c\\far.mdx", 5}});
    CHECK(again->hash == two->hash);
    CHECK(again->info.since == "1.0");
}

namespace {

struct NamedFile {
    u64 id;
    std::string name;
    u64 key;
};

/// A list whose names come from a listfile. @p present: every id the storage has,
/// for a game whose files are listed only when they have a name.
StorageListPtr ListOfIds(ProductId product, const char* build, const StorageList* before,
                         const std::vector<NamedFile>& files, const std::vector<u64>& present = {}) {
    StorageListBuilder builder;
    for (const u64 id : present)
        builder.AddPresent(id);
    for (const NamedFile& file : files) {
        const BrowseType type = BrowseTypeOfFile(file.name);
        builder.Add("ids\\" + std::to_string(file.id), file.name, Any(type) ? type : BrowseType::Models, true, file.key,
                    file.id);
    }
    StorageInfo info = InfoOf(product);
    info.build = build;
    return builder.Finish(std::move(info), before);
}

/// `name+` for a new file, `name*` for a changed one.
std::vector<std::string> MarksOf(const StorageList& list) {
    std::vector<std::string> out;
    for (u32 i = 0; i < list.files.size(); ++i) {
        const StorageChange change = list.files[i].Change();
        out.push_back(std::string(list.Name(i)) + (change == StorageChange::New       ? "+"
                                                   : change == StorageChange::Changed ? "*"
                                                                                      : ""));
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

TEST_CASE("What an update brought stays marked when a listfile names it", "[storage-list]") {
    using Marks = std::vector<std::string>;
    constexpr ProductId kGame = ProductId::Overwatch;
    const StorageListPtr one = ListOfIds(kGame, "1.0", nullptr, {{1, "001", 10}, {2, "002", 20}, {3, "003", 0}});
    // Named between the last look and the update: no news.
    const StorageListPtr two =
        ListOfIds(kGame, "1.1", one.get(),
                  {{1, "heroes\\ana", 10}, {2, "heroes\\mei", 21}, {3, "echo", 30}, {4, "004", 40}});
    CHECK(MarksOf(*two) == Marks{"004+", "ana", "echo", "mei*"});
    // Named after it, and two that swap their names: the marks go with the files.
    const StorageListPtr three =
        ListOfIds(kGame, "1.1", two.get(),
                  {{1, "heroes\\mei", 10}, {2, "heroes\\ana", 21}, {3, "echo", 30}, {4, "lucio", 40}});
    CHECK(MarksOf(*three) == Marks{"ana*", "echo", "lucio+", "mei"});
    // An old name on a new file.
    const StorageListPtr four =
        ListOfIds(kGame, "1.2", three.get(), {{1, "001", 10}, {2, "heroes\\ana", 21}, {5, "heroes\\mei", 50}});
    CHECK(MarksOf(*four) == Marks{"001", "ana", "mei+"});

    CHECK(three->Name(three->FindSame(*two, two->Find("004"))) == "lucio");
    CHECK(three->Name(three->FindSame(*two, two->Find("heroes\\ana"))) == "mei");
    CHECK(three->Name(three->FindSame(*two, two->Find("echo"))) == "echo");
    CHECK(four->FindSame(*three, three->Find("lucio")) == kNoIndex);

    CHECK(three->Name(three->Find("004", 4)) == "lucio");
    CHECK(three->Name(three->Find("heroes\\ana", 1)) == "mei");
    CHECK(three->Name(three->Find("heroes\\ana", 0)) == "ana");
    CHECK(three->Find("lucio", 9) == kNoIndex);
}

TEST_CASE("Files a listfile names long after they came are new only when they are", "[storage-list]") {
    using Marks = std::vector<std::string>;
    constexpr ProductId kGame = ProductId::Wow;
    const ScratchFolder scratch("wf_storage_ids_test");
    SetStorageKeepFolder(scratch.path);
    const StorageKeepPaths keep = StorageKeepPathsOf("C:/Games/Ids", "wow");
    const auto kept = [&](const StorageListPtr& list) {
        REQUIRE(KeepStorageList(keep.list, *list));
        const StorageListPtr back = LoadStorageList(keep.list);
        REQUIRE(back);
        CHECK(back->ComputeHash() == list->hash);
        return back;
    };
    // 2 has no name; 200 and 300 come with the update, and have none either.
    const StorageListPtr one = kept(ListOfIds(kGame, "1.0", nullptr, {{1, "bear", 10}}, {1, 2}));
    CHECK(MarksOf(*one) == Marks{"bear"});
    const StorageListPtr two = kept(ListOfIds(kGame, "1.1", one.get(), {{1, "bear", 11}}, {1, 2, 200, 300}));
    CHECK(MarksOf(*two) == Marks{"bear*"});
    // The new listfile. 400 was only downloaded since: nobody can say.
    const std::vector<NamedFile> named = {
        {1, "brownbear", 11}, {2, "wolf", 20}, {200, "drake", 30}, {400, "moth", 40}};
    const std::vector<u64> present = {1, 2, 200, 300, 400};
    const StorageListPtr three = kept(ListOfIds(kGame, "1.1", two.get(), named, present));
    CHECK(MarksOf(*three) == Marks{"brownbear*", "drake+", "moth", "wolf"});
    CHECK(ListOfIds(kGame, "1.1", three.get(), named, present)->hash == three->hash);
    // The next update, with 300 named at last and 500 named at once.
    const StorageListPtr four = ListOfIds(
        kGame, "1.2", three.get(), {{1, "brownbear", 11}, {200, "drake", 31}, {300, "crab", 50}, {500, "owl", 60}},
        {1, 2, 200, 300, 400, 500});
    CHECK(MarksOf(*four) == Marks{"brownbear", "crab", "drake*", "owl+"});
    SetStorageKeepFolder({});
}

TEST_CASE("A million files are listed, filtered and read back in time", "[storage-list]") {
    // Twenty times what this takes here: it is there to catch another quadratic.
    constexpr double kLimitMs = 8000.0;
    StorageListBuilder builder;
    std::string folder;
    for (u32 i = 0; i < 1000000; ++i) {
        if (i % 60 == 0)
            folder = "world\\part" + std::to_string(i / 6000) + "\\place" + std::to_string(i / 60);
        const u32 at = builder.Folder(folder);
        const std::string name = "thing_" + std::to_string(i * 7919 % 1000003) + (i % 4 == 0 ? ".m2" : ".blp");
        builder.Add(at, name, builder.ArchiveFolder(folder), name, BrowseTypeOfFile(name), true, i);
    }
    auto start = std::chrono::steady_clock::now();
    const StorageListPtr list = builder.Finish(InfoOf(ProductId::Wow));
    const double finish = MsSince(start);
    REQUIRE(list->files.size() == 1000000);

    start = std::chrono::steady_clock::now();
    const NameFilter filter("thing_12, *99.m2");
    StorageSieve sieve;
    sieve.Run(*list, list->raw, {BrowseType::M2, &filter, false, false});
    const double sift = MsSince(start);
    CHECK(sieve.Matches() > 0);

    start = std::chrono::steady_clock::now();
    const StorageViewPtr smart = SmartViewByName(*list, SmartWords());
    const double sort = MsSince(start);
    REQUIRE(smart);

    const ScratchFolder scratch("wf_storage_million_test");
    REQUIRE(KeepStorageList(scratch.path / "a.list", *list));
    start = std::chrono::steady_clock::now();
    const StorageListPtr back = LoadStorageList(scratch.path / "a.list");
    const double read = MsSince(start);
    REQUIRE(back);
    std::printf("[storage-list] a million files: made in %.0f ms, filtered in %.1f, sorted in %.0f, read back in %.0f\n",
                finish, sift, sort, read);
    CHECK(finish + sift + sort + read < kLimitMs);
}

TEST_CASE("A long folder is cut up by the words of its names", "[smart]") {
    std::vector<std::string> names;
    for (u32 i = 0; i < 900; ++i)
        names.push_back("helm_leather_" + std::to_string(i));
    for (u32 i = 0; i < 1500; ++i)
        names.push_back((i % 2 == 0 ? "helm_plate_Gold" : "helm_plate_iron") + std::string("_") + std::to_string(i));
    for (u32 i = 0; i < 5; ++i)
        names.push_back("odd" + std::to_string(i));
    const std::vector<std::string_view> views(names.begin(), names.end());
    const NameGroup all = GroupByName(views);
    // `helm` is on nearly all of them, so it is not what they are sorted by.
    REQUIRE(all.groups.size() == 3);
    CHECK(all.rows.empty());
    std::set<std::string> words;
    usize rows = 0;
    const auto walk = [&](auto&& self, const NameGroup& group) -> void {
        words.insert(group.name);
        rows += group.rows.size();
        CHECK(group.rows.size() <= kLongFolder);
        for (const NameGroup& each : group.groups)
            self(self, each);
    };
    walk(walk, all);
    CHECK(rows == names.size());
    CHECK(words.count("leather") == 1);
    CHECK(words.count("plate") == 1);
    CHECK(words.count("Gold") == 1);
    CHECK(words.count("iron") == 1);

    // Names with nothing to tell them apart by but their letters.
    names.clear();
    for (u32 i = 0; i < 3000; ++i)
        names.push_back(std::string(1, static_cast<char>('a' + i % 26)) + std::to_string(i * 37 % 3001) + "q");
    const NameGroup letters = GroupByName(std::vector<std::string_view>(names.begin(), names.end()));
    CHECK(letters.groups.size() > 3);
    rows = 0;
    walk(walk, letters);
    CHECK(rows == names.size());
}

TEST_CASE("StarCraft II's mods are one tree, with Warcraft III in a folder of its own", "[smart]") {
    const StorageListPtr list = ListOf(
        ProductId::Sc2,
        {"mods\\liberty.sc2mod\\base.sc2assets\\assets\\units\\terran\\marine\\marine.m3",
         "mods\\void.sc2mod\\base.sc2assets\\assets\\units\\protoss\\adept\\adept.m3",
         "mods\\void.sc2mod\\base.sc2assets\\assets\\units\\protoss\\adept\\adeptportrait.m3",
         "mods\\void.sc2mod\\base.sc2assets\\assets\\units\\protoss\\oracle\\oracle.m3",
         "mods\\novastoryassets.sc2mod\\base.sc2assets\\assets\\units\\terran\\ghost\\ghost.m3",
         "campaigns\\liberty.sc2campaign\\base.sc2assets\\assets\\units\\terran\\ghost\\ghost.m3",
         "mods\\war3.sc2mod\\base.sc2assets\\assets\\units\\human\\footman\\footman.m3",
         "mods\\war3.sc2mod\\base.sc2assets\\assets\\units\\human\\peasant\\peasant.m3",
         "mods\\liberty.sc2mod\\base.sc2assets\\assets\\textures\\marine_diff.dds",
         "mods\\core.sc2mod\\base.sc2assets\\assets\\effects\\boom\\ground.m3"});
    const StorageViewPtr view = SmartViewByName(*list, SmartWords());
    REQUIRE(view);
    const std::vector<std::string> rows = RowsOf(*list, *view);
    // One file in a folder of its own is one row.
    CHECK(Has(rows, "units\\terran\\marine.m3"));
    CHECK_FALSE(Has(rows, "units\\terran\\marine\\"));
    CHECK(Has(rows, "units\\protoss\\adept.m3"));
    CHECK(Has(rows, "war3.mod\\units\\human\\footman.m3"));
    CHECK_FALSE(Has(rows, "mods\\"));
    CHECK_FALSE(Has(rows, "units\\human\\"));
    // A name that does not say what it is takes its folder's along.
    CHECK(Has(rows, "effects\\boom / ground.m3"));

    const u32 ghost = ItemAt(*list, *view, "units\\terran\\ghost.m3");
    REQUIRE(ghost != kNoIndex);
    CHECK(view->VariantCount(ghost) == 2);
    CHECK(view->Note(ghost) == "Liberty, Nova");
    CHECK(view->Note(ItemAt(*list, *view, "units\\terran\\marine.m3")) == "Liberty");
}

TEST_CASE("StarCraft II's file names say look and part", "[smart][sc2]") {
    const auto split = [](std::string_view stem) {
        const Sc2Name name = SplitSc2Name(stem);
        return std::string(name.look) + "|" + std::string(name.part);
    };
    CHECK(split("adept") == "adept|");
    CHECK(split("adept_golden_deathragdoll") == "adept_golden|deathragdoll");
    CHECK(split("marinedeath_00") == "marine|death_00");
    CHECK(split("refinerydeath_blackops_coop") == "refinery|death_blackops_coop");
    // A building is not being built, and a race is no unit.
    CHECK(split("protossbuildingdeathex1") == "protossbuilding|deathex1");
    CHECK(split("protossbuild") == "protossbuild|");
    CHECK(Sc2NumberAt("plants_07") == 6);
    CHECK(Sc2NumberAt("plants_7") == 8);
    CHECK(Sc2NumberAt("ex2") == 3);
    CHECK(WithoutSc2Skin("hologram_skin_adept") == "adept");
    CHECK(WithoutSc2Skin("adept").empty());
}

TEST_CASE("StarCraft II's looks find their unit", "[smart][sc2]") {
    const std::vector<std::string> units = {
        "adept", "adept_golden", "hologram_skin_adept", "purifier_adept", "zealot", "zealotex2", "darkzealot",
        "darktemplar", "darktemplar_golden", "oracle_golden", "oracle_taldarim", "purifiermp", "larva", "larva_mecha",
        "larvalqueen", "queen", "ghost", "ghost_umojan", "overlord", "overlordtransport", "colossus",
        "archon", "darkarchon", "darkarchon_golden", "carrier", "arcadecarrier", "arcadecarrierhero"};
    Sc2Words words;
    for (const std::string& unit : units)
        words.Learn(unit);
    words.Learn("academy");
    words.Learn("academy_small");
    Sc2Families families(words);
    for (const std::string& unit : units)
        families.Add(unit, 0);
    families.Add("ghostacademy", 1);
    families.Make();
    const auto familyOf = [&](std::string_view look) {
        const u32 at = families.Find(look);
        return at == Sc2Families::kNoLook ? std::string() : families.Looks()[families.Looks()[at].family].name;
    };
    CHECK(familyOf("adept_golden") == "adept");
    CHECK(familyOf("hologram_skin_adept") == "adept");
    CHECK(familyOf("purifier_adept") == "adept");
    CHECK(familyOf("zealotex2") == "zealot");
    CHECK(familyOf("darkzealot") == "zealot");
    CHECK(familyOf("arcadecarrierhero") == "carrier");
    CHECK(familyOf("overlordtransport") == "overlord");
    // What only looks alike is not one.
    CHECK(familyOf("darktemplar_golden") == "darktemplar");
    CHECK(familyOf("darkarchon") == "darkarchon");
    CHECK(familyOf("larvalqueen") == "larvalqueen");
    CHECK(familyOf("ghostacademy") == "ghostacademy");
    // No file is called `oracle`: the skins say there is one, and it has an old name.
    CHECK(familyOf("oracle_golden") == "oracle");
    CHECK(familyOf("purifiermp") == "oracle");
    // A file of another folder.
    const auto about = [&](std::string_view name) {
        const u32 at = families.FamilyOf(name);
        return at == Sc2Families::kNoLook ? std::string() : families.Looks()[at].name;
    };
    CHECK(about("adept_missile_impact") == "adept");
    CHECK(about("colossusbeamimpact") == "colossus");
    CHECK(about("purifier_hologram_warpin_oracle") == "oracle");
    CHECK(about("blinkin").empty());
}

TEST_CASE("StarCraft II's units are folders of looks, with their parts under each", "[smart][sc2]") {
    std::vector<std::string> paths;
    const auto add = [&](const char* mod, std::string_view folder, std::string_view stem) {
        paths.push_back(std::string("mods\\") + mod + ".sc2mod\\base.sc2assets\\assets\\" + std::string(folder) + "\\" +
                        std::string(stem) + "\\" + std::string(stem) + ".m3");
    };
    for (const char* stem : {"adept", "adept_death", "adept_deathragdoll", "adept_golden", "adept_golden_death",
                             "hologram_skin_adept", "zealot", "zealotdeath_00", "zealotdeath_01"})
        add("liberty", "units\\protoss", stem);
    add("nova", "units\\protoss", "adept_death");
    for (const char* stem : {"adeptportrait", "adept_golden_portrait"})
        add("liberty", "portraits\\protoss", stem);
    for (const char* stem : {"adept_missile", "adept_missile_impact", "adept_warp", "blinkin"})
        add("liberty", "effects\\protoss", stem);
    add("liberty", "coop\\zeratul\\units", "adept_zeratul_coop");
    add("liberty", "coop\\zeratul\\units", "adept_zeratul_coop_death");
    add("liberty", "coop\\zeratul\\units", "blinker_zeratul_coop");
    const std::string doodads = "mods\\liberty.sc2mod\\base.sc2assets\\assets\\doodads\\";
    for (const char* file : {"rock\\rock_00", "rock\\rock_01", "rockdeath\\rockdeath_00", "gate\\gate", "ship\\ship",
                             "ship\\ship_low"})
        paths.push_back(doodads + file + ".m3");
    for (u32 i = 0; i < 20; ++i) {
        const std::string number = (i < 10 ? "_0" : "_") + std::to_string(i) + ".m3";
        paths.push_back(doodads + "sign\\sign" + number);
        paths.push_back(doodads + "signdeath\\signdeath" + number);
    }
    const StorageListPtr list = ListOf(ProductId::Sc2, paths);
    const StorageViewPtr view = SmartViewByName(*list, SmartWords());
    REQUIRE(view);

    const auto parts = [&](const char* path) { return PartsOf(*list, *view, path); };
    CHECK(parts("units\\protoss\\adept\\adept.m3") == ", death (Liberty), death (Nova), deathragdoll, portrait");
    CHECK(parts("units\\protoss\\adept\\adept_golden.m3") == ", death, portrait");
    CHECK(parts("units\\protoss\\adept\\hologram_skin_adept.m3").empty());
    CHECK(parts("units\\protoss\\adept\\adept_zeratul_coop.m3") == ", death");
    CHECK(parts("units\\protoss\\adept\\effects\\adept_missile.m3").empty());
    // A unit with one look needs no folder.
    CHECK(parts("units\\protoss\\zealot.m3") == ", death_00, death_01");
    CHECK(view->FindFolder("units\\protoss\\zealot") == kNoIndex);
    // The folders by kind keep what is theirs.
    CHECK(parts("portraits\\protoss\\adeptportrait.m3").empty());
    CHECK(parts("effects\\protoss\\adept_missile.m3").empty());
    CHECK(parts("effects\\protoss\\blinkin.m3").empty());
    CHECK(ItemAt(*list, *view, "coop\\zeratul\\units\\adept_zeratul_coop.m3") != kNoIndex);
    // The unit as itself is first, and what is called otherwise last.
    const u32 adept = view->FindFolder("units\\protoss\\adept");
    REQUIRE(adept != kNoIndex);
    const StorageFolder& in = view->folders[adept];
    CHECK((in.flags & StorageFolder::kUnit) != 0);
    CHECK(view->ShownName(*list, in.firstItem) == "adept.m3");
    CHECK(view->ShownName(*list, in.firstItem + in.itemCount - 1) == "hologram_skin_adept.m3");
    // Numbered files are one row; many are a folder, with how each breaks.
    CHECK(parts("doodads\\rock") == "00, 01, death_00");
    CHECK(parts("doodads\\gate.m3").empty());
    CHECK(parts("doodads\\sign\\sign_07.m3") == ", death");
    // What is stored with others stays with them.
    CHECK(parts("doodads\\ship\\ship.m3").empty());
    CHECK(parts("doodads\\ship\\ship_low.m3").empty());
    CHECK(FilesShown(*list, *view) == list->files.size());
}

TEST_CASE("Heroes' file names say kind, hero, look and part", "[smart][heroes]") {
    const auto split = [](std::string_view stem) {
        const StormName name = SplitStormName(stem);
        return std::string(name.kind) + "|" + std::string(name.subject) + "|" + std::string(name.look) + "|" +
               std::string(name.part);
    };
    CHECK(split("storm_hero_jaina_lunar") == "hero|jaina|storm_hero_jaina_lunar|");
    CHECK(split("storm_hero_jaina_lunar_deathragdoll") == "hero|jaina|storm_hero_jaina_lunar|deathragdoll");
    CHECK(split("storm_hero_nova_base_deathragdoll_v05") == "hero|nova|storm_hero_nova_base|deathragdoll");
    CHECK(split("storm_hero_butcher_base_var4_death_mat") == "hero|butcher|storm_hero_butcher_base|var4_death_mat");
    CHECK(split("storm_minion_luxoria_ranged_death_01") == "minion|luxoria|storm_minion_luxoria_ranged|death_01");
    CHECK(split("storm_merc_hvh2_defender_03_death") == "merc|hvh2|storm_merc_hvh2_defender|death");
    // Skins that only sound like a part.
    CHECK(split("storm_hero_dva_deathwing") == "hero|dva|storm_hero_dva_deathwing|");
    CHECK(split("storm_hero_kerrigan_ghost") == "hero|kerrigan|storm_hero_kerrigan_ghost|");
    CHECK(split("storm_hero_chromie_base_ghost_mat") == "hero|chromie|storm_hero_chromie_base|ghost_mat");
    // A building breaks in more ways than a horse.
    CHECK(split("storm_building_heaven_tower_rubble_01") == "building|heaven|storm_building_heaven_tower|rubble_01");
    CHECK(split("storm_mount_horse_dead") == "mount|horse|storm_mount_horse_dead|");
    CHECK(split("bilelauncherdeath") == "||bilelauncherdeath|");
    CHECK(split("storm_") == "||storm_|");
    CHECK(split("") == "|||");

    StormHeroes heroes;
    for (const char* hero : {"jaina", "ana", "medic", "dva", "dvamech", "lostolaf", "d3barbarianf", "alexstrasza"})
        heroes.Learn(hero);
    CHECK(heroes.HeroOf("jaina") == "jaina");
    CHECK(heroes.HeroOf("jainawaterelemental") == "jaina");
    CHECK(heroes.HeroOf("alexdragon") == "alexstrasza");
    CHECK(heroes.HeroOf("barbarian") == "d3barbarianf");
    CHECK(heroes.HeroOf("dvamech") == "dva");
    CHECK(heroes.HeroOf("lostvikingsship") == "lostvikings");
    // Three letters begin many a word, and a hero there is no model of is none.
    CHECK(heroes.HeroOf("analyser").empty());
    CHECK(heroes.HeroOf("monk").empty());
    CHECK(heroes.HeroOf("").empty());
}

TEST_CASE("Each of Heroes' heroes is a folder with all that is theirs", "[smart][heroes]") {
    std::vector<std::string> paths;
    const std::string assets = "mods\\heroes.stormmod\\base.stormassets\\assets\\";
    const auto add = [&](const std::string& folder, std::initializer_list<const char*> stems) {
        for (const std::string stem : stems)
            paths.push_back(assets + folder + "\\" + stem + "\\" + stem + ".m3");
    };
    add("units\\heroes",
        {"storm_hero_xalatath_base", "storm_hero_xalatath_base_deathragdoll", "storm_hero_xalatath_voidflame",
         "storm_hero_deathwing_base", "storm_hero_yrel_base", "storm_hero_yrel_mecha19", "storm_store_yrel_mecha19",
         "storm_hero_tassadar_altar", "storm_hero_tassadar_base", "storm_hero_tassadar_base_morph_archon",
         "storm_hero_alexstrasza_base", "storm_morph_alexstraszadragon_base", "storm_morph_alexstraszadragon_base_death_mat",
         "storm_hero_d3barbarianf_deathknight", "storm_hero_d3barbarianf_deathknight_nohelm"});
    paths.push_back("mods\\heroes.stormmod\\teen.stormassets\\assets\\units\\heroes\\storm_hero_xalatath_base\\"
                    "storm_hero_xalatath_base.m3");
    add("units\\pets", {"storm_pet_xalatathvoidminion_base", "storm_pet_scout_base", "storm_portrait_yrel_bunker_background"});
    add("units\\mounts", {"storm_mount_yrel_base", "storm_mount_yrelbike_base"});
    add("units\\mercs", {"storm_merc_hvh_boss", "storm_merc_hvh_boss_death", "storm_luxcrypt_giant_base",
                          "storm_luxcrypt_giant_death", "storm_minion_wcav_ranged_death"});
    add("units\\minions", {"storm_minion_wcav_ranged", "storm_minion_wcav_melee"});
    add("portraits", {"storm_portrait_xalatath_voidflame_background", "storm_portrait_xalatath_voidflame_var1_background",
                      "storm_portrait_d3barbarianf_deathknightnohelm_background", "storm_portrait_alexdragon_base_background"});
    // Stored with the effects, but none.
    add("effects", {"storm_pet_xalatathvoidminion_base_death", "storm_hero_tassadar_base_morph_archon_death",
                    "storm_building_heaven_fort_explosion", "storm_fx_xalatath_base_beam", "storm_effect_xalatath_base_cast",
                    "storm_fx_barbarian_base_leap", "storm_effect_blind_impact"});
    paths.push_back(assets + "effects\\glaze\\storm_hero_xalatath_voidflame_var2_mat.m3");
    paths.push_back(assets + "effects\\glaze\\storm_glaze_xalatath_base_curse.m3");
    paths.push_back(assets + "effects\\glaze\\storm_glaze_frozen.m3");
    paths.push_back(assets + "effects\\other\\dust.m3");
    add("buildings", {"storm_building_heaven_fort", "storm_building_heaven_fort_damage"});
    for (const char* number : {"_00.m3", "_01.m3"})
        paths.push_back(assets + "buildings\\storm_doodad_heaven_fence\\storm_doodad_heaven_fence" + number);
    paths.push_back("mods\\brawl.stormmod\\bilelauncher.m3");
    StorageInfo info = InfoOf(ProductId::Sc2);
    info.heroes = true;
    const StorageListPtr list = ListOf(info, paths);
    const StorageViewPtr view = SmartViewByName(*list, SmartWords());
    REQUIRE(view);
    const auto parts = [&](const char* path) { return PartsOf(*list, *view, path); };

    // However few models a hero has.
    CHECK(parts("units\\heroes\\deathwing\\storm_hero_deathwing_base.m3").empty());
    CHECK(view->FindFolder("units\\heroes\\Other") == kNoIndex);
    CHECK(parts("units\\heroes\\xalatath\\storm_hero_xalatath_base.m3") == ", teen, deathragdoll");
    CHECK(parts("units\\heroes\\xalatath\\storm_hero_xalatath_voidflame.m3") ==
          ", portrait_background, portrait_var1_background, var2_mat");
    CHECK(parts("units\\heroes\\yrel\\storm_hero_yrel_mecha19.m3") == ", store");
    CHECK(parts("units\\heroes\\tassadar\\storm_hero_tassadar_base_morph_archon.m3") == ", death");
    CHECK(parts("units\\heroes\\alexstrasza\\storm_morph_alexstraszadragon_base.m3") ==
          ", death_mat, portrait_background");
    CHECK(parts("units\\heroes\\d3barbarianf\\storm_hero_d3barbarianf_deathknight.m3").empty());
    CHECK(parts("units\\heroes\\d3barbarianf\\storm_hero_d3barbarianf_deathknight_nohelm.m3") == ", portrait_background");
    // The hero as themselves is first.
    const u32 tassadar = view->FindFolder("units\\heroes\\tassadar");
    REQUIRE(tassadar != kNoIndex);
    CHECK(view->ShownName(*list, view->folders[tassadar].firstItem) == "storm_hero_tassadar_base.m3");

    // Pets and effects are the hero's, and with their kind.
    CHECK(parts("units\\heroes\\xalatath\\storm_pet_xalatathvoidminion_base.m3") == ", death");
    CHECK(parts("units\\pets\\storm_pet_xalatathvoidminion_base.m3") == ", death");
    for (const char* in : {"units\\heroes\\xalatath\\effects\\", "effects\\xalatath\\"}) {
        CHECK(parts((std::string(in) + "storm_fx_xalatath_base_beam.m3").c_str()).empty());
        CHECK(parts((std::string(in) + "storm_effect_xalatath_base_cast.m3").c_str()).empty());
    }
    CHECK(parts("units\\heroes\\xalatath\\effects\\storm_glaze_xalatath_base_curse.m3").empty());
    CHECK(parts("effects\\glaze\\storm_glaze_xalatath_base_curse.m3").empty());
    CHECK(parts("units\\heroes\\d3barbarianf\\storm_fx_barbarian_base_leap.m3").empty());
    CHECK(parts("effects\\Other\\storm_effect_blind_impact.m3").empty());
    CHECK(parts("effects\\Other\\dust.m3").empty());
    // Anyone rides a bike; the hero's own mount is theirs.
    CHECK(parts("units\\heroes\\yrel\\storm_mount_yrel_base.m3").empty());
    CHECK(parts("units\\heroes\\yrel\\storm_mount_yrelbike_base.m3") == "none");

    // The rest is with its kind, whatever folder it is stored in.
    CHECK(parts("units\\mercs\\storm_merc_hvh_boss.m3") == ", death");
    CHECK(parts("units\\mercs\\storm_luxcrypt_giant_base.m3") == ", death");
    CHECK(parts("units\\minions\\storm_minion_wcav_ranged.m3") == ", death");
    CHECK(parts("buildings\\storm_building_heaven_fort.m3") == ", damage, explosion");
    CHECK(parts("portraits\\storm_portrait_yrel_bunker_background.m3").empty());
    CHECK(parts("doodads\\storm_doodad_heaven_fence\\storm_doodad_heaven_fence_00.m3").empty());
    CHECK(parts("Other\\bilelauncher.m3").empty());
    CHECK(FilesShown(*list, *view) == list->files.size());
}

TEST_CASE("A hero's images are together when their folder is cut up", "[smart][heroes]") {
    std::vector<std::string> paths;
    const std::string assets = "mods\\heroes.stormmod\\base.stormassets\\assets\\";
    for (const char* hero : {"jaina", "ana"})
        paths.push_back(assets + "units\\heroes\\storm_hero_" + hero + "_base\\storm_hero_" + hero + "_base.m3");
    for (const char* of : {"hero_jaina", "hero_ana", "fx_jaina", "ui_button", "doodad_rock"})
        for (u32 i = 0; i < 500; ++i)
            paths.push_back(assets + "textures\\storm_" + of + "_" + std::to_string(i) + "_diff.dds");
    paths.push_back(assets + "textures\\storm_hero_jainastaff_diff.dds");
    paths.push_back(assets + "textures\\storm_hero_fx_ana_mask.dds");
    StorageInfo info = InfoOf(ProductId::Sc2);
    info.heroes = true;
    const StorageListPtr list = ListOf(info, paths);
    const StorageViewPtr view = SmartViewByName(*list, SmartWords());
    REQUIRE(view);
    const auto folderOf = [&](const char* name) {
        for (u32 f = 0; f < view->folders.size(); ++f)
            if (ItemAt(*list, *view, view->PathOf(f) + "\\" + name) != kNoIndex)
                return view->PathOf(f);
        return std::string();
    };
    CHECK(folderOf("storm_hero_jainastaff_diff.dds").starts_with("textures\\hero\\jaina"));
    CHECK(folderOf("storm_hero_fx_ana_mask.dds").starts_with("textures\\hero\\ana"));
    CHECK(folderOf("storm_fx_jaina_7_diff.dds").starts_with("textures\\fx"));
    CHECK(FilesShown(*list, *view) == list->files.size());
}

TEST_CASE("Warcraft III's art tiers are one tree with a mark for each", "[smart]") {
    const StorageListPtr list = ListOf(ProductId::Wc3, {"units\\human\\footman\\footman.mdx",
                                                        "units\\human\\footman\\footman_portrait.mdx",
                                                        "_hd.w3mod\\units\\human\\footman\\footman.mdx",
                                                        "_de.w3mod\\units\\human\\footman\\footman.mdx",
                                                        "_hd.w3mod\\_teen.w3mod\\units\\human\\footman\\footman.mdx",
                                                        "_tilesets\\a.w3mod\\doodads\\rock\\rock0.mdx",
                                                        "_tilesets\\a.w3mod\\doodads\\rock\\rock1.mdx"});
    const StorageViewPtr view = SmartViewByName(*list, SmartWords());
    REQUIRE(view);
    const u32 footman = ItemAt(*list, *view, "units\\human\\footman\\footman.mdx");
    REQUIRE(footman != kNoIndex);
    CHECK(view->VariantCount(footman) == 4);
    CHECK(view->Note(footman) == "Classic, Reforged, Reforged Teen, Definitive");
    // The row opens the first of them.
    CHECK(list->PathOf(view->FileOf(footman)) == "units\\human\\footman\\footman.mdx");
    CHECK(ItemAt(*list, *view, "doodads\\rock\\rock0.mdx") != kNoIndex);

    // Nobody's folders are sorted but a game's.
    CHECK_FALSE(SmartViewByName(*ListOf(ProductId::Neutral, {"a\\b.mdx"}, StorageKind::Folder), SmartWords()));
    CHECK_FALSE(SmartViewByName(*ListOf(ProductId::Wc3, {"a\\b.mdx"}, StorageKind::Mpq), SmartWords()));
}

TEST_CASE("Smart keeps every file, in folders no longer than a screen or few", "[smart]") {
    std::vector<std::string> paths;
    for (u32 i = 0; i < 6000; ++i)
        paths.push_back("creature\\" + std::string(i % 3 == 0 ? "bear" : i % 3 == 1 ? "wolf" : "spider") + "_" +
                        std::to_string(i) + ".m2");
    // A folder called what a made one is: that one holds it.
    for (u32 i = 0; i < 20; ++i)
        paths.push_back("creature\\bear\\cub" + std::to_string(i) + ".m2");
    for (u32 i = 0; i < 3000; ++i)
        paths.push_back("creature\\skin" + std::to_string(i) + ".blp");
    const StorageListPtr list = ListOf(ProductId::Wow, paths);
    const StorageViewPtr view = SmartViewByName(*list, SmartWords());
    REQUIRE(view);
    REQUIRE(view->ItemCount(*list) == list->files.size());
    std::set<u32> files;
    usize made = 0;
    for (u32 f = 0; f < view->folders.size(); ++f) {
        const StorageFolder& folder = view->folders[f];
        CHECK(folder.itemCount + folder.folderCount <= kLongFolder);
        made += (folder.flags & StorageFolder::kMade) != 0 ? 1 : 0;
        for (u32 i = folder.firstItem; i < folder.firstItem + folder.itemCount; ++i)
            files.insert(view->FileOf(i));
    }
    CHECK(files.size() == list->files.size());
    CHECK(made > 3);
    CHECK(view->FindFolder("creature\\bear\\bear") != kNoIndex);
    CHECK(view->FindFolder("creature\\Textures") != kNoIndex);
}

TEST_CASE("Diablo III's folders come in one order, and tests are hidden", "[smart][diablo]") {
    const StorageListPtr list = ListOf(ProductId::D3, {"Actor\\door.acr", "Actor\\goat_a.acr", "Actor\\goat_b.acr",
                                                       "Actor\\rock.acr", "Actor\\test_goat.acr"});
    const SmartWords words;
    DiabloView view(*list, words);
    view.AddFile(3, view.In(SmartWord::Scenery, SmartWord::Props));
    view.AddFile(4, view.In(SmartWord::Scenery, SmartWord::Props));
    view.AddFile(0, view.In(SmartWord::Objects, SmartWord::Doors));
    const DiabloView::Look goats[] = {{2, "Goatman Chief"}, {1, "Goatman Brute"}};
    view.AddRow(view.In(SmartWord::Monsters, SmartWord::Goatmen), "Goatman", goats);
    const StorageViewPtr made = view.Finish();
    REQUIRE(made);

    const u32 goat = ItemAt(*list, *made, "Monsters\\Goatmen\\Goatman");
    REQUIRE(goat != kNoIndex);
    CHECK(made->VariantCount(goat) == 2);
    CHECK(made->FileOf(goat) == 2);
    CHECK(ItemAt(*list, *made, "Objects\\Doors\\door.acr") != kNoIndex);
    REQUIRE(made->folders[0].folderCount == 4);
    CHECK(made->FolderName(made->folders[0].firstFolder) == "Monsters");
    const u32 hidden = made->FindFolder("Placeholders");
    REQUIRE(hidden == made->folders[0].firstFolder + 3);
    CHECK((made->folders[hidden].flags & StorageFolder::kPlaceholders) != 0);
    CHECK(made->folders[hidden].itemCount == 1);
}

TEST_CASE("Diablo III's test files are told by their names", "[smart][diablo]") {
    CHECK(IsHiddenName("test_goat"));
    CHECK(IsHiddenName("Blockout wall"));
    CHECK_FALSE(IsHiddenName("testament_of_blood"));
    CHECK_FALSE(IsHiddenName("goat_test"));
}

TEST_CASE("A name of a folder has one key", "[smart]") {
    std::map<std::string, std::string> keys, names;
    for (const SmartNameRow& row : SmartNameRows()) {
        INFO(row.key << " = " << row.english);
        CHECK(keys.try_emplace(row.english, row.key).first->second == row.key);
        CHECK(names.try_emplace(row.key, row.english).first->second == row.english);
    }
}

namespace {

/// Where Diablo III's model @p name is, drawn by one actor: `Characters/Angels`, or
/// `Scenery/Zones:A5Bog` for a folder the game names.
std::string D3PlaceOf(std::string_view name, std::optional<ActorType> type, i32 kind = -1, bool scene = false) {
    D3Use use;
    use.types = type ? 1u << static_cast<u32>(*type) : 0;
    use.object = use.monster = kind;
    use.scene = scene;
    const D3Folder folder = D3FolderOf(name, use);
    const SmartWords words;
    if (!folder.name.key.empty())
        return words[folder.top] + "/" + std::string(folder.name.list) + ":" + std::string(folder.name.key);
    return words[folder.top] + (folder.in == folder.top ? "" : "/" + words[folder.in]);
}

} // namespace

#if WDX_ENABLE_D2R
TEST_CASE("Diablo II's file names say thing, part and which", "[smart][diablo]") {
    using namespace whiteout::flakes::io::d2r::smart;
    const NameParts parts = PartsOfName("chest_large_02_l.json");
    CHECK(Speak(parts.thing) == "Chest large");
    CHECK(Label(parts.which) == "2 left");
    CHECK(PartLabel("larm_lit_lod0.model") == "Left arm, light armor");
    CHECK(PartLabel("torso_lod0.model") == "Body");
    CHECK(PartLabel("fx_mesh_ring_lod0.model") == "Ring");
    CHECK(EffectLabel("vfx_wall_torch_fire.particles") == "Effect: wall torch fire");
    CHECK(EffectLabel("vfx_overlay.particles") == "Effect");
    CHECK(PlainName("vfx_overlay.particles") == "Vfx overlay");
    CHECK(KindOfUnit("fallen1").front() == "Monsters");
    CHECK(KindOfUnit("diablo").front() == "Bosses");
    CHECK(KindOfUnit("no_such_unit").empty());
}
#endif

TEST_CASE("Diablo III's creatures are sorted by their names", "[smart][diablo]") {
    constexpr i32 kDemon = 1, kHuman = 3, kCorruptAngel = 9;
    // To the game the first two are human, and Malthael's reapers angels.
    CHECK(D3PlaceOf("Angel_Trooper_A", ActorType::Monster, kHuman) == "Characters/Angels");
    CHECK(D3PlaceOf("Tyrael", ActorType::Monster, kHuman) == "Characters/Angels");
    CHECK(D3PlaceOf("x1_deathMaiden", ActorType::Monster, kCorruptAngel) == "Monsters/Reapers");
    CHECK(D3PlaceOf("Angel_Corrupt", ActorType::Monster, kDemon) == "Monsters/Other demons");
    CHECK(D3PlaceOf("Leah", ActorType::Monster, kHuman) == "Characters");
    CHECK(D3PlaceOf("x1_Westmarch_Male_D", ActorType::Monster, kHuman) == "Characters/Townspeople");
    CHECK(D3PlaceOf("TristramGuard_A", ActorType::Monster, kHuman) == "Characters/Guards and soldiers");
    CHECK(D3PlaceOf("graveRobber_A", ActorType::Monster, kHuman) == "Monsters/Humans");
    CHECK(D3PlaceOf("Diablo", ActorType::Monster, kDemon) == "Monsters/Bosses");
    CHECK(D3PlaceOf("cos_pet_diablo", ActorType::Monster, kDemon) == "Cosmetics/ItemTypeNames:Pets");
    CHECK(D3PlaceOf("p6_necro_revive_ghoul", ActorType::Monster, kDemon) == "Classes/Revived monsters");
    CHECK(D3PlaceOf("Wizard_Male", ActorType::Player) == "Classes");
    // What has no rule goes by the game's kind.
    CHECK(D3PlaceOf("newcomer", ActorType::Monster, kDemon) == "Monsters/Other demons");
    CHECK(D3PlaceOf("newcomer", ActorType::Critter) == "Monsters/Animals");
}

TEST_CASE("Diablo III's objects, scenery and effects are sorted by their names", "[smart][diablo]") {
    constexpr i32 kChest = 1, kSwitch = 57;
    CHECK(D3PlaceOf("trOut_Corpse_A", ActorType::Gizmo, kChest) == "Objects/Corpses and remains");
    CHECK(D3PlaceOf("a1dun_Leor_Chest_Rare", ActorType::Gizmo, kChest) == "Objects/Chests");
    CHECK(D3PlaceOf("newcomer", ActorType::Gizmo, kSwitch) == "Objects/Switches");
    CHECK(D3PlaceOf("newcomer", ActorType::Gizmo, kChest) == "Objects/Other objects");
    CHECK(D3PlaceOf("x1_Bog_Floating_Logs_A", ActorType::ServerProp) == "Scenery/Zones:A5Bog");
    CHECK(D3PlaceOf("newcomer", ActorType::Environment) == "Scenery/Props");
    CHECK(D3PlaceOf("WD_acidCloudRune_damage_corpse", ActorType::ServerProp) ==
          "Skills and effects/Bnet_Classes:WitchDoctor");
    CHECK(D3PlaceOf("DH_caltrops_base", ActorType::ClientEffect) == "Skills and effects/Bnet_Classes:DemonHunter");
    CHECK(D3PlaceOf("x1_Malthael_scythe", ActorType::ClientEffect) == "Skills and effects/Monsters");
    // The Skeleton King's bridge is no skeleton.
    CHECK(D3PlaceOf("trDun_SkeletonKing_Bridge_Rail", ActorType::ClientEffect) == "Scenery/Zones:A1Cathedral");
    CHECK(D3PlaceOf("newcomer", ActorType::Projectile) == "Skills and effects/Other");

    CHECK(D3PlaceOf("x1_westm_custom_alley_06", std::nullopt, -1, true) == "Map pieces/Zones:A5Westmarch");
    CHECK(D3PlaceOf("caOut_StingingWinds_E02_S09", std::nullopt) == "Map pieces/Zones:A2StingingWinds");
    CHECK(D3PlaceOf("PvP_Map2_x04_y03", std::nullopt) == "Map pieces/General:Brawling");
    CHECK(D3PlaceOf("newcomer_NSEW_02", std::nullopt) == "Map pieces");
    CHECK(D3PlaceOf("newcomer_SEWER", std::nullopt) == "Models nothing places");

    CHECK(D3PlaceOf("test_goat", ActorType::Monster) == "Placeholders");
    CHECK(D3PlaceOf("newcomer", ActorType::AxeSymbol) == "Placeholders");
    CHECK(IsD3Mark(D3BareName("mrHardpoint_01")));
    CHECK(IsD3Emitter(D3BareName("x1_emitter_piranhaWave")));
    CHECK(D3BareName("LS_x1_Pand_HexMaze") == "pand_hexmaze");
    CHECK(D3BareName("p43_AD_Cow") == "ad_cow");
    CHECK(D3BareName("priest") == "priest");
}

TEST_CASE("Diablo III's items are one for every class, sex and side", "[smart][diablo]") {
    CHECK(D3WholeItem("shoulderPad_wizF_norm_base_02_L") == "shoulderPads_norm_base_02");
    CHECK(D3WholeItem("shoulderPads_barbM_norm_base_02") == "shoulderPads_norm_base_02");
    CHECK(D3WholeItem("Axe_norm_base_flippy_01") == "Axe_norm_base_01");
    CHECK(D3ItemFamily("p67_shoulderPads_season_set_01") == "shoulderpads");
    CHECK(D3ItemFamily("mightyWeapon_1H_norm_base_01") == "mightyweapon_1h");
    CHECK(D3ItemFamily("GoldCoins").empty());
}

TEST_CASE("Folders are made of levels, none deep and none nearly empty", "[smart][levels]") {
    enum : u32 { World = 1, Plants, Trees, Bushes, Rocks, Odd, Old, New, Other, Lamps };
    std::vector<LevelsIn> rows;
    const auto add = [&](usize count, std::array<u32, LevelsIn::kMost> levels, u32 soft = 0) {
        const usize first = rows.size();
        rows.insert(rows.end(), count, {levels, soft});
        return first;
    };
    const usize trees = add(200, {World, Plants, Trees}, Old), bushes = add(90, {World, Plants, Bushes}),
                sedge = add(4, {World, Plants, Odd}), lone = add(1, {World, Plants, Lamps});
    const usize rocks = add(60, {World, Rocks}, Old), newRocks = add(50, {World, Rocks}, New),
                oneRock = add(1, {World, Rocks}, Odd);
    const usize odd = add(5, {World, Odd}), bare = add(2, {World});
    const std::vector<LevelsOut> out = FoldersOfLevels(rows, Other);
    using Folders = std::array<u32, LevelsIn::kMost>;

    // Plants are too many for one folder. The few of a kind lie beside its folders,
    // under a heading of their own when they are enough for one.
    CHECK(out[trees].folders == Folders{World, Plants, Trees});
    CHECK(out[bushes].folders == Folders{World, Plants, Bushes});
    CHECK(out[sedge].folders == Folders{World, Plants});
    CHECK(out[sedge].heading == Odd);
    CHECK(out[lone].folders == Folders{World, Plants});
    CHECK(out[lone].heading == Other);
    CHECK(out[lone].lost == Lamps);
    // One heading over all of a folder says nothing.
    CHECK(out[trees].heading == 0);
    CHECK(out[trees].lost == Old);
    // Rocks are not divided, and say when they came.
    CHECK(out[rocks].folders == Folders{World, Rocks});
    CHECK(out[rocks].heading == Old);
    CHECK(out[newRocks].heading == New);
    CHECK(out[oneRock].heading == Other);
    CHECK(out[odd].folders == Folders{World});
    CHECK(out[odd].heading == Odd);
    CHECK(out[bare].heading == Other);
    CHECK(out[bare].lost == 0);
}

TEST_CASE("Folders that lie side by side are divided alike", "[smart][levels]") {
    enum : u32 { Top = 1, World, Chests, Doors, Fences, Lamps, North, South, West, Elsewhere, Small, Other };
    std::vector<LevelsIn> rows;
    const auto add = [&](usize count, std::array<u32, LevelsIn::kMost> levels, u32 noFolder = 0) {
        const usize first = rows.size();
        rows.insert(rows.end(), count, {levels, 0, noFolder});
        return first;
    };
    LevelRules rules;
    rules.deepest = 4;
    rules.whole = 100;
    rules.loose = 0.5;
    rules.looser = 0.6;
    rules.alike = 40;
    rules.longHeading = 40;
    rules.deeperHeadings = true;
    for (const u32 kind : {Chests, Doors, Fences}) {
        add(70, {Top, World, kind, North});
        add(60, {Top, World, kind, South});
    }
    add(150, {Top, Other}); // The rule is for the third level on.
    const usize chest = 0;
    // Too few to be divided for themselves, but their neighbours are.
    const usize lamp = add(30, {Top, World, Lamps, North}), farLamp = add(20, {Top, World, Lamps, South});
    const usize nowhere = add(10, {Top, World, Lamps, Elsewhere}, 1u << 3);
    // Most of these would find no folder.
    const usize small = add(15, {Top, World, Small, North}), few = add(20, {Top, World, Small, West});
    const std::vector<LevelsOut> out = FoldersOfLevels(rows, Other, rules);
    using Folders = std::array<u32, LevelsIn::kMost>;
    CHECK(out[chest].folders == Folders{Top, World, Chests, North});
    CHECK(out[lamp].folders == Folders{Top, World, Lamps, North});
    CHECK(out[farLamp].folders == Folders{Top, World, Lamps, South});
    CHECK(out[nowhere].folders == Folders{Top, World, Lamps});
    CHECK(out[small].folders == Folders{Top, World, Small});
    CHECK(out[small].heading == North);
    CHECK(out[few].heading == West);

    // Without the rule the lamps stay together, under headings.
    rules.alike = 0;
    const std::vector<LevelsOut> plain = FoldersOfLevels(rows, Other, rules);
    CHECK(plain[lamp].folders == Folders{Top, World, Lamps});
    CHECK(plain[lamp].heading == North);
}

TEST_CASE("Patterns read file names", "[smart][pattern]") {
    using Letters = NamePattern::Letters;
    CHECK(NamePattern("shelf|rack").In("wood_rack_01"));
    CHECK_FALSE(NamePattern("Rack").In("wood_rack_01"));
    CHECK(NamePattern("Rack", Letters::AnyCase).In("wood_rack_01"));
    CHECK(NamePattern(R"(^TWN_([A-Z][a-z]+)_(\w+?)_(\d+)$)").Find("TWN_Scos_Tur_Dulra_07")->operator[](2) == "Tur_Dulra");
    CHECK(NamePattern(R"((?:^|_)s(\d\d?)(?=_|$))").Find("mnt_s07_horse")->operator[](1) == "07");
    CHECK(NamePattern(R"((?<!un)locked)").In("door_locked"));
    CHECK_FALSE(NamePattern(R"((?<!un)locked)").In("door_unlocked"));
    CHECK(NamePattern("(?i:TREE)s?").Whole("Trees"));
    CHECK_FALSE(NamePattern("tree").Whole("trees"));
    CHECK(NamePattern(R"([_ ]+)").Replace("a__b c", " ") == "a b c");
    CHECK(NamePattern(R"((\w)(\d+))").Replace("a1 b22", R"(\2\1)", 1) == "1a b22");
    CHECK(NamePattern(R"([A-Z]?[a-z]+|\d+)").All("HalfBurnt03") ==
          std::vector<std::string_view>{"Half", "Burnt", "03"});
    CHECK(NamePattern("_").Split("a__b") == std::vector<std::string_view>{"a", "", "b"});
    // A loop round nothing ends, and a mistake matches nothing.
    CHECK(NamePattern("(a*)*b").In("aab"));
    CHECK_FALSE(NamePattern("(open").Valid());
    CHECK_FALSE(NamePattern("(open").In("(open"));
}

TEST_CASE("Headings part a folder's rows, and words find them", "[smart][storage-list]") {
    const StorageListPtr list = ListOf(ProductId::Wow, {"a\\1.m2", "a\\2.m2", "a\\3.m2", "b\\4.m2"});
    const SmartWords words;
    SmartViewBuilder builder(*list, words);
    const u32 folder = builder.Folder(0, "Staves");
    const auto add = [&](u32 file, const char* title, const char* heading, u32 rank, const char* more) {
        const u32 row = builder.Row(folder, title, {}, rank);
        builder.SetHeading(row, heading);
        builder.SetWords(row, more);
        builder.Put(row, file);
    };
    add(0, "Zebra Staff", "Classic", 0, "");
    add(1, "Bent Staff", "Legion", 1, "Crooked Staff\nAtiesh");
    add(2, "Ash Staff", "Legion", 1, "");
    const u32 rest = builder.Row(builder.Folder(0, "Rest"));
    builder.Put(rest, 3, "Whole", "hero.acr\nhelm:Crown");
    builder.Put(rest, 3, "Helm");
    const StorageViewPtr made = builder.Finish(false);

    const auto check = [&](const StorageView& view) {
        const u32 dressed = view.variantStart[view.folders[view.FindFolder("Rest")].firstItem];
        CHECK(view.Dressed(dressed) == "hero.acr\nhelm:Crown");
        CHECK(view.Dressed(dressed + 1).empty());
        CHECK(view.Dressed(kNoIndex).empty());
        std::vector<std::string> rows;
        const StorageFolder& in = view.folders[view.FindFolder("Staves")];
        for (u32 i = in.firstItem; i < in.firstItem + in.itemCount; ++i)
            rows.push_back(std::string(view.Heading(i)) + ": " + std::string(view.ShownName(*list, i)));
        CHECK(rows == std::vector<std::string>{"Classic: Zebra Staff", "Legion: Ash Staff", "Legion: Bent Staff"});
        CHECK(view.Heading(view.folders[view.FindFolder("Rest")].firstItem).empty());
        const auto found = [&](const char* pattern) {
            const NameFilter filter(pattern);
            StorageSieve sieve;
            sieve.Run(*list, view, {BrowseType::M2, &filter, false, false});
            return sieve.Matches();
        };
        CHECK(found("atiesh") == 1);
        CHECK(found("legion") == 2);
        CHECK(found("staff, -crooked") == 2);
        CHECK(found("*.m2") == 4);
        CHECK(found("frostmourne") == 0);
    };
    check(*made);

    const ScratchFolder scratch("wf_storage_heading_test");
    SetStorageKeepFolder(scratch.path);
    const StorageKeepPaths keep = StorageKeepPathsOf("C:/Games/One", "wow");
    REQUIRE(KeepStorageView(keep.smart, *made, list->hash, "one"));
    const StorageViewPtr back = LoadStorageView(keep.smart, list->hash, "one");
    REQUIRE(back);
    check(*back);
    SetStorageKeepFolder({});
}

#if WDX_ENABLE_M2
TEST_CASE("World of Warcraft's game data is read where its tables are known", "[smart][wow]") {
    StorageInfo info = InfoOf(ProductId::Wow);
    for (const auto& [build, reads] : {std::pair("WOW-69587patch12.1.0_Retail", true), std::pair("12.1.0.69587", true),
                                       std::pair("WOW-61582patch1.15.7_ClassicRetail", false),
                                       std::pair("WOW-60000patch5.5.0_ClassicRetail", false), std::pair("", false)}) {
        info.build = build;
        INFO(build);
        CHECK(SmartReadsGame(info) == reads);
    }
}

TEST_CASE("Words written as one are cut into those that are known", "[smart][wow]") {
    using namespace whiteout::flakes::io::wow::smart;
    const std::set<std::string_view> known = {"vicious", "war", "fox", "warf"};
    const WordCutter cutter([&](std::string_view word) { return known.contains(word) ? 1.0 : 10.0 * word.size(); }, 12);
    CHECK(cutter.Cut("viciouswarfox") == std::vector<std::string>{"vicious", "war", "fox"});
    CHECK(RunsOf("sword_2h_ashbringer02") == std::vector<std::string_view>{"sword", "2", "h", "ashbringer", "02"});
}

// A table may be missing, or be another in the next patch. The files' names are
// enough then for all of them to be somewhere.
TEST_CASE("World of Warcraft's models have folders without a single table", "[smart][wow]") {
    using namespace whiteout::flakes::io::wow::smart;
    const StorageListPtr list = ListOf(
        ProductId::Wow,
        {"creature\\bear\\bear.m2", "character\\human\\male\\humanmale_hd.m2",
         "item\\objectcomponents\\weapon\\staff_2h_draenorcrafted_d_01_c.m2",
         "item\\objectcomponents\\head\\helm_plate_raidwarrior_a_01_hum.m2",
         "item\\objectcomponents\\head\\helm_plate_raidwarrior_a_01_huf.m2",
         "world\\expansion07\\doodads\\kultiras\\8hu_kultiras_crate01.m2",
         "world\\wmo\\azeroth\\buildings\\stormwind\\stormwind.wmo", "spells\\fireball_missile_low.m2",
         "environments\\stars\\netherskybox.m2", "interface\\glues\\models\\ui_human\\ui_human.m2",
         "nowhere\\known.m2"});
    const Models models(*list);
    CHECK(models.All().size() == list->files.size());
    const ClientTables tables([](const char*, u32) { return std::optional<std::vector<u8>>(); });
    const SmartWords words;
    Names names(words, tables);
    Journal journal;
    journal.Load(tables);
    Rows rows;
    ProgressMonitor progress;
    Part part{models, tables, journal, names, rows, progress};
    // A crate is with the crates and with the people who made it.
    std::map<std::string, std::set<std::string>> topsOf;
    for (void (*sort)(Part&) : {SortItems, SortCreatures, SortWorld, SortEffects})
        sort(part);
    for (const Row& row : rows.All())
        for (const Row::Look& look : row.looks)
            topsOf[std::string(list->Name(look.file))].emplace(names.English(row.levels[0]));
    CHECK(topsOf["bear.m2"].contains("Creatures"));
    CHECK(topsOf["humanmale_hd.m2"].contains("Characters"));
    CHECK(topsOf["staff_2h_draenorcrafted_d_01_c.m2"].contains("Items"));
    CHECK(topsOf["helm_plate_raidwarrior_a_01_huf.m2"].contains("Items"));
    CHECK(topsOf["8hu_kultiras_crate01.m2"] == std::set<std::string>{"Peoples and factions", "World objects"});
    CHECK(topsOf["stormwind.wmo"].contains("Buildings"));
    CHECK(topsOf["fireball_missile_low.m2"].contains("Spell effects"));
    CHECK(topsOf["netherskybox.m2"].contains("Skies"));
    CHECK(topsOf["ui_human.m2"].contains("Interface"));
    CHECK(topsOf.size() == list->files.size());
    // All its names are in the catalogs, or are the game's.
    CHECK(names.Missing() == std::vector<std::string>{});
}
#endif

TEST_CASE("The browser keeps its place when a newer list comes", "[storage-list][browser]") {
    StorageBrowser browser;
    const StorageListPtr one = ListOf(ProductId::Sc2, {"mods\\liberty.sc2mod\\base.sc2assets\\assets\\units\\a\\a.m3",
                                                       "mods\\liberty.sc2mod\\base.sc2assets\\assets\\units\\a\\b.m3"});
    browser.SetLook(StorageLook::Smart);
    browser.Show(one, SmartViewByName(*one, SmartWords()));
    REQUIRE(browser.Look() == StorageLook::Smart);
    browser.NavigateTo("units\\a");
    CHECK(browser.Current().modelFiles == std::vector<std::string>{"a.m3", "b.m3"});
    CHECK(browser.ChildPath("a.m3") == "mods\\liberty.sc2mod\\base.sc2assets\\assets\\units\\a\\a.m3");

    const StorageListPtr two = ListOf(ProductId::Sc2, {"mods\\liberty.sc2mod\\base.sc2assets\\assets\\units\\a\\a.m3",
                                                       "mods\\liberty.sc2mod\\base.sc2assets\\assets\\units\\a\\c.m3",
                                                       "mods\\liberty.sc2mod\\base.sc2assets\\assets\\units\\b\\d.m3"});
    browser.SetFilter("c");
    const u64 before = browser.Revision();
    browser.Show(two, SmartViewByName(*two, SmartWords()));
    CHECK(browser.Revision() != before);
    CHECK(browser.CurrentPath() == "units\\a");
    CHECK(browser.Current().modelFiles == std::vector<std::string>{"c.m3"});
    // The folder is gone: the one above it is shown.
    const StorageListPtr three =
        ListOf(ProductId::Sc2, {"mods\\liberty.sc2mod\\base.sc2assets\\assets\\units\\b\\d.m3",
                                "mods\\liberty.sc2mod\\base.sc2assets\\assets\\units\\b\\e.m3"});
    browser.Show(three, SmartViewByName(*three, SmartWords()));
    CHECK(browser.CurrentPath() == "units");

    // Each look has a place of its own.
    browser.SetFilter({});
    browser.SetLook(StorageLook::Raw);
    CHECK(browser.CurrentPath().empty());
    browser.NavigateTo("mods");
    browser.SetLook(StorageLook::Smart);
    CHECK(browser.CurrentPath() == "units");
    CHECK(browser.ItemOfFile(three->Find("mods\\liberty.sc2mod\\base.sc2assets\\assets\\units\\b\\e.m3")) != kNoIndex);
}

TEST_CASE("Builds of one install are listed together, each in a folder of its own", "[storage-list][join]") {
    const auto part = [](const char* product, const char* name, const std::vector<NamedFile>& files) {
        StorageBuildPart out{product, name, ListOfIds(ProductId::Wow, product, nullptr, files), nullptr};
        out.smart = SmartViewByName(*out.list, SmartWords());
        return out;
    };
    const std::vector<NamedFile> retail = {{1, "creature\\a\\a.m2", 1}, {2, "creature\\b\\b.m2", 2}, {3, "world\\c.m2", 3}};
    const std::vector<NamedFile> test = {{1, "creature\\a\\a.m2", 9}, {4, "creature\\new\\n.m2", 4}};
    const std::vector<StorageBuildPart> parts = {part("wow", "Retail", retail), part("wowxptr", "XPTR", test),
                                                 part("wow_classic_era", "Classic Era", {{2, "creature\\b\\b.m2", 7}})};
    const JoinedStorage joined = JoinBuilds(parts);
    const StorageList& list = *joined.list;

    CHECK(RowsOf(list, list.raw) ==
          std::vector<std::string>{"Classic Era\\", "Classic Era\\creature\\", "Classic Era\\creature\\b\\",
                                   "Classic Era\\creature\\b\\b.m2", "XPTR\\", "XPTR\\creature\\",
                                   "XPTR\\creature\\a\\", "XPTR\\creature\\a\\a.m2", "XPTR\\creature\\new\\",
                                   "XPTR\\creature\\new\\n.m2", "creature\\", "creature\\a\\", "creature\\a\\a.m2",
                                   "creature\\b\\", "creature\\b\\b.m2", "world\\", "world\\c.m2"});
    REQUIRE(list.builds.size() == 3);
    CHECK(list.builds[1].product == "wowxptr");

    // What a provider of its build reads a file by, and which build that is.
    const auto is = [&](const char* path, u32 build, const char* archivePath) {
        const u32 file = list.Find(path);
        REQUIRE(file != kNoIndex);
        CHECK(list.BuildOf(file) == build);
        CHECK(list.ArchivePath(file) == archivePath);
        CHECK(list.PathOf(file) == path);
        CHECK(list.BuildOfPath(path) == build);
        return file;
    };
    const u32 one = is("creature\\a\\a.m2", 0, "ids\\1");
    const u32 other = is("XPTR\\creature\\a\\a.m2", 1, "ids\\1");
    is("XPTR\\creature\\new\\n.m2", 1, "ids\\4");
    is("Classic Era\\creature\\b\\b.m2", 2, "ids\\2");
    CHECK(list.PathInBuild("XPTR\\creature\\a\\a.m2") == "creature\\a\\a.m2");
    CHECK(list.PathInBuild("creature\\a\\a.m2") == "creature\\a\\a.m2");
    CHECK(list.PathInBuild("XPTR").empty());
    // One id, two files: a favourite of one is not the other.
    CHECK(list.IdOf(one) == 1);
    CHECK(list.IdOf(other) != 1);

    // The same in Smart, with every file somewhere below its build.
    REQUIRE(joined.smart);
    CHECK(FilesShown(list, *joined.smart) == 6);
    for (u32 item = 0; item < joined.smart->ItemCount(list); ++item) {
        const std::string folder = joined.smart->PathOf(joined.smart->FolderOfItem(item));
        CHECK(list.BuildOfPath(folder) == list.BuildOf(joined.smart->FileOf(item)));
    }

    // Search, types and going places work as in any list.
    StorageBrowser browser;
    browser.SetLook(StorageLook::Raw);
    browser.Show(joined.list, joined.smart);
    browser.SetFilter("a.m2");
    CHECK(browser.TreeMatchCount() == 2);
    browser.SetFilter({});
    browser.NavigateTo("XPTR\\creature\\new");
    CHECK(browser.Current().modelFiles == std::vector<std::string>{"n.m2"});

    // A build taken away: the others keep their files, and the place goes up.
    const std::vector<StorageBuildPart> fewer = {parts[0], parts[2]};
    const JoinedStorage less = JoinBuilds(fewer);
    CHECK(less.list->FindSame(list, one) == less.list->Find("creature\\a\\a.m2"));
    CHECK(less.list->FindSame(list, other) == kNoIndex);
    CHECK(less.list->BuildOf(less.list->Find("Classic Era\\creature\\b\\b.m2")) == 1);
    CHECK(less.list->hash != list.hash);
}

TEST_CASE("The build at the root can be hidden, and one without Smart shows its folders", "[storage-list][join]") {
    StorageBuildPart hidden{"w3", "Retail", nullptr, nullptr};
    const auto listed = [](const std::vector<std::string>& paths) { return ListOf(ProductId::Wc3, paths); };
    StorageBuildPart ptr{"w3t", "PTR", listed({"_hd.w3mod\\units\\a.mdx", "_hd.w3mod\\units\\b.mdx"}), nullptr};
    ptr.smart = SmartViewByName(*ptr.list, SmartWords());
    REQUIRE(ptr.smart);
    StorageBuildPart beta{"w3b", "Beta", listed({"_hd.w3mod\\units\\c.mdx"}), nullptr};
    const std::vector<StorageBuildPart> parts = {hidden, ptr, beta};
    const JoinedStorage joined = JoinBuilds(parts);
    CHECK(joined.list->files.size() == 3);
    CHECK(joined.list->info.product == ProductId::Wc3);
    CHECK(joined.list->Find("_hd.w3mod\\units\\a.mdx") == kNoIndex);
    const u32 file = joined.list->Find("PTR\\_hd.w3mod\\units\\a.mdx");
    REQUIRE(file != kNoIndex);
    CHECK(joined.list->BuildOf(file) == 1);
    CHECK(joined.list->ArchivePath(file) == "_hd.w3mod\\units\\a.mdx");
    REQUIRE(joined.smart);
    CHECK(Has(RowsOf(*joined.list, *joined.smart), "Beta\\_hd.w3mod\\units\\c.mdx"));
    CHECK(Has(RowsOf(*joined.list, *joined.smart), "PTR\\units\\a.mdx"));
    CHECK(FilesShown(*joined.list, *joined.smart) == 3);
}

#if WDX_ENABLE_OVERWATCH
TEST_CASE("Overwatch's listfile takes both ways to write an id", "[storage-list][overwatch]") {
    CHECK(OwGuidOfId("0D000000000002B1") == 0x0D000000000002B1ull);
    CHECK(OwGuidOfId("0x0D000000000002B1") == 0x0D000000000002B1ull);
    CHECK(OwGuidOfId("0000000002B1.00C") == 0x0D000000000002B1ull);
    CHECK(OwGuidOfId("not an id") == 0);

    const OwNames names = OwNames::Parse("\xEF\xBB\xBF# a comment\r\n"
                                         "0D000000000002B1;heroes/genji/default\r\n"
                                         "0000000002B2.00C,heroes\\genji\\Sword.model\n"
                                         "rubbish\n"
                                         "0D000000000002B2;heroes/genji/dragon\n");
    CHECK(names.size() == 2);
    CHECK(names.PathOf(0x0D000000000002B1ull) == "heroes\\genji\\default.model");
    // The last line of an id counts.
    CHECK(names.PathOf(0x0D000000000002B2ull) == "heroes\\genji\\dragon.model");
    CHECK(names.GuidOf("Heroes/Genji/DEFAULT") == 0x0D000000000002B1ull);
    CHECK(names.GuidOf("heroes\\genji\\default.model") == 0x0D000000000002B1ull);
    CHECK(names.GuidOf("heroes\\genji\\sword") == 0);
    CHECK(names.PathOf(0x0D000000000002B9ull).empty());
    CHECK(OwNames::Parse(OwListfileLine(0x0D000000000002B1ull, "a\\b")).PathOf(0x0D000000000002B1ull) == "a\\b.model");
}

TEST_CASE("Overwatch's listfile names the parts of a model", "[storage-list][overwatch]") {
    const std::string whole = "0D000000000002B1;maps/busan/furniture/chair\n";
    const OwNames names = OwNames::Parse(whole + "0D000000000002B1#95;broken\r\n"
                                                 "0000000002B1.00C#1 ; intact\n"
                                                 "0D000000000002B1#zz;rubbish\n"
                                                 "0D000000000002B1#7;\n"
                                                 "nothing#7;rubbish\n");
    CHECK(names.size() == 1);
    CHECK(names.PathOf(0x0D000000000002B1ull) == "maps\\busan\\furniture\\chair.model");
    CHECK(names.PartOf(0x0D000000000002B1ull, 0x95) == "broken");
    CHECK(names.PartOf(0x0D000000000002B1ull, 1) == "intact");
    CHECK(names.PartOf(0x0D000000000002B1ull, 7).empty());
    CHECK(names.PartOf(0x0D000000000002B2ull, 1).empty());
    CHECK(OwPartId(0x0D000000000002B1ull, 0x95) == "0D000000000002B1#95");
    CHECK(names.Hash() != OwNames::Parse(whole).Hash());
}

TEST_CASE("A path of Overwatch's listfile says what the file is", "[smart][overwatch]") {
    using namespace overwatch;
    const auto of = [](std::string_view path, u64 guid = 0x0D00000000001234ull) { return ListedOf(path, guid); };
    Listed listed = of("heroes\\ana\\sakura\\ana_sakura_biotic_rifle.model");
    CHECK(listed.of == Listed::Of::Hero);
    CHECK(listed.place == "ana");
    CHECK(listed.skin == "sakura");
    CHECK(TitleOf(listed.name) == "Biotic rifle");

    listed = of("heroes/ana/captain/textures/ana_captain_body_m03_basecolor_02.txtr");
    CHECK(listed.skin == "captain");
    CHECK(listed.name == "body");
    CHECK(listed.material == 3);
    CHECK(listed.role == "basecolor_02");
    CHECK(RoleOf(listed.role) == "Colour");
    CHECK(of("heroes/ana/textures/ana_body_map_0eee7bae.txtr").role == "map_0eee7bae");
    CHECK(of("heroes/ana/textures/ana_body_m02_graph07.txtr").role == "graph07");
    CHECK(RoleOf(of("heroes/ana/textures/ana_body_detailmask.txtr").role) == "Mask");
    CHECK(of("heroes/npc/titan/titan_body.model").of == Listed::Of::Npc);
    CHECK(of("heroes/npc/titan/titan_body.model").place == "titan");

    listed = of("maps/busan/furniture/chair_office_wheeled_02.model");
    CHECK(listed.of == Listed::Of::World);
    CHECK(listed.place == "busan");
    CHECK(listed.category == "furniture");
    CHECK(listed.name == "chair_office_wheeled");
    CHECK(of("maps/shared/furniture/chair_office.model").place.empty());
    // One without a name says so, and its number is none.
    listed = of("unplaced/shapes/unk_strip_thin_1234.model");
    CHECK(listed.unsure);
    CHECK(listed.name == "strip_thin");
    listed = of("surfaces/metal/metal_grey_1525b_packed.txtr");
    CHECK(listed.of == Listed::Of::Surface);
    CHECK(listed.name == "metal_grey");
    CHECK(listed.id == "1525b");

    CHECK(of("weapon_charms/chun_li_mari.model").of == Listed::Of::Charm);
    listed = of("heroes/npc/slicer/animations/slicer_body_02/move_dir_180.stu", 0x0A0000000000919Aull);
    CHECK(listed.of == Listed::Of::Clip);
    CHECK(listed.name == "move_dir_180");
    // Somebody else's scheme.
    CHECK(of("heroes/genji.model").of == Listed::Of::Nothing);
    CHECK(of("models/a/b/c/d/e/f/g.model").of == Listed::Of::Nothing);
    CHECK(of("a.model").of == Listed::Of::Nothing);
}

TEST_CASE("Overwatch's models are sorted by the words of their names", "[smart][overwatch]") {
    using overwatch::KindOf;
    CHECK(KindOf("architecture", "wall_curved_stone").group == "Buildings");
    CHECK(KindOf("architecture", "wall_curved_stone").kind == "Walls");
    CHECK(KindOf("architecture", "wall_curved_stone").material == "Stone");
    CHECK(KindOf("architecture", "wall_curved_white").material == "Curved and round");
    CHECK(KindOf("architecture", "window_frame_door").material == "Frames and lattices");
    CHECK(KindOf("architecture", "doorway_shutter").material.empty());
    CHECK(KindOf("furniture", "chair_office").kind == "Chairs and benches");
    CHECK(KindOf("food", "sushi").kind == "Food");
    CHECK(KindOf("furniture", "gizmo").kind.empty());
    CHECK(KindOf("empty", "empty_12").group.empty());
}

// The program finds it by itself (ResolveOwListfile), so nothing else says it is whole.
TEST_CASE("The listfile that comes with the program is read and sorted", "[smart][overwatch]") {
    std::ifstream in(std::string(WDX_LISTFILE_DIR) + "/overwatch.csv", std::ios::binary);
    REQUIRE(in);
    const std::string csv{std::istreambuf_iterator<char>(in), {}};
    CHECK(OwNames::Parse(csv).size() > 100'000);

    std::set<std::string, std::less<>> known, missing;
    for (const SmartNameRow& row : SmartNameRows())
        known.insert(row.english);
    const auto named = [&](std::string_view name) {
        if (!name.empty() && !known.contains(name))
            missing.emplace(name);
    };
    usize unread = 0, sorted = 0, things = 0, parts = 0;
    for (usize at = 0; at < csv.size();) {
        const usize end = std::min(csv.find('\n', at), csv.size());
        const std::string_view line = std::string_view(csv).substr(at, end - at);
        at = end + 1;
        const usize cut = line.find(';');
        if (line.starts_with('#') || cut == std::string_view::npos)
            continue;
        if (line.substr(0, cut).find('#') != std::string_view::npos) {
            ++parts;
            continue;
        }
        const overwatch::Listed listed = overwatch::ListedOf(line.substr(cut + 1), OwGuidOfId(line.substr(0, cut)));
        unread += listed.of == overwatch::Listed::Of::Nothing ? 1 : 0;
        named(overwatch::RoleOf(listed.role));
        if (listed.of == overwatch::Listed::Of::Surface)
            named(overwatch::SurfaceOf(listed.category));
        if (listed.of != overwatch::Listed::Of::World || listed.category == "empty")
            continue;
        const overwatch::Kind kind = overwatch::KindOf(listed.category, listed.name);
        ++things;
        sorted += kind.group.empty() ? 0 : 1;
        for (const std::string_view name : {kind.group, kind.kind, kind.material})
            named(name);
    }
    CHECK(unread == 0);
    CHECK(parts > 3'000);
    CHECK(things > 20'000);
    CHECK(sorted == things);
    CHECK(missing == std::set<std::string, std::less<>>{});
}
#endif

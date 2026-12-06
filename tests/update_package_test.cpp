// ============================================================================
// An update's package on disk (tools/editor/platform/update_package.h): what
// unpacking writes and what it refuses, and the install's moves, with the old
// files put back when one fails.
//
// `[.package]` unpacks a real package, the zip windows.yml's Package step
// makes or a release holds, named by WDX_UPDATE_PACKAGE:
//   WDX_UPDATE_PACKAGE=<zip> update_release_test "[.package]"
// ============================================================================

#include "platform/update_package.h"

#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/zip.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::update;
namespace fs = std::filesystem;
namespace zip = whiteout::zip;

namespace {

/// A folder of this test's own, emptied first and removed after.
struct Scratch {
    explicit Scratch(const char* name) : dir(fs::temp_directory_path() / "wdx_update_package_test" / name) {
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    fs::path dir;
};

void Write(const fs::path& file, const std::string& text) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream(file, std::ios::binary) << text;
}

std::string Read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::vector<u8> Zip(const std::vector<std::pair<std::string, std::string>>& entries) {
    zip::Writer writer;
    for (const auto& [name, text] : entries)
        writer.add(name, text);
    return writer.finish();
}

struct Result {
    Unpacked outcome;
    std::string manifest;
    std::string error;
};

Result Unpack(const std::vector<u8>& package, const fs::path& files) {
    Result result;
    const std::atomic<bool> cancel{false};
    result.outcome = UnpackPackage(package, files, result.manifest, result.error, cancel);
    return result;
}

} // namespace

TEST_CASE("A package unpacks into the staging folder, each file in the manifest", "[update]") {
    const Scratch scratch("unpack");
    // A folder's own entry, as an empty folder gets one, and a backslash name.
    const Result result = Unpack(Zip({{"WhiteoutFlakes.exe", "exe"},
                                      {"samples/", ""},
                                      {"lang/en.ini", "catalog"},
                                      {"shaders\\d3d12\\ps.bls", "bundle"}}),
                                 scratch.dir);
    REQUIRE(result.outcome == Unpacked::Ok);
    CHECK(result.manifest == "WhiteoutFlakes.exe\nlang/en.ini\nshaders/d3d12/ps.bls\n");
    CHECK(Read(scratch.dir / "WhiteoutFlakes.exe") == "exe");
    CHECK(Read(scratch.dir / "lang" / "en.ini") == "catalog");
    CHECK(Read(scratch.dir / "shaders" / "d3d12" / "ps.bls") == "bundle");

    // The manifest reads back as it was written.
    Write(scratch.dir / "manifest.txt", result.manifest);
    CHECK(ReadManifest(scratch.dir / "manifest.txt") ==
          std::vector<std::string>{"WhiteoutFlakes.exe", "lang/en.ini", "shaders/d3d12/ps.bls"});
}

TEST_CASE("A package that could write outside its folder, or twice, is refused", "[update]") {
    const Scratch scratch("refuse");
    const fs::path files = scratch.dir / "files";
    const auto refused = [&](std::vector<std::pair<std::string, std::string>> entries) {
        entries.insert(entries.begin(), {"WhiteoutFlakes.exe", "exe"});
        return Unpack(Zip(entries), files).outcome == Unpacked::Damaged;
    };
    CHECK(refused({{"../outside.txt", "x"}}));
    CHECK(refused({{"lang/../../outside.txt", "x"}}));
    CHECK(refused({{"C:/outside.txt", "x"}}));
    CHECK(refused({{"/outside.txt", "x"}}));
    CHECK(refused({{"lang/en.ini:stream", "x"}}));
    // The staging folder is the installer's own, in any case.
    CHECK(refused({{".update/manifest.txt", "x"}}));
    CHECK(refused({{".UPDATE/files/WhiteoutFlakes.exe", "x"}}));
    // One file twice, as Windows reads names.
    CHECK(refused({{"lang/en.ini", "a"}, {"LANG/EN.INI", "b"}}));
    CHECK(refused({{"whiteoutflakes.EXE", "again"}}));
    CHECK_FALSE(fs::exists(scratch.dir / "outside.txt"));

    // No exe at the root: not a viewer's package. Nor is what is no zip.
    CHECK(Unpack(Zip({{"bin/WhiteoutFlakes.exe", "exe"}}), files).outcome == Unpacked::Damaged);
    const Result junk = Unpack({'n', 'o', 't', ' ', 'a', ' ', 'z', 'i', 'p'}, files);
    CHECK(junk.outcome == Unpacked::Damaged);
    CHECK_FALSE(junk.error.empty());

    // A manifest naming such a path is no manifest.
    Write(scratch.dir / "manifest.txt", "WhiteoutFlakes.exe\n../outside.txt\n");
    CHECK(ReadManifest(scratch.dir / "manifest.txt").empty());
    CHECK(ReadManifest(scratch.dir / "none.txt").empty());
    Write(scratch.dir / "twice.txt", "lang/en.ini\nLang/EN.ini\n");
    CHECK(ReadManifest(scratch.dir / "twice.txt").empty());
}

TEST_CASE("The install moves the staged files in and keeps what they replace", "[update]") {
    const Scratch scratch("install");
    const fs::path install = scratch.dir;
    const fs::path files = install / ".update" / "files";
    const fs::path kept = install / ".update" / "old";
    Write(install / "WhiteoutFlakes.exe", "old exe");
    Write(install / "lang" / "en.ini", "old catalog");
    Write(install / "settings.ini", "the user's");
    Write(files / "WhiteoutFlakes.exe", "new exe");
    Write(files / "lang" / "en.ini", "new catalog");
    Write(files / "guide" / "en" / "index.html", "new page");

    const std::string failure =
        MoveIntoInstall(files, kept, install, {"WhiteoutFlakes.exe", "lang/en.ini", "guide/en/index.html"});
    CHECK(failure.empty());
    CHECK(Read(install / "WhiteoutFlakes.exe") == "new exe");
    CHECK(Read(install / "lang" / "en.ini") == "new catalog");
    CHECK(Read(install / "guide" / "en" / "index.html") == "new page");
    CHECK(Read(install / "settings.ini") == "the user's");
    CHECK(Read(kept / "WhiteoutFlakes.exe") == "old exe");
    CHECK(Read(kept / "lang" / "en.ini") == "old catalog");
    CHECK_FALSE(fs::exists(files / "WhiteoutFlakes.exe"));
}

TEST_CASE("A move that fails puts every file back", "[update]") {
    const Scratch scratch("rollback");
    const fs::path install = scratch.dir;
    const fs::path files = install / ".update" / "files";
    const fs::path kept = install / ".update" / "old";
    Write(install / "WhiteoutFlakes.exe", "old exe");
    Write(install / "lang" / "en.ini", "old catalog");
    Write(install / "fonts" / "a.ttf", "old font");
    Write(files / "WhiteoutFlakes.exe", "new exe");
    Write(files / "lang" / "en.ini", "new catalog");
    Write(files / "fonts" / "a.ttf", "new font");
    // A file where the font's folder of kept files would go: the old font
    // cannot be moved aside, after the catalog was installed.
    Write(kept / "fonts", "in the way");

    const std::string failure =
        MoveIntoInstall(files, kept, install, {"WhiteoutFlakes.exe", "lang/en.ini", "fonts/a.ttf"});
    REQUIRE_FALSE(failure.empty());
    CHECK(failure.find("a.ttf") != std::string::npos);
    CHECK(failure.find("not put back") == std::string::npos);
    CHECK(Read(install / "WhiteoutFlakes.exe") == "old exe");
    CHECK(Read(install / "lang" / "en.ini") == "old catalog");
    CHECK(Read(install / "fonts" / "a.ttf") == "old font");
    // And the staged files are where they were, for nothing to install twice.
    CHECK(Read(files / "WhiteoutFlakes.exe") == "new exe");
    CHECK(Read(files / "lang" / "en.ini") == "new catalog");
    CHECK_FALSE(fs::exists(kept / "lang" / "en.ini"));
}

TEST_CASE("An install missing a staged file moves nothing", "[update]") {
    const Scratch scratch("incomplete");
    const fs::path install = scratch.dir;
    const fs::path files = install / ".update" / "files";
    Write(install / "WhiteoutFlakes.exe", "old exe");
    Write(install / "lang" / "en.ini", "old catalog");
    Write(files / "lang" / "en.ini", "new catalog");

    const std::string failure =
        MoveIntoInstall(files, install / ".update" / "old", install, {"lang/en.ini", "WhiteoutFlakes.exe"});
    CHECK(failure.find("incomplete") != std::string::npos);
    CHECK(Read(install / "lang" / "en.ini") == "old catalog");
    CHECK(Read(files / "lang" / "en.ini") == "new catalog");
}

TEST_CASE("A launch puts back what an install cut short left aside", "[update]") {
    const Scratch scratch("settle");
    const fs::path install = scratch.dir;
    const fs::path staging = install / ".update";
    // Cut short after the catalog and the exe went in, before the font did.
    Write(install / "WhiteoutFlakes.exe", "new exe");
    Write(install / "lang" / "en.ini", "new catalog");
    Write(install / "fonts" / "a.ttf", "old font");
    Write(install / "settings.ini", "the user's");
    Write(staging / "old" / "WhiteoutFlakes.exe", "old exe");
    Write(staging / "old" / "lang" / "en.ini", "old catalog");
    Write(staging / "files" / "fonts" / "a.ttf", "new font");
    Write(staging / "manifest.txt", "WhiteoutFlakes.exe\nlang/en.ini\nfonts/a.ttf\n");

    const Settled settled = SettleStaging(staging, install);
    CHECK(settled.restored);
    CHECK(settled.failure.empty());
    CHECK(Read(install / "WhiteoutFlakes.exe") == "old exe");
    CHECK(Read(install / "lang" / "en.ini") == "old catalog");
    CHECK(Read(install / "fonts" / "a.ttf") == "old font");
    CHECK(Read(install / "settings.ini") == "the user's");
    CHECK_FALSE(fs::exists(staging));
}

TEST_CASE("A launch only clears a folder whose install finished, or never began", "[update]") {
    const Scratch scratch("clear");
    const fs::path install = scratch.dir;
    const fs::path staging = install / ".update";
    Write(install / "WhiteoutFlakes.exe", "new exe");
    // Finished: the mark is there, and an old file its removal left behind.
    Write(staging / "old" / "WhiteoutFlakes.exe", "old exe");
    Write(staging / "installed", "1");
    Settled settled = SettleStaging(staging, install);
    CHECK_FALSE(settled.restored);
    CHECK(settled.failure.empty());
    CHECK(Read(install / "WhiteoutFlakes.exe") == "new exe");
    CHECK_FALSE(fs::exists(staging));

    // Never began: a download that was not installed.
    Write(staging / "files" / "WhiteoutFlakes.exe", "newer exe");
    Write(staging / "manifest.txt", "WhiteoutFlakes.exe\n");
    settled = SettleStaging(staging, install);
    CHECK_FALSE(settled.restored);
    CHECK(Read(install / "WhiteoutFlakes.exe") == "new exe");
    CHECK_FALSE(fs::exists(staging));
    // And none at all.
    CHECK(SettleStaging(staging, install).failure.empty());
}

// Hidden: needs a package. Proves the zip CI packs is one the updater reads.
TEST_CASE("A real package unpacks whole", "[.package]") {
    const char* named = std::getenv("WDX_UPDATE_PACKAGE");
    if (!named || !*named)
        SKIP("WDX_UPDATE_PACKAGE names no package");
    const fs::path package = io::FsPathFromUtf8(named);
    std::ifstream in(package, std::ios::binary);
    REQUIRE(in.is_open());
    const std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::vector<u8> bytes(raw.begin(), raw.end());

    // Beside an install when one is named, staged as a download leaves it
    // (its `.update/files/WhiteoutFlakes.exe --apply-update 0` then installs
    // it); in a folder of the test's own otherwise.
    const char* install = std::getenv("WDX_UPDATE_INSTALL");
    const Scratch scratch("real");
    const fs::path staging = install && *install ? io::FsPathFromUtf8(install) / kStagingName : scratch.dir;
    const fs::path files = staging / kStagedFiles;
    std::error_code ec;
    fs::remove_all(staging, ec);
    const Result result = Unpack(bytes, files);
    INFO(result.error);
    REQUIRE(result.outcome == Unpacked::Ok);
    Write(staging / kManifest, result.manifest);
    const std::vector<std::string> listed = ReadManifest(staging / kManifest);
    usize written = 0;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(files, ec))
        written += entry.is_regular_file(ec);
    CHECK(listed.size() == written);
    // What the viewer cannot start without, and what Help opens.
    for (const char* needed : {"WhiteoutFlakes.exe", "cornsyrup.dll", "vcruntime140.dll", "msvcp140.dll",
                               "lang/en.ini", "shaders", "fonts", "guide", "cfxlib", "LICENSE"})
        CHECK(fs::exists(files / needed));
    WARN("unpacked " << written << " files into " << io::PathToUtf8(files));
}

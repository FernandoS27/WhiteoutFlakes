// ============================================================================
// The updater's reading of GitHub (tools/editor/platform/update_release.h):
// the releases list, which release is newer than a build as
// resources/version_header.cmake names it, what each channel offers, and the
// zip names it will write below the install.
// ============================================================================

#include "platform/update_release.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace whiteout::flakes::update;

namespace {

// Two releases as the API lists them, the nightly created last, and a draft
// that an unauthenticated list never holds but a token's would.
constexpr const char* kReleases = R"([
  {"tag_name": "nightly", "prerelease": true, "draft": false,
   "target_commitish": "ABCDEF0123456789abcdef0123456789abcdef01",
   "html_url": "https://github.com/o/r/releases/tag/nightly",
   "published_at": "2026-12-05T10:00:00Z",
   "assets": [
     {"name": "WhiteoutFlakes-abcdef01-macos-universal.dmg", "size": 5,
      "browser_download_url": "https://example.invalid/mac.dmg"},
     {"name": "WhiteoutFlakes-abcdef01-windows-x64.zip", "size": 1234,
      "digest": "sha256:00FF00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff",
      "browser_download_url": "https://github.com/o/r/releases/download/nightly/win.zip"}]},
  {"tag_name": "v3.3.0", "prerelease": false, "draft": false, "target_commitish": "main",
   "html_url": "https://github.com/o/r/releases/tag/v3.3.0",
   "published_at": "2026-12-01T09:00:00Z",
   "assets": [{"name": "WhiteoutFlakes-12345678-linux-x86_64.AppImage", "size": 9,
               "browser_download_url": "https://example.invalid/linux"}]},
  {"tag_name": "v9.9.9", "draft": true, "published_at": "2026-12-06T00:00:00Z", "assets": []}
])";

Release Tagged(const char* tag) {
    Release release;
    release.tag = tag;
    return release;
}

} // namespace

TEST_CASE("The releases list keeps the Windows package of each release", "[update]") {
    std::string error;
    const auto releases = ParseReleases(kReleases, &error);
    REQUIRE(releases);
    REQUIRE(releases->size() == 2); // the draft is left out
    const Release& nightly = releases->at(0);
    CHECK(nightly.tag == "nightly");
    CHECK(nightly.prerelease);
    CHECK(nightly.commit == "abcdef0123456789abcdef0123456789abcdef01");
    CHECK(nightly.packageName == "WhiteoutFlakes-abcdef01-windows-x64.zip");
    CHECK(nightly.packageUrl == "https://github.com/o/r/releases/download/nightly/win.zip");
    CHECK(nightly.packageSize == 1234);
    CHECK(nightly.packageSha256 == "00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff");
    const Release& stable = releases->at(1);
    CHECK(stable.tag == "v3.3.0");
    CHECK(stable.commit.empty()); // a branch name is no commit
    CHECK(stable.packageName.empty());
}

TEST_CASE("Each platform's list keeps its own package", "[update]") {
    // macOS and Linux announce a release that carries their package, and
    // nothing else: the name is what is read.
    const auto dmg = ParseReleases(kReleases, nullptr, kMacPackage);
    REQUIRE(dmg);
    REQUIRE(dmg->size() == 2);
    CHECK(dmg->at(0).packageName == "WhiteoutFlakes-abcdef01-macos-universal.dmg");
    CHECK(dmg->at(0).packageUrl.empty()); // not GitHub's
    CHECK(dmg->at(1).packageName.empty());
    const auto appImage = ParseReleases(kReleases, nullptr, kLinuxPackage);
    REQUIRE(appImage);
    REQUIRE(appImage->size() == 2);
    CHECK(appImage->at(0).packageName.empty());
    CHECK(appImage->at(1).packageName == "WhiteoutFlakes-12345678-linux-x86_64.AppImage");
    // The release workflows' names.
    CHECK(std::string_view("WhiteoutFlakes-macos-universal.dmg").ends_with(kMacPackage));
    CHECK(std::string_view("WhiteoutFlakes-linux-x86_64.AppImage").ends_with(kLinuxPackage));
}

TEST_CASE("A package is taken from GitHub, with a whole digest, or not at all", "[update]") {
    const auto one = [](const char* url, const char* digest, const char* size) {
        const std::string json = std::string(R"([{"tag_name": "v1.0.0", "assets": [{"name": "a-windows-x64.zip",)") +
                                 R"("browser_download_url": ")" + url + R"(", "digest": ")" + digest +
                                 R"(", "size": )" + size + "}]}]";
        const auto releases = ParseReleases(json);
        REQUIRE(releases);
        REQUIRE(releases->size() == 1);
        return releases->front();
    };
    const std::string digest = "sha256:" + std::string(64, 'a');
    const Release good = one("https://github.com/o/r/releases/download/v1.0.0/a.zip", digest.c_str(), "10");
    CHECK_FALSE(good.packageUrl.empty());
    CHECK(good.packageSha256 == std::string(64, 'a'));
    CHECK(good.packageSize == 10);
    // The name is kept, so the window can say the release has no download.
    CHECK(one("http://github.com/o/r/a.zip", digest.c_str(), "10").packageUrl.empty());
    CHECK(one("https://github.com.evil.example/a.zip", digest.c_str(), "10").packageUrl.empty());
    CHECK(one("https://example.invalid/a.zip", digest.c_str(), "10").packageUrl.empty());
    const char* url = "https://github.com/o/r/a.zip";
    CHECK(one(url, "sha256:abcd", "10").packageSha256.empty());
    CHECK(one(url, ("sha512:" + std::string(64, 'a')).c_str(), "10").packageSha256.empty());
    CHECK(one(url, ("sha256:" + std::string(63, 'a') + "g").c_str(), "10").packageSha256.empty());
    CHECK(one(url, digest.c_str(), "-5").packageSize == 0);
    CHECK(one(url, digest.c_str(), "1e30").packageSize == 0);
}

TEST_CASE("The releases list sorts by publication and refuses what is no list", "[update]") {
    const auto releases = ParseReleases(R"([
        {"tag_name": "v1.0.0", "published_at": "2026-01-01T00:00:00Z"},
        {"tag_name": "v1.1.0", "published_at": "2026-02-01T00:00:00Z"}])");
    REQUIRE(releases);
    REQUIRE(releases->size() == 2);
    CHECK(releases->front().tag == "v1.1.0");

    std::string error;
    CHECK_FALSE(ParseReleases(R"({"message": "API rate limit exceeded"})", &error));
    CHECK_FALSE(error.empty());
    CHECK_FALSE(ParseReleases("<html>", &error));
    CHECK(ParseReleases("[]")->empty());
}

TEST_CASE("Versions read as version_header.cmake writes them", "[update]") {
    const auto at = ParseVersion("3.2.0");
    REQUIRE(at);
    CHECK(at->parts[0] == 3);
    CHECK(at->parts[1] == 2);
    CHECK(at->stage == 0);
    CHECK(ParseVersion("v3.2.0")->stage == 0);
    CHECK(ParseVersion("3.2.0-gabc1234")->stage == -1);
    CHECK(ParseVersion("3.2.0-12-gabc1234")->stage == 1);
    CHECK(ParseVersion("3.2.0-rc1")->stage == -1);
    CHECK(ParseVersion("1.2.3.4")->parts[3] == 4);
    CHECK_FALSE(ParseVersion("nightly"));
    CHECK_FALSE(ParseVersion("3"));
    CHECK_FALSE(ParseVersion("1.2.3.4.5"));
    CHECK_FALSE(ParseVersion("3.2.0beta"));
}

TEST_CASE("A numbered release is newer by its number, then by where the build stands", "[update]") {
    CHECK(IsNewer(Tagged("v3.3.0"), "3.2.0", ""));
    CHECK(IsNewer(Tagged("v3.2.1"), "3.2.0-12-gabc1234", ""));
    CHECK(IsNewer(Tagged("v4.0"), "3.9.9", ""));
    CHECK_FALSE(IsNewer(Tagged("v3.2.0"), "3.2.0", ""));
    CHECK_FALSE(IsNewer(Tagged("v3.1.0"), "3.2.0", ""));
    // A build on the way to 3.2.0 is older than 3.2.0; one past it is not.
    CHECK(IsNewer(Tagged("v3.2.0"), "3.2.0-gabc1234", ""));
    CHECK_FALSE(IsNewer(Tagged("v3.2.0"), "3.2.0-12-gabc1234", ""));
    // A number cannot be weighed against a build whose version reads as none.
    CHECK_FALSE(IsNewer(Tagged("v3.3.0"), "unknown", ""));
    // A release cut by hand is built before its tag: its own build reads as
    // on the way to the number, and is not offered itself.
    Release manual = Tagged("v3.2.0");
    manual.commit = "abcdef0123456789abcdef0123456789abcdef01";
    CHECK_FALSE(IsNewer(manual, "3.2.0-gabcdef0", "abcdef0123456789abcdef0123456789abcdef01"));
    CHECK(IsNewer(manual, "3.2.0-gfedcba9", "fedcba9876543210fedcba9876543210fedcba98"));
}

TEST_CASE("A rolling release is newer when it was built from another commit", "[update]") {
    Release nightly = Tagged("nightly");
    nightly.commit = "abcdef0123456789abcdef0123456789abcdef01";
    CHECK(IsNewer(nightly, "3.2.0-gfedcba9", "fedcba9876543210fedcba9876543210fedcba98"));
    CHECK_FALSE(IsNewer(nightly, "3.2.0-gabcdef0", "abcdef0123456789abcdef0123456789abcdef01"));
    CHECK_FALSE(IsNewer(nightly, "3.2.0-gabcdef0", "ABCDEF0"));
    // Without both commits nothing tells them apart, so nothing is offered.
    CHECK_FALSE(IsNewer(nightly, "3.2.0", ""));
    nightly.commit.clear();
    CHECK_FALSE(IsNewer(nightly, "3.2.0", "fedcba9876543210fedcba9876543210fedcba98"));
}

TEST_CASE("Each channel offers its newest release when that is newer", "[update]") {
    const auto releases = ParseReleases(kReleases);
    REQUIRE(releases);
    constexpr const char* kOther = "1111111111111111111111111111111111111111";

    const Release* stable = PickUpdate(*releases, /*nightly=*/false, "3.2.0", kOther);
    REQUIRE(stable);
    CHECK(stable->tag == "v3.3.0");
    CHECK_FALSE(PickUpdate(*releases, false, "3.3.0", kOther));
    // The stable channel's newest is not newer: nothing older is offered.
    CHECK_FALSE(PickUpdate(*releases, false, "3.4.0", kOther));

    const Release* nightly = PickUpdate(*releases, /*nightly=*/true, "3.3.0", kOther);
    REQUIRE(nightly);
    CHECK(nightly->tag == "nightly");
    CHECK_FALSE(PickUpdate(*releases, true, "3.3.0-gabcdef0", "abcdef0123456789abcdef0123456789abcdef01"));
    CHECK_FALSE(PickUpdate({}, true, "3.3.0", kOther));
}

TEST_CASE("A channel's newest is its highest number, or a rolling build after it", "[update]") {
    // A fix to the 3.1 line came out after 3.2.0, and an old nightly before both.
    const auto releases = ParseReleases(R"([
        {"tag_name": "v3.1.1", "published_at": "2026-03-01T00:00:00Z"},
        {"tag_name": "v3.2.0", "published_at": "2026-02-01T00:00:00Z"},
        {"tag_name": "nightly", "prerelease": true, "published_at": "2026-01-15T00:00:00Z",
         "target_commitish": "abcdef0123456789abcdef0123456789abcdef01"}])");
    REQUIRE(releases);
    constexpr const char* kOther = "1111111111111111111111111111111111111111";
    for (const bool nightly : {false, true}) {
        const Release* from310 = PickUpdate(*releases, nightly, "3.1.0", kOther);
        REQUIRE(from310);
        CHECK(from310->tag == "v3.2.0");
        const Release* from311 = PickUpdate(*releases, nightly, "3.1.1", kOther);
        REQUIRE(from311);
        CHECK(from311->tag == "v3.2.0");
        // The nightly is older than the release that followed it: not offered.
        CHECK_FALSE(PickUpdate(*releases, nightly, "3.2.0", kOther));
    }
}

TEST_CASE("A zip entry lands below the install or not at all", "[update]") {
    CHECK(SafeEntryPath("WhiteoutFlakes.exe") == "WhiteoutFlakes.exe");
    CHECK(SafeEntryPath("shaders/d3d12/ps.bls") == "shaders/d3d12/ps.bls");
    CHECK(SafeEntryPath("lang\\en.ini") == "lang/en.ini");
    CHECK(SafeEntryPath("./guide//en/index.html") == "guide/en/index.html");
    CHECK(SafeEntryPath("fonts/NotoSansSC.ttf") == "fonts/NotoSansSC.ttf");

    CHECK_FALSE(SafeEntryPath(""));
    CHECK_FALSE(SafeEntryPath("/etc/passwd"));
    CHECK_FALSE(SafeEntryPath("\\Windows\\system32\\x.dll"));
    CHECK_FALSE(SafeEntryPath("C:/Windows/x.dll"));
    CHECK_FALSE(SafeEntryPath("../outside.exe"));
    CHECK_FALSE(SafeEntryPath("shaders/../../outside.exe"));
    CHECK_FALSE(SafeEntryPath("file.txt:stream"));
    CHECK_FALSE(SafeEntryPath("name."));
    CHECK_FALSE(SafeEntryPath("name "));
    CHECK_FALSE(SafeEntryPath("a\x01" "b"));
    CHECK_FALSE(SafeEntryPath("./"));
    // A device, with any extension and in any folder; a short name's alias.
    CHECK_FALSE(SafeEntryPath("NUL"));
    CHECK_FALSE(SafeEntryPath("lang/con.ini"));
    CHECK_FALSE(SafeEntryPath("COM1"));
    CHECK_FALSE(SafeEntryPath("lpt9.txt"));
    CHECK_FALSE(SafeEntryPath("CONOUT$"));
    CHECK_FALSE(SafeEntryPath("WHITEO~1.EXE"));
    CHECK_FALSE(SafeEntryPath("UPDATE~1/files/x"));
    // Names that only look like them.
    CHECK(SafeEntryPath("console.ini") == "console.ini");
    CHECK(SafeEntryPath("com10.txt") == "com10.txt");
    CHECK(SafeEntryPath("samples/null.mdx") == "samples/null.mdx");
    CHECK(SafeEntryPath("notes~.txt") == "notes~.txt");
}

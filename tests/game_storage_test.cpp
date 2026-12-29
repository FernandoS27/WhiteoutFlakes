// ============================================================================
// The per-game storage layer: path spelling, the archive rules each product
// follows, and what the builder assembles from them.
//
// These were unreachable while they lived as file-static helpers inside
// FileContentProvider — the naming logic every single read depends on had no
// direct test, only the render gates downstream of it. Splitting the class up
// is what made them testable, so this is the test that split is for.
//
// Device-free and install-free: nothing here opens a real storage.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "io/storage/casc_registry.h"
#include "io/storage/game_rules.h"
#include "io/storage/install_builds.h"
#include "io/storage/storage_paths.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <filesystem>
#include <fstream>
#include <string>

using namespace whiteout::flakes::io;
using whiteout::flakes::ProductId;

TEST_CASE("Paths are spelled the way each backend stores them", "[storage]") {
    // CASC: lowercase, backslashes, no leading separator.
    CHECK(NormalizeCascPath("Textures/Water07-0.BLP") == "textures\\water07-0.blp");
    CHECK(NormalizeCascPath("\\\\Units\\Human\\Peasant.mdx") == "units\\human\\peasant.mdx");

    // Listing form drops the CASC mod chain, so a listed path can be handed
    // straight back to a read — the source re-applies its own prefixes.
    CHECK(ToListingPath("war3.w3mod:_hd.w3mod:units\\x.mdx") == "units/x.mdx");
    CHECK(ToListingPath("/Units/X.MDX") == "units/x.mdx");

    // A directory filter compares in that same form.
    CHECK(NormalizeListingDir("Textures\\FX\\") == "textures/fx");
    CHECK(MatchesListingDir("textures/fx/a.blp", "textures/fx", false));
    CHECK(MatchesListingDir("textures/fx/sub/a.blp", "textures/fx", true));
    // Non-recursive must not reach into a subdirectory...
    CHECK_FALSE(MatchesListingDir("textures/fx/sub/a.blp", "textures/fx", false));
    // ...and a prefix that is not a whole path component is not a match.
    CHECK_FALSE(MatchesListingDir("textures/fxsub/a.blp", "textures/fx", true));
    // Empty dir means "everything".
    CHECK(MatchesListingDir("a.blp", "", false));
}

TEST_CASE("Extension alternatives are what a Reforged install needs", "[storage]") {
    // A classic model asks for .blp and a Reforged install answers with .dds;
    // .mdl and .mdx shadow each other the same way. Anything else has no
    // alternatives, and probing for some would be wasted archive lookups.
    CHECK(GetLowerExtension("Water07.BLP") == ".blp");
    CHECK(GetLowerExtension("noext").empty());
    // A storage root's colon ends a name: Diablo IV's CoreTOC sits at its root.
    CHECK(GetLowerExtension("base:CoreTOC.dat") == ".dat");
    CHECK(GetLowerExtension("war3.w3mod:units\\x.MDX") == ".mdx");
    CHECK(GetLowerExtension("units.d/noext").empty());
    CHECK(StripExtension("units/x.mdx") == "units/x");
    CHECK(StripExtension("noext") == "noext");

    auto [tex, texCount] = AltExtensionsFor(".blp");
    REQUIRE(texCount > 0);
    bool sawDds = false;
    for (whiteout::flakes::usize i = 0; i < texCount; ++i)
        sawDds = sawDds || std::string(tex[i]) == ".dds";
    CHECK(sawDds);

    auto [model, modelCount] = AltExtensionsFor(".mdx");
    REQUIRE(modelCount == 2);

    auto [none, noneCount] = AltExtensionsFor(".slk");
    CHECK(none == nullptr);
    CHECK(noneCount == 0);

    CHECK(ClassifyByExtension(".dds") == AssetKind::Texture);
    CHECK(ClassifyByExtension(".mdl") == AssetKind::Model);
    CHECK(ClassifyByExtension(".slk") == AssetKind::Other);
}

TEST_CASE("Sound extensions shadow each other like textures do", "[storage]") {
    // Warcraft III's sound tables say .flac; its Classic and Reforged tiers
    // ship .ogg, and the locale packs still hold a few .wav and .mp3. Each
    // must be tried inside a tier before the read moves on to the next tier.
    CHECK(ClassifyByExtension(".ogg") == AssetKind::Sound);
    CHECK(ClassifyByExtension(".flac") == AssetKind::Sound);
    CHECK(ClassifyByExtension(".wav") == AssetKind::Sound);
    CHECK(ClassifyByExtension(".mp3") == AssetKind::Sound);

    auto [sound, soundCount] = AltExtensionsFor(".flac");
    REQUIRE(soundCount == 4);
    bool sawOgg = false, sawBlp = false;
    for (whiteout::flakes::usize i = 0; i < soundCount; ++i) {
        sawOgg = sawOgg || std::string(sound[i]) == ".ogg";
        sawBlp = sawBlp || std::string(sound[i]) == ".blp";
    }
    CHECK(sawOgg);
    CHECK_FALSE(sawBlp);
}

TEST_CASE("Each game's archive rules are its own", "[storage]") {
    const auto wc3 = DefaultArchives(ProductId::Wc3);
    REQUIRE(wc3.size() == 3);
    // Patch first: the chain returns the first hit, so an override has to
    // precede what it overrides.
    CHECK(wc3[0] == "War3Patch.mpq");
    CHECK(wc3[2] == "war3.mpq");

    // StarCraft II and Heroes are CASC-only in every version, so an archive
    // list here would name files that have never existed.
    CHECK(DefaultArchives(ProductId::Sc2).empty());
    // Diablo III likewise: CASC only, one root, and its own name table.
    CHECK(DefaultArchives(ProductId::D3).empty());
    CHECK(DefaultArchives(ProductId::D2r).empty());
    CHECK(DefaultArchives(ProductId::D4).empty());
    CHECK(DefaultArchives(ProductId::Overwatch).empty());

    const auto wow = DefaultArchives(ProductId::Wow);
    REQUIRE_FALSE(wow.empty());
    for (const auto& n : wow)
        CHECK(n.rfind("Data/", 0) == 0);

    // Only World of Warcraft scans: the others' names are fixed, so scanning
    // would be a directory walk that can only return what is already known.
    CHECK(ScanArchives(ProductId::Wc3, "D:/nowhere") == wc3);
    CHECK(ScanArchives(ProductId::Sc2, "D:/nowhere").empty());
    CHECK(ScanArchives(ProductId::D3, "D:/nowhere").empty());
    CHECK(ScanArchives(ProductId::D2r, "D:/nowhere").empty());
    CHECK(ScanArchives(ProductId::D4, "D:/nowhere").empty());
    CHECK(ScanArchives(ProductId::Overwatch, "D:/nowhere").empty());
    // A WoW install that is not there yields nothing rather than the static
    // list — reporting archives that cannot be opened would be a lie.
    CHECK(ScanArchives(ProductId::Wow, "D:/nowhere").empty());
}

#if WHITEOUT_HAS_CASC
TEST_CASE("An unset listfile falls back to the conventional names", "[storage]") {
    namespace fs = std::filesystem;
    // The install root is the more specific drop spot, so it is probed first;
    // the exe-dir leg is deliberately not asserted here — what sits beside the
    // test binary belongs to the build tree, not to this test.
    // The release's own copy is asserted where the tree has none.
    const fs::path root = fs::temp_directory_path() / "wf_wow_listfile_probe";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "install", ec);
    const std::string install = whiteout::flakes::PathToUtf8(root / "install");

    auto touch = [&](const char* name) {
        std::ofstream(root / "install" / name) << "1;interface/icons/temp.blp\n";
    };

    // Both conventional names are found on their own...
    touch("community-listfile.csv");
    CHECK(DiscoverWowListfile(install) ==
          whiteout::flakes::PathToUtf8(root / "install" / "community-listfile.csv"));
    // ...and when both are present, `listfile.csv` wins.
    touch("listfile.csv");
    CHECK(DiscoverWowListfile(install) ==
          whiteout::flakes::PathToUtf8(root / "install" / "listfile.csv"));

    const fs::path shipped = whiteout::flakes::io::ExecutableDirectory() / "listfiles";
    if (DiscoverWowListfile({}).empty() && !fs::exists(shipped)) {
        fs::create_directories(shipped, ec);
        std::ofstream(shipped / "community-listfile.csv") << "1;interface/icons/temp.blp\n";
        CHECK(DiscoverWowListfile({}) ==
              whiteout::flakes::PathToUtf8(shipped / "community-listfile.csv"));
        CHECK(DiscoverWowListfile(install) ==
              whiteout::flakes::PathToUtf8(root / "install" / "listfile.csv"));
        fs::remove_all(shipped, ec);
    }

    fs::remove_all(root, ec);
}

TEST_CASE("An install's builds are read from its .build.info", "[storage]") {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "wf_install_builds";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "Data", ec);
    const std::string install = whiteout::flakes::PathToUtf8(root);
    CHECK(OpenableBuilds(install).empty());
    CHECK(OpenableBuilds({}).empty());

    std::ofstream(root / ".build.info", std::ios::binary)
        << "Branch!STRING:0|Active!DEC:1|Tags!STRING:0|Version!STRING:0|Product!STRING:0\r\n"
        << "us|1|Windows enUS text?|12.1.7.71586|wow\r\n"
        << "us|0|Windows|12.0.0.1|wowt\r\n"
        << "us|1|Windows|12.2.0.71601|wowxptr\r\n"
        << "eu|1|Windows|12.1.7.1|wow\r\n"
        << "us|1|Windows|1.15.9.71313|wow_classic_era\r\n"
        << "us|1|Windows|1.0|\r\n";
    CHECK(ReadBuildInfo(install).size() == 6);
    // Those that can be opened, each once: the same for the Data folder.
    for (const std::string& at : {install, whiteout::flakes::PathToUtf8(root / "Data")}) {
        const std::vector<InstallBuild> builds = OpenableBuilds(at);
        REQUIRE(builds.size() == 3);
        CHECK(builds[0].product == "wow");
        CHECK(builds[0].version == "12.1.7.71586");
        CHECK(builds[1].product == "wowxptr");
        CHECK(builds[2].product == "wow_classic_era");
    }
    CHECK(BuildName("wowxptr") == "XPTR");
    CHECK(BuildName("w3t") == "PTR");
    CHECK(BuildName("wow_classic_era") == "Classic Era");
    CHECK(BuildName("wowz") == "wowz");
    fs::remove_all(root, ec);
}

TEST_CASE("Only a wow-product .build.info makes a root a WoW install", "[storage]") {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "wf_wow_root_probe";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "install" / "Data", ec);
    const std::string install = whiteout::flakes::PathToUtf8(root / "install");

    auto writeInfo = [&](const char* product) {
        std::ofstream(root / "install" / ".build.info")
            << "Branch!STRING:0|Active!DEC:1|Version!STRING:0|Product!STRING:0\n"
            << "us|1|11.0.0.99999|" << product << "\n";
    };

    // No .build.info at all: not a WoW root, whatever the folder is called.
    CHECK(WowInstallRoot(install).empty());

    // The wow family matches — retail and classic alike — and the answer is
    // the directory holding the build info, whether the caller handed that
    // directory or its Data/ subdirectory.
    writeInfo("wow");
    CHECK(WowInstallRoot(install) == install);
    CHECK(WowInstallRoot(whiteout::flakes::PathToUtf8(root / "install" / "Data")) == install);
    writeInfo("wow_classic");
    CHECK(WowInstallRoot(install) == install);

    // Another product's build info is decisive: no listfile probing for a
    // Warcraft III root, however WoW-shaped its directory happens to look.
    writeInfo("w3");
    CHECK(WowInstallRoot(install).empty());

    fs::remove_all(root, ec);
}
#endif // WHITEOUT_HAS_CASC

TEST_CASE("A storage built from nothing misses cleanly", "[storage]") {
    // The unconfigured case has to be a well-formed empty storage, not a null
    // one: an unconfigured provider still answers reads, it just answers "no".
    auto storage = StorageBuilder(ProductId::Wc3).Build();
    REQUIRE(storage != nullptr);
    CHECK(storage->Game() == ProductId::Wc3);
    CHECK_FALSE(storage->HasCasc());
    CHECK_FALSE(storage->HasArchives());
    CHECK_FALSE(storage->HasListfile());
    CHECK(storage->CascRoots().empty());

    SourceRead hit;
    CHECK_FALSE(storage->Read("units/human/peasant.mdx", whiteout::flakes::Wc3ArtTier::Classic, hit));
    CHECK_FALSE(storage->ReadById(21, hit));
    CHECK(hit.data.empty());
}

TEST_CASE("Roots and archives that are not there are skipped, not fatal", "[storage]") {
    // Every product is offered paths that may not exist — StarCraft II names
    // two installs of which one is usually absent, and WoW's archive set
    // varies by expansion. A miss at build time must leave a usable storage.
    auto storage = StorageBuilder(ProductId::Sc2)
                       .Casc("D:/nowhere/starcraft")
                       .Casc("D:/nowhere/heroes")
                       .Archives("D:/nowhere", {"absent.mpq"})
                       .Build();
    REQUIRE(storage != nullptr);
    CHECK_FALSE(storage->HasCasc());
    CHECK_FALSE(storage->HasArchives());

    SourceRead hit;
    CHECK_FALSE(storage->Read("assets/units/marine/marine.m3", whiteout::flakes::Wc3ArtTier::Classic, hit));
}

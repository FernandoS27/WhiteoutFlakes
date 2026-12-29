// ============================================================================
// Per-game IO overrides in the viewer's settings ini.
//
// The Settings window grew a game picker, so the single `[IO]` section became
// one section per product. Two things can break silently and neither shows up
// in a render gate: a save for one game overwriting another's, and Warcraft
// III's section moving (which would drop every existing user's install-path
// override on upgrade).
//
// Device-free — this is file parsing — so it is a G0 test. Every case
// redirects the ini into the build tree first: the real location is a shared
// per-user config directory on Linux and macOS, and a test has no business
// rewriting the developer's settings.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "app/orbit_camera_input.h"
#include "app/viewer_tuning.h"
#include "edit/edit_defaults.h"
#include "imgui_saved_sizes.h"
#include "imgui_window_chrome.h"
#include "ini_file.h"
#include "io/file_content_provider.h"
#include "settings_ini.h"
#include "storage_explorer_ini.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using whiteout::flakes::IoPathOverrides;
using whiteout::flakes::LoadIoPathOverrides;
using whiteout::flakes::LoadIoProduct;
using whiteout::flakes::ProductId;
using whiteout::flakes::SaveIoPathOverrides;
using whiteout::flakes::SaveIoProduct;

namespace {

// Fresh file per case, so one case's writes cannot satisfy another's reads.
struct ScopedIni {
    explicit ScopedIni(const char* name) {
        path = whiteout::flakes::io::ExecutableDirectory() / name;
        std::error_code ec;
        std::filesystem::remove(path, ec);
        whiteout::flakes::SetSettingsIniPathOverride(path);
    }
    ~ScopedIni() {
        whiteout::flakes::SetSettingsIniPathOverride({});
    }
    std::filesystem::path path;
};

// Distinct, recognisable state per product so a cross-write is visible rather
// than merely wrong.
IoPathOverrides Sample(const std::string& tag) {
    IoPathOverrides o;
    o.installPath = "D:/games/" + tag;
    o.ignoreCasc = (tag == "wow");
    o.ptrBuild = true;
    o.ignoreMpq = (tag == "sc2");
    o.mpqListSet = true;
    o.mpqList = {tag + "-a.mpq", tag + "-b.mpq"};
    o.listfilePath = "D:/lists/" + tag + ".csv";
    o.hotsInstallPath = "D:/games/" + tag + "-hots";
    return o;
}

} // namespace

TEST_CASE("Each game's IO overrides round-trip independently", "[settings]") {
    ScopedIni ini("test_io_pergame.ini");
    SaveIoPathOverrides(ProductId::Wc3, Sample("wc3"));
    SaveIoPathOverrides(ProductId::Wow, Sample("wow"));
    SaveIoPathOverrides(ProductId::Sc2, Sample("sc2"));

    // Written last-to-first would still pass if they shared a section, so read
    // all three back after all three writes.
    const auto wc3 = LoadIoPathOverrides(ProductId::Wc3);
    const auto wow = LoadIoPathOverrides(ProductId::Wow);
    const auto sc2 = LoadIoPathOverrides(ProductId::Sc2);

    CHECK(wc3.installPath == "D:/games/wc3");
    CHECK(wow.installPath == "D:/games/wow");
    CHECK(sc2.installPath == "D:/games/sc2");

    CHECK_FALSE(wc3.ignoreCasc);
    CHECK(wow.ignoreCasc);
    CHECK(sc2.ignoreMpq);

    REQUIRE(wc3.mpqList.size() == 2);
    CHECK(wc3.mpqList[0] == "wc3-a.mpq");
    REQUIRE(wow.mpqList.size() == 2);
    CHECK(wow.mpqList[1] == "wow-b.mpq");

    // Single-product settings are written only for the product that reads
    // them — a listfile key under [IO.Sc2] would be a setting nothing consults.
    CHECK(wow.listfilePath == "D:/lists/wow.csv");
    CHECK(wc3.listfilePath.empty());
    CHECK(sc2.listfilePath.empty());
    CHECK(sc2.hotsInstallPath == "D:/games/sc2-hots");
    CHECK(wc3.hotsInstallPath.empty());
    CHECK(wow.hotsInstallPath.empty());
    CHECK(wc3.ptrBuild);
    CHECK_FALSE(wow.ptrBuild);
    CHECK_FALSE(sc2.ptrBuild);

    // The no-argument overloads still mean Warcraft III: every pre-existing
    // caller (the Max plugin, the viewer's startup path) is written that way.
    CHECK(LoadIoPathOverrides().installPath == wc3.installPath);
}

TEST_CASE("A path from the command line stands over the saved one and is never saved", "[settings]") {
    using namespace whiteout::flakes;
    const ScopedIni ini("settings_ini_test_session.ini");
    IoPathOverrides saved = Sample("wow");
    for (const std::string& listfile : {std::string{}, std::string{"D:/lists/saved.csv"}}) {
        INFO("saved listfile '" << listfile << "'");
        saved.listfilePath = listfile;
        saved.tactKeyPath = "D:/lists/saved.txt";
        SaveIoPathOverrides(ProductId::Wow, saved);
        SetSessionIoPaths({"D:/run/now.csv", ""});

        IoPathOverrides now = IoPathsInEffect(ProductId::Wow);
        CHECK(now.listfilePath == "D:/run/now.csv");
        CHECK(now.tactKeyPath == saved.tactKeyPath);
        CHECK(IoPathsInEffect(ProductId::Sc2).listfilePath.empty());
        io::FileContentProvider provider;
        ApplyIoPathOverrides(provider, ProductId::Wow);
        CHECK(provider.ListfilePath() == "D:/run/now.csv");
        CHECK(provider.TactKeyPath() == saved.tactKeyPath);

        // The page saves the rows it shows: another one changed keeps the file's path.
        now.ignoreCasc = !now.ignoreCasc;
        SaveIoPathOverrides(ProductId::Wow, now);
        CHECK(LoadIoPathOverrides(ProductId::Wow).listfilePath == listfile);
        CHECK(LoadIoPathOverrides(ProductId::Wow).ignoreCasc == now.ignoreCasc);
        now.listfilePath = "D:/lists/typed.csv";
        SaveIoPathOverrides(ProductId::Wow, now);
        CHECK(LoadIoPathOverrides(ProductId::Wow).listfilePath == "D:/lists/typed.csv");
        SetSessionIoPaths({});
    }
}

TEST_CASE("Overwatch has a listfile of its own", "[settings]") {
    using namespace whiteout::flakes;
    const ScopedIni ini("settings_ini_test_ow_listfile.ini");
    IoPathOverrides saved;
    saved.listfilePath = "D:/lists/ow.csv";
    SaveIoPathOverrides(ProductId::Overwatch, saved);
    CHECK(LoadIoPathOverrides(ProductId::Overwatch).listfilePath == saved.listfilePath);
    CHECK(LoadIoPathOverrides(ProductId::Wow).listfilePath.empty());

    SetSessionIoPaths({"D:/run/wow.csv", "", "D:/run/ow.csv"});
    const IoPathOverrides now = IoPathsInEffect(ProductId::Overwatch);
    CHECK(now.listfilePath == "D:/run/ow.csv");
    CHECK(IoPathsInEffect(ProductId::Wow).listfilePath == "D:/run/wow.csv");
    SaveIoPathOverrides(ProductId::Overwatch, now);
    CHECK(LoadIoPathOverrides(ProductId::Overwatch).listfilePath == saved.listfilePath);
    SetSessionIoPaths({});
}

TEST_CASE("Warcraft III keeps the bare [IO] section", "[settings]") {
    ScopedIni ini("test_io_legacy.ini");
    // Not a style point: an ini written before the settings grew a game picker
    // has `[IO] InstallPath=...`, and moving WC3 to `[IO.Wc3]` would silently
    // discard it on the next launch.
    IoPathOverrides o;
    o.installPath = "D:/games/legacy";
    SaveIoPathOverrides(o);

    std::ifstream f(ini.path);
    REQUIRE(f);
    std::string line, section;
    bool found = false;
    while (std::getline(f, line)) {
        if (!line.empty() && line.front() == '[')
            section = line;
        if (line.rfind("InstallPath=D:/games/legacy", 0) == 0) {
            CHECK(section == "[IO]");
            found = true;
        }
    }
    CHECK(found);
}

TEST_CASE("The selected game persists", "[settings]") {
    ScopedIni ini("test_io_product.ini");
    // Unset is Warcraft III — a fresh install must not come up on a game the
    // user never picked.
    CHECK(LoadIoProduct() == ProductId::Wc3);
    SaveIoProduct(ProductId::Sc2);
    CHECK(LoadIoProduct() == ProductId::Sc2);
    SaveIoProduct(ProductId::Wow);
    CHECK(LoadIoProduct() == ProductId::Wow);
}

TEST_CASE("The editor's no-material colour persists, and is never white when unset", "[settings]") {
    ScopedIni ini("test_no_material_colour.ini");
    const whiteout::Vector3f unset = whiteout::flakes::LoadNoMaterialColor();
    CHECK(!(unset.x == 1.0f && unset.y == 1.0f && unset.z == 1.0f));
    whiteout::flakes::SaveNoMaterialColor({0.25f, 0.5f, 0.75f});
    const whiteout::Vector3f saved = whiteout::flakes::LoadNoMaterialColor();
    CHECK(saved.x == 0.25f);
    CHECK(saved.y == 0.5f);
    CHECK(saved.z == 0.75f);
}

// ============================================================================
// Where the Storage Explorer was left.
//
// One section, and two things that would break quietly: writing it
// dropping the IO sections beside it (they share one file), and a key the
// panel reads as "not recorded" being written as a value that means something
// else. `BrowseTypes=0` is the second kind - restored literally it is a panel
// browsing for no file type at all, which looks exactly like an empty storage.
// ============================================================================

namespace {

using whiteout::flakes::io::BrowseType;
using whiteout::flakes::tools::ExplorerState;
using whiteout::flakes::tools::ExplorerView;

ExplorerState SampleState() {
    ExplorerState st;
    st.view = ExplorerView::Grid;
    st.game = ProductId::Sc2;
    st.browseTypes = BrowseType::M3;
    // A real display path: backslashes and spaces, both of which an ini value
    // has to carry verbatim.
    st.folder = "campaigns\\liberty.sc2campaign\\base.sc2assets\\assets\\doodads";
    st.filter = "marine, -death";
    st.selected = "assets\\units\\terran\\marine\\marine.m3";
    st.iconSize = 96.0f;
    st.treeSplit = 412.0f;
    return st;
}

} // namespace

TEST_CASE("The Storage Explorer comes back where it was left", "[settings]") {
    ScopedIni ini("test_explorer.ini");

    // Nothing written yet: the defaults, not an empty panel.
    const ExplorerState fresh = whiteout::flakes::LoadStorageExplorerState();
    CHECK(fresh.view == ExplorerView::Tree);
    CHECK(fresh.game == ProductId::Neutral);
    CHECK(fresh.browseTypes == BrowseType::None);
    CHECK(fresh.folder.empty());
    CHECK(fresh.iconSize > 0.0f);
    CHECK(fresh.treeSplit > 0.0f);

    const ExplorerState saved = SampleState();
    whiteout::flakes::SaveStorageExplorerState(saved);
    const ExplorerState back = whiteout::flakes::LoadStorageExplorerState();

    CHECK(back.view == saved.view);
    CHECK(back.game == saved.game);
    CHECK(back.heroes == saved.heroes);
    CHECK(back.browseTypes == saved.browseTypes);
    CHECK(back.folder == saved.folder);
    CHECK(back.filter == saved.filter);
    CHECK(back.selected == saved.selected);
    CHECK(back.iconSize == saved.iconSize);
    CHECK(back.treeSplit == saved.treeSplit);

    // The key is what a host polls instead of rewriting the file. It has to
    // move when the state does and hold still when it doesn't - including
    // across the save/load, or every restored session would write once for
    // nothing.
    CHECK(whiteout::flakes::ExplorerStateKey(back) ==
          whiteout::flakes::ExplorerStateKey(saved));
    ExplorerState moved = saved;
    moved.folder += "\\props";
    CHECK(whiteout::flakes::ExplorerStateKey(moved) !=
          whiteout::flakes::ExplorerStateKey(saved));
    // Sub-pixel drags must not: the file stores whole pixels, so a key that
    // moved for one would rewrite the whole settings file for a mouse tremor.
    ExplorerState nudged = saved;
    nudged.treeSplit += 0.4f;
    CHECK(whiteout::flakes::ExplorerStateKey(nudged) ==
          whiteout::flakes::ExplorerStateKey(saved));
}

TEST_CASE("The Storage Explorer's looks, favourites and recent files come back", "[settings]") {
    using Mark = whiteout::flakes::tools::ExplorerMark;
    ScopedIni ini("test_explorer_marks.ini");
    const ExplorerState fresh = whiteout::flakes::LoadStorageExplorerState();
    CHECK(fresh.raw.empty());
    CHECK_FALSE(fresh.placeholders);
    CHECK(fresh.favourites.empty());

    ExplorerState st = SampleState();
    st.raw = {{ProductId::Sc2, true}, {ProductId::D4, false}};
    st.placeholders = true;
    st.builds = {{{ProductId::Wow, false}, "wow"},
                 {{ProductId::Wow, false}, "wow_classic_era"},
                 {{ProductId::Wc3, false}, "w3t"}};
    st.favourites = {{{ProductId::Sc2, false}, Mark::Kind::SmartFolder, "units\\zerg"},
                     {{ProductId::Wow, false}, Mark::Kind::RawFolder, "world\\a|b=c"},
                     {{ProductId::Sc2, true}, Mark::Kind::File, "mods\\x\\a.m3"}};
    st.recent = {{{ProductId::D4, false}, Mark::Kind::File, "base\\meta\\Actor\\x.acr"},
                 {{ProductId::Overwatch, false}, Mark::Kind::File, "heroes\\a:b", 0xFEDCBA9876543210u},
                 {{ProductId::Wow, false}, Mark::Kind::File, "creature\\x.m2", 1}};
    whiteout::flakes::SaveStorageExplorerState(st);
    const ExplorerState back = whiteout::flakes::LoadStorageExplorerState();
    CHECK(back.raw == st.raw);
    CHECK(back.placeholders);
    CHECK(back.builds == st.builds);
    CHECK(back.favourites == st.favourites);
    CHECK(back.recent == st.recent);
    CHECK(whiteout::flakes::ExplorerStateKey(back) == whiteout::flakes::ExplorerStateKey(st));

    // A shorter list leaves none of the longer one's lines.
    ExplorerState fewer = st;
    fewer.favourites.resize(1);
    CHECK(whiteout::flakes::ExplorerStateKey(fewer) != whiteout::flakes::ExplorerStateKey(st));
    whiteout::flakes::SaveStorageExplorerState(fewer);
    CHECK(whiteout::flakes::LoadStorageExplorerState().favourites == fewer.favourites);
}

TEST_CASE("A favourite is its file, whatever the file is called", "[settings]") {
    using Mark = whiteout::flakes::tools::ExplorerMark;
    const whiteout::flakes::tools::BrowseTarget ow{ProductId::Overwatch, false};
    const Mark unnamed{ow, Mark::Kind::File, "Unnamed\\0A1", 0xA1};
    CHECK(unnamed.Same({ow, Mark::Kind::File, "heroes\\ana", 0xA1}));
    CHECK_FALSE(unnamed.Same({ow, Mark::Kind::File, "Unnamed\\0A1", 0xA2}));
    CHECK_FALSE(unnamed.Same({{ProductId::Wow, false}, Mark::Kind::File, "Unnamed\\0A1", 0xA1}));
    // One kept without an id, and the files of the games that have none.
    CHECK(unnamed.Same({ow, Mark::Kind::File, "Unnamed\\0A1"}));
    CHECK_FALSE(unnamed.Same({ow, Mark::Kind::File, "heroes\\ana"}));
}

TEST_CASE("Heroes of the Storm survives the round trip as its own target", "[settings]") {
    ScopedIni ini("test_explorer_hots.ini");

    // Heroes is not a ProductId - it shares Sc2 with StarCraft II because it
    // shares a render profile - so "which game was the panel on" is the pair,
    // and a file that recorded only the product brings a Heroes session back
    // on StarCraft II.
    ExplorerState st = SampleState();
    st.heroes = true;
    st.folder = R"(mods\heroes.stormmod\base.stormassets\assets\units\heroes)";
    whiteout::flakes::SaveStorageExplorerState(st);

    const ExplorerState back = whiteout::flakes::LoadStorageExplorerState();
    CHECK(back.game == ProductId::Sc2);
    CHECK(back.heroes);
    CHECK(back.folder == st.folder);

    // The two targets are different states, so a host polling the key writes
    // when the user switches between them.
    ExplorerState sc2 = st;
    sc2.heroes = false;
    CHECK(whiteout::flakes::ExplorerStateKey(sc2) != whiteout::flakes::ExplorerStateKey(st));

    // And StarCraft II still round-trips as itself.
    whiteout::flakes::SaveStorageExplorerState(sc2);
    const ExplorerState backSc2 = whiteout::flakes::LoadStorageExplorerState();
    CHECK(backSc2.game == ProductId::Sc2);
    CHECK_FALSE(backSc2.heroes);
}

TEST_CASE("Saving the explorer section keeps the IO sections beside it", "[settings]") {
    ScopedIni ini("test_explorer_coexist.ini");

    IoPathOverrides wow;
    wow.installPath = "D:\\Games\\World of Warcraft";
    wow.listfilePath = "C:\\lists\\community.csv";
    SaveIoPathOverrides(ProductId::Wow, wow);
    SaveIoProduct(ProductId::Wow);

    whiteout::flakes::SaveStorageExplorerState(SampleState());

    // Both halves of the file survive the other's write.
    const IoPathOverrides backWow = LoadIoPathOverrides(ProductId::Wow);
    CHECK(backWow.installPath == wow.installPath);
    CHECK(backWow.listfilePath == wow.listfilePath);
    CHECK(LoadIoProduct() == ProductId::Wow);
    CHECK(whiteout::flakes::LoadStorageExplorerState().game == ProductId::Sc2);

    // And the reverse order: the IO write must not drop the explorer section.
    SaveIoPathOverrides(ProductId::Wow, wow);
    CHECK(whiteout::flakes::LoadStorageExplorerState().folder == SampleState().folder);
}

TEST_CASE("An unrecorded browse-type mask restores the game's own default", "[settings]") {
    ScopedIni ini("test_explorer_types.ini");

    // What a panel that never had its checkboxes touched writes, and what a
    // hand-trimmed ini leaves behind. Restored literally it would be a panel
    // browsing for nothing, which reads as an empty storage.
    ExplorerState st = SampleState();
    st.browseTypes = BrowseType::None;
    whiteout::flakes::SaveStorageExplorerState(st);
    CHECK(whiteout::flakes::LoadStorageExplorerState().browseTypes == BrowseType::None);

    // The rest of the section still round-trips around it.
    CHECK(whiteout::flakes::LoadStorageExplorerState().folder == st.folder);
}

TEST_CASE("The editor's options come back as they were left", "[settings]") {
    namespace edit = whiteout::flakes::edit;
    ScopedIni ini("test_edit_defaults.ini");
    edit::EditDefaults saved;
    saved.gizmo.space = edit::TransformSpace::View;
    saved.gizmo.snapRotate = true;
    saved.gizmo.translateStep = 2.5f;
    saved.nodes.showLabels = true;
    saved.nodes.depth = edit::SkeletonDepth::Always;
    saved.timeline.scale = edit::TimeScale::Fps60;
    saved.timeline.snapStep = 1.0f / 30.0f;
    saved.brush.radiusPixels = 64.0f;
    saved.uv.packResolution = 1024;
    saved.uv.backdrop = edit::UvBackdrop::Checker;
    saved.physics.filter = edit::kPickJoints;
    saved.physics.listView = edit::PhysicsListView::Flat;
    saved.physics.listBones = true;
    saved.physics.listLive = true;
    saved.physics.bodyKind = whiteout::models::wem::PhysicsShapeKind::ConvexHull;
    saved.physics.jointKind = whiteout::models::wem::JointKind::Revolute;
    saved.physics.symmetric = true;
    saved.physics.placing = edit::PhysicsPlacing::Free;
    saved.physics.test.start = edit::PhysicsTestOptions::Start::DeathClip;
    saved.physics.test.drop = 25.0f;
    saved.physics.test.speed = 0.5f;
    saved.physics.test.floor = false;
    saved.physics.forceKind = whiteout::models::wem::ForceKind::Directional;
    saved.physics.forceVolume = whiteout::models::wem::ForceVolume::Cone;
    saved.physics.test.wind = true;
    saved.physics.test.windHeading = -45.0f;
    saved.physics.test.windStrength = 1.5f;
    saved.physics.test.windChannel = 6;
    saved.physics.test.blastAtStart = true;
    saved.physics.test.blastRadius = 2.5f;
    saved.physics.test.blastChannel = 3;
    saved.soft.falloff = edit::SoftFalloff::Custom;
    saved.soft.pinch = -1.5f;
    saved.soft.distance = edit::SoftDistance::Edges;
    saved.soft.acrossMeshes = true;
    saved.soft.backfacing = false;
    saved.soft.on = true;
    saved.soft.radius = 12.0f;
    saved.snap = {.on = true, .to = edit::SnapFeature::Surface, .weld = true};
    saved.boneReduce = {.quality = 3, .capped = true, .keep = 40};
    saved.skinAmounts = {.smooth = 0.25f, .smoothPasses = 3, .soften = 0.5f, .prune = 0.05f, .limit = 2, .scale = 1.5f};
    saved.uv.stretchThreshold = 2.25f;
    edit::SaveEditDefaults(saved);

    const edit::EditDefaults loaded = edit::LoadEditDefaults();
    CHECK(loaded.gizmo.space == edit::TransformSpace::View);
    CHECK(loaded.gizmo.snapRotate);
    CHECK(loaded.gizmo.translateStep == 2.5f);
    CHECK(loaded.nodes.showLabels);
    CHECK(loaded.nodes.depth == edit::SkeletonDepth::Always);
    CHECK(loaded.timeline.scale == edit::TimeScale::Fps60);
    // Six places, so a 30 fps frame is still one frame.
    CHECK(std::abs(loaded.timeline.snapStep - 1.0f / 30.0f) < 1e-6f);
    CHECK(loaded.brush.radiusPixels == 64.0f);
    CHECK(loaded.uv.packResolution == 1024);
    CHECK(loaded.uv.backdrop == edit::UvBackdrop::Checker);
    CHECK(loaded.physics.filter == edit::kPickJoints);
    CHECK(loaded.physics.listView == edit::PhysicsListView::Flat);
    CHECK(loaded.physics.listBones);
    CHECK(loaded.physics.listLive);
    CHECK(loaded.physics.bodyKind == whiteout::models::wem::PhysicsShapeKind::ConvexHull);
    CHECK(loaded.physics.jointKind == whiteout::models::wem::JointKind::Revolute);
    CHECK(loaded.physics.symmetric);
    CHECK(loaded.physics.placing == edit::PhysicsPlacing::Free);
    CHECK(loaded.physics.test.start == edit::PhysicsTestOptions::Start::DeathClip);
    CHECK(loaded.physics.test.drop == 25.0f);
    CHECK(loaded.physics.test.speed == 0.5f);
    CHECK_FALSE(loaded.physics.test.floor);
    CHECK(loaded.physics.forceKind == whiteout::models::wem::ForceKind::Directional);
    CHECK(loaded.physics.forceVolume == whiteout::models::wem::ForceVolume::Cone);
    CHECK(loaded.physics.test.wind);
    CHECK(loaded.physics.test.windHeading == -45.0f);
    CHECK(loaded.physics.test.windStrength == 1.5f);
    CHECK(loaded.physics.test.windChannel == 6u);
    CHECK(loaded.physics.test.blastAtStart);
    CHECK(loaded.physics.test.blastRadius == 2.5f);
    CHECK(loaded.physics.test.blastChannel == 3u);
    CHECK(loaded.soft.falloff == edit::SoftFalloff::Custom);
    CHECK(loaded.soft.pinch == -1.5f);
    CHECK(loaded.soft.distance == edit::SoftDistance::Edges);
    CHECK(loaded.soft.acrossMeshes);
    CHECK_FALSE(loaded.soft.backfacing);
    // Whether it is on, and its reach, are the document's.
    CHECK_FALSE(loaded.soft.on);
    CHECK(loaded.soft.radius == 0.0f);
    CHECK(loaded.snap.to == edit::SnapFeature::Surface);
    CHECK(loaded.snap.weld);
    CHECK_FALSE(loaded.snap.on);
    CHECK(loaded.boneReduce.quality == 3);
    CHECK(loaded.boneReduce.capped);
    CHECK(loaded.boneReduce.keep == 40);
    CHECK(loaded.skinAmounts.smooth == 0.25f);
    CHECK(loaded.skinAmounts.smoothPasses == 3u);
    CHECK(loaded.skinAmounts.soften == 0.5f);
    CHECK(loaded.skinAmounts.prune == 0.05f);
    CHECK(loaded.skinAmounts.limit == 2u);
    CHECK(loaded.skinAmounts.scale == 1.5f);
    CHECK(loaded.uv.stretchThreshold == 2.25f);
}

TEST_CASE("An editor option past its end keeps the built-in one", "[settings]") {
    namespace edit = whiteout::flakes::edit;
    ScopedIni ini("test_edit_defaults_bad.ini");
    {
        std::ofstream f(ini.path);
        f << "[Edit]\nTransformSpace=9\nChainLength=0\nWeightOpacity=4\nGhostPoses=-1\nPhysicsPickFilter=0\n"
             "PhysicsListView=7\nPhysicsBodyKind=6\nPhysicsJointKind=8\nSoftFalloff=9\nSoftBubble=40\nMeshSnapTo=5\n"
             "SkinSmooth=0\nSkinSmoothPasses=99\nSkinPrune=3\nSkinLimit=0\nUvStretchOver=0\n";
    }
    const edit::EditDefaults loaded = edit::LoadEditDefaults();
    CHECK(loaded.gizmo.space == edit::TransformSpace::World);
    CHECK(loaded.gizmo.chainLength >= 1);
    CHECK(loaded.skinView.opacity == 1.0f);
    CHECK(loaded.nodes.ghostPoses == 0);
    CHECK(loaded.physics.filter == edit::kPickEverything);
    CHECK(loaded.physics.listView == edit::PhysicsListView::Ragdoll);
    // A joint kind's `Count` is By role, so only past it is bad.
    CHECK(loaded.physics.bodyKind == whiteout::models::wem::PhysicsShapeKind::Capsule);
    CHECK(loaded.physics.jointKind == whiteout::models::wem::JointKind::Count);
    CHECK(loaded.soft.falloff == edit::SoftFalloff::Smooth);
    CHECK(loaded.soft.bubble == edit::kSoftShapeLimit);
    CHECK(loaded.snap.to == edit::SnapFeature::Vertex);
    // A weight tool's amount never so small it does nothing, nor past its end.
    CHECK(loaded.skinAmounts.smooth == 0.05f);
    CHECK(loaded.skinAmounts.smoothPasses == edit::SkinAmounts{}.smoothPasses);
    CHECK(loaded.skinAmounts.prune == 0.5f);
    CHECK(loaded.skinAmounts.limit >= 1u);
    CHECK(loaded.uv.stretchThreshold == 1.05f);
}

TEST_CASE("Solid bones start on, whatever the key they had before saved", "[settings]") {
    namespace edit = whiteout::flakes::edit;
    ScopedIni ini("test_edit_defaults_solid.ini");
    {
        std::ofstream f(ini.path);
        f << "[Edit]\nSolidBones=0\n";
    }
    CHECK(edit::LoadEditDefaults().nodes.solidBones);
    edit::EditDefaults off;
    off.nodes.solidBones = false;
    edit::SaveEditDefaults(off);
    CHECK_FALSE(edit::LoadEditDefaults().nodes.solidBones);
}

TEST_CASE("The view cube's switch persists beside the editor's options", "[settings]") {
    ScopedIni ini("test_view_cube.ini");
    CHECK(whiteout::flakes::LoadShowViewCube());
    whiteout::flakes::SaveShowViewCube(false);
    CHECK_FALSE(whiteout::flakes::LoadShowViewCube());
    // Saving the editor options rewrites the file around it.
    whiteout::flakes::edit::SaveEditDefaults({});
    CHECK_FALSE(whiteout::flakes::LoadShowViewCube());
}

TEST_CASE("The camera's sensitivity persists, starts at 1 and stays in its range", "[settings]") {
    using whiteout::flakes::CameraSpeeds;
    namespace tuning = whiteout::flakes::tuning;
    ScopedIni ini("test_camera_speeds.ini");
    CHECK(whiteout::flakes::LoadCameraSpeeds() == CameraSpeeds{});
    const CameraSpeeds set{.orbit = 0.5f, .pan = 2.0f, .zoom = 0.25f, .fly = 3.0f};
    whiteout::flakes::SaveCameraSpeeds(set);
    CHECK(whiteout::flakes::LoadCameraSpeeds() == set);
    // A hand-edited file: out of range is clamped, garbage is the default.
    {
        std::ofstream out(ini.path, std::ios::trunc);
        out << "[Input]\nCameraOrbit=1000\nCameraPan=0\nCameraZoom=fast\nCameraFly=nan\n";
    }
    const CameraSpeeds read = whiteout::flakes::LoadCameraSpeeds();
    CHECK(read.orbit == tuning::kCameraSpeedMax);
    CHECK(read.pan == tuning::kCameraSpeedMin);
    CHECK(read.zoom == 1.0f);
    CHECK(read.fly == 1.0f);
}

TEST_CASE("The interface's theme persists and starts unset", "[settings]") {
    ScopedIni ini("test_interface_theme.ini");
    CHECK(whiteout::flakes::LoadInterfaceThemeKey().empty());
    whiteout::flakes::SaveInterfaceThemeKey("light");
    CHECK(whiteout::flakes::LoadInterfaceThemeKey() == "light");
    // And the colour theme's key beside it is not its to touch.
    whiteout::flakes::SaveColorThemeKey("canyon");
    whiteout::flakes::SaveInterfaceThemeKey("carbon");
    CHECK(whiteout::flakes::LoadInterfaceThemeKey() == "carbon");
    CHECK(whiteout::flakes::LoadColorThemeKey() == "canyon");
}

TEST_CASE("The editor's layout comes back as it was arranged", "[settings]") {
    using whiteout::flakes::UiLayoutSettings;
    ScopedIni ini("test_ui_layout.ini");
    CHECK(whiteout::flakes::LoadUiLayout().panels.empty());

    UiLayoutSettings layout;
    layout.rail = {"workshop", "nodes", "mesh"};
    layout.panels.push_back({"nodes", 480.0f, false, 0.0f, 0.0f, 0.0f, 0.0f});
    // A window dragged past the screen's left edge keeps its sign.
    layout.panels.push_back({"workshop", 440.0f, true, -120.0f, 64.0f, 420.0f, 600.0f});
    layout.scale = 1.5f;
    whiteout::flakes::SaveUiLayout(layout);
    whiteout::flakes::SaveShowViewCube(false);

    const UiLayoutSettings loaded = whiteout::flakes::LoadUiLayout();
    CHECK(loaded.rail == layout.rail);
    CHECK(loaded.scale == 1.5f);
    REQUIRE(loaded.panels.size() == 2);
    for (const UiLayoutSettings::Panel& panel : loaded.panels) {
        if (panel.workspace == "nodes") {
            CHECK(panel.width == 480.0f);
            CHECK_FALSE(panel.floating);
        } else {
            CHECK(panel.workspace == "workshop");
            CHECK(panel.floating);
            CHECK(panel.x == -120.0f);
            CHECK(panel.y == 64.0f);
            CHECK(panel.w == 420.0f);
            CHECK(panel.h == 600.0f);
        }
    }

    // A panel back at its default leaves no line behind.
    layout.panels.pop_back();
    whiteout::flakes::SaveUiLayout(layout);
    CHECK(whiteout::flakes::LoadUiLayout().panels.size() == 1);
    CHECK_FALSE(whiteout::flakes::LoadShowViewCube());
}

TEST_CASE("The window layout is kept in the settings file, through every other save", "[settings]") {
    ScopedIni ini("test_imgui_layout.ini");
    CHECK(whiteout::flakes::LoadImGuiLayout().empty());

    const std::string layout = "[Window][Settings###settings]\nPos=60,60\nSize=500,400\nCollapsed=0\n\n"
                               "[Table][0x1A2B3C4D,3]\nRefScale=13\nColumn 0  Width=120 Sort=0v\n\n";
    whiteout::flakes::SaveImGuiLayout(layout);
    // Settings saved after it load the file and write it back whole.
    whiteout::flakes::SaveShowViewCube(false);
    whiteout::flakes::UiLayoutSettings arranged;
    arranged.rail = {"nodes", "mesh"};
    whiteout::flakes::SaveUiLayout(arranged);

    CHECK(whiteout::flakes::LoadImGuiLayout() == "[Window][Settings###settings]\nPos=60,60\nSize=500,400\nCollapsed=0\n\n"
                                                 "[Table][0x1A2B3C4D,3]\nRefScale=13\nColumn 0  Width=120 Sort=0v\n");
    CHECK(whiteout::flakes::LoadUiLayout().rail == arranged.rail);
    CHECK_FALSE(whiteout::flakes::LoadShowViewCube());
    // ImGui's sections are its own: none of their lines is read as a setting,
    // and they follow ours.
    whiteout::flakes::ini::IniMap map;
    map.Load(ini.path);
    for (const auto& [key, value] : map.values)
        CHECK(key.find("][") == std::string::npos);
    std::ifstream in(ini.path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(text.find("[Layout]") < text.find("[Window]"));
}

TEST_CASE("An imgui.ini an older build left is taken in once", "[settings]") {
    // A folder of its own: the old file sits beside the settings file.
    const std::filesystem::path dir = whiteout::flakes::io::ExecutableDirectory() / "test_imgui_legacy";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path legacy = dir / "imgui.ini";
    {
        std::ofstream out(legacy, std::ios::binary);
        out << "[Window][Debug##Default]\r\nPos=60,60\r\nSize=400,400\r\n\r\n";
    }
    {
        ScopedIni ini("test_imgui_legacy/WhiteoutFlakes.ini");
        whiteout::flakes::SaveShowViewCube(false);
        CHECK(whiteout::flakes::LoadImGuiLayout() == "[Window][Debug##Default]\nPos=60,60\nSize=400,400\n");
        CHECK_FALSE(std::filesystem::exists(legacy));
        CHECK(whiteout::flakes::LoadImGuiLayout() == "[Window][Debug##Default]\nPos=60,60\nSize=400,400\n");
        CHECK_FALSE(whiteout::flakes::LoadShowViewCube());
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("A dragged pane's length comes back with the layout, within its bounds", "[settings]") {
    namespace ui = whiteout::flakes::ui;
    ImGuiContext* context = ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ui::RegisterSavedSizes();
    ImGui::LoadIniSettingsFromMemory("[Flakes][Sizes]\nskin.bones=240\nnodelist=500,600\nbroken=abc\n");

    CHECK(ui::SavedLength("skin.bones", 100.0f, 50.0f, 300.0f) == 240.0f);
    // Less room than it was left in: the bounds win, and what was saved stays.
    CHECK(ui::SavedLength("skin.bones", 100.0f, 50.0f, 200.0f) == 200.0f);
    CHECK(ui::SavedLength("skin.bones", 100.0f, 50.0f, 300.0f) == 240.0f);
    CHECK(ui::SavedLength("broken", 100.0f, 50.0f, 300.0f) == 100.0f);
    CHECK(ui::SavedLength("never", 100.0f, 50.0f, 300.0f) == 100.0f);

    ui::SetSavedLength("curves.tree", 180.0f);
    CHECK(std::string(ImGui::SaveIniSettingsToMemory()).find(
              "[Flakes][Sizes]\ncurves.tree=180\nnodelist=500,600\nskin.bones=240\n") != std::string::npos);
    // Preferences > Interface > Restore All clears the layout, and them with it.
    ui::ResetWindowPlacements();
    CHECK(ui::SavedLength("skin.bones", 100.0f, 50.0f, 300.0f) == 100.0f);
    CHECK(std::string(ImGui::SaveIniSettingsToMemory()).find("[Flakes][S") == std::string::npos);
    ImGui::DestroyContext(context);
}

TEST_CASE("A layout made at another display scale keeps its size to the eye", "[settings]") {
    namespace ui = whiteout::flakes::ui;
    const auto loaded = [](const char* text, float scale) {
        ImGuiContext* context = ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(2560.0f, 1600.0f);
        unsigned char* pixels = nullptr;
        int w = 0;
        int h = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
        ui::RegisterSavedSizes(scale);
        ImGui::LoadIniSettingsFromMemory(text);
        ImGui::NewFrame();
        CHECK(ui::FitSavedWindows());
        const float length = ui::SavedLength("curves.tree", 1.0f, 1.0f, 5000.0f);
        const std::string saved = ImGui::SaveIniSettingsToMemory();
        ImGui::EndFrame();
        ui::ResetWindowPlacements();
        ImGui::DestroyContext(context);
        return std::pair(length, saved);
    };
    const char* at100 = "[Window][Settings]\nPos=60,40\nSize=600,400\n\n[Flakes][Display]\nScale=100\n\n"
                        "[Flakes][Sizes]\ncurves.tree=180\n";
    const auto [same, sameText] = loaded(at100, 1.0f);
    CHECK(same == 180.0f);
    CHECK(sameText.find("Pos=60,40\nSize=600,400\n") != std::string::npos);
    const auto [grown, grownText] = loaded(at100, 1.5f);
    CHECK(grown == 270.0f);
    CHECK(grownText.find("Pos=90,60\nSize=900,600\n") != std::string::npos);
    CHECK(grownText.find("[Flakes][Display]\nScale=150\n") != std::string::npos);
    // One an older build saved says no scale, and comes back as it is.
    CHECK(loaded("[Flakes][Sizes]\ncurves.tree=180\n", 1.5f).first == 180.0f);
}

TEST_CASE("A panel's sections come back as they were left, and only those moved are saved", "[settings]") {
    namespace ui = whiteout::flakes::ui;
    ImGuiContext* context = ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ui::RegisterSavedSizes();
    ImGui::LoadIniSettingsFromMemory("[Flakes][Sections]\nmesh.lods=1\nmesh.flags=0\nbroken=yes\n");
    CHECK(ui::SavedOpen("mesh.lods", false));
    CHECK_FALSE(ui::SavedOpen("mesh.flags", true));
    CHECK(ui::SavedOpen("broken", true));
    CHECK(ui::SavedOpen("never", true));
    CHECK_FALSE(ui::SavedOpen("never", false));

    // Back the way it comes, it is not kept; the way it stands, nothing is.
    ui::SetSavedOpen("mesh.lods", false, false);
    ui::SetSavedOpen("never", true, true);
    ui::SetSavedOpen("mesh.tool", false, true);
    const std::string saved = ImGui::SaveIniSettingsToMemory();
    CHECK(saved.find("[Flakes][Sections]\nmesh.flags=0\nmesh.tool=0\n") != std::string::npos);
    CHECK(saved.find("mesh.lods") == std::string::npos);
    CHECK(saved.find("never") == std::string::npos);

    ui::ResetWindowPlacements();
    CHECK(ui::SavedOpen("mesh.tool", true));
    CHECK(std::string(ImGui::SaveIniSettingsToMemory()).find("[Flakes][S") == std::string::npos);
    ImGui::DestroyContext(context);
}

TEST_CASE("An export dialog's rows come back as they were run", "[settings]") {
    using whiteout::flakes::ExportRow;
    ScopedIni ini("test_export_rows.ini");
    // Unset, each row keeps the value it came with.
    ExportRow rows[] = {{"M3PopcornFx", 1.0}, {"M3ChildModels", 2.0}, {"ReduceKeysPercent", 0.1}};
    whiteout::flakes::LoadExportRows(rows);
    CHECK(rows[0].value == 1.0);
    CHECK(rows[1].value == 2.0);

    const ExportRow saved[] = {{"M3PopcornFx", 0.0}, {"M3ChildModels", 3.0}, {"ReduceKeysPercent", 0.025}};
    whiteout::flakes::SaveExportRows(saved);
    whiteout::flakes::LoadExportRows(rows);
    CHECK(rows[0].value == 0.0);
    CHECK(rows[1].value == 3.0);
    CHECK(std::fabs(rows[2].value - 0.025) < 1e-9);

    // A row that is not a number keeps the one it came with.
    {
        std::ofstream out(ini.path, std::ios::app);
        out << "\n[Export]\nM3EventObjects=particles\n";
    }
    ExportRow events[] = {{"M3EventObjects", 1.0}};
    whiteout::flakes::LoadExportRows(events);
    CHECK(events[0].value == 1.0);
}

TEST_CASE("Graphics and export choices go back to their defaults once", "[viewer][settings]") {
    const ScopedIni scoped("settings_reset_test.ini");
    using whiteout::flakes::ini::IniMap;
    {
        IniMap old;
        old.Set("Display.Language", "de");
        old.Set("Display.DefaultBackend", "vulkan");
        old.Set("Display.Wc3Antialiasing", "0");
        old.Set("Export.MdxParticles", "0");
        old.Set("Export.Clip0.Name", "Stand");
        old.Set("IO.Install", "C:/Games");
        REQUIRE(old.Save(scoped.path));
    }
    CHECK(whiteout::flakes::ResetChoicesOnce());
    IniMap now;
    now.Load(scoped.path);
    CHECK(now.Get("Display.Wc3Antialiasing") == nullptr);
    CHECK(now.Get("Export.MdxParticles") == nullptr);
    CHECK(now.Get("Export.Clip0.Name") == nullptr);
    REQUIRE(now.Get("Display.Language") != nullptr);
    CHECK(*now.Get("Display.Language") == "de");
    REQUIRE(now.Get("Display.DefaultBackend") != nullptr);
    REQUIRE(now.Get("IO.Install") != nullptr);

    // What is chosen from then on stays.
    now.Set("Export.MdxParticles", "0");
    REQUIRE(now.Save(scoped.path));
    CHECK_FALSE(whiteout::flakes::ResetChoicesOnce());
    IniMap later;
    later.Load(scoped.path);
    CHECK(later.Get("Export.MdxParticles") != nullptr);
}

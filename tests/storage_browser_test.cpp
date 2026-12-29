// ============================================================================
// What a storage is browsed for, and by whom.
//
// The browser used to admit exactly four extensions, which meant a World of
// Warcraft install browsed to an empty tree and a `.m2` was unreachable from
// the explorer at all. Now the set is the open *game's* — and since that set is
// also what a host turns into checkboxes, the two have to agree: a filter for a
// type the storage was never walked for would be a control that does nothing.
//
// The install-backed cases skip without one; skipped is not passed.
// ============================================================================

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "io/file_content_provider.h"
#include "io/smart/smart_view.h"
#include "io/storage/install_builds.h"
#include "io/storage_browser.h"
#include "io/storage_keep.h"
#include "io/storage_loader.h"
#include "io/worker_pool.h"
#if WDX_ENABLE_D2R
#include "io/d2r/d2r_paths.h"
#endif
#include "io/d4/d4_paths.h"
#if WDX_ENABLE_D4
#include "io/d4/d4_texture.h"

#include <whiteout/textures/tex/parser.h>
#endif
#include "whiteout/flakes/util/path_utf8.h"

#if WHITEOUT_HAS_CASC
#include <whiteout/storages/casc/storage_writable.h>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <string>
#include <vector>

using whiteout::flakes::ProductId;
using whiteout::flakes::io::Any;
using whiteout::flakes::io::BrowseType;
using whiteout::flakes::io::BrowseTypeLabel;
using whiteout::flakes::io::BrowseTypeOfFile;
using whiteout::flakes::io::BrowseTypesFor;
using whiteout::flakes::io::DefaultEnabledTypes;
using whiteout::flakes::io::FileContentProvider;
using whiteout::flakes::io::MatchesFilter;
using whiteout::flakes::io::OpenWithArchives;
using whiteout::flakes::io::StorageBrowser;
using whiteout::flakes::io::StorageKind;

TEST_CASE("Each game declares what it is worth browsing for", "[browser]") {
    // Warcraft III as it always was, plus the images every game ships and the
    // FaceFX actors its models name.
    CHECK(BrowseTypesFor(ProductId::Wc3) ==
          (BrowseType::Models | BrowseType::Effects | BrowseType::Textures | BrowseType::FaceFx));
    // World of Warcraft ships a world of formats this cannot draw; `.m2` and
    // its textures are the whole list.
    CHECK(BrowseTypesFor(ProductId::Wow) ==
          (BrowseType::M2 | BrowseType::Wmo | BrowseType::Textures));
    CHECK(BrowseTypesFor(ProductId::Sc2) == (BrowseType::M3 | BrowseType::Textures | BrowseType::M3Anims));
    CHECK(BrowseTypesFor(ProductId::D3) == (BrowseType::Actor | BrowseType::Textures));
    CHECK(BrowseTypesFor(ProductId::D2r) ==
          (BrowseType::D2rModel | BrowseType::D2rUnit | BrowseType::D2rEffect | BrowseType::Textures));
    // Diablo IV's actors and appearances are Diablo III's checkbox.
    CHECK(BrowseTypesFor(ProductId::D4) == (BrowseType::Actor | BrowseType::Textures));
    CHECK(BrowseTypesFor(ProductId::Overwatch) ==
          (BrowseType::OwHero | BrowseType::OwModel | BrowseType::Textures));
    // A loose folder has no product record, so it narrows nothing.
    CHECK(BrowseTypesFor(ProductId::Neutral) ==
          (BrowseType::Models | BrowseType::Effects | BrowseType::M2 | BrowseType::Wmo |
           BrowseType::M3 | BrowseType::Actor | BrowseType::Textures | BrowseType::FaceFx |
           BrowseType::D2rModel | BrowseType::D2rUnit | BrowseType::D2rEffect |
           BrowseType::OwHero | BrowseType::OwModel | BrowseType::M3Anims));

    // Every game is walked for its images and lists none of them: there are
    // far more images than models everywhere, so they are what you go looking
    // for rather than what you browse through. A FaceFX actor and an `.m3a`
    // are not listed either: there is nothing of one to open.
    for (ProductId game : {ProductId::Wc3, ProductId::Wow, ProductId::Sc2, ProductId::D3,
                           ProductId::D2r, ProductId::D4, ProductId::Overwatch,
                           ProductId::Neutral}) {
        const BrowseType all = BrowseTypesFor(game);
        INFO(static_cast<unsigned>(all));
        CHECK(Any(all & BrowseType::Textures));
        CHECK(DefaultEnabledTypes(all) ==
              (all & ~(BrowseType::Textures | BrowseType::FaceFx | BrowseType::M3Anims)));
    }
    // Unless those are all a host walked for (SetOpenTypes): hiding a
    // picker's only type would leave an empty grid, not a narrower one.
    CHECK(DefaultEnabledTypes(BrowseType::Textures) == BrowseType::Textures);
    CHECK(DefaultEnabledTypes(BrowseType::FaceFx) == BrowseType::FaceFx);
    CHECK(DefaultEnabledTypes(BrowseType::M3Anims) == BrowseType::M3Anims);

    // Extensions group by what a user would check, not by dialect: two model
    // dialects are one checkbox, two effect dialects are another.
    CHECK(BrowseTypeOfFile("units\\human\\peasant.MDX") == BrowseType::Models);
    CHECK(BrowseTypeOfFile("x.mdl") == BrowseType::Models);
    CHECK(BrowseTypeOfFile("x.pkb") == BrowseType::Effects);
    CHECK(BrowseTypeOfFile("x.pkfx") == BrowseType::Effects);
    // Diablo II Resurrected's bakes are a checkbox of their own, labelled with
    // its extension, as its models are.
    CHECK(BrowseTypeOfFile("vfx_tyrael_wings.particles") == BrowseType::D2rEffect);
    CHECK(BrowseTypeOfFile("data:data/hd/vfx/particles/x.PARTICLES") == BrowseType::D2rEffect);
    CHECK(BrowseTypeOfFile("creature/cow/cow.m2") == BrowseType::M2);
    CHECK(BrowseTypeOfFile("x.m3") == BrowseType::M3);
    CHECK(BrowseTypeOfFile("mods/a.sc2mod/base.sc2assets/assets/units/x_RequiredAnims.M3A") == BrowseType::M3Anims);
    // Both Diablo III entry points are one checkbox: an `.acr` is the actor a
    // user names and an `.app` is the model it resolves to, and browsing for
    // one without the other would hide half the corpus.
    CHECK(BrowseTypeOfFile("x.acr") == BrowseType::Actor);
    CHECK(BrowseTypeOfFile("x.app") == BrowseType::Actor);
    // The three image containers are one checkbox too, and the only non-model
    // thing an archive holds that this browses at all.
    CHECK(BrowseTypeOfFile("textures/white.BLP") == BrowseType::Textures);
    CHECK(BrowseTypeOfFile("x.dds") == BrowseType::Textures);
    CHECK(BrowseTypeOfFile("x.tga") == BrowseType::Textures);
    // An actor ships under either extension, and a model names both the same.
    CHECK(BrowseTypeOfFile("Units\\Human\\Arthas\\Arthas.facefx") == BrowseType::FaceFx);
    CHECK(BrowseTypeOfFile("units/human/arthas/arthas.FACEFX_INGAME") == BrowseType::FaceFx);
    // Not everything in an archive is a model or a picture.
    // A root; its group files are pieces of it.
    CHECK(BrowseTypeOfFile("world/wmo/a/goldshireinn.wmo") == BrowseType::Wmo);
    CHECK(BrowseTypeOfFile("world/wmo/a/goldshireinn_000.wmo") == BrowseType::None);
    CHECK(BrowseTypeOfFile("world/wmo/a/tower_012_lod2.WMO") == BrowseType::None);
    CHECK(BrowseTypeOfFile("world/wmo/a/pa_easttemple_lod1.wmo") == BrowseType::Wmo);
    CHECK(BrowseTypeOfFile("noextension") == BrowseType::None);
    // `.m2` must not be caught by a suffix test that only looks for "m2".
    CHECK(BrowseTypeOfFile("x.m2a") == BrowseType::None);
    // Diablo II Resurrected: a model at LOD 0 or with no LOD at all; the other
    // LODs are the same model again.
    CHECK(BrowseTypeOfFile("data:data\\hd\\character\\enemy\\fallen1\\torso_lod0.model") ==
          BrowseType::D2rModel);
    CHECK(BrowseTypeOfFile("a/fence_stone_b01_b_shadproxy.MODEL") == BrowseType::D2rModel);
    CHECK(BrowseTypeOfFile("a/torso_lod1.model") == BrowseType::None);
    CHECK(BrowseTypeOfFile("a/door_large02_lod4.model") == BrowseType::None);
    CHECK(BrowseTypeOfFile("x.texture") == BrowseType::Textures);
    // A unit file is a `.json` where the game keeps those of characters, objects,
    // items and missiles, under any separator; its name alone, or a `.json` anywhere
    // else, is not one.
    CHECK(BrowseTypeOfFile("data:data\\hd\\character\\enemy\\fallen1.json") == BrowseType::D2rUnit);
    CHECK(BrowseTypeOfFile("data/hd/character/NPC/akara.json") == BrowseType::D2rUnit);
    CHECK(BrowseTypeOfFile("data\\hd\\character\\player\\barbarian.json") == BrowseType::D2rUnit);
    CHECK(BrowseTypeOfFile("fallen1.json") == BrowseType::None);
    CHECK(BrowseTypeOfFile("data/hd/character/enemy/fallen1/fallen1_state_machine.json") ==
          BrowseType::None);
    CHECK(BrowseTypeOfFile("data:data\\hd\\objects\\chests\\bank.json") == BrowseType::D2rUnit);
    CHECK(BrowseTypeOfFile("data/hd/items/weapon/axe/large_axe.json") == BrowseType::D2rUnit);
    CHECK(BrowseTypeOfFile("data/hd/items/armor/helmet/coif_of_glory.json") == BrowseType::D2rUnit);
    CHECK(BrowseTypeOfFile("data/hd/missiles/arrow.json") == BrowseType::D2rUnit);
    CHECK(BrowseTypeOfFile("data/hd/missiles/missiles.json") == BrowseType::None);
    CHECK(BrowseTypeOfFile("data/hd/objects/objects.json") == BrowseType::None);
    CHECK(BrowseTypeOfFile("data/hd/items/weapon/axe.json") == BrowseType::None);
    CHECK(BrowseTypeOfFile("data/hd/items/weapon/axe/large_axe_drop.json") == BrowseType::None);
    CHECK(BrowseTypeOfFile("data/hd/objects/chests/bank_state_machine.json") == BrowseType::None);
    CHECK(BrowseTypeOfFile("data/hd/env/preset/act1/town/towne1.json") == BrowseType::None);
    // Diablo IV: the meta tier holds the files; the other tiers hold the same
    // names again as their bulk data. With the `base:` root or without it, as
    // the browser shows them.
    CHECK(BrowseTypeOfFile("base:meta\\Actor\\fallen_shaman.acr") == BrowseType::Actor);
    CHECK(BrowseTypeOfFile("meta\\Appearance\\fallen_shaman.app") == BrowseType::Actor);
    CHECK(BrowseTypeOfFile("base:payload\\Appearance\\fallen_shaman.app") == BrowseType::None);
    CHECK(BrowseTypeOfFile("base:child\\Actor\\x-1.acr") == BrowseType::None);
    CHECK(BrowseTypeOfFile("base:meta\\Texture\\x.tex") == BrowseType::Textures);
    CHECK(BrowseTypeOfFile("meta/texture/x.tex") == BrowseType::Textures);
    CHECK(BrowseTypeOfFile("base:paylow\\Texture\\x.tex") == BrowseType::None);
    // Diablo III's `.tex` is named by id, and is not browsed.
    CHECK(BrowseTypeOfFile("x.tex") == BrowseType::None);

    // Every offerable bit has a label; the empty mask and combinations do not.
    for (BrowseType t : {BrowseType::Models, BrowseType::Effects, BrowseType::M2, BrowseType::Wmo,
                         BrowseType::M3, BrowseType::Actor, BrowseType::Textures,
                         BrowseType::FaceFx, BrowseType::D2rModel, BrowseType::D2rUnit,
                         BrowseType::D2rEffect, BrowseType::M3Anims})
        CHECK(std::string(BrowseTypeLabel(t)).size() > 0);
    CHECK(std::string(BrowseTypeLabel(BrowseType::None)).empty());
}

TEST_CASE("The filter box takes the patterns a filter box is expected to take", "[browser]") {
    // Nothing typed matches everything — the box is not a gate.
    CHECK(MatchesFilter("peasant.mdx", ""));
    CHECK(MatchesFilter("peasant.mdx", "   "));

    // Substring, case-insensitive both ways.
    CHECK(MatchesFilter("units\\Human\\Peasant.mdx", "peas"));
    CHECK(MatchesFilter("PEASANT.MDX", "peasant"));
    CHECK_FALSE(MatchesFilter("footman.mdx", "peasant"));
    // A term may contain spaces: only commas separate.
    CHECK(MatchesFilter("night elf archer.mdx", "night elf"));

    // A term with a wildcard is matched against the WHOLE name, so `*.mdx` is
    // an extension test rather than "contains .mdx".
    CHECK(MatchesFilter("peasant.mdx", "*.mdx"));
    CHECK_FALSE(MatchesFilter("peasant.mdx.bak", "*.mdx"));
    CHECK(MatchesFilter("footman.mdx", "foot?an*"));
    CHECK_FALSE(MatchesFilter("peasant.mdx", "*.pkb"));
    // Stars alone, and a trailing run of them, still terminate.
    CHECK(MatchesFilter("peasant.mdx", "***"));
    CHECK(MatchesFilter("peasant.mdx", "peas***"));

    // Commas are alternatives.
    CHECK(MatchesFilter("footman.mdx", "peasant, footman"));
    CHECK(MatchesFilter("peasant.mdx", "peasant, footman"));
    CHECK_FALSE(MatchesFilter("rifleman.mdx", "peasant, footman"));
    // Empty terms are ignored rather than matching nothing.
    CHECK(MatchesFilter("footman.mdx", "footman,,"));

    // A '-' term excludes, and beats every include.
    CHECK(MatchesFilter("peasant.mdx", "-portrait"));
    CHECK_FALSE(MatchesFilter("peasant_portrait.mdx", "-portrait"));
    CHECK(MatchesFilter("peasant.mdx", "peasant, -portrait"));
    CHECK_FALSE(MatchesFilter("peasant_portrait.mdx", "peasant, -portrait"));
    CHECK_FALSE(MatchesFilter("peasant_portrait.mdx", "peasant, -*portrait*"));
}

TEST_CASE("A Warcraft III browse offers models and effects and images - and honours each",
          "[browser][casc]") {
    FileContentProvider probe;
    if (probe.Wc3Path().empty())
        SKIP("no Warcraft III install found");

    StorageBrowser br;
    std::string error;
    REQUIRE(br.Open(probe.Wc3Path(), StorageKind::Casc, &error));
    CHECK(br.Product() == ProductId::Wc3);
    CHECK(br.AvailableTypes() ==
          (BrowseType::Models | BrowseType::Effects | BrowseType::Textures | BrowseType::FaceFx));
    // Everything the game has except its images and its FaceFX actors, until a
    // host says otherwise.
    CHECK(br.EnabledTypes() == DefaultEnabledTypes(br.AvailableTypes()));
    CHECK_FALSE(Any(br.EnabledTypes() & (BrowseType::Textures | BrowseType::FaceFx)));

    // Found rather than named: which folders a build ships is a property of the
    // install, and a hardcoded one rots on the next patch. Not the first-folder
    // chain it used to be either - that one ends in a folder of nothing but
    // images, which the default mask now hides - so this searches until it
    // finds files, within a budget.
    int visited = 0;
    std::function<bool()> descendToFiles = [&]() {
        if (!br.Current().modelFiles.empty())
            return true;
        if (++visited > 512)
            return false;
        const std::vector<std::string> folders = br.Current().folders;
        for (const auto& folder : folders) {
            br.Descend(folder);
            if (descendToFiles())
                return true;
            br.Ascend();
        }
        return false;
    };
    REQUIRE(descendToFiles());
    INFO(br.CurrentPath());

    auto countAt = [&](BrowseType types) {
        br.SetEnabledTypes(types);
        return br.Current().modelFiles.size();
    };
    const std::size_t all = countAt(br.AvailableTypes());
    const std::size_t models = countAt(BrowseType::Models);
    const std::size_t effects = countAt(BrowseType::Effects);
    const std::size_t textures = countAt(BrowseType::Textures);
    const std::size_t actors = countAt(BrowseType::FaceFx);
    std::printf("[browser] wc3 %s: %zu all, %zu models, %zu effects, %zu textures, %zu actors\n",
                br.CurrentPath().c_str(), all, models, effects, textures, actors);
    // The four parts partition the whole: nothing counted twice, nothing lost.
    CHECK(models + effects + textures + actors == all);
    // ...and what the panel opens on is the whole minus the images and actors.
    CHECK(countAt(DefaultEnabledTypes(br.AvailableTypes())) == all - textures - actors);
    CHECK(countAt(BrowseType::None) == 0);

    // ...and what is listed is only ever what is enabled.
    br.SetEnabledTypes(BrowseType::Models);
    for (const auto& f : br.Current().modelFiles) {
        INFO(f);
        CHECK(BrowseTypeOfFile(f) == BrowseType::Models);
    }

    // The text filter narrows the same listing, and the type filter stays where
    // it was: they are two independent controls over one folder.
    br.SetEnabledTypes(br.AvailableTypes());
    const std::size_t total = br.Current().modelFiles.size();
    CHECK(br.Current().fileTotal == total); // no filter: everything is shown

    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    const std::string first = br.Current().modelFiles.front();
    const std::string ext = first.substr(first.find_last_of('.'));
    br.SetFilter("*" + ext);
    REQUIRE_FALSE(br.Current().modelFiles.empty());
    for (const auto& f : br.Current().modelFiles) {
        INFO(f);
        REQUIRE(f.size() >= ext.size());
        CHECK(lower(f).rfind(lower(ext)) == f.size() - ext.size());
    }
    // The total is what the folder holds, not what survived the filter — it is
    // the denominator a host shows as "n of m".
    CHECK(br.Current().fileTotal == total);
    CHECK(br.EnabledTypes() == br.AvailableTypes());

    br.SetFilter("no-such-thing-anywhere");
    CHECK(br.Current().modelFiles.empty());
    CHECK(br.Current().folders.empty()); // folders are filtered by the same pattern
    CHECK(br.Current().fileTotal == total);
    br.SetFilter("");
    CHECK(br.Current().modelFiles.size() == total);

    // Asking for a type this storage was not walked for cannot turn one on.
    br.SetEnabledTypes(BrowseType::M2);
    CHECK(br.EnabledTypes() == BrowseType::None);
}

TEST_CASE("A World of Warcraft browse is .m2 and .wmo roots", "[browser][casc]") {
    FileContentProvider probe;
    if (probe.GamePath(ProductId::Wow).empty())
        SKIP("no World of Warcraft install found");
    // The listfile is what makes an id-keyed root browsable at all, so without
    // one there is nothing here to check — see FileContentProvider. The corpus
    // ships one; fall back to it so this runs on a machine that has never
    // opened the settings panel.
    std::string listfile = probe.ListfilePath();
    if (listfile.empty()) {
        const char* env = std::getenv("WDX_TEST_LISTFILE");
        listfile = env ? env : "C:/Projects/WhiteoutLib/Corpus/community-listfile.csv";
        if (!std::filesystem::exists(listfile))
            SKIP("no listfile; a WoW root carries no names without one");
    }

    StorageBrowser br;
    br.SetCascKeys(listfile, probe.TactKeyPath());
    std::string error;
    REQUIRE(br.Open(probe.GamePath(ProductId::Wow), StorageKind::Casc, &error));
    CHECK(br.Product() == ProductId::Wow);
    CHECK(br.AvailableTypes() == (BrowseType::M2 | BrowseType::Wmo | BrowseType::Textures));
    // The images beside every model are walked for and listed only once a host
    // ticks the box - which is what makes the per-file check below hold in a
    // directory that is mostly `.blp`.
    CHECK(br.EnabledTypes() == (BrowseType::M2 | BrowseType::Wmo));

    // `creature/` is a directory of directories, so descend until there are
    // files: an empty listing would pass the loop below without proving a
    // thing.
    br.NavigateTo("creature");
    REQUIRE_FALSE(br.Current().folders.empty());
    for (int depth = 0; depth < 4 && br.Current().modelFiles.empty(); ++depth) {
        if (br.Current().folders.empty())
            break;
        br.Descend(br.Current().folders.front());
    }
    INFO(br.CurrentPath());
    REQUIRE_FALSE(br.Current().modelFiles.empty());
    std::printf("[browser] wow %s: %zu files\n", br.CurrentPath().c_str(),
                br.Current().modelFiles.size());

    // The point of the whole exercise: a WoW browse shows `.m2`, and the
    // `.blp`, `.skin`, `.anim` and `.phys` siblings beside each one do not
    // appear.
    for (const auto& f : br.Current().modelFiles) {
        INFO(f);
        CHECK(BrowseTypeOfFile(f) == BrowseType::M2);
    }

    // ...and what it lists is readable through a provider configured the way
    // StorageExplorer::OpenCasc configures its own — which is the part that was
    // missing. A scene detecting `.m2` sets its own product, but SceneView
    // deliberately does not push that onto an *external* provider (it is shared
    // with every other scene), so nothing else was ever going to say "this
    // provider serves World of Warcraft" and every thumbnail read missed.
    FileContentProvider reader;
    reader.SetGame(ProductId::Wow);
    reader.SetListfilePath(listfile);
    reader.SetInstallPath(br.Root());

    const std::string archivePath = br.ChildPath(br.Current().modelFiles.front());
    INFO(archivePath);
    REQUIRE_FALSE(archivePath.empty());
    auto bytes = reader.ReadFile(archivePath);
    REQUIRE(bytes);
    // 'MD21' is the chunked M2 magic; anything else means a wrong file, not a
    // wrong game.
    REQUIRE(bytes->size() > 4);
    CHECK(std::string(reinterpret_cast<const char*>(bytes->data()), 4) == "MD21");

    // The `.wmo` roots under `world/wmo`: the root lists and reads, its `_NNN`
    // group files do not list.
    br.NavigateTo("world\\wmo\\azeroth\\buildings\\stormwind");
    const auto& stormwind = br.Current().modelFiles;
    CHECK(std::find(stormwind.begin(), stormwind.end(), "8sw_magetower01.wmo") != stormwind.end());
    CHECK(std::find(stormwind.begin(), stormwind.end(), "8sw_magetower01_000.wmo") == stormwind.end());
    const auto tower = reader.ReadFile(br.ChildPath("8sw_magetower01.wmo"));
    REQUIRE(tower);
    REQUIRE(tower->size() > 4);
    CHECK(std::string(reinterpret_cast<const char*>(tower->data()), 4) == "REVM");

    // And no folder on the way opens onto nothing: `world/wmo` is as much
    // `.blp` as `.wmo`, and with images unticked an image-only folder is not offered.
    std::size_t emptyFolders = 0;
    const std::function<std::size_t(const std::string&)> filesUnder = [&](const std::string& path) {
        const auto kids = br.TreeChildren(path);
        std::size_t n = kids.files.size();
        for (const auto& folder : kids.folders) {
            const std::size_t below = filesUnder(path + "\\" + folder);
            emptyFolders += below == 0 ? 1u : 0u;
            n += below;
        }
        return n;
    };
    CHECK(filesUnder("world\\wmo") > 0);
    CHECK(emptyFolders == 0);
}

// The same walk for StarCraft II / Heroes, which had none. The two roots differ
// in the way that matters here: WoW's is id-keyed and unbrowsable without a
// listfile, SC2's carries its own names — so this asks for no keys at all, and
// a browse that comes back empty is a real failure rather than a missing file.
TEST_CASE("A StarCraft II browse is .m3 and nothing else", "[browser][casc]") {
    FileContentProvider probe;
    // Either install serves: they share ProductId::Sc2 and ship the same format
    // through the same frame, which is what the profile is named for.
    std::string root = probe.GamePath(ProductId::Sc2);
    if (root.empty())
        root = probe.HotsPath();
    if (root.empty())
        SKIP("no StarCraft II or Heroes of the Storm install found");

    StorageBrowser br;
    std::string error;
    REQUIRE(br.Open(root, StorageKind::Casc, &error));
    CHECK(br.Product() == ProductId::Sc2);
    CHECK(br.AvailableTypes() == (BrowseType::M3 | BrowseType::M3Anims | BrowseType::Textures));
    CHECK(br.EnabledTypes() == BrowseType::M3);

    // No fixed entry point, unlike WoW's `creature/`: SC2 buries its assets
    // under a mod/base chain whose names moved between versions. Descend the
    // first branch until files appear — an empty listing would pass a per-file
    // loop without checking anything.
    for (int depth = 0; depth < 10 && br.Current().modelFiles.empty(); ++depth) {
        if (br.Current().folders.empty())
            break;
        br.Descend(br.Current().folders.front());
    }
    INFO(br.CurrentPath());
    REQUIRE_FALSE(br.Current().modelFiles.empty());
    std::printf("[browser] sc2 %s: %zu files\n", br.CurrentPath().c_str(),
                br.Current().modelFiles.size());

    for (const auto& f : br.Current().modelFiles) {
        INFO(f);
        CHECK(BrowseTypeOfFile(f) == BrowseType::M3);
    }

    // And readable through a provider configured the way StorageExplorer
    // configures its own, which is what turns a listed name into a loaded model.
    FileContentProvider reader;
    reader.SetGame(ProductId::Sc2);
    reader.SetInstallPath(br.Root());

    const std::string archivePath = br.ChildPath(br.Current().modelFiles.front());
    INFO(archivePath);
    REQUIRE_FALSE(archivePath.empty());
    auto bytes = reader.ReadFile(archivePath);
    REQUIRE(bytes);
    REQUIRE(bytes->size() > 4);
    // "43DM" / "33DM" — MD34 (release) and MD33 (beta) written little-endian.
    // The same two the loader's LooksLikeM3 admits, spelled the same way.
    const std::string magic(reinterpret_cast<const char*>(bytes->data()), 4);
    CHECK((magic == "43DM" || magic == "33DM"));
}

#if WDX_ENABLE_D2R
TEST_CASE("A Diablo II Resurrected game path reads under the data: root", "[browser]") {
    using whiteout::flakes::io::D2rCascPath;
    // The game's files name each other without the root; only the storage needs it.
    CHECK(D2rCascPath("data/hd/character/enemy/fallen1.json") ==
          "data:data/hd/character/enemy/fallen1.json");
    // Already the storage's spelling, in any case: left alone.
    CHECK(D2rCascPath("data:data/hd/x.texture") == "data:data/hd/x.texture");
    CHECK(D2rCascPath("DATA:data\\hd\\x.texture") == "DATA:data\\hd\\x.texture");
}
#endif

TEST_CASE("A Diablo II Resurrected browse is units, models, effects and images", "[browser][casc]") {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D2r);
    if (root.empty())
        SKIP("no Diablo II Resurrected install found");

    StorageBrowser br;
    std::string error;
    REQUIRE(br.Open(root, StorageKind::Casc, &error));
    CHECK(br.Product() == ProductId::D2r);
    CHECK(br.AvailableTypes() ==
          (BrowseType::D2rModel | BrowseType::D2rUnit | BrowseType::D2rEffect | BrowseType::Textures));
    CHECK(br.EnabledTypes() == (BrowseType::D2rModel | BrowseType::D2rUnit | BrowseType::D2rEffect));

    // Its effects, listed as a `.pkb` folder is in Warcraft III.
    br.NavigateTo("data\\hd\\vfx\\particles\\character\\npc\\tyrael1");
    const auto& effects = br.Current().modelFiles;
    INFO(br.CurrentPath());
    CHECK(std::find(effects.begin(), effects.end(), "vfx_tyrael_wings.particles") != effects.end());

    // The `data:` root every name carries is not a folder of its own.
    br.NavigateTo("data\\hd\\character\\enemy");
    const auto& units = br.Current().modelFiles;
    INFO(br.CurrentPath());
    CHECK(std::find(units.begin(), units.end(), "fallen1.json") != units.end());
    for (const auto& f : units) {
        INFO(f);
        CHECK(f.ends_with(".json"));
    }
    std::printf("[browser] d2r enemy units: %zu\n", units.size());

    // A unit's own folder: its models at LOD 0 only, and its textures once asked.
    br.Descend("fallen1");
    CHECK(br.Current().modelFiles.size() >= 1);
    for (const auto& f : br.Current().modelFiles) {
        INFO(f);
        CHECK(BrowseTypeOfFile(f) == BrowseType::D2rModel);
    }
    br.SetEnabledTypes(BrowseType::Textures);
    br.Descend("textures");
    const auto& images = br.Current().modelFiles;
    REQUIRE(std::find(images.begin(), images.end(), "fallen_alb.texture") != images.end());

    // Read back by the name the browse hands out, as the explorer's provider does.
    FileContentProvider reader;
    reader.SetGame(ProductId::D2r);
    reader.SetInstallPath(br.Root());
    const std::string archivePath = br.ChildPath("fallen_alb.texture");
    INFO(archivePath);
    CHECK(archivePath.starts_with("data:"));
    auto bytes = reader.ReadFile(archivePath);
    REQUIRE(bytes);
    REQUIRE(bytes->size() > 4);
    CHECK(std::string(reinterpret_cast<const char*>(bytes->data()), 4) == "<DE(");
}

#if WDX_ENABLE_D2R
TEST_CASE("Diablo II Resurrected's files all have a row by what they are", "[browser][smart][casc]") {
    using namespace whiteout;
    using namespace whiteout::flakes::io;
    FileContentProvider probe;
    StorageLoadRequest request;
    request.storage.root = probe.GamePath(ProductId::D2r);
    if (request.storage.root.empty())
        SKIP("no Diablo II Resurrected install found");
    StorageContents contents;
    std::string error;
    REQUIRE(LoadStorage(request, [&](StorageContents made) { contents = std::move(made); }, error));
    std::vector<u8> facts;
    const StorageViewPtr view = SmartViewOfGame(*contents.list, *contents.casc, request.words, facts);
    REQUIRE(view);

    std::vector<bool> shown(contents.list->files.size());
    std::set<std::string> rows;
    u32 alike = 0;
    for (u32 f = 0; f < view->folders.size(); ++f) {
        const StorageFolder& folder = view->folders[f];
        const std::string path = view->PathOf(f);
        INFO(path);
        CHECK(std::count(path.begin(), path.end(), '\\') < 4);
        for (u32 i = folder.firstItem; i < folder.firstItem + folder.itemCount; ++i) {
            shown[view->FileOf(i)] = true;
            for (u32 v = view->variantStart[i]; v < view->variantStart[i + 1]; ++v)
                shown[view->variants[v].file] = true;
            const std::string row = path + '\n' + std::string(view->Heading(i)) + '\n' + std::string(view->Title(i)) +
                                    '\n' + std::string(view->Note(i));
            alike += rows.insert(row).second ? 0 : 1;
        }
    }
    CHECK(std::count(shown.begin(), shown.end(), false) == 0);
    CHECK(alike == 0);
    std::printf("[browser] d2r rows: %zu\n", rows.size());
}
#endif

#if WDX_ENABLE_D4
TEST_CASE("A Diablo IV storage path names its tier, group and name", "[browser]") {
    using namespace whiteout::flakes::io;
    CHECK(D4IsCascPath("BASE:meta\\Actor\\x.acr"));
    CHECK_FALSE(D4IsCascPath("data:data/hd/x.texture"));
    CHECK(D4GroupOfPath("base:meta\\Actor\\fallen_shaman.acr") == whiteout::sno::SnoGroup::Actor);
    CHECK(D4GroupOfPath("base:payload/appearance/x.app") == whiteout::sno::SnoGroup::Appearance);
    CHECK(D4GroupOfPath("base:meta\\Actor\\x.app") == whiteout::sno::SnoGroup::None);
    CHECK(D4NameOfPath("base:meta\\Actor\\fallen_shaman.acr") == "fallen_shaman");
    CHECK(D4TierPath("base:meta\\Texture\\x.tex", "paylow") == "base:paylow\\Texture\\x.tex");
    CHECK(D4TierPath("x.tex", "paylow").empty());
}
#endif

TEST_CASE("A Diablo IV browse is actors and images", "[browser][casc]") {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");

    StorageBrowser br;
    std::string error;
    REQUIRE(br.Open(root, StorageKind::Casc, &error));
    CHECK(br.Product() == ProductId::D4);
    CHECK(br.AvailableTypes() == (BrowseType::Actor | BrowseType::Textures));
    CHECK(br.EnabledTypes() == BrowseType::Actor);

    // The `base:` root is not a folder of its own, and only the meta tier lists.
    br.NavigateTo("meta\\Actor");
    const auto& actors = br.Current().modelFiles;
    INFO(br.CurrentPath());
    CHECK(std::find(actors.begin(), actors.end(), "fallen_shaman.acr") != actors.end());
    std::printf("[browser] d4 actors: %zu\n", actors.size());
    const std::string actorPath = br.ChildPath("fallen_shaman.acr");
    CHECK(actorPath.starts_with("base:"));
    br.NavigateTo("meta\\Appearance");
    const auto& looks = br.Current().modelFiles;
    CHECK_FALSE(looks.empty());
    CHECK(std::all_of(looks.begin(), looks.end(), [](const std::string& n) { return n.ends_with(".app"); }));
    std::printf("[browser] d4 appearances: %zu\n", looks.size());

#if WDX_ENABLE_D4
    // A texture reads back by the name the browse hands out. The first
    // two-tier one decodes its whole chain: the large mips from `payload`,
    // the small ones from `paylow`.
    br.SetEnabledTypes(BrowseType::Textures);
    br.NavigateTo("meta\\Texture");
    const auto& images = br.Current().modelFiles;
    REQUIRE_FALSE(images.empty());
    FileContentProvider reader;
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(br.Root());
    whiteout::textures::tex::Parser parser;
    bool twoTier = false;
    for (size_t i = 0; i < images.size() && i < 64 && !twoTier; ++i) {
        const std::string texPath = br.ChildPath(images[i]);
        INFO(texPath);
        auto bundle = whiteout::flakes::io::D4ReadTexture(reader, texPath);
        REQUIRE(bundle);
        auto parts = whiteout::flakes::io::D4UnbundleTexture(*bundle);
        REQUIRE(parts);
        whiteout::textures::tex::D4TexInfo info{};
        auto tex = parser.parse(parts->meta, parts->payload, parts->paylow, &info);
        if (!tex || !info.hasLowPayload)
            continue;
        twoTier = true;
        CHECK(info.lowResMipCount > 0);
        CHECK(tex->mipCount() == info.hiResMipCount + info.lowResMipCount);
    }
    CHECK(twoTier);
#endif
}

// ============================================================================
// The tree view's filter is a different filter.
//
// The grid narrows ONE folder by entry name. An outline shows every level at
// once, where that rule collapses: `units` does not contain the string
// "footman", so a name filter hides the only route to the file that does. The
// tree matches full paths instead and keeps a folder exactly when something
// under it survived, which prunes subtrees rather than levels.
//
// Folder-backed so it is deterministic and needs no install: the tree the
// browser builds is the same one either way.
// ============================================================================
namespace {

// A tiny model tree on disk, removed when the test leaves.
struct TempTree {
    std::filesystem::path root;
    explicit TempTree(const char* tag) {
        root = std::filesystem::temp_directory_path() / (std::string("wf_browser_") + tag);
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        for (const char* rel : {"units/human/footman/footman.mdx",
                                "units/human/footman/footman_portrait.mdx",
                                "units/orc/grunt/grunt.mdx", "effects/blood/humanblood.mdx"}) {
            const std::filesystem::path p = root / rel;
            std::filesystem::create_directories(p.parent_path(), ec);
            std::FILE* f = std::fopen(p.string().c_str(), "wb");
            if (f)
                std::fclose(f);
        }
    }
    ~TempTree() {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
};

std::vector<std::string> Sorted(std::vector<std::string> v) {
    std::sort(v.begin(), v.end());
    return v;
}

} // namespace

TEST_CASE("The tree filter prunes subtrees, where the grid filter prunes levels", "[browser]") {
    TempTree tmp("tree_filter");
    StorageBrowser br;
    std::string err;
    REQUIRE(br.Open(tmp.root.string(), StorageKind::Folder, &err));

    // Unfiltered, the outline is simply the tree.
    CHECK(Sorted(br.TreeChildren("").folders) == std::vector<std::string>{"effects", "units"});
    CHECK(br.TreeChildren("").files.empty());
    CHECK(Sorted(br.TreeChildren("units").folders) == std::vector<std::string>{"human", "orc"});
    CHECK(Sorted(br.TreeChildren("units\\human\\footman").files) ==
          std::vector<std::string>{"footman.mdx", "footman_portrait.mdx"});
    // Nothing was pruned, so there is nothing to count.
    CHECK(br.TreeMatchCount() == 0);

    br.SetFilter("footman");

    // The grid's answer, and the reason this API exists: at the root, no ENTRY
    // is named "footman", so the folder view of the same filter is empty.
    br.NavigateTo("");
    CHECK(br.Current().folders.empty());

    // The tree's answer: the one route to the match survives, whole.
    CHECK(br.TreeChildren("").folders == std::vector<std::string>{"units"});
    CHECK(br.TreeChildren("units").folders == std::vector<std::string>{"human"});
    CHECK(br.TreeChildren("units\\human").folders == std::vector<std::string>{"footman"});
    CHECK(Sorted(br.TreeChildren("units\\human\\footman").files) ==
          std::vector<std::string>{"footman.mdx", "footman_portrait.mdx"});
    // Three folders lead to the two matches; `effects` and `orc` do not.
    CHECK(br.TreeVisibleFolderCount() == 3);
    CHECK(br.TreeMatchCount() == 2);

    // A filter that hits the other branch prunes the other way round, and the
    // level they share keeps only the child that leads somewhere.
    br.SetFilter("grunt");
    CHECK(br.TreeChildren("").folders == std::vector<std::string>{"units"});
    CHECK(br.TreeChildren("units").folders == std::vector<std::string>{"orc"});
    CHECK(br.TreeMatchCount() == 1);

    // A folder's own name counts too, because it is part of the path its files
    // are matched by: everything under `effects` survives "effects".
    br.SetFilter("effects");
    CHECK(br.TreeChildren("").folders == std::vector<std::string>{"effects"});
    CHECK(br.TreeChildren("effects\\blood").files ==
          std::vector<std::string>{"humanblood.mdx"});

    // An exclusion still beats every include, applied to the whole path.
    br.SetFilter("footman, -portrait");
    CHECK(br.TreeChildren("units\\human\\footman").files ==
          std::vector<std::string>{"footman.mdx"});
    CHECK(br.TreeMatchCount() == 1);

    // Nothing matches: the tree empties rather than falling back to everything.
    br.SetFilter("nosuchmodel");
    CHECK(br.TreeChildren("").folders.empty());
    CHECK(br.TreeMatchCount() == 0);

    // And clearing it restores the whole tree - the cache is keyed to the
    // filter, not baked at open.
    br.SetFilter("");
    CHECK(Sorted(br.TreeChildren("").folders) == std::vector<std::string>{"effects", "units"});
}

TEST_CASE("The tree reads any folder, without moving the one the grid is in", "[browser]") {
    TempTree tmp("tree_paths");
    StorageBrowser br;
    std::string err;
    REQUIRE(br.Open(tmp.root.string(), StorageKind::Folder, &err));

    // ChildPathAt is ChildPath for a folder that is not the current one - what
    // an outline needs, since every row it draws is somewhere else.
    br.NavigateTo("");
    const std::string archive = br.ChildPathAt("units\\orc\\grunt", "grunt.mdx");
    CHECK_FALSE(archive.empty());
    CHECK(std::filesystem::exists(archive));
    CHECK(br.CurrentPath().empty()); // and reading it moved nothing
    CHECK(br.ChildPath("grunt.mdx").empty());

    // A path that is not there answers empty rather than throwing.
    CHECK(br.ChildPathAt("units\\orc\\nosuchfolder", "grunt.mdx").empty());
    CHECK(br.TreeChildren("units\\orc\\nosuchfolder").folders.empty());

    // The type mask applies to the tree as well: with models off, the folders
    // that led only to models stop leading anywhere.
    br.SetEnabledTypes(BrowseType::Effects);
    CHECK(br.TreeChildren("units\\orc\\grunt").files.empty());
    br.SetFilter("grunt");
    CHECK(br.TreeChildren("").folders.empty());
    CHECK(br.TreeMatchCount() == 0);
}

// ============================================================================
// Images are walked for and not listed.
//
// The one type that is not a drawable, and the one there are far more of than
// anything else: an install ships an order of magnitude more textures than
// models, and a World of Warcraft one is mostly textures. A grid that listed
// them by default would bury what the panel was opened for, so the checkbox
// starts unticked in every game (io::DefaultEnabledTypes) and turns them on
// without reopening the storage.
//
// Folder-backed, because this is the browser's default and not a game's.
// ============================================================================
TEST_CASE("A browse walks for images and lists none until asked", "[browser]") {
    TempTree tmp("images");
    // Textures beside the model that samples them, which is the shape content
    // actually has on disk.
    std::error_code ec;
    // And a folder of nothing but images, which is most of a WoW install.
    for (const char* rel : {"units/human/footman/footman.blp",
                            "units/human/footman/footman_team.blp",
                            "units/human/footman/footman.dds", "textures/shared/skin.blp"}) {
        const std::filesystem::path file = tmp.root / rel;
        std::filesystem::create_directories(file.parent_path(), ec);
        if (std::FILE* f = std::fopen(file.string().c_str(), "wb"))
            std::fclose(f);
    }
    constexpr std::size_t kImages = 3;

    StorageBrowser br;
    std::string err;
    REQUIRE(br.Open(tmp.root.string(), StorageKind::Folder, &err));
    CHECK(Any(br.AvailableTypes() & BrowseType::Textures));     // walked for...
    CHECK_FALSE(Any(br.EnabledTypes() & BrowseType::Textures)); // ...not listed

    br.NavigateTo("units\\human\\footman");
    const std::size_t models = br.Current().modelFiles.size();
    REQUIRE(models > 0);
    for (const auto& f : br.Current().modelFiles) {
        INFO(f);
        CHECK(BrowseTypeOfFile(f) != BrowseType::Textures);
    }
    // The total is after the type filter, so a folder does not read as holding
    // files the grid then refuses to show.
    CHECK(br.Current().fileTotal == models);
    // One mask, both views: the tree hides them on the same setting.
    CHECK(br.TreeChildren("units\\human\\footman").files.size() == models);
    // A folder holding only unticked types is not offered at all, in either
    // view: it would open onto nothing.
    CHECK(Sorted(br.TreeChildren("").folders) == std::vector<std::string>{"effects", "units"});
    br.NavigateTo("");
    CHECK(Sorted(br.Current().folders) == std::vector<std::string>{"effects", "units"});
    CHECK(br.Current().folderTotal == 2);

    // And ticking the box brings them back, without reopening the storage.
    br.SetEnabledTypes(br.AvailableTypes());
    CHECK(Sorted(br.Current().folders) == std::vector<std::string>{"effects", "textures", "units"});
    CHECK(Sorted(br.TreeChildren("").folders) ==
          std::vector<std::string>{"effects", "textures", "units"});
    br.NavigateTo("units\\human\\footman");
    CHECK(br.Current().modelFiles.size() == models + kImages);
    CHECK(br.TreeChildren("units\\human\\footman").files.size() == models + kImages);
}

// ============================================================================
// One file, one row.
//
// A host may lay archives over a Reforged install — that is what the additive
// half of OpenWithArchives is for — and the obvious thing to lay over it is the
// classic game's own War3*.mpq. Then the same model is named twice: the install
// spells it through the mod chain and in lower case
// ("war3.w3mod:units\human\footman\footman.mdx"), the archive spells it however
// its author typed it ("Units\Human\Footman\Footman.mdx").
//
// Folders were keyed case-insensitively and files were not, so those two landed
// in one folder as two rows. Worse, the archive's spelling carries no mod chain,
// and a bare Warcraft III path resolves through the chain — HD first, as the
// reader had it — so the second "footman.mdx" previewed and imported as the HD
// model. Hence the report: two footmen in units\human\footman, and an HD model
// imported from an SD path.
//
// Needs both generations installed, which is the configuration that shows it.
// ============================================================================
namespace {

// The classic Warcraft III archives beside @p wc3Path, in load order. Empty
// when this machine has only the Reforged install. Found by walking the
// siblings of the Reforged directory for one that holds War3.mpq: a downgraded
// install lives next to the one it was downgraded from, and its folder name is
// not fixed.
std::vector<std::string> ClassicArchivesNear(const std::string& wc3Path) {
    static const char* kOrder[] = {"War3xLocal.mpq", "War3Local.mpq", "War3x.mpq", "War3.mpq",
                                   "Deprecated.mpq"};
    std::error_code ec;
    const std::filesystem::path parent = std::filesystem::path(wc3Path).parent_path();
    for (std::filesystem::directory_iterator it(parent, ec), end; it != end; it.increment(ec)) {
        if (ec)
            break;
        if (!it->is_directory(ec))
            continue;
        if (!std::filesystem::exists(it->path() / "War3.mpq", ec))
            continue;
        std::vector<std::string> out;
        for (const char* name : kOrder) {
            const std::filesystem::path p = it->path() / name;
            if (std::filesystem::is_regular_file(p, ec))
                out.push_back(p.string());
        }
        if (!out.empty())
            return out;
    }
    return {};
}

} // namespace

TEST_CASE("A Warcraft III folder lists each model once, by its mod-chain name",
          "[browser][casc]") {
    FileContentProvider probe;
    if (probe.Wc3Path().empty())
        SKIP("no Warcraft III install found");
    const std::vector<std::string> archives = ClassicArchivesNear(probe.Wc3Path());
    if (archives.empty())
        SKIP("no classic Warcraft III archives to lay over the install");

    StorageBrowser br;
    std::string error;
    // Exactly what a host with a configured archive list opens: the install,
    // then its archives on top.
    REQUIRE(OpenWithArchives(br, probe.Wc3Path(), StorageKind::Casc, archives, &error));
    REQUIRE(br.Product() == ProductId::Wc3);

    auto lower = [](std::string s) {
        for (char& c : s)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };

    // No folder anywhere may hold two spellings of one name. Checked over the
    // whole tree rather than one folder: the duplication is a property of how
    // the two namespaces overlap, so a fix that only tidied `units` would not
    // be one.
    std::size_t files = 0;
    std::vector<std::string> dupes;
    std::function<void(const std::string&)> walk = [&](const std::string& path) {
        const auto here = br.TreeChildren(path);
        std::vector<std::string> keys;
        for (const std::string& f : here.files) {
            ++files;
            keys.push_back(lower(f));
        }
        std::sort(keys.begin(), keys.end());
        for (std::size_t i = 1; i < keys.size(); ++i)
            if (keys[i] == keys[i - 1] && dupes.size() < 10)
                dupes.push_back(path + "\\" + keys[i]);
        for (const std::string& d : here.folders)
            walk(path.empty() ? d : path + "\\" + d);
    };
    walk("");
    INFO("first duplicates: " << (dupes.empty() ? std::string("-") : dupes.front()));
    CHECK(dupes.empty());
    CHECK(files > 1000); // the walk actually walked

    // And the surviving spelling is the one that says which mod it came from.
    // A stock unit, so this is about the rule and not about one odd asset.
    const auto sd = br.TreeChildren("units\\human\\footman");
    REQUIRE_FALSE(sd.files.empty());
    CHECK(sd.files.size() == 2); // footman.mdx and footman_portrait.mdx
    const std::string archive = lower(br.ChildPathAt("units\\human\\footman", "footman.mdx"));
    CHECK(archive.rfind("war3.w3mod:", 0) == 0);
    CHECK(archive.find("_hd.w3mod") == std::string::npos);

    // The HD model is still there — under the mod folder it belongs to.
    const std::string hd =
        lower(br.ChildPathAt("_hd.w3mod\\units\\human\\footman", "footman.mdx"));
    CHECK(hd.find("_hd.w3mod:") != std::string::npos);
    CHECK(hd != archive);

    // A name the caller spells differently still resolves: the lookup is keyed
    // the same way the tree is.
    CHECK(br.ChildPathAt("units\\human\\footman", "FOOTMAN.MDX") ==
          br.ChildPathAt("units\\human\\footman", "footman.mdx"));
}

#if WHITEOUT_HAS_CASC
// ============================================================================
// An install under a directory the ANSI code page cannot spell.
//
// Every path a host hands over is UTF-8. Given to std::filesystem as a plain
// std::string, Windows decodes it in the ANSI code page instead, so a Warcraft
// III install under "D:/光模型" looked like no directory at all — to the
// Settings install path and to a Storage Explorer browse alike. A small storage
// written by the library stands in for the install.
// ============================================================================
TEST_CASE("An install under a non-ASCII directory opens from Settings and from a browse",
          "[browser][casc][unicode]") {
    namespace fs = std::filesystem;
    namespace casc = whiteout::storages::casc;
    const fs::path parent = fs::temp_directory_path() / u8"wf_browser_\u5149\u6a21\u578b";
    const std::string root = whiteout::flakes::PathToUtf8(parent / "Warcraft III");
    std::error_code ec;
    fs::remove_all(parent, ec);
    {
        casc::CreateOptions opts;
        opts.product = "w3";
        auto storage = casc::StorageWritable::create(opts);
        REQUIRE(storage.writeFile("units/human/footman/footman.mdx",
                                  std::vector<std::uint8_t>(64, 0x5A)));
        REQUIRE(storage.save(root));
    }

    // Scoped so every mapping of the archives is gone before the cleanup.
    {
        CHECK(whiteout::flakes::io::ClassifyStorage(root) == StorageKind::Casc);
        StorageBrowser br;
        std::string error;
        const bool opened = br.OpenAuto(root, &error);
        INFO(error);
        REQUIRE(opened);
        CHECK(br.Kind() == StorageKind::Casc);
        CHECK(br.Product() == ProductId::Wc3);
    }
    {
        FileContentProvider provider;
        provider.SetGame(ProductId::Wc3);
        provider.SetInstallPath(root);
        CHECK(provider.OpenStorages());
        CHECK(provider.HasCasc());
    }

    fs::remove_all(parent, ec);
}
#endif

#ifdef _WIN32
TEST_CASE("A file name that is not valid UTF-16 costs a folder nothing but itself", "[browser]") {
    const auto dir = std::filesystem::temp_directory_path() / "wdx_bad_name";
    std::filesystem::create_directories(dir);
    const auto bad = dir / std::wstring(L"b\xD800" L"x.mdx");
    std::ofstream(dir / "good.mdx") << "x";
    std::ofstream(bad) << "x";
    REQUIRE(std::filesystem::exists(bad));

    StorageBrowser br;
    std::string error;
    REQUIRE(br.Open(whiteout::flakes::io::PathToUtf8(dir), StorageKind::Folder, &error));
    CHECK(br.Current().modelFiles == std::vector<std::string>{"good.mdx"});
    std::filesystem::remove(bad);
    std::filesystem::remove(dir / "good.mdx");
    std::filesystem::remove(dir);
}
#endif

TEST_CASE("The builds of one install are listed together, and read each from its own", "[browser][casc][builds]") {
    using namespace whiteout::flakes::io;
    const ProductId game = GENERATE(ProductId::Wow, ProductId::Wc3);
    FileContentProvider probe;
    StorageLoadRequest request;
    request.storage.root = probe.GamePath(game);
    const std::vector<InstallBuild> builds = OpenableBuilds(request.storage.root);
    if (builds.size() < 2)
        SKIP("no install with a second build found");
    if (game == ProductId::Wow) {
        const char* env = std::getenv("WDX_TEST_LISTFILE");
        request.storage.listfilePath = env ? env : "C:/Projects/WhiteoutLib/Corpus/community-listfile.csv";
        if (!std::filesystem::exists(request.storage.listfilePath))
            SKIP("no listfile; a WoW root carries no names without one");
    }
    for (std::size_t i = 1; i < builds.size(); ++i)
        request.builds.push_back({builds[i].product, BuildName(builds[i].product)});

    StorageContents all;
    std::string error;
    bool early = false; // the first build shows while the others open
    REQUIRE(LoadStorage(
        request,
        [&](StorageContents contents) {
            early = early || (!contents.complete && contents.list->builds.empty());
            all = std::move(contents);
        },
        error));
    CHECK(early);
    CHECK(all.complete);
    CHECK(all.failed.empty());
    REQUIRE(all.list->builds.size() == builds.size());
    CHECK(all.buildCascs.size() == builds.size() - 1);

    std::vector<std::vector<whiteout::u32>> models(builds.size());
    for (whiteout::u32 file = 0; file < all.list->files.size(); ++file)
        if (Any(all.list->files[file].Type() & (BrowseType::M2 | BrowseType::Models)))
            models[all.list->BuildOf(file)].push_back(file);
    for (std::size_t i = 0; i < builds.size(); ++i) {
        INFO(builds[i].product);
        FileContentProvider reader;
        reader.SetGame(game);
        reader.SetListfilePath(request.storage.listfilePath);
        reader.SetCascProductCode(i == 0 ? std::string() : builds[i].product);
        reader.SetInstallPath(request.storage.root);
        // By content key: a second build that were the first one again has none.
        std::size_t other = 0, added = 0;
        for (const whiteout::u32 file : models[i]) {
            const whiteout::u32 first = all.list->Find(all.list->PathInBuild(all.list->PathOf(file)));
            added += first == kNoIndex ? 1 : 0;
            other += first != kNoIndex && all.list->files[first].Key() != all.list->files[file].Key() ? 1 : 0;
        }
        std::printf("[builds] %s %s: %zu models, %zu not in the first build, %zu other than there\n",
                    builds[i].product.c_str(), builds[i].version.c_str(), models[i].size(), added, other);
        REQUIRE(models[i].size() > 100);
        if (i > 0 && game == ProductId::Wow)
            CHECK(added + other > 0);
        for (std::size_t n = 0; n < 16; ++n) {
            const std::string path = all.list->ArchivePath(models[i][n * models[i].size() / 16]);
            INFO(path);
            const auto bytes = reader.ReadFile(path);
            CHECK((bytes && !bytes->empty()));
        }
    }

    // Only the others: a build that shows alone keeps its folder.
    request.own = false;
    request.whole = true;
    int shown = 0;
    REQUIRE(LoadStorage(
        request,
        [&](StorageContents contents) {
            ++shown;
            all = std::move(contents);
        },
        error));
    CHECK(shown == 1);
    CHECK_FALSE(all.casc);
    CHECK(all.list->BuildOf(0) != 0);

    // One that is not installed is told of, and takes nothing with it.
    request.own = true;
    request.builds = {{"no_such_build", "Nothing"}};
    REQUIRE(LoadStorage(request, [&](StorageContents contents) { all = std::move(contents); }, error));
    CHECK(all.failed == std::vector<std::string>{"Nothing"});
    CHECK(all.list->builds.empty());
    CHECK(all.complete);
}

// The goals this is read against are in specs/SMART_EXPLORE_DESIGN.md, 5.1.
TEST_CASE("How long every installed game takes to show, a first and a second time", "[.open-times]") {
    using namespace whiteout::flakes::io;
    SetWorkerThreads(MostWorkerThreads()); // as the viewer does
    FileContentProvider probe;
    const auto keep = std::filesystem::temp_directory_path() / "wdx_open_times";
    std::filesystem::remove_all(keep);
    SetStorageKeepFolder(keep);
    for (const ProductId game : {ProductId::Wc3, ProductId::Sc2, ProductId::Wow, ProductId::D2r, ProductId::D3,
                                 ProductId::D4, ProductId::Overwatch}) {
        StorageLoadRequest request;
        request.storage.root = probe.GamePath(game);
        request.smart = true;
        if (request.storage.root.empty())
            continue;
        if (const char* listfile = std::getenv("WDX_TEST_LISTFILE"); listfile && game == ProductId::Wow)
            request.storage.listfilePath = listfile;
        for (const char* run : {"first", "second"}) {
            const auto start = std::chrono::steady_clock::now();
            std::string times, error;
            StorageContents last;
            const bool ok = LoadStorage(
                request,
                [&](StorageContents contents) {
                    const std::chrono::duration<double, std::milli> ms = std::chrono::steady_clock::now() - start;
                    times += "  " + std::to_string(static_cast<int>(ms.count())) + " ms" +
                             (contents.complete ? " complete" : contents.opened ? " open" : " kept");
                    last = std::move(contents);
                },
                error);
            INFO(request.storage.root << ": " << error);
            REQUIRE(ok);
            std::printf("%s, %s time: %zu files%s\n", request.storage.root.c_str(), run, last.list->files.size(),
                        times.c_str());
        }
    }
    SetStorageKeepFolder({});
    SetWorkerThreads(0);
    std::filesystem::remove_all(keep);
}

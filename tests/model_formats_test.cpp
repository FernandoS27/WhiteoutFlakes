// ============================================================================
// The viewer's model-format table (tools/editor/documents/model_formats.h):
// what each extension is, which game it follows, and the Open dialog filters it
// produces for this build's WDX_ENABLE_* configuration.
// ============================================================================

#include "documents/model_formats.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace whiteout::flakes;

namespace {

const FileFilter* FilterNamed(const std::vector<FileFilter>& filters, const std::string& name) {
    for (const FileFilter& f : filters)
        if (f.name == name)
            return &f;
    return nullptr;
}

} // namespace

TEST_CASE("Extensions resolve case-insensitively to their kind and game", "[viewer][formats]") {
    struct Row {
        const char* path;
        ModelKind kind;
        ProductId game;
    };
    const Row rows[] = {
        {"units/footman.mdx", ModelKind::Wc3Model, ProductId::Wc3},
        {"C:/x/Footman.MDL", ModelKind::Wc3Model, ProductId::Wc3},
        {"fx.pkb", ModelKind::Effect, ProductId::Wc3},
        {"fx.PKFX", ModelKind::Effect, ProductId::Wc3},
        {"model.wem", ModelKind::Wem, ProductId::Neutral},
        {"model.gltf", ModelKind::Gltf, ProductId::Neutral},
        {"model.GLB", ModelKind::Gltf, ProductId::Neutral},
        {"model.OBJ", ModelKind::Dcc, ProductId::Neutral},
        {"rig.Fbx", ModelKind::Dcc, ProductId::Neutral},
        {"creature.m2", ModelKind::ForeignModel, ProductId::Wow},
        {"world/wmo/house.WMO", ModelKind::ForeignModel, ProductId::Wow},
        {"Marine.M3", ModelKind::ForeignModel, ProductId::Sc2},
        {"Wizard_Female.app", ModelKind::D3Actor, ProductId::D3},
        {"x.acr", ModelKind::D3Actor, ProductId::D3},
        {"data:data/hd/character/enemy/fallen1/torso_lod0.MODEL", ModelKind::ForeignModel,
         ProductId::D2r},
        // A unit file opens by path and from the explorer, never offered by
        // the dialog (the filters below have no `json`).
        {"data/hd/character/enemy/fallen1.json", ModelKind::ForeignModel, ProductId::D2r},
        {"C:/x/vfx_tyrael_wings.PARTICLES", ModelKind::Effect, ProductId::D2r},
    };
    for (const Row& r : rows) {
        INFO(r.path);
        const ModelFormat* f = FindModelFormat(r.path);
        REQUIRE(f != nullptr);
        CHECK(f->kind == r.kind);
        CHECK(f->game == r.game);
        CHECK(IsModelKind(r.path, r.kind));
    }
#if WDX_ENABLE_D4
    // Diablo IV names its actors with Diablo III's extensions, under its own
    // root; an animation opens on its appearance.
    for (const char* path : {"base:meta\\Actor\\fallen_shaman.acr", "BASE:meta/Appearance/sword_base01.app",
                             "base:meta\\Animation\\fallen_shaman_walk.ani"}) {
        INFO(path);
        const ModelFormat* f = FindModelFormat(path);
        REQUIRE(f != nullptr);
        CHECK(f->kind == ModelKind::ForeignModel);
        CHECK(f->game == ProductId::D4);
    }
#endif
#if WDX_ENABLE_OVERWATCH
    // Overwatch's models have Diablo II Resurrected's extension, and its heroes
    // one of their own; its storage's folder tells.
    for (const char* path : {"contentmanifestfiles\\windows-rdev\\0d000000000002b1.model",
                             "ContentManifestFiles/Windows-RDEV/02e0000000000003.stu"}) {
        INFO(path);
        const ModelFormat* f = FindModelFormat(path);
        REQUIRE(f != nullptr);
        CHECK(f->kind == ModelKind::ForeignModel);
        CHECK(f->game == ProductId::Overwatch);
    }
#endif
    CHECK(FindModelFormat("readme.txt") == nullptr);
    CHECK(FindModelFormat("noextension") == nullptr);
    CHECK(FindModelFormat("anims.m3a") == nullptr);
    CHECK(FindModelFormat(std::filesystem::path(u8"C:/\u5149/\u6a21\u578b.mdx")) != nullptr);
}

TEST_CASE("Open dialog filters follow the compiled formats", "[viewer][formats]") {
    const std::vector<FileFilter> filters = OpenDialogFilters();
    REQUIRE(!filters.empty());
    CHECK(filters.front().name == "All supported");

    const FileFilter* wc3 = FilterNamed(filters, "Warcraft III Model");
    REQUIRE(wc3 != nullptr);
    CHECK(wc3->extensions == "mdx,mdl");
    const FileFilter* effect = FilterNamed(filters, "PKB Effect");
    REQUIRE(effect != nullptr);
    CHECK(effect->extensions == "pkb,pkfx");
    // The startup picker once lacked this row (B4); both dialogs read this list.
    const FileFilter* wem = FilterNamed(filters, "WEM model");
    REQUIRE(wem != nullptr);
    CHECK(wem->extensions == "wem");

    std::string foreign;
#if WDX_ENABLE_M2
    foreign = "m2,wmo";
#endif
#if WDX_ENABLE_M3
    foreign += foreign.empty() ? "m3" : ",m3";
#endif
    const FileFilter* other = FilterNamed(filters, "Other Blizzard model");
    if (foreign.empty()) {
        CHECK(other == nullptr);
    } else {
        REQUIRE(other != nullptr);
        CHECK(other->extensions == foreign);
    }

    const FileFilter* d3 = FilterNamed(filters, "Diablo III model");
#if WDX_ENABLE_D3
    REQUIRE(d3 != nullptr);
    CHECK(d3->extensions == "acr,app");
#else
    CHECK(d3 == nullptr);
#endif

    const FileFilter* d2r = FilterNamed(filters, "Diablo II Resurrected model");
    const FileFilter* d2rEffect = FilterNamed(filters, "Diablo II Resurrected effect");
#if WDX_ENABLE_D2R
    REQUIRE(d2r != nullptr);
    CHECK(d2r->extensions == "model");
    REQUIRE(d2rEffect != nullptr);
    CHECK(d2rEffect->extensions == "particles");
#else
    CHECK(d2r == nullptr);
    CHECK(d2rEffect == nullptr);
#endif

    std::string all = "mdx,mdl,pkb,pkfx,wem,gltf,glb,obj,fbx";
    if (!foreign.empty())
        all += "," + foreign;
#if WDX_ENABLE_D3
    all += ",acr,app";
#endif
#if WDX_ENABLE_D2R
    all += ",model,particles";
#endif
    CHECK(filters.front().extensions == all);
}

TEST_CASE("Every row names a build option exactly when it can be compiled out",
          "[viewer][formats]") {
    for (const ModelFormat& f : ModelFormats()) {
        INFO(std::string(f.extension));
        if (f.buildOption.empty())
            CHECK(f.compiled);
        CHECK(f.extension.size() > 1);
        CHECK(f.extension.front() == '.');
    }
}

TEST_CASE("A save dialog starts with the model's folder and name") {
    using whiteout::flakes::SaveSuggestion;
    using whiteout::flakes::SuggestSave;
    const std::filesystem::path folder =
        std::filesystem::absolute(std::filesystem::temp_directory_path() / "wdx_suggest_save");
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "foot man.v2.mdx") << "x";

    const SaveSuggestion loose = SuggestSave(folder / "foot man.v2.mdx", "tab", "fbx");
    CHECK(loose.folder == folder);
    CHECK(loose.name == "foot man.v2.fbx");

    // Out of a storage: its name, and no folder that is not there.
    const SaveSuggestion stored = SuggestSave("war3.w3mod:units/human/footman/footman.mdx", "Footman", "glb");
    CHECK(stored.folder.empty());
    CHECK(stored.name == "footman.glb");
    // Overwatch's storage has a number for a name, and the tab the hero's.
    CHECK(SuggestSave("ContentManifestFiles/Windows-RDEV/02e0000000000003.stu", "Soldier: 76", "fbx").name ==
          "Soldier_ 76.fbx");

    // A new model has the tab's name alone, and a file can be called so.
    CHECK(SuggestSave({}, "New: what/ever? ...", "wem").name == "New_ what_ever_.wem");
    CHECK(SuggestSave({}, " . ", "wem").name == "model.wem");
    std::filesystem::remove_all(folder);
}

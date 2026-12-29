#include "harness/settings_round_trip.h"

#include "app/orbit_camera_input.h"
#include "app/viewer_app.h"
#include "capture/export_ini.h"
#include "capture/export_recipe.h"
#include "edit/edit_defaults.h"
#include "harness/ui_shot.h"
#include "settings_ini.h"
#include "storage_explorer_ini.h"
#include "ui/hotkeys.h"
#include "ui/mouse_setup.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace whiteout::flakes {

i32 RunSettingsRoundTrip(ViewerApp& app, const std::filesystem::path& out) {
    const std::filesystem::path in = SettingsIniPath();
    // A few frames first: what the first frames read is read by then.
    for (i32 i = 0; i < 5; ++i)
        app.Tick(0.0f);

    // Every section the app does not hold in hand, read from the file the run
    // began with...
    constexpr ProductId kGames[] = {ProductId::Wc3, ProductId::Wow, ProductId::Sc2, ProductId::D3,
                                    ProductId::D2r, ProductId::D4,  ProductId::Overwatch};
    std::vector<IoPathOverrides> installs;
    for (const ProductId game : kGames)
        installs.push_back(LoadIoPathOverrides(game));
    const ProductId product = LoadIoProduct();
    const std::string prefix = LoadMdxTexturePrefix();
    const ExportPhysicsDefaults physics = LoadExportPhysics();
    const i32 clothDetail = LoadExportClothDetail();
    const i32 reduceBones = LoadExportReduceBones();
    const bool trackpad = LoadTrackpadNavigation();
    const CameraSpeeds speeds = LoadCameraSpeeds();
    const bool orbitSelection = LoadOrbitSelection();
    const std::string frameRate = LoadFrameRateKey();
    const Vector3f noMaterial = LoadNoMaterialColor();
    const ConversionOptimize optimize = LoadConversionOptimize();
    const Sc2EntryChoices entry = LoadSc2EntryChoices();
    const bool viewCube = LoadShowViewCube();
    const bool welcomed = LoadWelcomed();
    const std::string lastVersion = LoadLastVersion();
    const std::string theme = LoadColorThemeKey();
    const std::string interfaceTheme = LoadInterfaceThemeKey();
    const bool colouredIcons = LoadColouredIcons();
    const McpSettings mcp = LoadMcpSettings();
    const UpdateSettings update = LoadUpdateSettings();
    const UiLayoutSettings layout = LoadUiLayout();
    const edit::EditDefaults edits = edit::LoadEditDefaults();
    const tools::ExplorerState explorer = LoadStorageExplorerState();
    ExportRecipe recipe;
    LoadExportRecipe(recipe, {});

    // ...and all of it written into a file of its own: first the frame's save,
    // from what the app loaded at startup, then the rest.
    std::error_code ec;
    std::filesystem::remove(out, ec);
    SetSettingsIniPathOverride(out);
    MarkSettingsDirtyForShot(app);
    app.Tick(0.0f);
    hotkeys::Save(out);
    mouse::Save(out);
    for (usize g = 0; g < std::size(kGames); ++g)
        SaveIoPathOverrides(kGames[g], installs[g]);
    SaveIoProduct(product);
    SaveMdxTexturePrefix(prefix);
    SaveExportPhysics(physics);
    SaveExportClothDetail(clothDetail);
    SaveExportReduceBones(reduceBones);
    SaveTrackpadNavigation(trackpad);
    SaveCameraSpeeds(speeds);
    SaveOrbitSelection(orbitSelection);
    SaveFrameRateKey(frameRate);
    SaveNoMaterialColor(noMaterial);
    SaveConversionOptimize(optimize);
    SaveSc2EntryChoices(entry);
    SaveShowViewCube(viewCube);
    // Written once the wizard closes, never as "not yet".
    if (welcomed)
        SaveWelcomed();
    if (!lastVersion.empty())
        SaveLastVersion(lastVersion);
    SaveColorThemeKey(theme);
    SaveInterfaceThemeKey(interfaceTheme);
    SaveColouredIcons(colouredIcons);
    SaveMcpSettings(mcp);
    SaveUpdateSettings(update);
    SaveUiLayout(layout);
    edit::SaveEditDefaults(edits);
    SaveStorageExplorerState(explorer);
    SaveExportRecipe(recipe, {}, {});
    // The override stays: whatever the close writes lands in @p out too.
    std::printf("[settings] %s -> %s\n", io::PathToUtf8(in).c_str(), io::PathToUtf8(out).c_str());
    return 0;
}

} // namespace whiteout::flakes

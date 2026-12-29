#pragma once

#include "whiteout/flakes/enums.h" // ProductId
#include "whiteout/flakes/types.h" // Vector3f

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::io {
class FileContentProvider;
}

namespace whiteout::flakes {

// Where the settings ini lives: beside the executable on Windows, in the
// per-user config directory on Linux / macOS.
std::filesystem::path SettingsIniPath();

// Redirect that file. An empty path restores the per-OS default. Exists so a
// test can exercise the round-trip without touching the developer's real
// settings, which on Linux and macOS are in a shared user config directory.
void SetSettingsIniPathOverride(const std::filesystem::path& file);

// The user's language packs, `<code>.ini` each (LANGUAGE_PACKS_DESIGN.md D4):
// a `languages` folder beside the settings file, which an update leaves alone.
// Nothing creates it but installing a pack.
std::filesystem::path LanguagesDir();

// `--languages-dir`: the packs read from @p dir for this run. An empty path
// restores the folder beside the settings.
void SetLanguagesDirOverride(const std::filesystem::path& dir);

// Root for bundled read-only assets (`lang/`, `fonts/`): the executable's
// directory, or Contents/Resources/ inside a macOS .app bundle (where codesign
// accepts non-code data), mirroring the engine's asset lookup.
std::filesystem::path AssetDir();

// What the viewer starts with where it differs from the engine, whose defaults
// are the game's own: Warcraft III with its post-processing on and all three
// shadow cascades. Before LoadSettingsIni, so that the user's choices win.
void SetViewerDefaults(renderer::RenderService& service);

// Puts the graphics and export choices a file holds back to their defaults,
// once for each time a release asks it to; true when it did. Language, sound,
// looping, the backend and its device stay: a backend is picked where another
// does not start. For the user's own launch, before anything reads the file.
bool ResetChoicesOnce();

// `loopNonLoopingPolicy` is a tool-side default: when true, freshly-loaded
// actors should have actor->ignoreNonLooping = true (callers apply this on
// load). `forceHd` is the "Reforged Graphics" tool toggle (force HD for every
// model). `languageCode` is the persisted UI-language code ("en", "es", …).
// These are viewer-side prefs the caller applies after load; the rest of the
// settings live on RenderService. LoadSettingsIni populates them from disk;
// SaveSettingsIni reads them.
//
// The view's own keys -- the debug view, the six display flags, the physics
// overlays and the LOD override -- are the renderer's for a host with one view
// (the Max plugin). The viewer keeps them per workspace and reads and writes
// them itself (edit/viewport_profile.h), so that a workspace holding particles
// off is never saved as the user having turned them off.
enum class ViewKeys : u8 { Renderer, Callers };

void LoadSettingsIni(renderer::RenderService& service, bool& loopNonLoopingPolicy, bool& forceHd,
                     std::string& languageCode, ViewKeys view = ViewKeys::Renderer);

// Settings a tool holds in place of the user's while it is up (the Portrait
// Maker's lighting): saved as the user had them, never as the tool set them.
struct HeldSettings {
    std::optional<LightingMode> lighting;
    std::optional<IblMode> ibl;
    std::optional<std::string> dncModel;
};

void SaveSettingsIni(const renderer::RenderService& service, bool loopNonLoopingPolicy, bool forceHd,
                     const std::string& languageCode, const HeldSettings& held = {},
                     ViewKeys view = ViewKeys::Renderer);

// `[Viewer] BackendNotice=`: the last pair (`vulkan>d3d11`) the viewer told the
// user about, so that it says so once and not at every launch.
std::string LoadBackendNotice();
void SaveBackendNotice(const std::string& pair);

// Reads only the keys that must land on RenderSettings *before* the
// render thread spins up — currently `GraphicsDebug` (the validation
// layer is wired in at gfx::CreateDevice time) and `DefaultBackend`
// (main.cpp consults it when --backend is omitted). Default values
// stay in place when the keys are missing.
void LoadStartupSettingsFromIni(renderer::RenderService& service);

// User overrides for the FileContentProvider, driven by the Settings > IO
// tab. installPath empty means "use that game's auto-detected path";
// mpqListSet=false means "use the provider's default list for the game" (so
// "never opened the IO tab" silently falls back to defaults instead of
// loading zero MPQs).
//
// Stored per game, because the three products have genuinely different
// storage setups and a user configures each once. Warcraft III keeps the
// original `[IO]` section so an existing ini carries over untouched; the
// others get `[IO.Wow]` / `[IO.Sc2]`.
struct IoPathOverrides {
    std::string installPath;
    bool ignoreCasc = false;
    // Warcraft III only: open the install's PTR build in place of retail.
    bool ptrBuild = false;
    bool ignoreMpq = false;
    bool mpqListSet = false;
    std::vector<std::string> mpqList;
    // World of Warcraft: community `id;path` CSV that turns its id-keyed CASC
    // root into something browsable. Overwatch: names for the files it has none
    // for (io/ow/ow_names.h).
    std::string listfilePath;
    // World of Warcraft only: community `keyName keyHex` list, without which
    // any file holding a TACT-encrypted frame reads back as missing.
    std::string tactKeyPath;
    // StarCraft II only: the Heroes of the Storm root, the second CASC that
    // product opens.
    std::string hotsInstallPath;
};

// The no-argument forms mean Warcraft III, which is what every existing
// caller meant before the settings grew a per-game profile.
IoPathOverrides LoadIoPathOverrides();
IoPathOverrides LoadIoPathOverrides(ProductId game);
void SaveIoPathOverrides(const IoPathOverrides& overrides);
void SaveIoPathOverrides(ProductId game, const IoPathOverrides& overrides);

// `--listfile` and `--tact-keys`, World of Warcraft's, and `--ow-listfile`,
// Overwatch's, for this run alone. They stand over the saved paths until the
// settings page is given others, and saving never writes them.
struct SessionIoPaths {
    std::string listfilePath;
    std::string tactKeyPath;
    std::string owListfilePath;
};
void SetSessionIoPaths(SessionIoPaths paths);
const SessionIoPaths& GetSessionIoPaths();
// What @p game reads with now: its saved overrides under this run's paths.
IoPathOverrides IoPathsInEffect(ProductId game);

// Which game the Settings profile panel was left on, so the viewer comes back
// reading the same storage it was closed on. Warcraft III when unset.
ProductId LoadIoProduct();
void SaveIoProduct(ProductId game);

// `[Export] MdxTexturePrefix=`: the folder the Export to MDX dialog last put in
// front of every custom texture path (`war3mapImported\`). The command line reads
// only `--export-mdx-texture-prefix`.
std::string LoadMdxTexturePrefix();
void SaveMdxTexturePrefix(const std::string& prefix);

// `[Export] BakePhysics= M3BakedKeys=`: the export dialogs' physics rows
// (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §8.6), both off unless set. The MDX
// export's is a row of its own, `MdxBakePhysics=`, on unless set.
struct ExportPhysicsDefaults {
    bool bakePhysics = false;
    bool m3BakedKeys = false;
};
ExportPhysicsDefaults LoadExportPhysics();
void SaveExportPhysics(const ExportPhysicsDefaults& defaults);

// `[Export] <key>=`: an export dialog's row as its last run left it, a number
// (ui/export_dialogs.cpp and ui/workspaces/profiles/profile_panel.cpp name the keys). Loading
// keeps each row's `value` where the file has no number for it.
struct ExportRow {
    const char* key = "";
    f64 value = 0;
};
void LoadExportRows(std::span<ExportRow> rows);
void SaveExportRows(std::span<const ExportRow> rows);

// `[Export] ClothDetail=`: the export dialogs' *Cloth detail*, into
// `wem::ClothDetail` (BONE_REDUCTION_RESEARCH.md §7.4); Medium unless set.
i32 LoadExportClothDetail();
void SaveExportClothDetail(i32 detail);

// `[Export] ReduceBones=`: the export dialogs' *Reduce bones*, 0 off or the
// tier + 1 (BONE_REDUCTION_RESEARCH.md §7.3); off unless set.
i32 LoadExportReduceBones();
void SaveExportReduceBones(i32 tier);

// `[Input] TrackpadNavigation=`: two fingers on a Mac's trackpad orbit the view
// instead of zooming it (app/orbit_camera_input.h). On unless set to 0; read
// on a Mac alone.
bool LoadTrackpadNavigation();
void SaveTrackpadNavigation(bool on);

// `[Input] CameraOrbit= CameraPan= CameraZoom= CameraFly=`: View ▸ Camera
// Sensitivity, each a factor clamped to tuning's range; 1 unless set.
struct CameraSpeeds; // app/orbit_camera_input.h
CameraSpeeds LoadCameraSpeeds();
void SaveCameraSpeeds(const CameraSpeeds& speeds);

// `[Input] OrbitSelection=`: the navigation strip's Orbit Around Selection, one
// for every workspace. On unless set to 0.
bool LoadOrbitSelection();
void SaveOrbitSelection(bool on);

// `[Viewer] FrameRate=`: Settings ▸ General ▸ Frame rate, by its key
// (app/frame_pace.h). Empty when unset, which is Automatic.
std::string LoadFrameRateKey();
void SaveFrameRateKey(const std::string& key);

// `[Edit] NoMaterialColor=r,g,b`: what the editor draws a mesh that wears no
// material in, in place of the file's white. The viewer's, never the model's.
Vector3f LoadNoMaterialColor();
void SaveNoMaterialColor(const Vector3f& color);

// `[Edit] OptimizeMeshes= OptimizeBlended= OptimizeNodes= OptimizeKeepTPose=
// OptimizeMaterials= OptimizeKeys= OptimizeAsk=`: what a conversion to WEM --
// entering Edit Mode, File ▸ Export ▸ WEM -- does to the document it makes
// (EDIT_MODE_OPTIMIZE_DESIGN.md).
struct ConversionOptimize {
    bool meshes = true;
    bool blended = false;
    bool nodes = true;
    /// With `nodes`, entering Edit Mode keeps what the T-pose solve reads a
    /// limb by (`wem::TPoseNodes`, EDIT_MODE_REPOSING_PLAN.md Q8).
    bool keepTPose = true;
    bool materials = true;
    bool keys = true;
    /// Entering Edit Mode asks for these first, when it converts.
    bool ask = true;

    bool any() const {
        return meshes || nodes || materials || keys;
    }
};
ConversionOptimize LoadConversionOptimize();
void SaveConversionOptimize(const ConversionOptimize& optimize);

// `[Edit] Sc2DropHelpers= Sc2ExactKeys= Sc2ReduceKeys= Sc2RebuildLimbs=
// Sc2Ask=`: what entering Edit Mode does to a shipped StarCraft II
// or Heroes `.m3` (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R5, R6). Apart from the
// Warcraft III set: the two games' choices never mix.
struct Sc2EntryChoices {
    /// Drop the bones and helpers that draw nothing, carry nothing, and that
    /// nothing in the model or the engine names.
    bool dropHelpers = true;
    bool exactKeys = true;
    /// Remove keys within 0.1 % of the model's height.
    bool reduceKeys = false;
    /// Reconnect the limbs 3ds Max held by IK, and name them. No goal is
    /// added: Pose Stages' *3ds Max IK limbs* does that, a limb at a time.
    bool rebuildLimbs = true;
    /// Fit Curves over every animation once entered, as a run of its own and
    /// one undo step (SC2_CURVE_LIFT_DESIGN.md §8.3); not one of `any()`'s.
    bool fitCurves = false;
    bool ask = true;

    bool any() const {
        return dropHelpers || exactKeys || reduceKeys || rebuildLimbs;
    }
};
Sc2EntryChoices LoadSc2EntryChoices();
void SaveSc2EntryChoices(const Sc2EntryChoices& choices);

// `[Viewer] ShowViewCube=`: View ▸ Show ▸ View Cube. The viewer's own widget
// rather than a render setting, so it is not in `[Display]`'s table.
bool LoadShowViewCube();
void SaveShowViewCube(bool show);

// `[Viewer] Welcomed=`: the welcome wizard has been closed once
// (WELCOME_WIZARD_DESIGN.md §2). An interactive launch whose file lacks it
// shows the wizard, so deleting the file brings it back.
bool LoadWelcomed();
void SaveWelcomed();

// `[Viewer] LastVersion=`: the version of the last interactive launch, which
// tells the first one after an update (ui/whats_new_window.h). Empty when unset.
std::string LoadLastVersion();
void SaveLastVersion(const std::string& version);

// `[Viewer] ColorTheme=`: Preferences ▸ Themes, by the theme's key
// (ui/color_theme.h). Empty when unset, which is the default theme.
std::string LoadColorThemeKey();
void SaveColorThemeKey(const std::string& key);

// `[Viewer] InterfaceTheme=`: Preferences ▸ Themes, by the interface's key
// (imgui_theme.h). Empty when unset, which is Midnight.
std::string LoadInterfaceThemeKey();
void SaveInterfaceThemeKey(const std::string& key);

// `[Viewer] ColouredIcons=`: Preferences ▸ Themes, whether icons wear the
// theme's colours (icon_paint.h). They do when unset.
bool LoadColouredIcons();
void SaveColouredIcons(bool on);

// `[Mcp] Enabled= Port= Allowed= Roots=`: Preferences ▸ General ▸ MCP server
// (MCP_SERVER_PLAN.md M0.7). `Allowed` lists the clients the user chose to
// always allow, and `Roots` the folders saves may write into, `|`-separated.
struct McpSettings {
    bool enabled = false;
    u16 port = 13390;
    std::vector<std::string> allowed;
    std::vector<std::string> roots;
};
McpSettings LoadMcpSettings();
void SaveMcpSettings(const McpSettings& settings);

// `[Update] CheckAtStartup= Nightly=`: Preferences ▸ General ▸ Updates, the
// Updates window and the welcome wizard (platform/app_update.h). The check is
// on unless set off: on Windows it downloads what it finds, on macOS and Linux
// it says that a release is out. Nightly is off unless set.
struct UpdateSettings {
    bool checkAtStartup = true;
    /// The nightly prerelease is offered as well as releases.
    bool nightly = false;
};
UpdateSettings LoadUpdateSettings();
void SaveUpdateSettings(const UpdateSettings& settings);

// `[Layout] Rail= Scale= Panel.<workspace>=`: how the user arranged the editor -- the
// mode rail's order and each workspace panel's width against the right edge,
// or the rectangle it floats in. By workspace name, `|`-separated for the rail,
// so a workspace added later shifts nothing that was saved.
struct UiLayoutSettings {
    struct Panel {
        /// The workspace's key, or `uvwindow` for the UV window.
        std::string workspace;
        f32 width = 0.0f; ///< Docked; 0 is the panel's own default.
        bool floating = false;
        f32 x = 0.0f;
        f32 y = 0.0f;
        f32 w = 0.0f;
        f32 h = 0.0f;
    };
    std::vector<std::string> rail;
    std::vector<Panel> panels;
    /// The display scale the panels were arranged at; 0 where an older build
    /// saved them, which are then taken as they are.
    f32 scale = 0.0f;
};
UiLayoutSettings LoadUiLayout();
void SaveUiLayout(const UiLayoutSettings& layout);

// Dear ImGui's own window layout (its `[Window][...]` and `[Table][...]`
// sections, and the sizes in imgui_saved_sizes.h), kept at the end of this
// file rather than in an imgui.ini beside it. Loading takes in the imgui.ini an
// older build left, once; saving writes only a layout that changed.
std::string LoadImGuiLayout();
void SaveImGuiLayout(std::string_view text);

// Point @p provider at @p game and apply that game's saved overrides. Startup
// and the Settings profile panel both go through here so a provider is
// configured identically whether the user picked the game now or last week.
void ApplyIoPathOverrides(io::FileContentProvider& provider, ProductId game);

} // namespace whiteout::flakes

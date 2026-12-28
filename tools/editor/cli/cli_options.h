#pragma once

// ============================================================================
// The viewer's command line: every option as one table row, parsed into
// CliOptions, and the run mode the options select.
//
// Scripts drive the exe by these flags (render-diff.ps1, war3-diff.ps1,
// particle-diff.ps1, sc2-particle-coverage.ps1, the viewer gates), so a row's
// name, alias, arity and effect are a contract. Device-free:
// viewer_cli_options_test replays tests/data/viewer_cli_characterisation.txt.
// ============================================================================

#include "export/export_options.h"
#include "capture/export_recipe.h"
#include "harness/frame_bench.h"
#include "harness/ui_shot.h"
#include "whiteout/flakes/enums.h"
#include "whiteout/flakes/gfx_types.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes::cli {

namespace wem = ::whiteout::models::wem;

// ---- Gates -------------------------------------------------------------------

/// Gate G5's scripted scenario. The `.mdx` and `.m2` arms need nothing like it —
/// they play whatever sequence the model opens on and cut hard between them, so
/// "spawn and let it run" already covers their whole playback surface.
/// StarCraft II's does not: layered plays, blend envelopes and cross-fades only
/// exist once something asks for a second sequence.
///
/// Everything is frame-indexed rather than time-indexed on purpose. The
/// capture's dt is fixed, so a frame number is an exact millisecond, and a
/// baseline recorded today stays reproducible if the dt ever changes shape.
struct AnimScenario {
    /// Index or (case-insensitive substring of a) name. Empty leaves whatever
    /// the model opens on, which is what the geometry arm records.
    std::string sequence;
    /// Hard-ish switch: `SetActiveSequence`, so it takes the format's own
    /// transition policy — a cut for WC3/WoW, a cross-fade for M3.
    i32 switchFrame = -1;
    std::string switchSequence;
    /// Additive layer: a second play stacked on the first, the only way to reach
    /// the weight-budget blender.
    i32 layerFrame = -1;
    std::string layerSequence;
    i32 layerBlendInMs = 250;
    f32 layerWeight = 1.0f;
    /// One sub-track container of the layered sequence, or -1 for all of them.
    /// The Marine's shield is `Cover` sub-track 0; playing the whole of `Cover`
    /// also runs `Cover_full`, so only this can isolate a prop.
    i32 layerSubtrack = -1;
    /// Silence the model's global loops. The engine plays them, and silencing
    /// is how a baseline pins one sequence on its own.
    bool noGlobals = false;
    /// Print the sequence table and stop: sequence indices are export order and
    /// differ per model, so the corpus names sequences and this lists them.
    bool list = false;
    /// Print every `PAR_`'s statics and stop — the SC2 particle content survey
    /// (SC2_PARTICLE_PLAN.md §5).
    bool particleList = false;
    /// Print every `ATT_` after the first frame: name, bone, the bone's
    /// model-space position and rest visibility (WC3_TO_SC2_COMPLETION_PLAN.md
    /// C3.5).
    bool attachList = false;
    /// Print every `RIB_` as registration sees it and stop (C7.5).
    bool ribbonList = false;
    /// Turn the pose stages on and install a ground plane, so a capture can see
    /// terrain IK and the turret. Off in every other arm, which is what makes
    /// the byte-identical baselines mean "the animation did not move".
    bool solvers = false;
    /// Ground plane height for the solver arm. Non-zero is the interesting case:
    /// a plane at the model's own feet is what the tolerance skip declines.
    f32 groundZ = 0.0f;
    /// Aim target for turrets, in model space. Only used with @ref solvers.
    bool hasAim = false;
    Vector3f aim{0.0f, 0.0f, 0.0f};
    /// Collapse a Diablo III rigid rig after the settle. D3 builds one on a
    /// gameplay event, not at load, so nothing else can tell a rig that failed
    /// to build from one nobody armed.
    bool ragdoll = false;
    /// Dress a Diablo III player character by item name before the settle:
    /// (EVisualSlot ordinal, GameBalance item name).
    std::vector<std::pair<i32, std::string>> d3Equip;
    /// (EVisualSlot ordinal, dye row), applied after the equips.
    std::vector<std::pair<i32, i32>> d3Dyes;
    bool d3Sheathed = false;
    /// Dress a Diablo II Resurrected unit before the spawn: (slot, variant),
    /// slot `*` for every slot offering the variant.
    std::vector<std::pair<std::string, std::string>> d2rParts;
    /// A player's items: (attach location, item unit file).
    std::vector<std::pair<i32, std::string>> d2rItems;
    /// The weapon class a unit's states play for (`1hs`); empty for its own.
    std::string d2rWeaponClass;
    /// An Overwatch model's parts to hide or show, by their place in its list.
    std::vector<std::pair<u32, bool>> owParts;
    /// The look it wears, by its GUID; 0 for its own.
    u64 owLook = 0;
    /// A Diablo IV actor's dye, by the install's Dye name (`Purple`).
    std::string d4Dye;
    /// A Diablo or World of Warcraft player's outfit, or a Diablo IV mount's
    /// or NPC's, in its wardrobe's words (`tier:3,sheathed`). The draw trace dresses Diablo IV's.
    std::string outfit;
    /// A world map object's doodad sets to turn on besides set 0.
    std::vector<u16> wmoDoodadSets;
    /// Print the skinning plumbing and a per-frame pose hash. A frozen palette
    /// renders a healthy bind pose; a hash that never moves is the cheap tell.
    bool probe = false;

    bool Any() const {
        return !sequence.empty() || switchFrame >= 0 || layerFrame >= 0 || noGlobals || list ||
               probe || solvers || ragdoll || !d3Equip.empty() || !wmoDoodadSets.empty();
    }
};

/// `--draw-trace <model>`: gates G1 (draw trace) and G2 (golden image).
struct DrawTraceOptions {
    std::string recordPath;
    std::string checkPath;
    std::string goldenPath;
    /// The golden is the mean of the last N frames' readbacks rather than the
    /// last frame: a random particle cloud's one frame measures its draws, and
    /// its mean what the emitter looks like. 0: the last frame.
    i32 goldenMeanFrames = 0;
    /// Draw no particles or ribbons: the frame a particle comparison measures
    /// the particles over.
    bool noParticles = false;
    /// Draw no grid or axes: the effects alone (G4).
    bool noGrid = false;
    bool hd = false;
    /// Route SD through the HDR scene target + tonemap, as the interactive viewer
    /// does for D3. Off by default so the recorded baselines keep their meaning.
    bool sdHdr = false;
    /// A DebugView value (include/whiteout/flakes/enums.h); -1 leaves it off.
    i32 debugView = -1;
    /// The viewport's Edges over that view (renderer::Viewport::edgedFaces).
    bool edges = false;
    /// Select every Nth vertex and triangle of every geoset (the mesh overlay's
    /// selection arm); 0 selects nothing.
    i32 selectStride = 0;
    /// Geoset ids to mark Selected (`3` or `0,4`): the Mesh workspace's marks.
    std::string markGeosets;
    /// The viewport's level-of-detail override (-1 picks by size); 0 is what
    /// every baseline is recorded at.
    i32 lodOverride = 0;
    /// A modelling level's element display on every geoset:
    /// `cage[+dots][+diagonals][+xray]` or `dots[+xray]`
    /// (EDIT_MODE_MODELLING_DESIGN.md §6.2). Empty is none.
    std::string elementDisplay;
    /// Face ids that join each triangle to the next one when the two share an
    /// edge, so a quad written as two triangles draws as a quad.
    bool facePairs = false;
    /// Select every Nth edge by its own state (MeshElementKind::Edge); 0 none.
    i32 edgeSelectStride = 0;
    /// Mark every Nth edge as a UV mark and the edge after it as a UV cut
    /// (EDIT_MODE_UV_PLAN.md U9); 0 none.
    i32 edgeMarkStride = 0;
    /// Hover the first 16 elements of this kind (`vertex`, `edge`, `face`) on
    /// the lowest-id geoset of every actor. Empty is none.
    std::string hoverKind;
    /// A weight view and the bone it shows, `<view>:<node>` — `bone:12`,
    /// `influences`, `count`, `problems`, `stretch` (EDIT_MODE_SKIN_DESIGN.md
    /// §4.2). Empty leaves every actor's weight view off.
    std::string weightView;
    /// Draw the geosets the source hides as ghosts.
    bool ghosts = false;
    /// Geoset ids to show; every other one is hidden from the view.
    std::string onlyGeosets;
    bool unlitOddGeosets = false;
    bool noClothDeform = false;
    bool noRefraction = false;
    bool refractionMask = false;
    bool noDistortion = false;
    bool distortionBuffer = false;
    bool noMultiTex = false;
    bool noDepthEffects = false;
    bool debugLight = false;
    bool shadows = false;
    /// A shader fog mode (bls::FogParams::mode); 0 is off.
    i32 fogMode = 0;
    /// Warcraft III's tileset by its letter (io::TilesetLetter); empty keeps
    /// Lordaeron Summer.
    std::string tileset;
    bool lazyAnim = false;
    /// The `WindSettings` row bone-wind models sway to; -1 keeps the setting's.
    i32 wowWindRow = -1;
    /// Diablo III's retail programs (RenderSettings::D3RetailProgramsEnabled).
    bool d3Retail = true;
    /// The `Light` row `.m2`s are lit by, and the time of day in minutes; -1
    /// keeps the settings'.
    i32 wowLight = -1;
    i32 wowTime = -1;
    /// Warcraft III HD's occlusion: 0 GTAO, 1 ASSAO, 2 ASSAO at full strength up
    /// close, 3 none; -1 keeps the setting's.
    i32 wc3Ao = -1;
    /// Warcraft III HD's anti-aliasing.
    bool wc3Aa = false;
    /// And its supersampling, in percent.
    i32 wc3Ss = 100;
    /// WoW's Shadow Quality entry (0 Low .. 5 Ultra High); -1 keeps the setting's.
    i32 wowShadows = -1;
    /// WoW's SSAO (0 Off .. 4 Ultra); -1 keeps the setting's.
    i32 wowSsao = -1;
    /// WoW's ground-clutter preset (1..10); -1 keeps the setting's.
    i32 wowGroundClutter = -1;
    /// WoW's waterDetail (0..3); -1 keeps the setting's.
    i32 wowWaterDetail = -1;
    i32 wowArea = -1;
    bool allowLateAssets = false;
    f32 distanceTol = 0.0f;
    i32 cameraDistance = 350;
    f32 cameraYaw = 0.7f;
    f32 cameraPitch = 0.35f;
    f32 cameraTargetX = 0.0f;
    f32 cameraTargetY = 0.0f;
    f32 cameraTargetZ = 50.0f;
    f32 cameraFar = 0.0f; ///< 0 keeps the camera's default
    /// Units a second every instance flies along x, the camera's target with
    /// it: a missile's trail is laid only in flight (G4).
    f32 fly = 0.0f;
    i32 perturbSeed = 0;
    /// Every particle emitter's seed, and every PopcornFX effect's fixed seed,
    /// from this (0 keeps theirs): one draw of a random effect (G4).
    i32 particleSeed = 0;
    /// The background, `r,g,b` in 0..255; black unless set.
    std::string background;
    /// Every instance's team colour, `r,g,b` in 0..255; the actor's red unless
    /// set (G4 compares a team effect on a colour both games share).
    std::string team;
    /// Every captured frame's readback, at 1/8 size and sRGB-encoded, one
    /// after another (64 × 64 RGBA8 each): what G4 compares.
    std::string framesOut;
    i32 instances = 3;
    /// `wc3 | wow | sc2 | d3`, as typed; validated when the run starts. Empty
    /// is the corpus arm: nothing resolves beyond the file it was handed.
    std::string game;
    AnimScenario anim;
};

/// `--particle-diff <model>`: the L1/L2 particle trace harness.
struct ParticleDiffOptions {
    std::string recordPath;
    std::string checkPath;
    bool curveTolerance = false;
    bool dump = false;
    bool useDevice = true;
};

// ---- Conversion -------------------------------------------------------------

struct ConvertOptions {
    std::filesystem::path wemPath;

    std::filesystem::path mdxPath;
    MdxExportOptions mdx;
    /// Diablo IV: every clip, not the ones an export starts with.
    bool allClips = false;

    std::filesystem::path m3Path;
    M3ExportOptions m3;

    /// `.gltf` writes JSON + .bin + images; anything else one `.glb`
    /// (`gltf.binary` is decided from this path when the export runs).
    std::filesystem::path gltfPath;
    GltfExportOptions gltf;

    /// The `.obj`; its `.mtl` and textures land beside it.
    std::filesystem::path objPath;
    ObjExportOptions obj;

    /// The `.fbx` (one per clip with `fbx.splitClips`); textures beside it.
    std::filesystem::path fbxPath;
    FbxExportOptions fbx;

    /// The `.3mf` or `.stl` of `--export-3mf` / `--export-stl`; `--print-also`
    /// names the files written beside it (PRINT_EXPORT_DESIGN.md §17).
    std::filesystem::path printPath;
    PrintExportOptions print;

    /// Save As for a model that IS `.m3`.
    std::filesystem::path saveM3Path;
    M3SaveOptions saveM3;

    /// Save As for a model that is already Warcraft III — including one the
    /// viewer holds as a document: a `.wem` or a `.gltf` opened as either
    /// Warcraft III profile writes the profile it was opened as. `.mdl` writes
    /// text, anything else binary.
    std::filesystem::path saveMdxPath;
    /// Hiveworkshop MDL rather than the engine-faithful dialect; `.mdl` only.
    bool saveMdxHive = false;
    /// Write the referenced textures that are not the game's own beside the
    /// model, keeping each one's format (Save As's own default; the dialog can
    /// convert them).
    bool saveMdxTextures = false;
    /// The World of Warcraft skin profile a held document writes.
    u32 saveMdxSkinProfile = 0;
    /// `--save-mdx-lods on|off`: a held document's generated levels of detail,
    /// over its own setting. Unset, the model's own.
    std::optional<bool> saveMdxLods;

    /// Commit (archive_commit.h): the model written as `--export-mdx` /
    /// `--export-m3` writes it — or, already in that format, as `--save-mdx` /
    /// `--save-m3` with its textures — into this existing map, mod or MPQ.
    std::filesystem::path commitMdxArchive;
    std::filesystem::path commitM3Archive;
    /// The model's path inside it; empty takes the dialog's default.
    std::string commitPath;
};

// ---- Animation capture ----------------------------------------------------------

/// `--export-anim` and its modifiers. A recipe file is the base and flags
/// override it, so the overrides are optional: only what the user typed may
/// overwrite what the recipe stored.
struct CaptureCliOptions {
    bool enabled = false;
    /// The positional sequence index; ignored when any `--export-clip` is given.
    i32 sequence = 0;
    std::optional<i32> fps;
    std::filesystem::path folder;
    /// `name|#index[:repeats][@speed]`.
    std::vector<std::string> clips;
    i32 durationMs = 0; ///< 0 = the queue's own length
    std::optional<ExportFill> fill;
    i32 preRollMs = 0;
    /// Applied to every clip start, so a queue can cross-fade without a recipe.
    i32 blendMs = 0;
    i32 frameStep = 1;
    bool orbit = false;
    f32 orbitDegPerSec = 0.0f;
    std::optional<f32> orbitRevolutions;
    std::optional<f32> orbitPitch;
    f32 orbitDistance = 0.0f;
    f32 orbitStart = 0.0f;
    bool orbitFit = false;
    OrbitSubject subject = OrbitSubject::Camera;
    i32 angles = 1;
    i32 sheetColumns = -1; ///< -1 = not a sheet, 0 = auto
    bool crop = false;
    std::string nameTemplate;
    std::filesystem::path recipeFile;
    std::optional<ExportFormat> format;
    std::optional<bool> transparent;
    std::optional<bool> captureUi;
    std::optional<std::pair<i32, i32>> resolution;
    i32 camera = -1; ///< -1 = free camera; >= 0 = model camera preset index
};

// ---- Everything ----------------------------------------------------------------

struct CliOptions {
    std::optional<gfx::GfxApi> backend;
    /// Dawn's adapter backend (d3d11/d3d12/vulkan/gl/metal), for `--backend webgpu`.
    std::string wgpuBackend;

    /// The first positional path, and the rest, each opened in its own tab.
    std::filesystem::path model;
    std::vector<std::filesystem::path> extraModels;

    /// World of Warcraft's `id;path` CSV, the TACT key list and the loose tree
    /// searched before the archives. The GUI takes these from Settings > IO;
    /// headless runs happen before those apply.
    std::string listfilePath;
    std::string owListfilePath;
    std::string tactKeyPath;
    std::string contentRoot;

    /// Which profile a `.wem` opens as. `Count` leaves it to the document.
    wem::ProfileId wemProfile = wem::ProfileId::Count;
    /// What an FBX, OBJ or glTF's numbers are read as; unset, what the file says.
    std::optional<wem::LengthUnit> importUnits;
    /// `.m3a` files merged into the loaded `.m3` before anything else runs.
    std::vector<std::filesystem::path> attachAnims;
    /// `--optimize`: a scripted run's conversions to WEM (`--export-wem`, an
    /// Edit Mode entry) optimize as the settings' defaults say. Off without it,
    /// so a round-trip gate converts the model it names.
    bool optimize = false;
    bool listClips = false;
    /// G14: every material through the Materials preview, checked (harness/material_preview_check.h).
    bool materialPreviewCheck = false;
    /// The Effects workspace's device-level gates (harness/effect_stage_check.h), and
    /// the text a case's name must hold to run (all when empty).
    bool effectStageCheck = false;
    std::string effectStageCase;
    /// Where the settings round trip writes what it read
    /// (harness/settings_round_trip.h); empty runs none.
    std::filesystem::path settingsRoundTrip;
    /// `--apply-update`: the viewer whose exit the install waits for, and
    /// whether to start the viewer again after it.
    std::optional<i32> applyUpdate;
    bool relaunch = false;
    /// `--languages-dir`: where this run reads the language packs (LanguagesDir()).
    std::filesystem::path languagesDir;
    /// Force the collision-shape overlay on, so a headless capture shows it.
    bool showCollisions = false;
    /// `--d4-route a|b`: Diablo IV's shading for this run, over the setting's.
    std::optional<bool> d4RouteB;
    /// `--ow-route a|b`: Overwatch's, the same.
    std::optional<bool> owRouteB;
    /// `--d4-module on|off`: RenderSettings::D4Module for this run.
    std::optional<bool> d4Module;

    /// The MCP server (MCP_SERVER_PLAN.md C1): `--mcp-http` serves this run
    /// over loopback HTTP, on `--mcp-port` (0 = any free port) or the
    /// settings' port; `--mcp-stdio` is a hidden instance a client starts and
    /// talks to over its pipes, and with `--mcp-http` serves both.
    bool mcpHttp = false;
    std::optional<i32> mcpPort;
    bool mcpStdio = false;
    /// `--mcp-test-no-token`: the hidden instance's HTTP side takes requests
    /// with no bearer token, for the conformance suite, which cannot send one.
    bool mcpTestNoToken = false;
    /// `--mcp-test-iconify`: the hidden instance minimises its window first, so
    /// a probe can check that calls still run and render meanwhile.
    bool mcpTestIconify = false;
    /// Folders `doc_save` may write into besides the document's own.
    std::vector<std::filesystem::path> mcpRoots;

    bool headlessTest = false;
    bool multiSceneTest = false;
    bool childModelCheck = false;
    /// `--live-skin-check`: the live skin draws what a rebuild would
    /// (EDIT_MODE_SKIN_DESIGN.md §11.6).
    bool liveSkinCheck = false;
    /// `--live-geometry-check`: a geoset rewritten in place moves alone and
    /// comes back (EDIT_MODE_MODELLING_DESIGN.md §6.1).
    bool liveGeometryCheck = false;
    bool particleDiff = false;
    bool drawTrace = false;
    /// `--trace-frames`: shared by the particle diff, the draw trace and the
    /// child-model check.
    i32 traceFrames = 120;
    DrawTraceOptions drawTraceOptions;
    ParticleDiffOptions particleDiffOptions;

    ConvertOptions convert;
    CaptureCliOptions capture;
    UiShotOptions uiShot;
    FrameBenchOptions bench;
};

/// What one run of the exe does. Picked from the options in a fixed precedence;
/// every scripted mode states whether it needs a visible window.
enum class RunMode : u8 {
    Interactive,
    HeadlessTest,
    MultiSceneTest,
    ChildModelCheck,
    LiveSkinCheck,
    LiveGeometryCheck,
    ParticleDiff,
    DrawTrace,
    ListClips,
    UiShot,
    /// `--ui-shot-list`: the shot table printed before anything starts.
    ListShots,
    FrameBench,
    MaterialPreviewCheck,
    EffectStageCheck,
    SettingsRoundTrip,
    ExportWem,
    ExportMdx,
    ExportM3,
    ExportGltf,
    ExportObj,
    ExportFbx,
    ExportPrint,
    SaveM3,
    SaveMdx,
    CommitMdx,
    CommitM3,
    CaptureAnimation,
    /// `--mcp-stdio`: the hidden window serves the client on its pipes until
    /// the client closes them.
    McpStdio,
    /// `--apply-update <pid>`: the staged exe installs its update
    /// (platform/app_update.h), before anything else starts.
    ApplyUpdate,
};

RunMode SelectRunMode(const CliOptions& options);

/// Only the interactive viewer is shown. A scripted mode that needs the full
/// app runs it in a hidden window, so a corpus sweep never flashes or steals
/// focus.
constexpr bool NeedsWindow(RunMode mode) {
    return mode == RunMode::Interactive;
}

/// The modes that dispatch before the viewer app exists and never open a window.
constexpr bool IsGateHarness(RunMode mode) {
    return mode == RunMode::HeadlessTest || mode == RunMode::MultiSceneTest ||
           mode == RunMode::ChildModelCheck || mode == RunMode::ParticleDiff ||
           mode == RunMode::DrawTrace;
}

/// A command line the parser rejects: a missing value, a value that is another
/// flag, a non-number where a number goes.
inline constexpr i32 kUsageExitCode = 2;

struct ParseResult {
    CliOptions options;
    /// Printed to stderr whatever happens next, e.g. an unknown `--d3-equip` slot.
    std::string warnings;
    /// Set when the command line already decided the run: `--help` (0) or a
    /// rejected value.
    std::optional<i32> exitCode;
    /// What to print before exiting: the help text (stdout) or the reason (stderr).
    std::string message;
    bool messageIsError = false;
};

/// @p args excludes the program name.
ParseResult Parse(std::span<const std::string> args);

/// Model paths and nothing else, as the shell launches the viewer for a file:
/// a command line that hands its models to a viewer already open
/// (platform/viewer_instance.h). Any option keeps the run its own.
bool OnlyDocuments(std::span<const std::string> args);

/// The `--help` text, grouped, one line per option.
std::string HelpText();

/// `vk` / `D3D12` / ... through the backend table, `wc3 | wow | sc2 | heroes | d3` for
/// `--draw-trace-game`.
std::optional<ProductId> TraceGameFromName(std::string_view name);

} // namespace whiteout::flakes::cli

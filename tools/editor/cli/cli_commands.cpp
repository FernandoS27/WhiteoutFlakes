#include "cli/cli_commands.h"

#include "app/platform_window.h"
#include "app/reference_images.h"
#include "app/viewer_tuning.h"
#include "backend_names.h"
#include "capture/capture_controller.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/reference_planes.h"
#include "edit/viewport_profile.h"
#include "export/model_export_service.h"
#include "features/d4_wardrobe.h"
#include "features/game_features.h"
#include "features/sc2_animation_files.h"
#include "ini_file.h"
#include "io/load_task.h"
#include "io/wem/wem_import.h"
#include "session/storage_session.h"
#include "string_util.h"
#include "cubeb_sound_emitter.h"
#include "capture/export_ini.h"
#include "capture/export_recipe.h"
#include "export/archive_commit.h"
#include "harness/effect_stage_check.h"
#include "harness/material_preview_check.h"
#include "harness/settings_round_trip.h"
#include "harness/ui_shot.h"
#include "localization.h"
#include "platform/app_update.h"
#include "platform/platform_paths.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "ui/backend_notice.h"
#include "ui/hotkeys.h"
#include "ui/ui_metrics.h"
#include "ui/welcome_window.h"
#include "ui/whats_new_window.h"
#include "app/viewer_app.h"
#include "whiteout/flakes/util/path_utf8.h"
#if WDX_HAVE_MCP
#include "mcp/mcp_host.h"
#endif

#include <nfd.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <vector>

namespace whiteout::flakes::cli {

namespace {

namespace fs = std::filesystem;

// The scripted modes that work on a loaded model, and the flag that asked.
const char* ModelFlagOf(RunMode mode) {
    switch (mode) {
    case RunMode::ListClips:
        return "--list-clips";
    case RunMode::MaterialPreviewCheck:
        return "--material-preview-check";
    case RunMode::EffectStageCheck:
        return "--effect-stage-check";
    case RunMode::ExportWem:
        return "--export-wem";
    case RunMode::ExportMdx:
        return "--export-mdx";
    case RunMode::ExportM3:
        return "--export-m3";
    case RunMode::ExportGltf:
        return "--export-gltf";
    case RunMode::ExportObj:
        return "--export-obj";
    case RunMode::ExportFbx:
        return "--export-fbx";
    case RunMode::ExportPrint:
        return "--export-3mf";
    case RunMode::SaveM3:
        return "--save-m3";
    case RunMode::SaveMdx:
        return "--save-mdx";
    case RunMode::CommitMdx:
        return "--commit-mdx";
    case RunMode::CommitM3:
        return "--commit-m3";
    case RunMode::CaptureAnimation:
        return "--export-anim";
    default:
        return nullptr;
    }
}

// The `<code>.ini` catalogs in `lang/` next to the exe, and the user's packs.
// A file that names no language: the system's, where there is a catalog
// for it (WELCOME_WIZARD_DESIGN.md §4.1). A scripted run stays in English,
// so a shot does not depend on the machine's locale.
void LoadLanguage(const std::string& code, bool interactive) {
    i18n::Localizer& localizer = i18n::Localizer::instance();
    localizer.load(io::PathToUtf8(AssetDir() / "lang"), io::PathToUtf8(LanguagesDir()), code);
    if (code.empty() && interactive)
        localizer.setLanguage(i18n::languageFromLocale(platform::SystemLanguageCode(), localizer.languages()));
}

// No device came up, so there is no window to say it in.
void SayNoBackend(const tools::BackendChoice& backend) {
    ini::IniMap file;
    file.Load(SettingsIniPath());
    const std::string* code = file.Get("Display.Language");
    LoadLanguage(code ? *code : std::string(), /*interactive=*/true);
    platform::ShowFailure(ui::kWindowTitle,
                          backend.only ? i18n::FormattedLogical("backend.failed.only",
                                                                tools::BackendNameOf(backend.api).label.data())
                                       : i18n::Unshape(i18n::tr("backend.failed")));
}

// Persistent settings, the UI language and the IO profile. After Open: they
// validate against services the device brings up (ShadowService's cascades).
void ApplySettings(ViewerApp& app, renderer::RenderService& renderer, const CliOptions& options, bool interactive) {
    bool loopPolicy = app.Playback().LoopNonLooping();
    bool forceHdPolicy = app.Loader().ForceHd();
    std::string languageCode;
    SetViewerDefaults(renderer);
    LoadSettingsIni(renderer, loopPolicy, forceHdPolicy, languageCode, ViewKeys::Callers);
    {
        // What each workspace's view shows, which the app tells the renderer
        // every frame (ViewerApp::ApplyViewport).
        ini::IniMap file;
        file.Load(SettingsIniPath());
        edit::LoadViewport(file, app.Views());
        app.References().SetOld(edit::LoadOldReferencePlanes(file));
        if (interactive && edit::DeprecateOldReferencePlanes(file))
            file.Save(SettingsIniPath());
    }
    app.Playback().SetLoopNonLooping(loopPolicy);
    app.Loader().SetForceHd(forceHdPolicy);
    hotkeys::Load(SettingsIniPath());

    LoadLanguage(languageCode, interactive);

    // Settings > IO, per game: the profile the panel was left on is loaded now.
    // Through the app so the product is recorded as configured — switching onto
    // it later must not re-apply (see ViewerApp::ApplyProfile).
    app.Session().ApplyProfile(app.Session().SettingsProfile(), /*force=*/true);

    if (options.showCollisions)
        app.Views().SetShown(Workspace::Preview, edit::kShowCollisions, true);
    // The run's route over the one the file kept.
    if (options.d4RouteB)
        renderer.Settings().SetD4RouteB(*options.d4RouteB);
    if (options.owRouteB)
        renderer.Settings().SetOwRouteB(*options.owRouteB);
    if (options.d4Module)
        renderer.Settings().SetD4Module(*options.d4Module);
    // For the runs that render without a tick: a capture, an export.
    app.ApplyViewport();
}

// The model, in what `--outfit` dresses it in: Diablo IV's opens in it, another
// game's is put on.
bool LoadDressed(ViewerApp& app, const CliOptions& options) {
    const std::string& words = options.drawTraceOptions.anim.outfit;
    std::vector<std::string> issues;
    std::shared_ptr<const io::D4PlayerDesc> d4;
    if (D4Wardrobe* wardrobe = app.Features().D4Outfit(); wardrobe && !words.empty())
        d4 = wardrobe->ParseOutfit(io::PathToUtf8(options.model), words, issues);
    const bool worn = d4 || words.empty();
    if (!app.Loader().LoadModel(options.model, std::move(d4)))
        return false;
    if (Wardrobe* wardrobe = worn ? nullptr : app.Features().Dressing()) {
        issues.clear();
        wardrobe->SetWords(words, issues);
        wardrobe->Settle();
    }
    for (const std::string& issue : issues)
        std::cerr << "--outfit: " << issue << "\n";
    return true;
}

// The documents the command line names. A scripted run loads them now: its
// work follows immediately and cannot wait for a load that finishes later.
// The interactive viewer queues them for the frame loop, which puts a progress
// bar in front of each — loading here, before any frame exists, is what froze
// the window with nothing on screen.
void OpenDocuments(ViewerApp& app, const CliOptions& options, bool loadNow) {
    // Before any open: the profile decides which game's storage the textures
    // resolve against, which FollowModelGame settles on the way in.
    app.Loader().SetPreferredWemProfile(options.wemProfile);
    app.Loader().SetImportUnits(options.importUnits);

    if (!options.model.empty()) {
        // No exists() pre-check for a synchronous load: LoadModel accepts a
        // storage-internal path and says so itself when nothing resolves it.
        if (loadNow) {
            if (!LoadDressed(app, options))
                std::cerr << "Failed to load model.\n";
        } else if (!fs::exists(options.model)) {
            std::cerr << "File not found: " << io::PathToUtf8(options.model) << "\n";
        } else {
            app.Loader().QueueInitialOpen(options.model);
        }
    }
    // The rest in their own tabs; the last one loaded ends up active.
    for (const auto& extra : options.extraModels) {
        if (!fs::exists(extra)) {
            std::cerr << "File not found: " << io::PathToUtf8(extra) << "\n";
        } else if (loadNow) {
            if (!app.Loader().LoadModel(extra))
                std::cerr << "Failed to load model: " << io::PathToUtf8(extra) << "\n";
        } else {
            app.Loader().QueueInitialOpen(extra);
        }
    }

    // After this the sequence list — the toolbar dropdown and --export-anim's
    // index — spans the model's sequences followed by each attached file's.
    for (const auto& anim : options.attachAnims) {
        Sc2AnimationFiles* sc2 = app.Features().Sc2();
        if (!sc2 || !sc2->Attach(anim)) {
            std::cerr << "Failed to attach animation file: " << io::PathToUtf8(anim) << "\n";
        } else {
            std::printf("[viewer] attached '%s'; %zu sequence(s) now available\n",
                        io::PathToUtf8(anim.filename()).c_str(), app.Playback().SequenceNames().size());
        }
    }
}

// What the model can play, and where each clip came from: the gate for the
// catalog attach, since a Heroes hero carries a handful of its own sequences
// and gets the rest from the `.m3a` its `CModel` entry names.
i32 ListClips(ViewerApp& app) {
    const auto& names = app.Playback().SequenceNames();
    const Sc2AnimationFiles* sc2 = app.Features().Sc2();
    const auto attached = sc2 ? sc2->AttachedFiles() : std::vector<Sc2AnimationFiles::Attached>{};
    usize fromFiles = 0;
    for (const auto& a : attached)
        fromFiles += a.sequenceCount;
    std::printf("[clips] %zu sequence(s): %zu from the model, %zu from %zu attached file(s)\n",
                names.size(), names.size() - (std::min)(names.size(), fromFiles), fromFiles,
                attached.size());
    for (const auto& a : attached)
        std::printf("[clips]   attached '%s': %zu sequence(s) at %zu\n", a.label.c_str(),
                    a.sequenceCount, a.firstSequence);
    for (usize i = 0; i < names.size(); ++i)
        std::printf("[clips]   [%zu] %s\n", i, names[i].c_str());
    return names.empty() ? 1 : 0;
}

// The conversions read the parsed model the load produced and the content
// provider: nothing on the GPU, so no warm-up ticks.
bool Convert(ViewerApp& app, const ConvertOptions& c, RunMode mode) {
    const auto logged = [](std::string_view operation, const ExportOutcome& outcome) {
        LogOutcome(operation, outcome);
        return outcome.ok;
    };
    ModelExportService& exports = app.Exports();
    // As the dialogs open for the model.
    const auto started = [&](auto options) {
        ExportStart start = exports.Start();
        if (!c.allClips)
            options.clips = std::move(start.clips);
        if (!options.reduceKeysPercent)
            options.reduceKeysPercent = start.reduceKeysPercent;
        return options;
    };
    switch (mode) {
    case RunMode::ExportWem:
        return logged("Export WEM", exports.ExportWem(c.wemPath));
    case RunMode::ExportMdx:
        return logged("Export MDX", exports.ExportMdx(c.mdxPath, started(c.mdx)));
    case RunMode::ExportM3:
        return logged("Export M3", exports.ExportM3(c.m3Path, started(c.m3)));
    case RunMode::ExportGltf: {
        GltfExportOptions gltf = c.gltf;
        gltf.binary = tools::ToLowerAscii(io::PathToUtf8(c.gltfPath.extension())) != ".gltf";
        return logged("Export glTF", exports.ExportGltf(c.gltfPath, gltf));
    }
    case RunMode::ExportObj:
        return logged("Export OBJ", exports.ExportObj(c.objPath, c.obj));
    case RunMode::ExportFbx:
        return logged("Export FBX", exports.ExportFbx(c.fbxPath, c.fbx));
    case RunMode::ExportPrint: {
        if (!exports.Capabilities().exportPrint) {
            std::fprintf(stderr, "[viewer] Export 3D print: this model has no 3D print export\n");
            return false;
        }
        // A model of many large parts takes a while to unite: say how far it is.
        u32 parts = 0;
        io::ExportProgress progress;
        progress.stage = [&](io::ExportStage stage, u32 total) {
            parts = stage == io::ExportStage::UnitingParts ? total : 0;
        };
        progress.step = [&](u32 done) {
            if (parts != 0)
                std::printf("[export] uniting the parts: %u of %u\n", done, parts);
            std::fflush(stdout);
        };
        ExportHooks hooks;
        hooks.progress = &progress;
        PrintExportOptions print = c.print;
        if (!print.pose)
            print.pose = exports.UnaskedPose();
        return logged("Export 3D print", exports.PreparePrint(c.printPath, print)(hooks));
    }
    case RunMode::SaveM3:
        // After the attaches on purpose: --save-m3-merge-anims folds them in.
        return logged("Save M3", exports.SaveM3(c.saveM3Path, c.saveM3));
    case RunMode::SaveMdx:
        // Logs its own outcome, like the dialog's half of Save As does. An
        // empty texture format keeps each texture in the format it is in.
        return exports.SaveAsMdx(io::PathToUtf8(c.saveMdxPath), c.saveMdxHive, c.saveMdxTextures,
                                 "", c.saveMdxSkinProfile, c.saveMdxLods);
    case RunMode::CommitMdx:
    case RunMode::CommitM3: {
        // The dialog's write: through WEM when the model converts, back in its
        // own format with its files when it already is that format.
        const ModelCapabilities caps = exports.Capabilities();
        const bool wc3 = mode == RunMode::CommitMdx;
        const fs::path& archive = wc3 ? c.commitMdxArchive : c.commitM3Archive;
        const CommitGame game = wc3 ? CommitGame::Warcraft3 : CommitGame::StarCraft2;
        const ArchiveKind kind = ArchiveKindOf(archive, game).value_or(ArchiveKind::Mpq);
        const std::string stem = io::PathToUtf8(app.Documents().ActiveState().modelPath.stem());
        const std::string path =
            c.commitPath.empty() ? CommitModelPath(archive, kind, game, stem, c.mdx.texturePrefix) : c.commitPath;
        if (wc3) {
            MdxExportOptions mdx = started(c.mdx);
            if (mdx.texturePrefix.empty())
                mdx.texturePrefix = ArchiveFolder(ArchivePath(path));
            return logged("Commit MDX", exports.CommitMdx(archive, path, caps.exportMdx ? std::optional(mdx) : std::nullopt,
                                                          true));
        }
        M3SaveOptions save = c.saveM3;
        save.textures = true;
        return logged("Commit M3", exports.CommitM3(archive, path,
                                                    caps.exportM3 ? std::optional(started(c.m3)) : std::nullopt, save));
    }
    default:
        return false;
    }
}

// `name|#index[:repeats][@speed]`.
ExportClip ParseClipSpec(std::string spec, std::span<const std::string> sequenceNames) {
    ExportClip clip;
    if (const usize at = spec.rfind('@'); at != std::string::npos) {
        clip.speed = static_cast<f32>(std::atof(spec.c_str() + at + 1));
        spec.resize(at);
    }
    if (const usize colon = spec.rfind(':'); colon != std::string::npos) {
        clip.repeats = std::atoi(spec.c_str() + colon + 1);
        spec.resize(colon);
    }
    if (!spec.empty() && spec[0] == '#') {
        clip.sequence = std::atoi(spec.c_str() + 1);
        clip.savedName = SequenceKey(sequenceNames, clip.sequence);
    } else {
        clip.savedName = spec;
        clip.sequence = ResolveSequenceKey(sequenceNames, spec);
        if (clip.sequence < 0)
            std::cerr << "[viewer] no animation named '" << spec << "'\n";
    }
    return clip;
}

// A recipe file is the base and the flags override it — but only the flags the
// user typed, or a flag's default would overwrite what the recipe stored.
ExportRecipe BuildCaptureRecipe(ViewerApp& app, const CaptureCliOptions& c) {
    ExportRecipe recipe;
    const bool fromRecipe = !c.recipeFile.empty();
    const auto& names = app.Playback().SequenceNames();
    if (fromRecipe) {
        ExportRecipeLoadReport rep;
        if (!ReadExportRecipeFile(c.recipeFile, recipe, names, &rep))
            std::cerr << "Failed to read export recipe: " << io::PathToUtf8(c.recipeFile) << "\n";
        for (const std::string& missing : rep.unresolvedClips)
            std::cerr << "[viewer] recipe clip not in this model: " << missing << "\n";
    }

    if (!c.clips.empty()) {
        if (c.sequence != 0)
            std::printf("[viewer] --export-clip given; ignoring the positional index %d\n", c.sequence);
        recipe.clips.clear();
        for (const std::string& spec : c.clips)
            recipe.clips.push_back(ParseClipSpec(spec, names));
    } else if (recipe.clips.empty()) {
        ExportClip clip;
        clip.sequence = c.sequence;
        clip.savedName = SequenceKey(names, c.sequence);
        recipe.clips.push_back(std::move(clip));
    }

    if (c.fps || !fromRecipe)
        recipe.timing.fps = c.fps.value_or(30);
    if (c.durationMs > 0) {
        recipe.timing.duration = ExportDuration::Fixed;
        recipe.timing.durationMs = c.durationMs;
    }
    if (c.fill || !fromRecipe)
        recipe.timing.fill = c.fill.value_or(ExportFill::LoopLast);
    if (c.preRollMs > 0)
        recipe.timing.preRollMs = c.preRollMs;
    if (c.blendMs > 0)
        for (ExportClip& clip : recipe.clips)
            clip.blendMs = c.blendMs;
    if (c.frameStep > 1)
        recipe.timing.frameStep = c.frameStep;

    if (c.orbit) {
        recipe.camera.mode = ExportCameraMode::Orbit;
        recipe.camera.subject = c.subject;
        recipe.camera.angleCount = c.angles;
        recipe.camera.startYawDeg = c.orbitStart;
        recipe.camera.fitToBounds = c.orbitFit;
        if (c.orbitRevolutions) {
            recipe.camera.timing = OrbitTiming::Revolutions;
            recipe.camera.revolutions = *c.orbitRevolutions;
        } else {
            recipe.camera.timing = OrbitTiming::Velocity;
            recipe.camera.degPerSec = c.orbitDegPerSec;
        }
        if (c.orbitPitch) {
            recipe.camera.overridePitch = true;
            recipe.camera.pitchDeg = *c.orbitPitch;
        }
        if (c.orbitDistance > 0.0f) {
            recipe.camera.overrideDistance = true;
            recipe.camera.distance = c.orbitDistance;
        }
    } else if (c.camera >= 0) {
        recipe.camera.mode = ExportCameraMode::Preset;
        recipe.camera.preset = c.camera;
    }

    if (c.sheetColumns >= 0)
        recipe.output.format = ExportFormat::PngSheet;
    else if (c.format || !fromRecipe)
        recipe.output.format = c.format.value_or(ExportFormat::PngFrames);
    if (c.sheetColumns > 0)
        recipe.output.sheetColumns = c.sheetColumns;
    if (c.transparent || !fromRecipe)
        recipe.output.transparent = c.transparent.value_or(false);
    if (c.captureUi || !fromRecipe)
        recipe.output.captureUi = c.captureUi.value_or(false);
    if (c.resolution || !fromRecipe) {
        recipe.output.width = c.resolution ? c.resolution->first : 0;
        recipe.output.height = c.resolution ? c.resolution->second : 0;
    }
    if (c.crop)
        recipe.output.autoCrop = true;
    if (!fromRecipe) {
        // A bare headless run is a gate: overlays stay where the other flags put
        // them (--show-collisions must export its colliders) and no sidecar is
        // written beside a golden. A recipe says what it wants.
        recipe.output.hideOverlays = false;
        recipe.output.writeSidecar = false;
    }
    if (!c.nameTemplate.empty())
        recipe.output.nameTemplate = c.nameTemplate;
    if (!c.folder.empty())
        recipe.output.folder = c.folder;
    return recipe;
}

void CaptureAnimation(ViewerApp& app, renderer::SceneManager& scene, const CaptureCliOptions& c) {
    // Warm-up: drain the async asset pump and let a standalone `.pkb`'s particle
    // cloud develop, so the deferred effect framing reframes before the capture.
    for (i32 i = 0; i < tuning::kHeadlessWarmupTicks && !app.ShouldClose(); ++i) {
        scene.Update(tuning::kHeadlessTickSeconds);
        app.Tick(tuning::kHeadlessTickSeconds);
    }
    // Camera presets exist only once the model template has loaded.
    if (c.camera >= 0) {
        std::printf("[viewer] model has %zu camera preset(s); activating #%d\n",
                    app.Playback().CameraPresets().size(), c.camera);
        app.Playback().ActivateCameraPreset(c.camera);
    }
    app.Capture().Request(BuildCaptureRecipe(app, c));
    scene.Update(tuning::kHeadlessTickSeconds);
    app.Tick(tuning::kHeadlessTickSeconds); // runs the export synchronously
}

// The MCP server this run asked for: `--mcp-stdio`, `--mcp-http`, or the
// Preferences toggle in an interactive run (MCP_SERVER_PLAN.md M0.5, C1).
bool StartMcp(ViewerApp& app, const CliOptions& options, RunMode mode) {
#if WDX_HAVE_MCP
    const bool stdio = mode == RunMode::McpStdio;
    const bool fromSettings = mode == RunMode::Interactive && LoadMcpSettings().enabled;
    if (!stdio && !options.mcpHttp && !fromSettings)
        return true;
    mcp::McpOptions mcp;
    mcp.stdio = stdio;
    mcp.hidden = stdio;
    mcp.noToken = stdio && options.mcpTestNoToken;
    for (const std::filesystem::path& root : options.mcpRoots) {
        std::error_code ec;
        const std::filesystem::path full = std::filesystem::absolute(root, ec);
        mcp.roots.push_back(io::PathToUtf8(ec ? root : full));
    }
    mcp.http = options.mcpHttp || fromSettings;
    if (options.mcpPort)
        mcp.port = static_cast<u16>(*options.mcpPort);
    std::string error;
    if (!app.StartMcp(mcp, error)) {
        std::cerr << "[mcp] not started: " << error << "\n";
        return false;
    }
    return true;
#else
    if (mode == RunMode::McpStdio || options.mcpHttp) {
        std::cerr << "[mcp] this build has no MCP server (WDX_ENABLE_MCP=OFF)\n";
        return false;
    }
    return true;
#endif
}

// `--mcp-stdio`: tick the hidden window while the client holds the pipe. An
// idle run waits on the queue rather than spinning frames nobody sees.
[[noreturn]] void ServeMcpStdio(ViewerApp& app, renderer::SceneManager& scene);

[[noreturn]] void CloseAndExit(ViewerApp& app, i32 code) {
    // What a restart into a downloaded update opens again: the tabs' files
    // that are on disk, read while the tabs are still there.
    std::vector<std::filesystem::path> reopen;
    for (i32 i = 0; i < app.Documents().Count(); ++i) {
        std::error_code ec;
        const std::filesystem::path& file = app.Documents().At(i)->state.modelPath;
        if (file.empty() || !std::filesystem::is_regular_file(file, ec))
            continue;
        // In full: the restart runs from the install's folder, not this one.
        const std::filesystem::path full = std::filesystem::absolute(file, ec);
        reopen.push_back(ec ? file : full);
    }
    // Close() does the orderly GPU shutdown; static teardown after it crashes
    // (~RenderService destructs gfx services after the device is gone).
    app.Close();
    // A downloaded update goes in once this process lets go of the install.
    update::Updater::Instance().InstallOnExit(reopen);
    std::fflush(stdout);
    std::fflush(stderr);
    std::_Exit(code);
}

void ServeMcpStdio(ViewerApp& app, renderer::SceneManager& scene) {
#if WDX_HAVE_MCP
    mcp::McpHost* host = app.Mcp();
    if (!host)
        CloseAndExit(app, 1);
    auto last = std::chrono::steady_clock::now();
    while (!app.ShouldClose() && !host->StdinClosed()) {
        const auto now = std::chrono::steady_clock::now();
        const f32 dt = std::chrono::duration<f32>(now - last).count();
        last = now;
        scene.Update(dt);
        app.Tick(dt);
        if (host->Idle() && !app.Tasks().Busy())
            host->WaitForWork(std::chrono::milliseconds(50));
    }
    host->Flush();
#else
    (void)scene;
#endif
    CloseAndExit(app, 0);
}

} // namespace

i32 RunViewer(renderer::RenderService& renderer, renderer::SceneManager& scene,
              const CliOptions& options, RunMode mode, const tools::BackendChoice& backend) {
    const bool interactive = mode == RunMode::Interactive;
    if (const char* flag = ModelFlagOf(mode); flag && options.model.empty()) {
        // A scripted run has nobody to answer a file picker.
        std::cerr << "[viewer] " << flag << " needs a model path\n";
        return 2;
    }

    ViewerApp app(renderer);
    if (!interactive)
        app.Edit().UseBuiltInDefaults();
    // A bench measures what a person sees, and an agent's instance is used like theirs.
    if (!interactive && mode != RunMode::FrameBench && mode != RunMode::McpStdio)
        app.Edit().AnswerOnTheSpot();
    if (options.optimize) {
        ConversionOptimize every;
        every.ask = false;
        app.Edit().SetOptimize(every, /*save=*/false);
    }
    const bool uiShot = mode == RunMode::UiShot;
    if (uiShot)
        app.SetDpiScaleOverride(options.uiShot.scale);
    // Before Open: the atlas bakes the glyphs of the packs found there.
    if (!options.languagesDir.empty())
        SetLanguagesDirOverride(options.languagesDir);
    const i32 width = uiShot ? options.uiShot.width : ui::kDefaultWindowWidth;
    const i32 height = uiShot ? options.uiShot.height : ui::kDefaultWindowHeight;
    if (!app.Open(width, height, backend, /*visible=*/NeedsWindow(mode))) {
        std::cerr << "Failed to open viewer\n";
        if (interactive)
            SayNoBackend(backend);
        return 1;
    }

    // The real sound emitter before LoadSettingsIni: that applies the persisted
    // volume, and the default NullSoundEmitter would swallow it.
    renderer.SwapSoundEmitter(std::make_unique<CubebSoundEmitter>(scene.ActiveContentProvider()));
    ApplySettings(app, renderer, options, interactive);
    // The user's launch alone: a scripted run never reaches GitHub, nor shows
    // the welcome wizard. While the wizard is up GitHub is not asked: it asks
    // about the check first, and runs it as it closes.
    if (interactive) {
        const bool welcome = OpenWelcomeAtLaunch(app.Ui());
        OpenWhatsNewAtLaunch(app.Ui(), welcome);
        OpenBackendNoticeAtLaunch(app.Ui(), backend.api);
        const UpdateSettings updates = LoadUpdateSettings();
        update::Updater::Instance().Startup(updates.checkAtStartup && !welcome, updates.nightly);
    }

    // Also used by Settings > IO and File > Open, so initialised whatever the mode.
    NFD::Init();
    // With no file named the viewer opens empty: no picker at launch.
    // `--attach-anim` without scripted work still loads now: the attach needs
    // the model in hand.
    OpenDocuments(app, options, /*loadNow=*/!interactive || !options.attachAnims.empty());
    if (!StartMcp(app, options, mode) && mode == RunMode::McpStdio)
        CloseAndExit(app, 1);

    switch (mode) {
    case RunMode::ListClips: {
        const i32 code = ListClips(app);
        app.Close();
        return code;
    }
    case RunMode::UiShot:
        CloseAndExit(app, RunUiShot(app, options.uiShot));
    case RunMode::FrameBench:
        CloseAndExit(app, RunFrameBench(app, options.bench));
    case RunMode::MaterialPreviewCheck:
        CloseAndExit(app, RunMaterialPreviewCheck(app));
    case RunMode::EffectStageCheck:
        CloseAndExit(app, RunEffectStageCheck(app, options.effectStageCase));
    case RunMode::SettingsRoundTrip:
        CloseAndExit(app, RunSettingsRoundTrip(app, options.settingsRoundTrip));
    case RunMode::ExportWem:
    case RunMode::ExportMdx:
    case RunMode::ExportM3:
    case RunMode::ExportGltf:
    case RunMode::ExportObj:
    case RunMode::ExportFbx:
    case RunMode::ExportPrint:
    case RunMode::SaveM3:
    case RunMode::SaveMdx:
    case RunMode::CommitMdx:
    case RunMode::CommitM3: {
        const bool ok = Convert(app, options.convert, mode);
        app.Close();
        return ok ? 0 : 1;
    }
    case RunMode::CaptureAnimation:
        CaptureAnimation(app, scene, options.capture);
        CloseAndExit(app, 0);
    case RunMode::McpStdio:
        if (options.mcpTestIconify)
            app.Window().Iconify();
        ServeMcpStdio(app, scene);
    default:
        break;
    }

    auto last = std::chrono::steady_clock::now();
    while (!app.ShouldClose()) {
        app.WaitForNextFrame();
        const auto now = std::chrono::steady_clock::now();
        const f32 dt = std::chrono::duration<f32>(now - last).count();
        last = now;
        scene.Update(dt);
        app.Tick(dt);
    }
    CloseAndExit(app, 0);
}

} // namespace whiteout::flakes::cli

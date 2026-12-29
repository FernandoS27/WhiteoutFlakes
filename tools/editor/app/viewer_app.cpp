#include "app/viewer_app.h"

#if defined(__APPLE__)
#include "app/mac_app.h"
#endif
#include "app/frame_pace.h"
#include "app/orbit_camera_input.h"
#include "app/platform_window.h"
#include "app/reference_images.h"
#include "app/storage_explorer_host.h"
#include "app/viewer_tuning.h"
#include "capture/capture_controller.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/model_formats.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/viewport_profile.h"
#include "export/model_export_service.h"
#include "features/face_files.h"
#include "features/face_preview.h"
#include "features/game_features.h"
#include "imgui_theme.h"
#include "io/load_task.h"
#include "session/storage_session.h"
#include "settings/setting_descriptors.h"
#include "settings_ini.h"
#include "io/file_content_provider.h"
#if WDX_HAVE_MCP
#include "mcp/mcp_host.h"
#endif
#include "storage_explorer.h"
#include "ui/mouse_setup.h"
#include "ui/ui_metrics.h"
#include "ui/viewer_ui.h"
#include "ui/workspaces/effects/effect_stage.h"

#include "renderer/assets/replaceable_texture_manager.h"
#include "renderer/camera.h"
#include "renderer/frame_ticker.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "io/worker_pool.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/viewport.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace whiteout::flakes {

using namespace whiteout::flakes::renderer;
using namespace whiteout::flakes::renderer::model;

namespace {

std::shared_ptr<utils::SimpleThreadPool> MakeWorkers() {
    io::SetWorkerThreads(io::MostWorkerThreads());
    return io::SharedWorkerPool();
}

} // namespace

/// The subsystems, which the header only names.
struct ViewerApp::Impl {
    Impl(RenderService& service)
        : workers(MakeWorkers()),
          window(service),
          session(service, tasks),
          documents(service),
          playback(service, documents),
          loader(service, documents, playback, session, tasks),
          edit(service, documents, playback, loader, tasks),
          features(service, tasks, documents, playback, loader),
          exports(service, documents, playback, edit),
          capture(service, window, documents, playback),
          references(service, documents),
          cameraInput(service, playback),
          explorer(service, session,
                   [this](const tools::ActivatedFile& f) { loader.OpenStorageDocument(f.path, f.isEffect, f.provider, f.heroes, f.title, f.outfit); }) {}

    // Declaration order is construction order, and each subsystem takes the
    // ones above it. Destruction runs the other way.
    std::shared_ptr<utils::SimpleThreadPool> workers;
    PlatformWindow window;
    StorageSession session;
    DocumentManager documents;
    PlaybackController playback;
    DocumentLoader loader;
    EditService edit;
    GameFeatures features;
    ModelExportService exports;
    CaptureController capture;
    ReferenceImages references;
    OrbitCameraInput cameraInput;
    StorageExplorerHost explorer;
    edit::ViewportStates viewport;
    std::unique_ptr<ViewerUI> ui;
    // Tabs CloseDocument queued, by scene: indices shift as each one closes.
    std::vector<SceneId> closing;

    FramePacer pacer{ProcessCores()};
    /// The wait found nothing of the window to be seen: Tick draws no frame.
    bool unseen = false;
    /// RenderService::AssetArrivalCounter as the last frame began. One that
    /// brought an asset may have asked for those it names, which the next fetches.
    u64 arrivals = 0;
    /// The last frame drew thumbnails or a workspace's own previews, which play.
    bool previewsPlay = false;

    // The title bar's frame counter.
    f64 fpsAccum = 0.0;
    i32 fpsFrames = 0;

    // Declared before the task runner, so it is destroyed after it: a job a
    // call started is joined while the call's slot is still alive. Shared, not
    // unique, so this header compiles in a build without the server.
    std::shared_ptr<mcp::McpHost> mcp;

    // LAST member, deliberately. Members are destroyed in reverse declaration
    // order, so declaring it here is what makes it the FIRST thing torn down —
    // and its destructor cancels the running task and joins the thread. A task
    // body captures the Storage Explorer, the provider and this object; every
    // one of them is still alive while that join happens, because every one of
    // them is declared above.
    io::LoadTaskRunner tasks;
};

ViewerApp::ViewerApp(RenderService& service) : service_(service), impl_(std::make_unique<Impl>(service)) {
    service_.SetWorkers(impl_->workers.get());
    // A different install has different items.
    impl_->session.SetOnProfileApplying([this](ProductId game) {
        if (auto* d3 = impl_->features.D3(); d3 && game == ProductId::D3)
            d3->OnProfileApplying();
        if (auto* d2r = impl_->features.D2rOutfit(); d2r && game == ProductId::D2r)
            d2r->OnProfileApplying();
        if (auto* wow = impl_->features.WowOutfit(); wow && game == ProductId::Wow)
            wow->OnProfileApplying();
    });
    // The client databases landed behind a model spawned before them.
    impl_->session.SetOnCatalogRead([this](ProductId game) {
        if (auto* wow = impl_->features.Wow(); wow && game == ProductId::Wow)
            wow->RestyleActiveModel();
    });
    impl_->exports.SetFaceBones([this] { return ActiveFaceBones(*this); });
    // A `.wem` opens in Edit Mode when it can (EDIT_MODE_DESIGN.md §1.1).
    impl_->loader.SetOnInterchangeOpened([this] { return impl_->edit.EnterOpened(); });
    impl_->loader.SetOnOpenRefused([this](const std::filesystem::path& path, const std::string& why) {
        if (impl_->ui)
            impl_->ui->SayOpenRefused(path, why);
    });
    impl_->ui = std::make_unique<ViewerUI>(*this);
    impl_->capture.SetUiFrameBuilder([this] { impl_->ui->BuildFrame(); });
}

ViewerApp::~ViewerApp() {
    Close();
    service_.SetWorkers(nullptr);
}

bool ViewerApp::Open(i32 width, i32 height, const tools::BackendChoice& backend, bool visible) {
    WindowEvents events;
    // dt 0 — the modal sizing loop owns wall-clock time; advancing animation per
    // repaint would fast-forward the scene while the user drags.
    events.redraw = [this] {
        impl_->unseen = false;
        Tick(0.0f);
    };
    events.mouseButton = [this](i32 button, i32 action, f64 x, f64 y) {
        impl_->cameraInput.OnMouseButton(button, action, x, y);
    };
    events.cursorPos = [this](f64 x, f64 y) { impl_->cameraInput.OnCursorPos(x, y); };
    events.scroll = [this](f64 yoffset) { impl_->cameraInput.OnScroll(yoffset); };
    // Unsaved edits are asked about before the window goes.
    events.closing = [this] { return impl_->ui->RequestQuit(); };
    // Each model in a tab of its own. A drop can carry anything; what is not
    // a model this build opens is passed over.
    events.openPaths = [this](std::vector<std::string> paths) {
        for (const std::string& path : paths) {
            std::filesystem::path file = io::FsPathFromUtf8(path);
            std::error_code ec;
            if (FindModelFormat(file) && std::filesystem::is_regular_file(file, ec))
                impl_->ui->OpenPath(std::move(file));
            else
                std::fprintf(stderr, "[viewer] not a model this viewer opens: %s\n", path.c_str());
        }
    };
#if defined(__APPLE__)
    events.trackpadScroll = [this](f64 xoffset, f64 yoffset) {
        return impl_->cameraInput.OnTrackpadScroll(xoffset, yoffset);
    };
    events.magnify = [this](f64 amount) { impl_->cameraInput.OnMagnify(amount); };
    impl_->cameraInput.SetTrackpadNavigation(LoadTrackpadNavigation());
#endif
    impl_->cameraInput.SetSpeeds(LoadCameraSpeeds());
    impl_->cameraInput.SetOrbitSelection(LoadOrbitSelection());
    impl_->pacer.SetRate(FrameRateFromKey(LoadFrameRateKey()).value_or(FrameRate::Automatic));
    if (!impl_->window.Open(width, height, backend, visible, dpiScaleOverride_, std::move(events)))
        return false;
    // What Preferences keeps beside the layout: the interface's colours, and
    // what the mouse's buttons do.
    impl_->window.SetInterfaceTheme(InterfaceThemeFromKey(LoadInterfaceThemeKey()).value_or(InterfaceTheme::Midnight));
    mouse::Load(SettingsIniPath());
    return true;
}

void ViewerApp::Close() {
    // First: its renders hold a target on the device, and a call waiting on
    // the main thread is answered before the thread stops ticking.
#if WDX_HAVE_MCP
    if (impl_->mcp)
        impl_->mcp->Shutdown();
#endif
    impl_->explorer.Shutdown();
    if (impl_->ui)
        impl_->ui->Shutdown();
    impl_->references.Release();
    impl_->window.Close();
}

bool ViewerApp::ShouldClose() const {
    return impl_->window.ShouldClose();
}

bool ViewerApp::StartMcp(const mcp::McpOptions& options, std::string& error) {
#if WDX_HAVE_MCP
    if (impl_->mcp)
        impl_->mcp->Shutdown();
    impl_->mcp = std::make_shared<mcp::McpHost>(*this);
    if (impl_->mcp->Start(options, error))
        return true;
    impl_->mcp.reset();
    return false;
#else
    (void)options;
    error = "this build has no MCP server (WDX_ENABLE_MCP=OFF)";
    return false;
#endif
}

bool ViewerApp::StartMcpHttp(u16 port, std::string& error) {
#if WDX_HAVE_MCP
    if (!impl_->mcp) {
        mcp::McpOptions options;
        options.http = true;
        options.port = port;
        return StartMcp(options, error);
    }
    return impl_->mcp->StartHttp(port, error);
#else
    (void)port;
    error = "this build has no MCP server (WDX_ENABLE_MCP=OFF)";
    return false;
#endif
}

void ViewerApp::StopMcpHttp() {
#if WDX_HAVE_MCP
    if (impl_->mcp)
        impl_->mcp->StopHttp();
#endif
}

// ---- The subsystems, as the header's callers ask for them ------------------------

PlatformWindow& ViewerApp::Window() {
    return impl_->window;
}

FramePacer& ViewerApp::Pacer() {
    return impl_->pacer;
}

OrbitCameraInput& ViewerApp::CameraInput() {
    return impl_->cameraInput;
}

io::LoadTaskRunner& ViewerApp::Tasks() {
    return impl_->tasks;
}

DocumentManager& ViewerApp::Documents() {
    return impl_->documents;
}

const DocumentManager& ViewerApp::Documents() const {
    return impl_->documents;
}

PlaybackController& ViewerApp::Playback() {
    return impl_->playback;
}

const PlaybackController& ViewerApp::Playback() const {
    return impl_->playback;
}

DocumentLoader& ViewerApp::Loader() {
    return impl_->loader;
}

const DocumentLoader& ViewerApp::Loader() const {
    return impl_->loader;
}

EditService& ViewerApp::Edit() {
    return impl_->edit;
}

const EditService& ViewerApp::Edit() const {
    return impl_->edit;
}

edit::ViewportStates& ViewerApp::Views() {
    return impl_->viewport;
}

const edit::ViewportStates& ViewerApp::Views() const {
    return impl_->viewport;
}

ReferenceImages& ViewerApp::References() {
    return impl_->references;
}

bool ViewerApp::OverlaysShown() const {
    return !impl_->viewport.overlaysOff;
}

StorageSession& ViewerApp::Session() {
    return impl_->session;
}

StorageExplorerHost& ViewerApp::Explorer() {
    return impl_->explorer;
}

const GameFeatures& ViewerApp::Features() const {
    return impl_->features;
}

ModelExportService& ViewerApp::Exports() {
    return impl_->exports;
}

CaptureController& ViewerApp::Capture() {
    return impl_->capture;
}

ViewerUI& ViewerApp::Ui() {
    return *impl_->ui;
}

mcp::McpHost* ViewerApp::Mcp() {
    return impl_->mcp.get();
}

// ---- Tabs ------------------------------------------------------------------------

void ViewerApp::ActivateDocument(i32 index) {
    // A glide is the tab's own view: it lands before another is shown.
    impl_->cameraInput.SettleGlide();
    if (!impl_->documents.Activate(index))
        return;
    impl_->loader.ApplyRenderMode(service_.EffectiveRenderMode(service_.SceneAt(impl_->documents.ActiveScene())));
}

void ViewerApp::CloseDocument(i32 index) {
    const Document* doc = impl_->documents.At(index);
    if (doc && std::find(impl_->closing.begin(), impl_->closing.end(), doc->scene) == impl_->closing.end())
        impl_->closing.push_back(doc->scene);
}

void ViewerApp::CloseQueuedDocuments() {
    if (!impl_->closing.empty())
        impl_->cameraInput.SettleGlide();
    for (const SceneId scene : std::exchange(impl_->closing, {})) {
        DocumentManager& documents = impl_->documents;
        for (i32 i = 0; i < documents.Count(); ++i) {
            if (documents.At(i)->scene != scene)
                continue;
            if (documents.Close(i))
                impl_->loader.ApplyRenderMode(service_.EffectiveRenderMode(service_.SceneAt(documents.ActiveScene())));
            break;
        }
    }
}

// ---- Frame -----------------------------------------------------------------------

namespace {

/// Whether @p scene holds a model with physics or cloth: the stages that take
/// nothing from the host are the ones that simulate (IPoseStage).
bool Simulates(const SceneManager& scene) {
    for (const auto& [id, actor] : scene.Actors().All())
        for (const auto& stage : actor->animation.PoseStages())
            if (!stage->NeedsHostInputs())
                return true;
    return false;
}

} // namespace

FrameSituation ViewerApp::Situation() const {
    const PlatformWindow& window = impl_->window;
    const EditService& edit = impl_->edit;
    FrameSituation now;
    now.software = window.Backend().software;
    now.shown = window.Shown();
    now.focused = window.Focused();
    now.sinceInput = window.SinceInput();

    // A task's reads and completions go through this loop, and so do a call's
    // steps.
    now.busy = !impl_->tasks.Idle();
#if WDX_HAVE_MCP
    now.busy = now.busy || (impl_->mcp && impl_->mcp->Busy());
#endif
    // These wait out a minimised window, whose frames end before them.
    if (!now.busy && window.Restored())
        now.busy = impl_->explorer.Loading() || impl_->ui->DialogWorking() || edit.SimulateRunning() ||
                   edit.FractureRecording() || service_.AssetArrivalCounter() != impl_->arrivals;

    const SceneManager& scene = service_.SceneAt(ViewScene());
    const FacePreview* face = impl_->features.Face();
    // Cloth keeps moving in a paused scene.
    now.simulating = edit.PhysicsPreviewPlaying() || Simulates(scene);
    now.playing = now.simulating || (!scene.IsPaused() && !scene.Actors().All().empty()) || impl_->previewsPlay ||
                  (face && face->Playing()) || impl_->ui->Export().Previewing();
    return now;
}

void ViewerApp::WaitForNextFrame() {
    const auto seconds = [] {
        return std::chrono::duration<f64>(std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    PlatformWindow& window = impl_->window;
    FrameSituation now;
    while (true) {
        // As in Tick: the callbacks steer the active scene's camera.
        service_.SetActiveScene(impl_->documents.ActiveScene());
        window.PollEvents();
        if (window.ShouldClose())
            return;
        now = Situation();
        const f64 left = impl_->pacer.Left(seconds(), now);
        if (window.TakeWake() || left <= 0.0)
            break;
        window.WaitForEvents(left);
    }
    impl_->arrivals = service_.AssetArrivalCounter();
    impl_->unseen = !now.shown && !now.busy;
    impl_->pacer.Begin(seconds(), ProcessCpuSeconds(), now);
}

void ViewerApp::Tick(f32 dt) {
    // The active document's scene BEFORE polling: input callbacks fire inside
    // the poll and steer the active scene's camera, and every Scene() read below
    // must resolve to the active document too.
    service_.SetActiveScene(impl_->documents.ActiveScene());
    impl_->window.PollEvents();
    if (impl_->window.ShouldClose())
        return;

    // A queued animation capture owns the frame (its own UI frame and render
    // loop) and skips the normal tick. It draws the view as the bar has it.
    const edit::ViewportFrame view =
        edit::ResolveViewport(impl_->edit.ActiveWorkspace(), impl_->viewport, impl_->edit.Session());
    impl_->capture.SetWire(view.edges, view.vertices);
    if (impl_->capture.RunPending())
        return;

    // The export dialog's live preview poses the model from the schedule the
    // recording uses. Here rather than inside the UI frame, because it mutates
    // the actor, which the frame build must not.
    impl_->ui->Export().Tick(dt);

    // The async provider's completion queue, before any per-frame asset access,
    // so callbacks land before the rest of the tick reads what they produced.
    if (auto* cp = service_.Scene().ActiveContentProvider())
        cp->Pump();
    // And whichever a running task reads through, though its tab is closed or
    // not the active one.
    impl_->tasks.PumpHeld();

    // Task completions, on the same thread and for the same reason. After the
    // provider's pump: a task body blocked in ReadFile is woken by that, and
    // delivering its completion first would report a task that has not returned.
    impl_->tasks.Pump();
    // What a running export hands this thread: its conversion, which reads the
    // model on screen (ExportHooks::onHost).
    impl_->exports.Host()->Pump();

    // Before the UI frame, so the modal opens in the frame the task is submitted.
    impl_->loader.OpenNextQueued(impl_->tasks.Busy());

    // The rest of the frame waits out a window that is minimised or cannot be
    // seen -- but an agent's calls do not: an offscreen pass needs no ImGui
    // frame (MCP_SERVER_PLAN.md F7).
    if (!impl_->window.SyncFramebufferSize() || impl_->unseen) {
#if WDX_HAVE_MCP
        if (impl_->mcp && !impl_->mcp->Idle()) {
            static bool told = false;
            if (!told)
                std::fprintf(stderr, "[mcp] the window is minimised; calls still run\n");
            told = true;
            impl_->mcp->Drain();
            impl_->edit.Tick(dt);
            ApplyViewport();
            UpdateEngine();
            if (impl_->mcp->RenderParked())
                service_.SetActiveScene(impl_->documents.ActiveScene());
        }
#endif
        return;
    }

    // A document on its own scene needs its clock ticked here; inactive tabs keep
    // theirs, so switching back resumes where they left off.
    if (impl_->documents.Active())
        service_.Scene().Update(dt);

    impl_->playback.AdvanceWalkDrift(dt);

    // The agent's calls, right before the edit tick and for the same reason:
    // a call may rebuild the actor, which the frame must not see (R§5.3).
#if WDX_HAVE_MCP
    if (impl_->mcp)
        impl_->mcp->Drain();
#endif
    // Outside the ImGui frame, deliberately: a rebuild from the edit buffer
    // destroys and respawns the actor, and the frame build must not see that
    // happen under it (§10). A tab close destroys a whole scene, the same way.
    CloseQueuedDocuments();
    impl_->edit.Tick(dt);
    impl_->features.Update();

    if (auto* dnc = service_.GetDncService())
        dnc->Advance(dt);

    // Pump the panel's own provider, apply staged navigation and mark its cells
    // not yet visible — before the panel's BuildWindow acquires visible cells.
    impl_->explorer.NewFrame(dt);

#if defined(__APPLE__)
    mac::SyncMenu();
#endif
    impl_->window.BeginImGuiFrame();
    impl_->ui->BuildFrame();
    ImGui::Render();

    // Published for the NEXT frame's GLFW callbacks, which fire during
    // glfwPollEvents before the ImGui frame that decides (§7.1).
    impl_->cameraInput.SetEditorCapture(impl_->ui->EditorWantsMouse());
    impl_->cameraInput.SetEditorScroll(impl_->ui->EditorWantsScroll());
    impl_->cameraInput.SetViewCamera(impl_->ui->SteeredCamera());
    impl_->cameraInput.Update(dt);

    // After the frame, whose viewport menu may have changed the set.
    impl_->playback.PublishHiddenGeosets();
    // And the view, before the tick: a workspace that holds events off holds
    // them off for the tick that would fire them.
    ApplyViewport();

    // The face's pose and layers, for the tick that evaluates them. Real time:
    // its clock follows the voice.
    if (FacePreview* face = impl_->features.Face())
        face->Tick(dt);
    UpdateEngine();

    impl_->playback.AdvanceEffectReframe();

    // Every visible thumbnail into its offscreen target BEFORE the main pass
    // composites the draw data that samples them. It juggles the active scene
    // per cell, so the document's is re-published after.
    if (impl_->explorer.RenderThumbnails(dt))
        service_.SetActiveScene(impl_->documents.ActiveScene());
    impl_->previewsPlay = impl_->ui->RenderOffscreen(dt);
    if (impl_->previewsPlay)
        service_.SetActiveScene(impl_->documents.ActiveScene());
    impl_->previewsPlay = impl_->previewsPlay || impl_->explorer.CellsPlay();
#if WDX_HAVE_MCP
    if (impl_->mcp && impl_->mcp->RenderParked())
        service_.SetActiveScene(impl_->documents.ActiveScene());
#endif

    RenderViewport();
    UpdateTitle(dt);
}

void ViewerApp::ApplyViewport() {
    impl_->viewport.choosingPoints = impl_->edit.ChoosingSoft();
    const edit::ViewportFrame frame =
        edit::ResolveViewport(impl_->edit.ActiveWorkspace(), impl_->viewport, impl_->edit.Session());
    RenderSettings& settings = service_.Settings();
    settings.SetDebugView(frame.view);
    // The flags travel with the render mode, which is not the view's.
    DisplayFlags flags = settings.GetDisplayFlags();
    flags.showGrid = frame.grid;
    flags.showParticles = frame.particles;
    flags.showRibbons = frame.ribbons;
    flags.showEvents = frame.events;
    flags.showCollisions = frame.collisions;
    flags.showLights = frame.lights;
    settings.SetDisplayFlags(flags);
    for (const settings::BoolSetting* overlay : settings::kPhysicsOverlays)
        (settings.*overlay->set)(frame.physics);
    settings.SetLodOverride(frame.lod);
    // The camera the main view is drawn through; a thumbnail's and a
    // preview's are their own.
    service_.SceneAt(ViewScene()).Camera().SetOrthographic(frame.orthographic && !OrthographicBlocked());
    // After the lens, which decides which side of a plane the view sees.
    impl_->references.Publish(ViewScene(), frame.references);
}

const char* ViewerApp::OrthographicBlocked() const {
    // The product picks the renderer, and an effect with no surfaces has no
    // shading model of its own to tell it by.
    if (service_.SceneAt(ViewScene()).Product() == ProductId::Sc2)
        return nullptr;
    // An actor that names its own shading model is another game's; Warcraft
    // III's leave it to the profile.
    const renderer::model::Actor* actor = impl_->playback.FocusActor();
    const bool own = actor && actor->shadingModel != renderer::core::ShadingModelId::None;
    return own ? "viewport.view.orthographic.blocked" : nullptr;
}

void ViewerApp::UpdateEngine() {
    const f32 parentDt = impl_->playback.ParentClockStep();
    impl_->playback.UpdateCameraPresetAnimator();
    (void)service_.Replaceables().ConsumeDirty();
    (void)service_.Settings().ConsumeRenderModeDirty();

    // The camera pose to the sound emitter before the tick fires SND events, so
    // 3D-positioned event objects pan and attenuate against this frame's camera.
    const auto& cam = service_.Scene().Camera();
    const Vector3f eye = cam.GetOrbitSource();
    service_.Sound().SetListener(eye, cam.GetTarget() - eye, cam.GetUp());

    // Tick publishes the scene and restores the default one on exit, so the
    // document's is re-published for the effect framing and the render.
    service_.Ticker().Tick(service_.SceneAt(impl_->documents.ActiveScene()), parentDt);
    service_.SetActiveScene(impl_->documents.ActiveScene());
}

renderer::SceneId ViewerApp::ViewScene() const {
    if (sceneHiddenForCapture_)
        return service_.DefaultSceneId();
    if (const renderer::SceneId stage = impl_->ui ? impl_->ui->Effects().ViewScene() : 0)
        return stage;
    return impl_->documents.ActiveScene();
}

void ViewerApp::RenderViewport() {
    // RenderViewport names the scene explicitly, so a document on a non-default
    // scene composites correctly.
    Viewport vp;
    vp.scene = ViewScene();
    vp.target = impl_->window.Target();
    vp.camera = &service_.SceneAt(vp.scene).Camera();
    // Edges and vertices are this render's alone (renderer::Viewport), so
    // they need no writer: resolved here, for the workspace on screen.
    const edit::ViewportFrame view =
        edit::ResolveViewport(impl_->edit.ActiveWorkspace(), impl_->viewport, impl_->edit.Session());
    vp.edgedFaces = view.edges;
    vp.vertexDots = view.vertices;
    vp.antialias = true;
    // The stage's own debug view, grid and backdrop, around this render only.
    impl_->ui->Effects().BeginMainView();
    service_.Pipeline().RenderViewport(vp);
    impl_->ui->Effects().EndMainView();
    service_.Pipeline().Present(impl_->window.Target());
}

void ViewerApp::UpdateTitle(f32 dt) {
    impl_->fpsAccum += static_cast<f64>(dt);
    impl_->fpsFrames += 1;
    if (impl_->fpsAccum < 1.0)
        return;
    i32 nGeo = 0, nTex = 0, nNodes = 0, nParts = 0, nSegs = 0;
    // Of the scene on screen: the render has put the default one back.
    const SceneId active = service_.ActiveSceneId();
    service_.SetActiveScene(ViewScene());
    service_.Pipeline().GetFrameStats(nGeo, nTex, nNodes, nParts, nSegs);
    service_.SetActiveScene(active);
    char title[300];
    std::snprintf(title, sizeof(title), "%s — %d FPS | %d geo, %d tex, %d nodes, %d parts, %d segs",
                  ui::kWindowTitle, impl_->fpsFrames, nGeo, nTex, nNodes, nParts, nSegs);
    impl_->window.SetTitle(title);
#if defined(__APPLE__)
    // Only a file on disk can stand behind the title: a model out of a game's
    // storage has a path and no file.
    const std::filesystem::path& file = impl_->documents.ActiveState().modelPath;
    std::error_code ec;
    impl_->window.SetDocument(std::filesystem::is_regular_file(file, ec) ? io::PathToUtf8(file) : std::string(),
                              impl_->edit.AnyUnsaved());
#endif
    impl_->fpsAccum = 0.0;
    impl_->fpsFrames = 0;
}

} // namespace whiteout::flakes

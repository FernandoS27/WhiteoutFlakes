#pragma once

// ============================================================================
// ViewerApp — the viewer's composition root and frame loop.
//
// It owns the subsystems and wires them in its constructor: the window, the
// camera input, the storage session, the documents with their loader and
// playback, the embedded Storage Explorer and the UI. Tick runs one frame on
// the calling thread; the caller owns the outer loop.
//
// The subsystems are named here and defined in their own headers: a file that
// asks the app for one includes that one (COMPILE_TIME_PLAN.md).
// ============================================================================

#include "whiteout/flakes/enums.h"
#include "whiteout/flakes/gfx_types.h"
#include "whiteout/flakes/types.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
using SceneId = u32; // as render_service.h has it
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes::io {
class LoadTaskRunner; // io/load_task.h
}

namespace whiteout::flakes::mcp {
class McpHost;
struct McpOptions;
} // namespace whiteout::flakes::mcp

namespace whiteout::flakes::edit {
struct ViewportStates; // edit/viewport_profile.h
}

namespace whiteout::flakes::tools {
struct BackendChoice; // tools/common/backend_names.h
}

namespace whiteout::flakes {

// Each subsystem, and the header a caller of its accessor includes.
class CaptureController;   // capture/capture_controller.h
class DocumentLoader;      // documents/document_loader.h
class DocumentManager;     // documents/document_manager.h
class EditService;         // edit/edit_document.h
class FramePacer;          // app/frame_pace.h
class GameFeatures;        // features/game_features.h
class ModelExportService;  // export/model_export_service.h
class OrbitCameraInput;    // app/orbit_camera_input.h
class PlatformWindow;      // app/platform_window.h
class PlaybackController;  // documents/playback_controller.h
class ReferenceImages;     // app/reference_images.h
class StorageExplorerHost; // app/storage_explorer_host.h
class StorageSession;      // session/storage_session.h
class ViewerUI;            // ui/viewer_ui.h
struct FrameSituation;     // app/frame_pace.h

class ViewerApp {
public:
    explicit ViewerApp(renderer::RenderService& service);
    ~ViewerApp();

    ViewerApp(const ViewerApp&) = delete;
    ViewerApp& operator=(const ViewerApp&) = delete;

    /// `visible == false` creates the window hidden: the full app runs (device,
    /// swap chain, tick loop) but nothing appears on screen — what scripted
    /// export and attach runs use so a corpus sweep never flashes windows.
    bool Open(i32 width, i32 height, const tools::BackendChoice& backend, bool visible = true);
    /// The Storage Explorer (its thumbnail scenes and offscreen targets) goes
    /// first, while the device is still alive; then ImGui, the device, the window.
    void Close();

    /// Pin the DPI scale instead of asking the monitor. Before Open; the
    /// `--ui-shot` harness uses it so a capture does not depend on the display.
    void SetDpiScaleOverride(f32 scale) {
        dpiScaleOverride_ = scale;
    }
    /// Draw the empty default scene under the UI instead of the document's. The
    /// `--ui-shot` harness captures the UI alone: a cloth solver keeps stepping
    /// while paused, and those pixels are not what the shot is for.
    void SetSceneHiddenForCapture(bool hidden) {
        sceneHiddenForCapture_ = hidden;
    }

    bool ShouldClose() const;
    /// Sleep until the next frame is due (app/frame_pace.h). The user's own
    /// loop alone asks: a capture, a conversion or an agent's hidden instance
    /// ticks as fast as it can.
    void WaitForNextFrame();
    void Tick(f32 dt);

    // ---- Subsystems ----
    renderer::RenderService& Service() {
        return service_;
    }
    const renderer::RenderService& Service() const {
        return service_;
    }
    PlatformWindow& Window();
    /// The frame rate, as Settings ▸ General ▸ Frame rate has it.
    FramePacer& Pacer();
    OrbitCameraInput& CameraInput();
    /// Where every load long enough to freeze the window goes. One thread, tasks
    /// in submission order; the UI polls it once a frame and draws the modal.
    io::LoadTaskRunner& Tasks();
    DocumentManager& Documents();
    const DocumentManager& Documents() const;
    PlaybackController& Playback();
    const PlaybackController& Playback() const;
    DocumentLoader& Loader();
    const DocumentLoader& Loader() const;
    /// Edit Mode: the gate, the buffer, and when the actor catches up with it.
    EditService& Edit();
    const EditService& Edit() const;
    /// What each workspace's view shows (VIEWPORT_MENU_REDESIGN.md §10): the
    /// viewport bar and the wheels write it, and `ApplyViewport` alone tells
    /// the renderer.
    edit::ViewportStates& Views();
    const edit::ViewportStates& Views() const;
    /// The reference planes, every tab's, which `ApplyViewport` puts in the
    /// view where the workspace's Show menu lets it.
    ReferenceImages& References();
    /// False while the viewport bar's eye is off (§6.5): what an overlay draws
    /// from a session's view options -- the rig, the weight points, the
    /// normals' lines, the physics wire, the stage's lenses -- asks this, as
    /// the renderer's flags are held by `ApplyViewport`. What a workspace is
    /// editing (a cage, a selection's marks, a gizmo) does not ask.
    bool OverlaysShown() const;
    /// The active workspace's view to the renderer: its debug view, its
    /// display flags, its physics overlays and its LOD. The one writer of
    /// those for the main view. `Tick` calls it after the interface is built
    /// and before the engine's tick, which fires events under the flag that
    /// shows them; a run that renders without ticking calls it once the
    /// settings are read.
    void ApplyViewport();
    /// Why the view cannot be orthographic now, as a catalog key, or null. A
    /// Warcraft III or StarCraft II model is drawn either way; the other
    /// games' renderers rebuild positions from depth as a perspective view
    /// has them.
    const char* OrthographicBlocked() const;
    StorageSession& Session();
    StorageExplorerHost& Explorer();
    /// Each null when its format is compiled out.
    const GameFeatures& Features() const;
    ModelExportService& Exports();
    CaptureController& Capture();
    ViewerUI& Ui();
    /// The MCP server (MCP_SERVER_PLAN.md M0.5), or null while none runs and
    /// in a build without one.
    mcp::McpHost* Mcp();
    /// Starts the server as @p options say; false, with @p error, when it
    /// could not, or the build has none.
    bool StartMcp(const mcp::McpOptions& options, std::string& error);
    /// Preferences' toggle: HTTP on @p port, the server made first if needed.
    bool StartMcpHttp(u16 port, std::string& error);
    void StopMcpHttp();

    // ---- Tabs ----
    /// Make document @p index active and re-apply the render mode its scene
    /// carries; the splat and event-data hand-over runs only when it changed.
    void ActivateDocument(i32 index);
    /// Destroy document @p index. When it was active a neighbour takes over;
    /// closing the last tab leaves the viewer empty. Queued and applied by Tick
    /// between frames: the UI frame that asks has already drawn from its scene.
    void CloseDocument(i32 index);

    /// Which scene the main view shows (EDIT_MODE_EFFECTS_DESIGN.md §3.2): the
    /// harness's hidden one, else the Effects stage's while the active
    /// document is in Effects, else the document's. The one chokepoint: the
    /// active scene during the UI frame stays the document's, so a rebuild
    /// never lands on the stage.
    renderer::SceneId ViewScene() const;

private:
    /// What CloseDocument queued, before the edit tick.
    void CloseQueuedDocuments();
    /// What the time of the next frame depends on, as things stand.
    FrameSituation Situation() const;
    // Tick's stages after the UI frame.
    void UpdateEngine();
    void RenderViewport();
    void UpdateTitle(f32 dt);

    renderer::RenderService& service_;
    std::optional<f32> dpiScaleOverride_;
    bool sceneHiddenForCapture_ = false;

    /// The subsystems, which this header only names: including the app does not
    /// include every one of them (viewer_app.cpp).
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace whiteout::flakes

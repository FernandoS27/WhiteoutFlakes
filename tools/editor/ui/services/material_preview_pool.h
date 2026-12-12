#pragma once

// ============================================================================
// The Materials workspace's preview cells (EDIT_MODE_MATERIALS_DESIGN.md §9.4,
// §9.6, §9.7): the large preview of the selected material, and a still
// thumbnail per visible list row.
//
// A cell is `ThumbnailPool`'s recipe — a scene and an offscreen target, a
// `Viewport{scene, target, camera, drawImGui = false}` and a `Present` so the
// deferred-submit backends flush it — around a document of its own
// (edit/material_preview.h) spawned through `ModelLoader::SpawnWemDocument`,
// which is the path the model takes. So the sample shows what the model's
// surfaces get, and the renderer learns nothing new.
//
// Its lifetime rules are `ThumbnailPool`'s, and so are its traps:
//
//  * a spawn sets the ACTIVE scene's product and mode, so every spawn is
//    bracketed by `SetActiveScene(cell)` and the host re-publishes the
//    document's scene after the pool renders;
//  * `WaitIdle` before a target or a scene is freed, and `DestroyScene` — never
//    anything else — before the device goes, since it is what unregisters the
//    scene's actors from the global replaceable-texture manager;
//  * the debug view, the display flags and the background colour are global,
//    so the pool saves and restores them around the whole of its render.
// ============================================================================

#include "edit/material_preview.h"
#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <memory>
#include <optional>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
}
namespace whiteout::flakes::renderer {
class RenderService;
using SceneId = u32;
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes {

class MaterialPreviewPool {
public:
    /// What a cell shows: which material, of which document, looked at how.
    struct Request {
        renderer::SceneId documentScene = 0;
        std::shared_ptr<io::IContentProvider> provider;
        const ::whiteout::models::wem::Document* document = nullptr;
        u32 model = 0;
        ::whiteout::models::wem::ProfileId profile = ::whiteout::models::wem::ProfileId::Wc3Classic;
        u32 slot = 0;
        edit::MaterialPreviewOptions options;
        /// The focus actor's, so the sample wears the team colour the model does.
        u32 teamColor = 0x000000FFu;
        /// The main view's sequence, which Animate plays.
        i32 sequence = 0;
    };

    explicit MaterialPreviewPool(renderer::RenderService& service);
    ~MaterialPreviewPool();

    MaterialPreviewPool(const MaterialPreviewPool&) = delete;
    MaterialPreviewPool& operator=(const MaterialPreviewPool&) = delete;

    /// Inside the UI frame, before any request: mark every cell not yet asked for.
    void BeginFrame(u64 frame);

    /// The large preview, rebuilt whenever what it shows changed — every frame
    /// a slider is held, unless the budget said otherwise (§9.6). Invalid until
    /// its first render. One cell per document, so one caller a frame: a second
    /// size would remake its target under the first caller's image.
    gfx::TextureHandle Large(const Request& request, int pixels);
    /// The large preview for a box @p width by @p height. The sample keeps the
    /// size a square's side gives it, and the long side shows more around it.
    /// The target is rounded up past the box, which is its middle: drawn from
    /// (u, v) to (1 - u, 1 - v), the image is the box's, pixel for pixel.
    struct Framed {
        gfx::TextureHandle texture = gfx::TextureHandle::Invalid;
        f32 u = 0.0f;
        f32 v = 0.0f;
    };
    Framed LargeBox(const Request& request, int width, int height);
    /// A row's still, rendered once per change and then drawn from its target.
    gfx::TextureHandle Thumbnail(const Request& request, int pixels);

    /// After the UI frame, before the main pass composites: rebuild and render
    /// what was asked for. True when it touched the active scene, which the host
    /// then re-publishes.
    bool Render(f32 dt);

    /// Drop every cell of @p documentScene — its tab closed, or it left Edit
    /// Mode. Cells of scenes not in @p live are dropped too.
    void DropDocument(renderer::SceneId documentScene);
    void KeepOnly(const std::vector<renderer::SceneId>& live);
    /// Free everything, while the device is alive.
    void Clear();

    // ---- The large preview's camera (§9.4) ----
    void Orbit(f32 dx, f32 dy);
    void Zoom(f32 wheel);
    void ResetCamera();

    /// The last time a catching-up rebuild of the large preview took, and
    /// whether that pushed the preview to rebuilding on release only (§9.6).
    f32 LastRebuildMs() const {
        return lastRebuildMs_;
    }
    bool ReleaseOnly() const {
        return releaseOnly_;
    }
    /// A gesture is being held: a large rebuild in release-only mode waits.
    void SetGestureHeld(bool held) {
        gestureHeld_ = held;
    }

private:
    struct Cell;

    Cell* Find(renderer::SceneId documentScene, bool large, u32 slot);
    Cell& Acquire(const Request& request, bool large, int width, int height);
    void Rebuild(Cell& cell);
    void SetupScene(Cell& cell, const Request& request);
    void EnsureTarget(Cell& cell, int width, int height);
    void Destroy(Cell& cell);
    void PlaceCamera(Cell& cell);

    renderer::RenderService& service_;
    std::vector<std::unique_ptr<Cell>> cells_;
    u64 frame_ = 0;
    f32 yaw_ = 0.0f;
    f32 pitch_ = 0.0f;
    f32 distance_ = 0.0f;
    f32 lastRebuildMs_ = 0.0f;
    bool releaseOnly_ = false;
    bool gestureHeld_ = false;
};

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// The Merge Options window's preview pane (EDIT_MODE_SCENE_MERGER_DESIGN.md
// §4, §9.7): one cell — `MaterialPreviewPool`'s recipe, a scene and an
// offscreen target of its own around a document spawned through
// `ModelLoader::SpawnWemDocument` — showing the donor or the merge's result,
// with the row's meshes marked in the selection's colour, its node drawn, and
// the clip the row is about playing.
//
// Its traps are the pool's: every spawn and every per-actor call is bracketed
// by `SetActiveScene(cell)`, and the host re-publishes the document's scene
// after `Render`; `WaitIdle` before a target or scene is freed; the debug
// view, the display flags and the background are global and put back.
// ============================================================================

#include "edit/drawn_file.h"
#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <memory>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
}
namespace whiteout::flakes::renderer {
class RenderService;
using SceneId = u32;
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes {

class MergePreview {
public:
    struct Request {
        renderer::SceneId documentScene = 0;
        std::shared_ptr<io::IContentProvider> provider;
        ::whiteout::models::wem::ProfileId profile = ::whiteout::models::wem::ProfileId::Wc3Classic;
        /// The document shown, and what it was built from: a change of key
        /// spawns it again, and nothing else does.
        std::shared_ptr<const ::whiteout::models::wem::Document> document;
        u64 key = 0;
        u32 model = 0;
        /// Marked in the selection's colour.
        std::vector<u32> meshes;
        /// Drawn at its pivot, with the line to its parent.
        u32 node = ~0u;
        /// The clip played; none stands at rest.
        u32 clip = ~0u;
    };

    explicit MergePreview(renderer::RenderService& service);
    ~MergePreview();
    MergePreview(const MergePreview&) = delete;
    MergePreview& operator=(const MergePreview&) = delete;

    /// Inside the UI frame: what the pane shows this frame. Its image, once
    /// rendered; invalid before.
    gfx::TextureHandle Want(Request request, int pixels);

    /// After the UI frame: spawn what changed and render. True when it touched
    /// the active scene.
    bool Render(f32 dt);
    /// Free everything, while the device is alive.
    void Clear();

    void Orbit(f32 dx, f32 dy);
    void Zoom(f32 wheel);
    /// Framed again on the next render.
    void Reframe();
    bool playing = true;

private:
    void Destroy();

    renderer::RenderService& service_;
    renderer::SceneId scene_ = 0;
    u32 target_ = 0;
    int res_ = 0;
    gfx::Format fmt_ = gfx::Format::Unknown;
    u32 actor_ = 0;
    u64 builtKey_ = 0;
    /// The preview's own drawn file, of `builtKey_`.
    edit::DrawnFile drawn_;
    bool asked_ = false;
    bool hasImage_ = false;
    bool frame_ = true;
    Request request_;
    f32 baseYaw_ = 0.0f;
    f32 basePitch_ = 0.0f;
    f32 baseDistance_ = 0.0f;
    f32 yaw_ = 0.0f;
    f32 pitch_ = 0.0f;
    f32 distance_ = 0.0f;
};

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// The live layer UV (EDIT_MODE_TVANIM_DESIGN.md §7): while a TVAnim Editor
// drag keys a layer's texture animation, the 3D view follows it before the
// rebuild, because the layer is handed to the actor as an override of its
// texture matrix (`Actor::layerUvOverrides`).
//
// The live tint's shape (ui/live_tint.h): the drag writes on every frame it
// changes the value; after the release the override is held until the rebuild
// replaces the actor, so the texture does not snap back first, and let go
// sooner when the document moves past the drag, the playhead moves, or the
// workspace is left. The release is Commit and MarkWritten first, then Hold,
// so the held generation is the committed one.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::models::wem {
struct Matrix3x2f;
}
namespace whiteout::flakes::edit {
class EditSession;
struct TvSubject;
}
namespace whiteout::flakes::renderer::model {
struct Actor;
}

namespace whiteout::flakes {

class ViewerApp;

class LiveLayerUv {
public:
    /// Each frame the drag writes: @p matrix, the flat affine the layer's
    /// three values now compose, for @p subject's layer of the drawn file.
    void Set(ViewerApp& app, const edit::EditSession& session, const edit::TvSubject& subject,
             const ::whiteout::models::wem::Matrix3x2f& matrix);
    /// Release: held until the rebuild, or until the document or the playhead
    /// moves past where @p session stood.
    void Hold(const edit::EditSession& session);
    /// The override dropped now.
    void Clear(ViewerApp& app);
    /// Once a frame: a held override let go when it no longer shows the
    /// document. @p shown is whether the TVAnim Editor is up.
    void Tick(ViewerApp& app, const edit::EditSession* session, bool shown);

private:
    bool dragging_ = false;
    const renderer::model::Actor* overridden_ = nullptr;
    u32 heldGeneration_ = 0;
    u32 heldClip_ = ~0u;
    u32 heldMs_ = 0;
};

} // namespace whiteout::flakes

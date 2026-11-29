#pragma once

// The Soft Body tool's side of EditService (soft_host.cpp): its deformer and maps, this
// frame's positions and lumps.

#include "documents/document.h"
#include "edit/session_key.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/physics/soft_run.h>

#include <memory>
#include <span>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

/// The Soft Body tool's bodies stepped where its strip's playhead is (soft
/// design §10): the session's preview made this edit's and stepped on @p skin.
/// A clip whose bake keyed a bone in place is stepped on what that bake read:
/// @p source then holds that pose, and @p skin names it. With @p swing what
/// swings is solved over the clip as well, on the preview's worker, and the
/// answer is at the playhead of the run it has (with @p wait, of the one asked
/// for); without, the step alone, which is all a handle is drawn from.
std::span<const wem::Transform> StepSoftTool(DocumentState& state, std::span<const Matrix44f>& skin,
                                             std::vector<Matrix44f>& source, bool swing, bool wait = false);

/// The soft bodies' geosets as their lumps pose them: the deformer, for
/// the session and edit `builtFor` names; each soft geoset's
/// vertices as the edit actor was built; and this frame's positions, which
/// the actor's host deforms point into until the next.
struct SoftHost {
    edit::KeyMark builtFor;
    /// The build a rebuild was last asked for: an actor staged before the
    /// body was made cannot move its geosets.
    edit::KeyMark askedFor;
    std::unique_ptr<wem::SoftDeformer> deformer;
    struct Map {
        u32 mesh = 0;
        i32 geoset = -1;
        std::vector<u32> vertices;
        std::vector<wem::geom::HalfedgeId> corners;
    };
    std::vector<Map> maps;
    struct Geoset {
        std::vector<Vector3f> positions;
        std::vector<Vector3f> normals;
    };
    std::vector<Geoset> draw;
    /// Per mesh of the model, its vertices and its corner normals this
    /// frame; empty where no point is soft, and when nothing was fed.
    std::vector<std::vector<Vector3f>> positions;
    std::vector<std::vector<Vector3f>> normals;
    /// Each body's lumps this frame, body after body: the body's id and
    /// where its lumps start, then each lump's anchor where its carrier
    /// has it and where the effects put it.
    /// Whether the clip its key names holds a lump's baked track.
    edit::Keyed<bool> keys;
    std::vector<u32> lumpBody;
    std::vector<u32> lumpStart;
    std::vector<Vector3f> lumpCarried;
    std::vector<Vector3f> lumpPosed;
};

} // namespace whiteout::flakes

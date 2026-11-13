#pragma once

// ============================================================================
// The Mesh workspace's pose, chosen in the bar under the view: Rest, or an
// animation at a time, so a mesh is edited where that animation puts it -- a
// corpse's skeleton laid where the Decay leaves the body.
//
// The document never leaves rest. The VIEW is posed and edits are mapped back:
// the element levels pick, frame and snap on the posed mesh (`ViewPose`, which
// poses each view's cast), and a move lands in the document through each
// vertex's own skin matrix, inverted (`MoveDrag`). A tool that places a plane
// or a shape in space is refused while posed, since that space would be rest's.
//
// Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::edit {

class EditSession;

/// What the bar chose, per document (`EditSession::State<MeshPose>()`). View
/// state, like the selection: never journalled, never saved.
struct MeshPose {
    bool rest = true;
    u32 clip = ~0u; ///< A `Document::clips` index.
    u32 ms = 0;     ///< Into that clip.
    /// The actor's global clock is the bar's, pinned: given back once the
    /// model leaves the pose, as the Workshop's tools give theirs back.
    bool pinned = false;
};

/// A pose as the element levels see it: every node's skin matrix, as
/// `PoseNodes` gives them, and a key that moves whenever they do. No matrices
/// is rest, where every view stands as the document has it.
struct ViewPose {
    std::vector<Matrix44f> skin;
    u64 key = 0;

    bool Rest() const {
        return skin.empty();
    }
};

/// Whether @p pose names an animation of the session's model: Rest, or a clip
/// deleted since, does not.
bool PoseShown(EditSession& session, const MeshPose& pose);

/// @p view brought to the session's `MeshPose` (rest unless @p shown, the Mesh
/// workspace being up), its matrices sampled again only when the clip, the
/// time or the document moved. True when it moved.
bool SyncViewPose(ViewPose& view, EditSession& session, bool shown);

} // namespace whiteout::flakes::edit

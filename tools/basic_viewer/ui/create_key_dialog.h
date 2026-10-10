#pragma once

// ============================================================================
// Create Key (EDIT_MODE_READABILITY_DESIGN.md §10.7): the selection's pose at
// some other time — in this clip or another — keyed at a time here, as 3ds
// Max's Create Key does, plus the two rows a Warcraft III model needs: which
// CLIP the pose comes from, animation or global loop, and Mirror.
//
// Non-modal, like Sequences. It says what it will refuse and what it
// will pair before OK rather than after, and while it is up the source pose
// stands on the selection's subtree as a ghost, next to the pose there now.
// The write itself is `edit::CreateKeys`, which Paste Pose also calls.
// ============================================================================

#include "edit/anim_sample.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

namespace whiteout::flakes {

class NodeOverlay;
struct UiContext;

class CreateKeyDialog {
public:
    CreateKeyDialog(UiContext& ctx, NodeOverlay& overlay);

    /// Open on the timeline's clip at 0 ms, with the destination at the
    /// playhead: "frame 0 of this" is the pose most often wanted.
    void Open();
    /// The `--ui-shot` harness: open with Mirror on, so the pair list is in
    /// the picture too.
    void OpenForShot() {
        Open();
        mirror_ = true;
    }
    bool IsOpen() const {
        return open_;
    }
    /// One frame. Closes itself outside the Animations workspace, and publishes
    /// the source pose on `UiContext::createKeySource` while it is up.
    void Build();

private:
    UiContext& ctx_;
    /// For the refusal wording, which is the gizmo's (A§5.7).
    NodeOverlay& overlay_;
    bool open_ = false;
    u32 source_ = ::whiteout::models::wem::kInvalidIndex;
    i32 sourceMs_ = 0;
    i32 destinationMs_ = 0;
    bool translation_ = true;
    bool rotation_ = true;
    bool scale_ = true;
    bool mirror_ = false;
    /// The pose at the source, kept so the pointer the overlay reads next
    /// frame still points at something.
    edit::NodePose sourcePose_;
};

} // namespace whiteout::flakes

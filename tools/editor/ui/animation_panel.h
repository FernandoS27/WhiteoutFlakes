#pragma once

// ============================================================================
// The Animations workspace's right-edge panel (EDIT_MODE_CURVE_EDITOR_DESIGN.md
// §2): for one selected node, every track it animates — its transform, its
// visibility where its kind has one, and its kind's own — each with its keys in
// the timeline's animation, its controller, a button that opens its curves, and
// its value at the playhead, which keys the track when it is changed (§2.3).
// ============================================================================

#include "edit/anim_edits.h"
#include "ui/track_controls.h"
#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes {

namespace edit {
class EditSession;
}
struct UiContext;
class KeyProperties;
class CurveEditor;

class AnimationPanel {
public:
    AnimationPanel(UiContext& ctx, KeyProperties& keyProperties, CurveEditor& curveEditor);

    /// Pinned to the right edge while the active document is in the Animations
    /// workspace, and nothing otherwise.
    void Build();

private:
    void BuildNode(edit::EditSession& session, u32 node);
    /// The mix (WEM_ANIMATION_RUNTIME_DESIGN.md §7.4): clips played beside the
    /// timeline's, their weights and offsets, and *Bake mix as clip*.
    void BuildMix(edit::EditSession& session);
    void BuildRow(edit::EditSession& session, const edit::TrackRow& row);
    /// The keys, or the loop chip that puts the timeline on the track's own
    /// clock (§2.2).
    void BuildKeys(edit::EditSession& session, const edit::TrackRow& row);
    /// An event node's events (CURVE §4.11): where it fires, an event added or
    /// taken away at the playhead, and its times in the timeline's animation.
    void BuildEvents(edit::EditSession& session, const edit::TrackRow& row);

    /// A value field taken (§2.3): the clips it may write captured, and what
    /// the track showed before; a transform's node handed to the live mesh.
    void BeginValue(edit::EditSession& session, const edit::TrackRow& row);
    /// The field let go: what it wrote, as one entry.
    void EndValue(edit::EditSession& session);

    UiContext& ctx_;
    KeyProperties& keyProperties_;
    CurveEditor& curveEditor_;

    /// A value gesture in flight, and the session it was begun on.
    bool gesture_ = false;
    const edit::EditSession* gestureSession_ = nullptr;
    edit::TrackRow gestureRow_;
    edit::AnimCapture capture_;
    std::vector<u8> before_;
    /// The node a rotation's Euler angles are held for.
    u32 eulerNode_ = ~0u;
    track_ui::EulerHold euler_;
    track_ui::NoneConfirm noneConfirm_;
};

} // namespace whiteout::flakes

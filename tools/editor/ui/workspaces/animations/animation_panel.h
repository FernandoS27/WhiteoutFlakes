#pragma once

// ============================================================================
// The Animations workspace's right-edge panel (EDIT_MODE_CURVE_EDITOR_DESIGN.md
// §2): for one selected node, every track it animates — its transform, its
// visibility where its kind has one, and its kind's own — each with its keys in
// the timeline's animation, its controller, a button that opens its curves, and
// its value at the playhead, which keys the track when it is changed (§2.3).
// ============================================================================

#include "edit/anim_entries.h"
#include "edit/ik_goals.h"
#include "edit/ik_hold.h"
#include "ui/track_controls.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace edit {
class EditSession;
struct NodePose;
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
    /// The IK section (EDIT_MODE_ANIMATION_NEXT_PLAN.md K3), for a limb's
    /// joint, a goal or a pole: a goal added, snapped, switched, fitted, baked.
    void BuildIk(edit::EditSession& session, u32 node);
    /// Fit and Bake's window: the animations to run over, the keys, a dry run's
    /// miss per clip, then Apply.
    void BuildIkWindow(edit::EditSession& session);
    /// Hold in Place (K4): the selected Ends over the timeline's range.
    void BuildHoldWindow(edit::EditSession& session);
    /// The pose library (EDIT_MODE_ANIMATION_NEXT_PLAN.md P3): the model's
    /// saved poses, each keyed at the playhead by a click, shown by a hover.
    void BuildPoses(edit::EditSession& session);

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

    // ---- IK (K3, K4) ----
    /// The stage Fit or Bake runs over, and which of the two it is.
    u32 ikStage_ = ~0u;
    bool ikBake_ = false;
    bool ikOpen_ = false;
    /// Per clip of the document, whether it is picked; the name filter.
    std::vector<u8> ikPicked_;
    std::string ikFilter_;
    i32 ikKeys_ = 0; ///< 0 fewest, 1 as the animation.
    bool ikRemove_ = false;
    std::vector<edit::IkReport> ikReport_;
    /// The weight slider's value while it is dragged; it keys on release.
    f32 ikWeightDraft_ = 0.0f;
    bool ikWeightHeld_ = false;
    /// An Aim's limit, then each joint's share, while a slider of them is
    /// dragged; written on release.
    std::vector<f32> aimDraft_;
    bool aimHeld_ = false;
    /// What the last IK change left (how far IK misses the pose), shown until
    /// the document, the stage or the playhead moves on.
    std::string ikNote_;
    u32 ikNoteGeneration_ = ~0u, ikNoteStage_ = ~0u, ikNoteClip_ = ~0u, ikNoteMs_ = ~0u;
    i32 holdEaseMs_ = 0;
    std::optional<edit::HoldReport> holdReport_;

    // ---- The pose library (P3) ----
    f32 poseAmount_ = 1.0f;
    bool poseMirror_ = false;
    /// Save's name, and whether it takes the whole rig rather than the selection.
    std::string poseName_;
    bool poseWhole_ = false;
    /// The row renamed in place, and its text.
    u32 poseRenaming_ = ~0u;
    std::string poseRename_;
    /// The hovered row's pose and nodes, for the overlay's ghost
    /// (`UiContext::createKeySource`). Shared, so the header needs no pose.
    std::shared_ptr<edit::NodePose> poseGhost_;
    std::vector<u32> poseGhostNodes_;
};

} // namespace whiteout::flakes

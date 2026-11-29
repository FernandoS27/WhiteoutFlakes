#pragma once

// ============================================================================
// Auto Animate Camera (the Animations workspace's View ▸ row), device-free:
// where a camera stands and looks at a moment of the document, and the
// gesture that keys it somewhere else at the playhead. A move of the view is a
// key drag, as a gizmo drag is on a bone's tracks (EDIT_MODE_ANIMATIONS_DESIGN.md
// §5.4): on a Warcraft III camera's Position and Target, and on a StarCraft II
// one's node, which it looks down, its Position and Rotation.
// The view's half, the stand-in the mouse steers and the pose put on the
// view, is ui/auto_camera.h. Animations' node overlay draws a camera where
// this poses it, and keys its target alone where it is picked by that.
// ============================================================================

#include "edit/anim_entries.h"
#include "edit/anim_key_write.h"
#include "edit/anim_sample.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// A camera at one moment, in document space. Aimed at a target: its place and
/// its target with their keys added (KCTR, KTTR), and what its Roll track reads
/// (KCRL). Aimed by its node: where the node's posed frame stands and looks,
/// the target the point on that line nearest the model's middle, and the roll
/// the view itself turns by, as `renderer::Camera` rolls.
struct CameraPose {
    Vector3f eye{0, 0, 0};
    Vector3f target{0, 0, 0};
    f32 roll = 0.0f;
    /// Its field of view where the keys put it, measured as its convention
    /// measures it (`VerticalFovOf`).
    f32 fov = 0.0f;
    /// Aimed by its node: the axes the view runs and stands up along.
    Vector3f forward{1, 0, 0};
    Vector3f up{0, 0, 1};
};

/// @p posed, when given, is the document's pose at @p when already.
CameraPose CameraPoseAt(const wem::Document& document, u32 model, u32 node, const PoseTime& when,
                        const NodePose* posed = nullptr);

/// @p pose looking from @p eye at @p target, its roll kept: what a view that
/// does not roll, the stand-in the mouse steers, puts a camera aimed by its
/// node at.
CameraPose Relooked(CameraPose pose, const Vector3f& eye, const Vector3f& target);

/// Whether a move of the view may key @p node in @p clip, each track as the
/// timeline keys it: its Position and its Target, or, aimed by its node, its
/// Position and its Rotation. @p refused, when given, is the channel a refusal
/// is about.
KeyGate CanKeyCameraPose(const wem::Document& document, u32 model, u32 clip, u32 node,
                         wem::Channel* refused = nullptr);
/// Whether @p node's Target may be keyed in @p clip: the gate for a drag of
/// the target alone.
KeyGate CanKeyCameraTarget(const wem::Document& document, u32 model, u32 clip, u32 node);

/// @p node's Target keyed at @p ms of @p clip so the target stands at
/// @p target, in document space; @p from is where it stood before, what a
/// first key at 0 holds.
void WriteCameraTargetKey(wem::Document& document, u32 model, u32 clip, u32 node, u32 ms, const Vector3f& target,
                          const Vector3f& from, u32 container = 0);

/// One navigation, opened on its first move and journalled as one entry.
struct CameraGesture {
    KeyDrag drag;
    u32 node = wem::kInvalidNode;
    u32 ms = 0;
    u32 container = 0;
    /// Where the camera was on the press: what a key at 0 holds when the
    /// gesture makes the first, and what says which tracks it moved.
    CameraPose from;
    /// Aimed by its node: that node's tracks and bases on the press, which a
    /// move is solved against as a gizmo's is.
    NodeSolveFrame at;

    bool open() const {
        return drag.clip != wem::kInvalidIndex;
    }
};

/// Opens a gesture on @p node at @p ms of @p clip (its layer @p container),
/// the camera as @p when poses it. The clip detaches. Not open where
/// `CanKeyCameraPose` refuses.
CameraGesture BeginCameraGesture(wem::Document& document, u32 model, u32 clip, u32 node, u32 ms,
                                 const PoseTime& when, u32 container = 0);

/// The camera put at @p to, written over the press's base: its Position keyed
/// where the eye is not where it was on the press, and its Target where the
/// target is not, or, aimed by its node, its Rotation where it looks another
/// way. The roll is never keyed: a navigation does not turn it.
void TrackCameraGesture(wem::Document& document, u32 model, const CameraGesture& gesture, const CameraPose& to);

/// The gesture's entry; empty when it wrote nothing.
AnimEdit EndCameraGesture(const wem::Document& document, u32 model, const CameraGesture& gesture);
/// The document as it was before the gesture opened.
void CancelCameraGesture(wem::Document& document, u32 model, const CameraGesture& gesture);

} // namespace whiteout::flakes::edit

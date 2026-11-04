#pragma once

// ============================================================================
// Auto Animate Camera (the Animations workspace's View ▸ row), device-free:
// where a camera aimed at its target stands and looks at a moment of the
// document, and the gesture that keys it somewhere else at the playhead. A
// move of the view is a key drag on the camera's Position and Target, as a
// gizmo drag is on a bone's tracks (EDIT_MODE_ANIMATIONS_DESIGN.md §5.4).
// The view's half, the stand-in the mouse steers and the pose put on the
// view, is ui/auto_camera.h. Animations' node overlay draws a camera where
// this poses it, and keys its target alone where it is picked by that.
// ============================================================================

#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// A camera at one moment, in document space: its place and its target with
/// their keys added (KCTR, KTTR), and what its Roll track reads (KCRL).
struct CameraPose {
    Vector3f eye{0, 0, 0};
    Vector3f target{0, 0, 0};
    f32 roll = 0.0f;
};

CameraPose CameraPoseAt(const wem::Document& document, u32 model, u32 node, const PoseTime& when);

/// Whether a move of the view may key @p node in @p clip: its Position and
/// its Target, each as the timeline keys it. @p refused, when given, is the
/// channel a refusal is about.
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
/// where the eye is not where it was on the press, its Target where the
/// target is not. The roll is never keyed: a navigation does not turn it.
void TrackCameraGesture(wem::Document& document, u32 model, const CameraGesture& gesture, const CameraPose& to);

/// The gesture's entry; empty when it wrote nothing.
AnimEdit EndCameraGesture(const wem::Document& document, u32 model, const CameraGesture& gesture);
/// The document as it was before the gesture opened.
void CancelCameraGesture(wem::Document& document, u32 model, const CameraGesture& gesture);

} // namespace whiteout::flakes::edit

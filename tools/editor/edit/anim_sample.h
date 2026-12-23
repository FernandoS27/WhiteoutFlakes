#pragma once

// ============================================================================
// The host sampler (EDIT_MODE_ANIMATIONS_DESIGN.md §4.2): a document's clip,
// evaluated the way the renderer plays the `.mdx` `toMdx` writes of it.
//
// The overlay and the gizmo need every node's posed frame at the playhead, and
// a key a drag writes needs each channel's current value. Neither can come from
// the actor, which may be a rebuild behind, and EDIT_MODE §1 keeps no map from
// a document node to a renderer bone. So the host evaluates the document, and
// A1 holds it to the renderer: the arithmetic below is the renderer's own
// (io/mdx_eval_math.h), called rather than copied.
//
// Device-free.
// ============================================================================

#include "edit/anim_channels.h"
#include "edit/skin_motion.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/rigging/detect.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

// The track read by the clip's rule (`wem/anim/track_read.h`): the window
// `ClipWindow` gives, `KeepsWindow`, and `SampleSubTrack`, which for a `Wc3`
// clip reads the keys `toMdx` writes as `MdxHierarchy` reads a track — the
// arithmetic A1 holds to the renderer.
using wem::ClipWindow;
using wem::HeldByRenderer;
using wem::KeepsWindow;
using wem::SampleQuat;
using wem::SampleSubTrack;
using wem::SampleSubTrackBatch;
using wem::SampleVec3;
using wem::SampleWindow;

/// The moment a pose is taken at (§4.1): the animation whose sequence the actor
/// plays and its playhead, and the global clock every global loop is read at.
/// With the timeline on a global loop, @ref clip is the animation the actor was
/// left on, since the actor's own sequence stays where it was.
struct PoseTime {
    u32 clip = wem::kInvalidIndex;
    u32 ms = 0;
    i32 globalMs = 0;
    /// The plays to pose instead of @ref clip alone (the Animations
    /// workspace's mix, §7.4); the global loops still read @ref globalMs.
    const wem::Mix* mix = nullptr;
    /// Whether the global loops play at all: off for a rest, which is where
    /// the model stands with nothing playing.
    bool globals = true;
    /// @ref globalMs is a still time on a global loop's timeline, where the
    /// last frame is a picture of its own: a loop it is at the end of reads its
    /// end, and not the start the game wraps to (`wem::ClipWindow`). Taken as
    /// set when @ref clip is itself a global loop.
    bool holdLoopEnds = false;
    /// The playhead stands still: a track @ref ms is at the wrap of reads its
    /// last key, not the first the wrap reads. Only a StarCraft II track wraps
    /// inside its clip, at its own last key (`wem::Mix::holdTrackEnds`).
    bool holdTrackEnds = false;
    /// Blocking (EDIT_MODE_ANIMATION_NEXT_PLAN.md T2): every node transform
    /// holds its key before, so the timeline plays pose to pose.
    bool held = false;
    /// The nodes stand at their bind, as the actor's rest pose draws them, and
    /// not where an unkeyed StarCraft II bone plays (`wem::Animator::standAtBind`).
    /// For a rest the stages run on.
    bool bind = false;
};

/// Whether @p when reads a global loop's end at its end (@ref PoseTime::holdLoopEnds).
bool HoldsLoopEnds(const wem::Document& document, u32 model, const PoseTime& when);

/// @p when as the `Animator` plays it: @ref PoseTime::mix, or its clip at its
/// playhead over the global loops.
wem::Mix MixOf(const PoseTime& when);

// A track's rests, under the main profile's storage (`wem/anim/rests.h`).
using wem::KeyedAnywhere;
using wem::SectionStaticAlpha;
using wem::RestsOf;
using wem::RestValue;
using wem::TrackRests;

/// The same for a row, which has no channel yet or whose channel no clip keys.
std::vector<u8> RestValue(const wem::Document& document, u32 model, const TrackRow& row);

/// A channel's value (§4.2): from @p when's clip if the channel runs on the
/// sequence timeline, from the global loop it runs on at the global time
/// otherwise, and its rest (`RestValue`) when nothing keys it there.
/// `initValue` is not read: `toMdx` writes the record's field instead.
std::vector<u8> SampleChannel(const wem::Document& document, u32 model, const wem::AnimChannel& channel,
                              const PoseTime& when);

/// Whether the renderer draws the geoset `toMdx` writes of @p section at
/// @p when: its alpha is above zero. @p alpha is the section's Alpha channel, or
/// null. Where a clip keys it, it is read as `SampleChannel` reads it, and as 1
/// in an animation that keys none of it; keyed nowhere, the section's static
/// alpha, which a hidden section writes as 0.
bool SectionDrawn(const wem::Document& document, u32 model, const wem::MeshSection& section,
                  const wem::AnimChannel* alpha, const PoseTime& when);

/// The geosets, numbered as @p geosetsOfMesh numbers them, whose keyed alpha
/// reads 0 at the start of @p model's first clip named Stand (case ignored,
/// `Document::clips` order): what a model shows only in its Decay, drawn at
/// rest by its static alpha. Empty when the model has no Stand.
std::vector<i32> GeosetsUnseenAtStand(const wem::Document& document, u32 model,
                                      std::span<const std::vector<u32>> geosetsOfMesh);

/// Every node's pose at @p when, by the `Animator`: each clip read by its own
/// rule, the layers and plays blended, and composed parents first as the
/// model's rig composes (`MdxHierarchy`'s way on a pivot rig, don't-inherit
/// flags included) with billboarding left out: it depends on the camera, not
/// the animation.
struct NodePose {
    /// The skinning matrix (`MdxHierarchy`'s `allNodeMatrices`): identity at
    /// rest, and how the node's surroundings move rather than where it is.
    std::vector<Matrix44f> skin;
    /// `T(pivot) · skin`: the node's own frame, `worldBind` at rest. What a
    /// marker stands on (§4.3).
    std::vector<Matrix44f> frame;
    /// The transform channels each node was posed with: its track values,
    /// before any constraint moved it, which is what a key writes.
    std::vector<Vector3f> t;
    std::vector<Quaternion> r;
    std::vector<Vector3f> s;
    /// Whether a Link carries the node, so `frame` is not its tracks' under
    /// its parent. Empty for a pose no constraint ran on.
    std::vector<u8> linked;
};
/// Whether any enabled constraint drives a node of @p model: what makes its
/// rest differ from the stored one.
bool Constrained(const wem::Document& document, u32 model);

/// @p deltas is the Skin workspace's hand-moved bones (§11.2, `skin_pose.h`),
/// applied to each node's own transform BEFORE its children compose from it, so
/// a rotated shoulder takes the whole arm with it. Empty for every other
/// caller, which is the animation alone. @p constrain off skips the constraint
/// stages, for a caller that reads only `t`, `r` and `s` (a clip frame taken as
/// a pose), which no constraint moves.
NodePose PoseNodes(const wem::Document& document, u32 model, const PoseTime& when,
                   std::span<const NodeDelta> deltas = {}, bool constrain = true);

/// `PoseNodes` for a caller that poses one model at many moments: what a pose
/// has to look up in the document is looked up once. A cursor like the
/// `Animator` it holds: an edit of what it reads outdates it.
class NodePoser {
public:
    NodePoser(const wem::Document& document, u32 model);
    NodePose At(const PoseTime& when) const;

private:
    const wem::Document& document_;
    u32 model_;
    wem::Animator animator_;
};

/// @p track turned further by @p delta, both about the node's pivot in the
/// parent's space: how a hand-moved bone is posed (EDIT_MODE_SKIN_DESIGN.md
/// §11.2). It lives here, with the composition it is part of, because the
/// sampler is what applies it.
Quaternion ComposeDelta(const Quaternion& track, const Quaternion& delta);

/// What the tools solve a key with (§5.1): one node's track values, its frame,
/// and the two matrices its tracks reach the world through — the translation
/// through `translateBasis`'s linear part, the rotation in `rotateBasis`'s —
/// which a don't-inherit flag can make differ. A linked node's go on through
/// what carries it, so a drag moves it by the drag and no more.
struct NodeSolveFrame {
    Vector3f t{0, 0, 0};
    Quaternion r{0, 0, 0, 1};
    Vector3f s{1, 1, 1};
    Matrix44f frame = Matrix44f::identity();
    Matrix44f translateBasis = Matrix44f::identity();
    Matrix44f rotateBasis = Matrix44f::identity();
};
NodeSolveFrame SolveFrameOf(const wem::NodeTree& tree, const NodePose& pose, u32 node);
/// @p node composed as `wem::Animator` composes it, from @p t, @p r and @p s
/// and its parent's frame in @p pose: its frame and both bases. A pivot rig's
/// are `io::ComposeNode`'s; an explicit rig's node is its own transform under
/// its parent's frame, which is then both bases, and a bone in model space
/// composes as a root (EDIT_MODE_SC2_PROFILE_PLAN.md S3.3).
NodeSolveFrame ComposeNodeOf(const wem::NodeTree& tree, const NodePose& pose, u32 node, const Vector3f& t,
                             const Quaternion& r, const Vector3f& s);

/// The two halves of a gizmo drag, against one of those frames
/// (EDIT_MODE_ANIMATIONS_DESIGN.md §5.1). `TurnInBasis` is a world delta
/// brought into the node's rotate basis, `A_r · D · A_r⁻¹`; `ComposeTurn`
/// applies one to a rotation; `StepInBasis` is the step the origin takes,
/// `d · A_t⁻¹`. `SolveKey` is those three and nothing else, and the Skin
/// workspace's Pose tool wants the MOVE rather than the value it lands on
/// (EDIT_MODE_SKIN_DESIGN.md §11.2).
///
/// Here rather than beside `SolveKey` so that the one statement of this tree's
/// rotation convention sits with the composition it describes.
Matrix44f TurnInBasis(const NodeSolveFrame& at, const Matrix44f& delta);
Quaternion ComposeTurn(const Quaternion& rotation, const Matrix44f& turn);
Vector3f StepInBasis(const NodeSolveFrame& at, const Matrix44f& delta);

/// The skinning matrices alone (§4.2's `PoseAt`).
std::vector<Matrix44f> PoseAt(const wem::Document& document, u32 model, const PoseTime& when);

/// The clips' poses as rig detection reads them (EDIT_MODE_AUTO_IK_PLAN.md P4):
/// @p model's animations, each at its roots' key times, posed by `PoseNodes`,
/// so detection measures the pose the editor draws. It holds @p document by
/// reference, so it is used while the document stands still.
wem::RigPoses RigPosesOf(const wem::Document& document, u32 model);

/// @p node's `mdx::Node::NodeFlag` bits, as `toMdx` writes them.
using wem::MdxNodeFlags;

/// Whether the renderer turns @p node or one of its ancestors toward the camera,
/// which a pose that leaves billboarding out cannot follow.
bool Billboarded(const wem::NodeTree& tree, u32 node);

} // namespace whiteout::flakes::edit

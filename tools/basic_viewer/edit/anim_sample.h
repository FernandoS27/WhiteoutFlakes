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

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/rigging/detect.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// Where a sub-track is read, as `MdxHierarchy` reads a track: a time and a
/// window, in milliseconds on the clip's own timeline.
struct SampleWindow {
    i32 timeMs = 0;
    i32 startMs = 0;
    i32 endMs = 0;
};

/// Whether `toMdx` writes @p clip's keys as they stand — it came from an `.mdx`
/// and keeps its window or its global sequence id — rather than keying its
/// edges and dropping what lies outside (§1.5).
bool KeepsWindow(const wem::Clip& clip);

/// The window @p clip is played in: `[0, duration]` at @p ms for an animation;
/// for a global loop, `[0, duration]` at @p globalMs modulo the duration, and an
/// unbounded window at 0 for a loop of no length — `MdxHierarchy`'s `effTime`.
SampleWindow ClipWindow(const wem::Clip& clip, u32 ms, i32 globalMs);

/// One element of @p valueType: @p track's value in @p window, the way the
/// renderer plays the file `toMdx` writes of @p clip. Only keys inside the
/// window count; past the last of them a clip that keeps its window wraps round
/// to the first, and one that does not holds, because the export keys its
/// edges. With no key inside, @p fallback. An integer is held from its "from"
/// key whatever the controller says, as the renderer holds it (CURVE §8).
std::vector<u8> SampleSubTrack(const wem::Clip& clip, const wem::SubTrack& track,
                               wem::geom::AttrType valueType, const SampleWindow& window,
                               std::span<const u8> fallback);

/// @p track's value at each of @p timesMs, read as `SampleSubTrack` reads one
/// in the window `ClipWindow` gives each time with no global clock — a global
/// loop at the times themselves — and the exported key list built once for the
/// batch (CURVE §4.3). One element of @p valueType per time, back to back. With
/// @p held, every span holds its "from" key (`HeldByRenderer`).
std::vector<u8> SampleSubTrackBatch(const wem::Clip& clip, const wem::SubTrack& track,
                                    wem::geom::AttrType valueType, std::span<const i32> timesMs,
                                    std::span<const u8> fallback, bool held = false);

/// Whether the renderer steps @p channel whatever its controller says: a PRE2's
/// emission rate with its squirt flag set (`forceNoInterp`, CURVE §4.10).
bool HeldByRenderer(const wem::Document& document, u32 model, const wem::AnimChannel& channel);

Vector3f SampleVec3(const wem::Clip& clip, const wem::SubTrack& track, const SampleWindow& window,
                    const Vector3f& fallback);
Quaternion SampleQuat(const wem::Clip& clip, const wem::SubTrack& track,
                      const SampleWindow& window, const Quaternion& fallback);

/// The moment a pose is taken at (§4.1): the animation whose sequence the actor
/// plays and its playhead, and the global clock every global loop is read at.
/// With the timeline on a global loop, @ref clip is the animation the actor was
/// left on, since the actor's own sequence stays where it was.
struct PoseTime {
    u32 clip = wem::kInvalidIndex;
    u32 ms = 0;
    i32 globalMs = 0;
};

/// A track's two rests (CURVE §7.1, §7.2): what an animation that does not key
/// it plays while no clip of the model keys it — the record's static field,
/// read where `toMdx` reads it — and while another clip does, which is not the
/// static: Warcraft III writes its caller's default then (`InterpolateRetained`),
/// 1 for a visibility, an alpha or an emissive gain, white for a fresnel
/// colour, and 0 for a light's, an emitter's and a ribbon's values, a fresnel's
/// opacity and team colour and a geoset's colour — but 1 for a PopcornFX
/// emitter's multipliers, whose alpha is 1 even unkeyed. A transform and a
/// texture animation rest at the identity offset either way, and a flipbook at
/// its layer's texture. One element of @p type each.
struct TrackRests {
    std::vector<u8> unkeyed;
    std::vector<u8> keyedElsewhere;
    /// Whether the two differ: the tracks an edit in one animation could change
    /// another's picture through (§7.2).
    bool differ() const {
        return unkeyed != keyedElsewhere;
    }
};
TrackRests RestsOf(const wem::Document& document, u32 model, const wem::TrackTarget& target,
                   wem::geom::AttrType type);

/// Whether any clip of @p model keys @p channelId — what makes the exported
/// track used, and a clip that does not key it read the keyed-elsewhere rest.
bool KeyedAnywhere(const wem::Document& document, u32 model, u32 channelId);

/// What @p channel plays in an animation that does not key it (§7.1): its
/// keyed-elsewhere rest once any clip keys it, its static one otherwise.
std::vector<u8> RestValue(const wem::Document& document, u32 model, const wem::AnimChannel& channel);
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

/// Every node's pose at @p when, composed parents first as `MdxHierarchy`
/// composes them, don't-inherit flags included and billboarding left out: it
/// depends on the camera, not the animation.
struct NodePose {
    /// The skinning matrix (`MdxHierarchy`'s `allNodeMatrices`): identity at
    /// rest, and how the node's surroundings move rather than where it is.
    std::vector<Matrix44f> skin;
    /// `T(pivot) · skin`: the node's own frame, `worldBind` at rest. What a
    /// marker stands on (§4.3).
    std::vector<Matrix44f> frame;
    /// The transform channels each node was posed with: its track values.
    std::vector<Vector3f> t;
    std::vector<Quaternion> r;
    std::vector<Vector3f> s;
};
/// @p deltas is the Skin workspace's hand-moved bones (§11.2, `skin_pose.h`),
/// applied to each node's own transform BEFORE its children compose from it, so
/// a rotated shoulder takes the whole arm with it. Empty for every other
/// caller, which is the animation alone.
NodePose PoseNodes(const wem::Document& document, u32 model, const PoseTime& when,
                   std::span<const NodeDelta> deltas = {});

/// @p track turned further by @p delta, both about the node's pivot in the
/// parent's space: how a hand-moved bone is posed (EDIT_MODE_SKIN_DESIGN.md
/// §11.2). It lives here, with the composition it is part of, because the
/// sampler is what applies it.
Quaternion ComposeDelta(const Quaternion& track, const Quaternion& delta);

/// What the tools solve a key with (§5.1): one node's track values, its frame,
/// and the two matrices its tracks reach the world through — the translation
/// through `translateBasis`'s linear part, the rotation in `rotateBasis`'s —
/// which a don't-inherit flag can make differ.
struct NodeSolveFrame {
    Vector3f t{0, 0, 0};
    Quaternion r{0, 0, 0, 1};
    Vector3f s{1, 1, 1};
    Matrix44f frame = Matrix44f::identity();
    Matrix44f translateBasis = Matrix44f::identity();
    Matrix44f rotateBasis = Matrix44f::identity();
};
NodeSolveFrame SolveFrameOf(const wem::NodeTree& tree, const NodePose& pose, u32 node);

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
u32 MdxNodeFlags(const wem::Node& node);

/// Whether the renderer turns @p node or one of its ancestors toward the camera,
/// which a pose that leaves billboarding out cannot follow.
bool Billboarded(const wem::NodeTree& tree, u32 node);

} // namespace whiteout::flakes::edit

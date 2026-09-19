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

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/document.h>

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
/// edges. With no key inside, @p fallback.
std::vector<u8> SampleSubTrack(const wem::Clip& clip, const wem::SubTrack& track,
                               wem::geom::AttrType valueType, const SampleWindow& window,
                               std::span<const u8> fallback);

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

/// A transform channel's value (§4.2): from @p when's clip if the channel runs
/// on the sequence timeline, from the global loop it runs on at the global time
/// otherwise, and the identity offset — translation 0, rotation identity,
/// scale 1 — when nothing keys it there. `initValue` is not read: `toMdx` has
/// nowhere to write it for a transform.
std::vector<u8> SampleChannel(const wem::Document& document, u32 model, const wem::AnimChannel& channel,
                              const PoseTime& when);

/// Whether the renderer draws the geoset `toMdx` writes of @p section at
/// @p when: its alpha is above zero. @p alpha is the section's Alpha channel, or
/// null. Where a clip keys it, it is read as `SampleChannel` reads a transform,
/// and as 1 in an animation that keys none of it; keyed nowhere, the section is
/// drawn unless it is hidden.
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
NodePose PoseNodes(const wem::Document& document, u32 model, const PoseTime& when);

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

/// The skinning matrices alone (§4.2's `PoseAt`).
std::vector<Matrix44f> PoseAt(const wem::Document& document, u32 model, const PoseTime& when);

/// @p node's `mdx::Node::NodeFlag` bits, as `toMdx` writes them.
u32 MdxNodeFlags(const wem::Node& node);

/// Whether the renderer turns @p node or one of its ancestors toward the camera,
/// which a pose that leaves billboarding out cannot follow.
bool Billboarded(const wem::NodeTree& tree, u32 node);

} // namespace whiteout::flakes::edit

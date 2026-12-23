#pragma once

// ============================================================================
// What the Nodes workspace shows, per document (`EditSession::View`).
// ============================================================================

#include "edit/index_selection.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

/// How much of the rig the mesh is allowed to hide
/// (EDIT_MODE_READABILITY_DESIGN.md §2). Three modes over two draws: `Occlude`
/// is the depth buffer's plain answer, `Always` is the old x-ray, and `Ghost`
/// is both — solid in front, faint behind.
enum class SkeletonDepth : u8 { Occlude, Ghost, Always };

/// How much of a node the rig draws when it is not what the user is working on
/// (EDIT_MODE_READABILITY_DESIGN.md §3). `Focused` reduces a REST node and
/// nothing else — a collider to its pivot, a camera to its body, a light to its
/// symbol — so eight lights stop being eight circles across the viewport
/// permanently. `All` is the debugging view, where everything is drawn whole.
enum class NodeDetail : u8 { Focused, All };

/// Which part of a selected camera is picked, where it aims at a target
/// (`CameraConvention::aimsAtTarget`): the camera, the point it looks at, or the
/// two together. A click in the view picks one and Ctrl adds the other, as 3ds
/// Max selects a camera and its target; the picked part wears the selection's
/// colour and is what Move moves.
enum class CameraPart : u8 { Body, Target, Both };

/// What a ghost pose is drawn as (EDIT_MODE_ANIMATION_NEXT_PLAN.md P5): the
/// bone links, the mesh's outline (`edit/ghost_outline.h`), or the two.
enum class GhostStyle : u8 { Bones, Outline, Both };

/// The most ghost poses drawn either way.
inline constexpr u8 kMaxGhostPoses = 4;
/// The spacings the bar and the wheel offer: at the keys, then every 1, 2 and
/// 5 of the timeline's steps. `kMaxGhostEvery` bounds one set by hand.
inline constexpr u8 kGhostEveryChoices[] = {0, 1, 2, 5};
inline constexpr u8 kMaxGhostEvery = 60;

/// What the Nodes workspace shows, per document. Host view state rather than
/// document content, kept here because it is per tab exactly as the buffer is.
struct NodeViewOptions {
    bool showBones = true;
    bool showHelpers = true;
    bool showAttachments = true;
    bool showLights = true;
    bool showCameras = true;
    bool showEmitters = true;
    bool showEvents = true;
    bool showCollision = true;
    bool showLabels = false;
    /// Nodes draws an `ExplicitBind` rig's `authoritativePose` beside its rest
    /// (EDIT_MODE_DESIGN §14.1): an `.m3` skins from a bind the rest chain is
    /// not, 2.2 units off on Marine.
    bool showBind = false;
    /// Bones drawn as shaded solids rather than lines: each body's faces and
    /// its joint filled, with their edges over them (EDIT_MODE_RIGGING_DESIGN.md
    /// §9). Every other kind keeps its gizmo. On unless the user turns it off.
    bool solidBones = true;
    /// The Workshop's Bones row: its tools that act on nodes draw the rig.
    bool workshopBones = true;
    /// What the scene's depth buffer is allowed to do to the rig
    /// (EDIT_MODE_READABILITY_DESIGN.md §2).
    ///
    /// The bodies are drawn IN the scene, so a rig inside the mesh it drives is
    /// hidden by it — which is the point, and occasionally the problem. This
    /// used to be one boolean with only the two ends of it: everything
    /// occluded, or everything over the model. `Ghost` is the middle and the
    /// default, because "where is that bone really" and "where is that bone at
    /// all" are both questions, and drawing the hidden half faintly answers
    /// both at once.
    SkeletonDepth depth = SkeletonDepth::Ghost;
    f32 markerScale = 1.0f;
    /// How many hops from the selection still count as beside it
    /// (EDIT_MODE_READABILITY_DESIGN.md §4). Clamped to `kMaxHierarchyRadius`
    /// by its setter and again by `ComputeEmphasis`, so a value set by hand
    /// cannot walk a whole rig. One by default: a parent and the children.
    u8 hierarchyRadius = 1;
    /// How much of a Rest node is drawn (§3). `Focused` by default: the normal
    /// editing view prefers clarity to completeness, and `All` is one menu row
    /// away for the times it does not.
    NodeDetail detail = NodeDetail::Focused;
    /// Whether the rest of the rig recedes from the selection at all (§4). Off
    /// reports every Rest node as Near, which is the picture that existed
    /// before emphasis did — one weight, everything legible, nothing implied
    /// about what the user is working on.
    bool dimUnrelated = true;
    /// Focus mode: a Rest node is not drawn and not pickable (§4, R§9). Held
    /// rather than latched, because the cost of this one is getting back out.
    ///
    /// It keys off the SELECTION only, never the pointer, and an empty
    /// selection isolates nothing — otherwise holding the key with nothing
    /// chosen would hide the rig, and there would be nothing left to hover to
    /// bring it back.
    bool isolateFocus = false;
    /// The Animations workspace's posing aids (EDIT_MODE_READABILITY_DESIGN.md
    /// §10.2, §10.4, §10.5), which `Animate ▸` sets. The trail, the pips and
    /// the ring are on: they are drawn only for what the user is working on,
    /// so on is quiet. Ghost poses are a count each way, 0 to 4, and 0: two
    /// more copies of a limb are an aid to reach for, not a default. They
    /// stand at the selection's keys, or every `ghostEvery` steps of the
    /// timeline (a frame, or the snap step) when that is not 0.
    bool motionTrail = true;
    u8 ghostPoses = 0;
    u8 ghostEvery = 0;
    GhostStyle ghostStyle = GhostStyle::Bones;
    bool channelPips = true;
    bool keyedRing = true;
    /// The nodes the view hides and the ones it freezes
    /// (EDIT_MODE_WHEEL_PLAN.md §3.1, §3.2). Hidden is not drawn and not
    /// pickable; frozen is drawn grey and not pickable. View state, like every
    /// other field here: not journalled, not saved, not exported — and per tab,
    /// because a model that saved "hidden" would export a rig the game cannot
    /// see.
    ///
    /// `IndexSelection` for its sorted `Contains`, `Remap` and `Prune`, which
    /// is all either needs; `Primary()` is meaningless for both and is never
    /// read. They follow a renumbering where the selection does
    /// (`EditSession::FollowNodeIndices`).
    IndexSelection hidden;
    IndexSelection frozen;
    /// The nodes drawn see-through, as 3ds Max's See-Through: a bone's body as
    /// its outline, unfilled, and every line fainter, so what stands behind
    /// shows (EDIT_MODE_NODE_GROUPS_DESIGN.md). Still pickable. View state like
    /// the two above.
    IndexSelection seeThrough;
    /// The picked part of the selected cameras. View state like the two above,
    /// and one for the whole selection: a model has a camera or two.
    CameraPart cameraPart = CameraPart::Body;
};

/// The hidden, frozen and see-through sets through a renumbering, and cut to
/// @p count nodes: what the session does to them where it does to a selection.
inline void RemapNodeSets(NodeViewOptions& view, const std::vector<u32>& remap) {
    view.hidden.Remap(remap);
    view.frozen.Remap(remap);
    view.seeThrough.Remap(remap);
}
inline void PruneNodeSets(NodeViewOptions& view, u32 count) {
    view.hidden.Prune(count);
    view.frozen.Prune(count);
    view.seeThrough.Prune(count);
}

} // namespace whiteout::flakes::edit

#pragma once

// ============================================================================
// The edits the editor makes, and their inverses: set a node's rest transform,
// set the values that are not its transform, add a node, remove some, and link
// some to a new parent.
//
// Device-free and UI-free — it takes a `wem::NodeTree` (a removal or a link, the
// model around it) and returns the before and after values of everything it
// touched.
// That is what the journal stores (EDIT_MODE_DESIGN.md §3) and what the gates
// aim at (§15, G1).
//
// Two rules live here and nowhere else:
//
//  * §9.2 — a stored bind pose moves BY DELTA, per what its `PoseSchema` row
//    says it is. Never `conformPoses()`, which recomputes from the rest chain
//    and would replace a shipped `.m3` `IREF`'s shear with a shear-free
//    approximation of it. On a Warcraft III tree the rows are model-space
//    rests that follow their node; the bind frame (`BPOS`) is the one a turn
//    writes outright (`TurnRests`), since its pivot rig holds no rest turn.
//
//  * §9.3 — on a `PivotRelative` tree the exporter reads `Node::pivot`, not
//    `Node::local`, so a move re-derives the pivots of the whole moved subtree
//    from the composed chain. Writing only `local` would move the markers and
//    not the model.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/tree.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// The pose row holding the bind frames the model's own FaceFX actor was
/// fitted at (EDIT_MODE_BIND_ORIENTATION_PLAN.md P8): Model space, a `Trs`,
/// never written to a file. Every rest edit here is a re-bind and leaves it,
/// so the fit sees the bone moved under the actor; Make Rest moves it with the
/// mesh (`wem::Rebind` turns every row), so the fit sees nothing.
inline constexpr const char* kFaceFxFitRow = "faceFxFit";

/// Everything about one node that a rest edit can change. Enough to restore it
/// exactly, and small enough that a drag over a hundred bones is a few KB.
struct NodeRestState {
    u32 node = wem::kInvalidNode;
    Vector3f pivot{0, 0, 0};
    wem::Transform local;
    std::vector<wem::Transform> poses;
    std::vector<Matrix44f> poseMatrices;
    /// A collision node's sphere centre. MDX writes it in MODEL space, so it is
    /// the one payload value that has to ride a move the way the pivot does —
    /// left behind, the marker moves and the sphere the game selects by stays.
    std::optional<Vector3f> sphereCentre;
    /// A camera's target, the other MODEL-space payload point. A move leaves it
    /// where it is; it is here so that dragging the target, alone or with its
    /// camera, is the one step a move is.
    std::optional<Vector3f> cameraTarget;
};

/// The nodes one edit touched, before and after. `before` and `after` name the
/// same nodes in the same order, so undo and redo are one function each.
struct NodeRestEdit {
    std::vector<NodeRestState> before;
    std::vector<NodeRestState> after;
    /// Only bones' and helpers' pose rows changed: a bind frame, which no
    /// renderer reads, so the actor is not rebuilt for it (`DrawsNothing`).
    bool drawsNothing = false;
    /// A keyed transform track that moved with its node's rest
    /// (`FollowRestChannels`), its values either side.
    struct FollowedTrack {
        u32 clip = 0;
        u32 container = 0;
        u32 track = 0;
        std::vector<u8> before;
        std::vector<u8> after;
    };
    std::vector<FollowedTrack> followed;

    bool empty() const {
        return before.empty();
    }
};

/// Channel follow (EDIT_MODE_SC2_PROFILE_PLAN.md S3.3, EDIT_MODE_DESIGN §14.1
/// b): on an `ExplicitBind` rig a transform channel holds the whole local, so a
/// rest moved without its keys leaves every clip where it was. Each node
/// @p edit moved takes the same move on every key of its translation, rotation
/// and scale tracks: the step added, the turn applied in the parent's space,
/// the scale multiplied. The tracks' values go into @p edit, one undo step with
/// the rest. A pivot rig's channel is an offset from the rest, which follows it
/// already: nothing.
void FollowRestChannels(wem::Document& document, u32 model, NodeRestEdit& edit);

/// @p node's state as it stands.
NodeRestState CaptureNodeRest(const wem::NodeTree& tree, u32 node);

/// Every node in the subtrees of @p roots, once each, ascending.
///
/// What an edit to @p roots touches, and therefore what a drag snapshots before
/// its first write so the whole drag undoes as one step.
std::vector<u32> NodesTouchedBy(const wem::NodeTree& tree, const std::vector<u32>& roots);

/// @ref CaptureNodeRest over a set.
std::vector<NodeRestState> CaptureNodeRests(const wem::NodeTree& tree,
                                            const std::vector<u32>& nodes);

/// Write @p states back. The inverse of any edit, in either direction.
void RestoreNodeRest(wem::NodeTree& tree, const std::vector<NodeRestState>& states);

/// The effective parent transform `worldBind` composes @p node's local onto —
/// the parent's world with this node's `DontInherit*` bits already applied, and
/// the identity for a root or a `ModelSpace` node.
///
/// Public because the gizmo needs it to turn a world-space drag back into a
/// local, and because getting it wrong is invisible until a model uses an
/// inherit flag.
wem::Transform EffectiveParentBind(const wem::NodeTree& tree, u32 node);

/// Set @p node's rest `local` and move its subtree with it.
///
/// Returns an empty edit when nothing changed, so a drag that ended where it
/// started journals nothing.
NodeRestEdit SetNodeLocal(wem::NodeTree& tree, u32 node, const wem::Transform& local);

/// The same for several nodes at once — one journal entry for one drag.
///
/// @p nodes and @p locals are parallel. Nodes are applied in tree order and a
/// node whose ancestor is also in the list is skipped by the caller, not here:
/// this one applies exactly what it is given.
NodeRestEdit SetNodeLocals(wem::NodeTree& tree, const std::vector<u32>& nodes,
                           const std::vector<wem::Transform>& locals);

// ---- Rigging (EDIT_MODE_RIGGING_DESIGN.md §1) ---------------------------------

/// What a Rigging move places, taken at the press: the nodes moved, and every
/// child of one that is not moved itself, which keeps where it stands. Each
/// with its world bind then. Both ascending.
struct RigMove {
    std::vector<u32> moved;
    std::vector<Matrix44f> movedWorld;
    std::vector<u32> kept;
    std::vector<Matrix44f> keptWorld;

    bool empty() const {
        return moved.empty();
    }
};

/// @p nodes as a Rigging move takes them. Every one moves, a node under
/// another selected one included: each moves by the drag alone.
RigMove BeginRigMove(const wem::NodeTree& tree, std::span<const u32> nodes);

/// Each moved node's world bind set to @p targets (parallel to `moved`), and
/// each kept child put back where it stood, its local re-solved under its
/// parent's new place, with §9.2's poses and §9.3's pivots carried as every
/// rest edit carries them. Replayed from the press every frame.
NodeRestEdit ApplyRigMove(wem::NodeTree& tree, const RigMove& move, std::span<const Matrix44f> targets);

/// The same, every moved node by one world @p delta (row convention).
NodeRestEdit ApplyRigMove(wem::NodeTree& tree, const RigMove& move, const Matrix44f& delta);

// ---- Turns (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO4) ---------------------------

/// What turning a rest does. Rotate carries the subtree; Orient — Rotate with
/// Rigging on — turns the joint's own axes, and its children stay. On a leaf
/// the two are one.
enum class TurnMode : u8 { Rotate, Orient };

/// Turn the rests of @p roots by @p delta, a model-space rotation about the
/// gesture's anchor (row convention, the anchor's translation included).
///
/// A pivot rig holds no rest turn in `local`: its turns are its bind frames
/// (`NodeTree::bindFrame`). Rotate moves every pivot under @p roots by @p delta
/// and turns each frame by it, solving the locals again with their rotation
/// the identity; Orient turns each root's frame by @p delta's rotation about
/// its own pivot and changes nothing else. Every other pose row follows its
/// node as a move's does. An explicit bind, or a tree with no bind frame row,
/// gets an empty edit: that arm is StarCraft II's channel follow
/// (EDIT_MODE_SC2_PROFILE_DESIGN.md, phase S3).
NodeRestEdit TurnRests(wem::NodeTree& tree, const std::vector<u32>& roots, const Matrix44f& delta,
                       TurnMode mode);

/// Where @p node stands and how it is turned, as its marker is drawn and the
/// Local gizmo reads its axes (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO5): its
/// rest, or @p posed (the node's frame in a pose), with a pivot rig's bind
/// turn applied first, since neither holds it there. Only the turn: a bind
/// frame's uniform scale sizes no marker. A camera is drawn by its target and
/// takes none.
Matrix44f NodeFrame(const wem::NodeTree& tree, u32 node, const Matrix44f* posed = nullptr);

/// Whether the game aims @p node: a bone or helper named as one it looks with
/// (`wem::IsWarcraftLookAtBoneName`), which points its bind +X at the target.
bool AimsAlongX(const wem::Node& node);

/// Whether turning @p node in @p mode turns its own frame alone: an Orient, or
/// a Rotate of a leaf. What @ref OrientRefusal rules on.
bool TurnsOwnFrame(const wem::NodeTree& tree, u32 node, TurnMode mode);

/// Whether Nodes scales rests under @p profile: StarCraft II and Heroes keep a
/// bone's scale in its bind (`IREF`), unevenly as often as not, and size their
/// hit tests and bodies by it. A pivot rig's rest holds none.
bool ScalesRests(wem::ProfileId profile, const wem::NodeTree& tree);

/// Whether a turn of @p node's own frame may be made under @p profile, and the
/// note an allowed one carries (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO4):
///  - a billboarded node is turned to the camera by the game: refused;
///  - a camera turns toward its target: refused;
///  - a bone or a helper under Classic keeps its frame only in an HD file, so it
///    is refused unless @p document carries one, and noted when it does (the
///    user's Q4);
///  - a carrier's turn is written as its keys in every profile: allowed;
///  - a bone the game aims (`wem::IsWarcraftLookAtBoneName`) looks along the
///    frame's +X in the game: said, as `aim`, wherever the turn is kept.
/// All null when it is allowed and has nothing to say.
struct OrientVerdict {
    const char* refused = nullptr;
    const char* note = nullptr;
    const char* aim = nullptr;
};
OrientVerdict OrientRefusal(const wem::Document& document, wem::ProfileId profile, const wem::NodeTree& tree,
                            u32 node);

/// Re-derive `Node::pivot` from the composed rest chain. What makes `toMdx`
/// write what the overlay drew (§9.3).
///
/// A no-op on an `ExplicitBind` tree, whose `pivot` is zero by construction.
void ConformPivots(wem::NodeTree& tree);

/// The same over @p nodes only. An edit conforms exactly the nodes it moved:
/// a pivot is the node's composed rest translation and therefore depends only
/// on its ancestors, so nodes outside the moved subtree cannot have changed —
/// and restricting the write is what keeps the journal's undo complete.
void ConformPivots(wem::NodeTree& tree, const std::vector<u32>& nodes);

// ---- Properties -------------------------------------------------------------

/// A node's own values, minus its place in the hierarchy and minus its rest
/// transform: what the inspector's forms write and a gizmo never touches.
///
/// Kept apart from `NodeRestState` on purpose. A drag captures one rest state
/// per moved node per gesture, and folding a name and a payload variant into it
/// would copy a string and a `NativeBag` a hundred times over to record nothing.
struct NodeProps {
    std::string name;
    wem::NodeFlags flags = wem::NodeFlags::None;
    bool uniformScaleOnly = false;
    wem::NodePayload payload;
    /// StarCraft II's records on the node beside its payload
    /// (EDIT_MODE_SC2_PROFILE_PLAN.md S7.1): its billboards and its shadow box.
    std::vector<wem::Sc2Billboard> billboards;
    std::optional<wem::native::M3ShadowBox> shadowBox;
};

/// One property write, and what it did to the rest chain.
///
/// `rest` is there because the inherit and `ModelSpace` bits are properties that
/// move the model: they change what `EffectiveParentBind` composes, so the
/// node's world bind moves without a single `local` changing — and with it the
/// pivot a `.mdx` exporter actually writes (§9.3).
struct NodePropsEdit {
    u32 node = wem::kInvalidNode;
    NodeProps before, after;
    NodeRestEdit rest;

    bool empty() const {
        return node == wem::kInvalidNode;
    }
};

/// @p node's properties as they stand.
NodeProps CaptureNodeProps(const wem::NodeTree& tree, u32 node);

/// Write @p props back — the inverse of a property edit, in either direction.
void RestoreNodeProps(wem::NodeTree& tree, u32 node, const NodeProps& props);

/// Set @p node's properties, carrying §9.2's pose delta and §9.3's pivot
/// re-derive for whatever the flags moved. Empty when every field already
/// agreed, so re-typing a value journals nothing.
NodePropsEdit SetNodeProps(wem::NodeTree& tree, u32 node, NodeProps props);

/// `SetNodeProps` for a change that must NOT move the node: its `local` is
/// re-solved against the parent the new flags leave it with, so its world bind
/// — and therefore its pivot, and every descendant — stays where it was.
///
/// For a bit that says something about what the node CONTAINS rather than where
/// it is. `ModelSpace` is one: on a Warcraft III `PRE2` it is the space the
/// particles live in, and the game's hierarchy never reads it to place the
/// emitter, while WEM reads it as "detached from the parent". Written through
/// `SetNodeProps` it would move the pivot the exporter writes, and ticking a
/// particle-space box would relocate the emitter in the saved file.
NodePropsEdit SetNodePropsInPlace(wem::NodeTree& tree, u32 node, NodeProps props);

/// Set @p shape — @p node's collider — to @p kind. A sphere's centre is a
/// MODEL-space point no other kind reads (an imported box carries none, so it
/// sits at the model origin), so a collider that becomes a sphere gets its
/// centre on its node, where the shape was drawn.
void SetCollisionKind(const wem::NodeTree& tree, u32 node, wem::CollisionShapeDesc& shape,
                      wem::CollisionShapeKind kind);

// ---- Creation ---------------------------------------------------------------

/// A node appended to the tree.
///
/// `NodeTree::add` appends, so "parents precede children" — the tree's one order
/// invariant — holds for free as long as the parent already exists. The inverse
/// is "drop the last node": an index that did not exist a moment ago cannot be
/// referenced, so no row of the WEM design's §10.6 referencer table has to be
/// walked and no remap is needed. That is true only while the added node IS the
/// last one, which the journal guarantees by undoing in order.
struct NodeAddEdit {
    u32 node = wem::kInvalidNode;
    wem::Node value;

    bool empty() const {
        return node == wem::kInvalidNode;
    }
};

/// Append @p node, seed the bind poses a new Bone needs and conform its pivot.
///
/// Empty when `node.parent` is neither the root marker nor an index that
/// already exists — either would break the order invariant, and a tree that
/// cannot be evaluated is worse than a node that was not created.
NodeAddEdit AddNode(wem::NodeTree& tree, wem::Node node);

// ---- Naming -----------------------------------------------------------------
//
// One place, because Create and Copy both need it and a model with two nodes of
// one name is a model whose attachments and exports pick the wrong one.

/// The longest node name that survives an export. The `.mdx` writer copies
/// `min(80, size)` bytes into an 80-byte field and reserves no NUL
/// (EDIT_MODE_WHEEL_PLAN.md C2), so the 80th byte would leave the field with no
/// terminator — and two names that differ only past here are one name in the
/// file, whatever the editor shows.
inline constexpr usize kMaxNodeNameBytes = 79;

/// Whether any node of @p tree already answers to @p name.
bool NodeNameTaken(const wem::NodeTree& tree, std::string_view name);

/// The game's attachment points, the most asked-for first: Warcraft III's, or
/// under StarCraft II and Heroes the `Ref_` names of the game's own table
/// (`GameNames`, EDIT_MODE_SC2_PROFILE_PLAN.md S7.7). The game finds one by
/// NAME, so a new or copied attachment takes the first nothing claims rather
/// than a numbered name nothing reads.
std::span<const char* const> AttachmentPointNames(wem::ProfileId profile);

/// The first name of @p stem's family that no node of @p tree answers to.
///
/// @p stem's trailing digits are the counter: "Bone01" grows to "Bone02", and a
/// stem with none starts at "<stem>01".
///
/// **Capped at 79 bytes**, trimming the stem rather than the counter: the `.mdx`
/// writer copies `min(80, size)` bytes into an 80-byte field with no reserved
/// NUL (EDIT_MODE_WHEEL_PLAN.md C2), so an 80-byte name has no terminator and
/// two nodes that look distinct in the editor collide in the file.
std::string UniqueNodeName(const wem::NodeTree& tree, std::string_view stem);

// ---- Copying ----------------------------------------------------------------

/// Which model-space plane a copy is mirrored across — the plane whose NORMAL
/// is this axis. WEM's own enum, so the editor and the skin mirror cannot
/// disagree about what "Y" means.
using MirrorAxis = wem::skinning::MirrorAxis;

/// A copy's sub-track, and where it was appended: the clip, and the container
/// its source's sub-track is in.
struct CopiedTrack {
    u32 clip = wem::kInvalidIndex;
    u32 container = 0;
    wem::SubTrack track;
};

/// A copy's event, and the clip it was appended to.
struct CopiedEvent {
    u32 clip = wem::kInvalidIndex;
    wem::ClipEvent event;
};

/// Some nodes copied and appended (EDIT_MODE_WHEEL_PLAN.md §4.6), with their
/// animation (W6).
///
/// `NodeAddEdit`'s invariant, over N nodes at once: an append renumbers
/// nothing, so the inverse is "erase the last N" and no §10.6 referencer has to
/// be walked. Valid only while the copies are still last, which the journal
/// guarantees by stepping in order.
///
/// The animation is recorded the same way, as what was APPENDED: channels to
/// the model's table, each sub-track to the end of its container, each event to
/// the end of its clip. Undo trims every list back and redo appends again, in
/// order. It is not an `AnimEdit`, whose diff reads container 0 alone: a copy
/// has to land in whichever container its source's keys are in.
struct NodeCopyEdit {
    u32 first = wem::kInvalidNode;
    std::vector<wem::Node> nodes; ///< In the order they were appended.
    std::vector<wem::AnimChannel> channels;
    std::vector<CopiedTrack> tracks;
    std::vector<CopiedEvent> events;

    bool empty() const {
        return nodes.empty();
    }
    /// Whether it wrote outside the tree, which the tree-only overloads of
    /// `Undo` and `Redo` then refuse to half-step.
    bool Animated() const {
        return !channels.empty() || !events.empty();
    }
};

/// Copy exactly @p nodes — not their subtrees — and append the copies, in
/// ascending source order, so they keep the order the sources had (§4.1). The
/// mirrored locals are solved parents first all the same: an `.mdx` import
/// numbers bones ahead of the helpers they hang from.
///
/// A copy whose source's parent was also copied hangs off THAT copy; one whose
/// parent was not copied keeps the original parent. That is what makes a
/// mirrored arm chain come out as a right arm under the same chest.
///
/// With @p mirror given, each copy is reflected across the model-space plane
/// whose normal is that axis. The reflection is done on the TRS components and
/// never through a matrix: a mirror has negative determinant and `FromMatrix`
/// of one is not the mirrored node but the nearest proper rotation to it (C1).
/// Across axis *k*: `translation[k]` is negated, the rotation keeps `w` and its
/// own component *k* and negates the other two, and the scale is untouched.
/// Model-space payload values — a collision sphere's centre, a collision box's
/// corners, a camera's target — ride the mirror; sizes about the node do not.
///
/// The copies carry no skin weights: nothing is bound to a bone that did not
/// exist.
///
/// Empty when @p nodes names nothing that exists.
NodeCopyEdit CopyNodes(wem::NodeTree& tree, const std::vector<u32>& nodes,
                       std::optional<MirrorAxis> mirror, wem::ProfileId profile = wem::ProfileId::Generic);

/// The same on model @p model of @p document, and the copies ANIMATED
/// (EDIT_MODE_WHEEL_PLAN.md W6): every channel that targets a copied node is
/// cloned under a new id, its sub-tracks go into every clip and container its
/// source's are in, and an event at a copied node fires at the copy too.
///
/// Mirrored, the keys go through the reflection with the node. What that means
/// depends on what a channel holds (`RigConvention`):
///
/// - **PivotRelative** (MDX, `.m2`): a transform channel is an OFFSET from the
///   rest, applied about the pivot. The reflection of that motion is the
///   reflected offset about the reflected pivot, whatever the parent is, so each
///   key goes through `MirroredTransform`'s rule and nothing else.
/// - **ExplicitBind** (`.m3`, D3): a channel is the whole local. A copy under a
///   copy is under a reflected frame and takes the same rule; a copy left under
///   a parent that was NOT copied also takes the fixed correction its rest local
///   was solved with, `parent⁻¹ ∘ mirror(parent)`.
///
/// A Hermite derivative is carried by the linear part alone; a Bezier control
/// value, a rotation's squad points and the channel's `initValue` go the way a
/// value does. Both maps are isometries of the quaternion, so a rotation track
/// that was in one hemisphere stays in one. Every other channel is copied as
/// it is. An attachment's copy is named for `document.defaultProfile`'s game.
NodeCopyEdit CopyNodes(wem::Document& document, u32 model, const std::vector<u32>& nodes,
                       std::optional<MirrorAxis> mirror);

/// @p transform reflected across the plane whose normal is axis @p axis, on the
/// TRS components (C1). Public because the gate aims at it directly.
wem::Transform MirroredTransform(const wem::Transform& transform, MirrorAxis axis);

/// What a local of @p from lands on @p onto as, past the reflection, on an
/// `ExplicitBind` rig: the fixed frame `parent(onto)⁻¹ ∘ mirror(parent(from))`,
/// so the mirrored local is `Compose(frame, MirroredTransform(local))`. A pivot
/// rig's channel is an offset about the pivot and needs none: nullopt
/// (EDIT_MODE_SC2_PROFILE_PLAN.md S3.3).
std::optional<wem::Transform> MirrorKeyFrame(const wem::NodeTree& tree, u32 from, u32 onto, MirrorAxis axis);

/// The kinds the Create tab offers for @p profile: what the profile carries,
/// minus the generic emitter kinds wherever the game runs a system of its own.
/// A generic emitter is a name and a node, so made by hand it is an emitter of
/// nothing; a Warcraft III PopcornFX emitter is `Wc3CornEmitter`.
bool CreatableNodeKind(wem::ProfileId profile, wem::NodeKind kind);

// ---- Removal ----------------------------------------------------------------

/// Everything a removal can rewrite in one model: the nodes and every §10.6
/// referencer that names one by index.
///
/// Captured whole rather than inverted. A removal renumbers every node after
/// the first it takes, and a deleted bone's skin weights MERGE into its
/// parent's; neither has an inverse short of the values it overwrote.
struct NodeGraphState {
    std::vector<wem::Node> nodes;
    std::vector<wem::geom::SkinBinding> skins;          ///< Per mesh.
    std::vector<std::vector<wem::MeshSection>> sections; ///< Per mesh: `rigidNode`, the gate.
    std::vector<u32> channelNodes;                      ///< Per channel: `target.node`.
    std::vector<u32> channelSubs;                       ///< Per channel: `target.sub`, a physics record.
    /// Per `Document::clips` entry, its events' `node`; empty for a clip that
    /// drives another model.
    std::vector<std::vector<u32>> eventNodes;
    /// Likewise, its winds' and blasts' `centreNode`.
    std::vector<std::vector<u32>> blastNodes;
    /// The pose stages, which name nodes and go when one of theirs does; kept
    /// with the rest of the referencers.
    bool stagesKept = false;
    std::vector<wem::PoseStage> stages;
    /// The physics, whose bodies and colliders ride nodes and go with them.
    wem::PhysicsSet physics;
    /// The saved poses (EDIT_MODE_ANIMATION_NEXT_PLAN.md P3), renumbered too.
    std::vector<wem::SavedPose> poses;
};

/// Some nodes taken out of one model.
struct NodeRemoveEdit {
    std::vector<u32> removed; ///< Old indices, ascending.
    std::vector<u32> remap;   ///< Old index -> new, or `kInvalidNode` for a removed one.
    /// Skin influences that named a removed bone: moved up to its nearest
    /// surviving ancestor, or dropped where the whole chain went.
    u32 reassigned = 0;
    NodeGraphState before, after;

    bool empty() const {
        return removed.empty();
    }
};

/// Remove @p nodes from `document.models[model]`, through WEM's own two-phase
/// removal (`RemoveNode`, then `CompactNodes` over the §10.6 table).
///
/// - A removed node's children go to its parent and keep their world bind:
///   each local is re-solved against the parent it is left with, inherit bits
///   and `ModelSpace` included — which `RemoveNode`'s own recompose is not.
/// - A removed bone's skin weights go to its nearest surviving ancestor and
///   merge with what that one already had; with no ancestor left they drop.
/// - A channel that animated a removed node is invalidated, not dropped (WEM's
///   rule: an id is never reused).
///
/// Empty when nothing named exists.
NodeRemoveEdit RemoveNodes(wem::Document& document, u32 model, const std::vector<u32>& nodes);

// ---- Linking ----------------------------------------------------------------

/// Whether @p parent can take every one of @p nodes as a child: the root
/// (`kInvalidNode`), or an existing node that is none of them and under none of
/// them. Either of those would close a loop — walking up from @p parent reaches
/// a node that now hangs off @p parent.
bool CanLinkTo(const wem::NodeTree& tree, const std::vector<u32>& nodes, u32 parent);

/// Some nodes given a new parent, or unlinked to the root.
struct NodeLinkEdit {
    std::vector<u32> nodes;          ///< Old indices, ascending: the ones relinked.
    u32 parent = wem::kInvalidNode;  ///< Old index of the new parent; none is the root.
    /// Old index -> new, or empty when no node moved in the list. A node linked
    /// under one that comes after it breaks "parents precede children"
    /// (tree.h), so its subtree moves to the end, and everything that names a
    /// node by index is renumbered with it.
    std::vector<u32> remap;
    /// The node list, before and after; the rest of the graph only when
    /// `remap` renumbered it.
    NodeGraphState before, after;

    bool empty() const {
        return nodes.empty();
    }
};

/// Give each of @p nodes the parent @p parent, or none. Every node keeps its
/// world bind: its `local` is re-solved against the parent it is left with,
/// inherit bits and `ModelSpace` included, and its subtree rides along.
///
/// Empty when @p parent is refused (`CanLinkTo`) or every node already hangs
/// off it.
NodeLinkEdit LinkNodes(wem::Document& document, u32 model, const std::vector<u32>& nodes,
                       u32 parent);

// ---- Gestures ---------------------------------------------------------------
//
// A slider held down writes the tree on every frame it is held, and has to
// journal exactly once. Both halves of that are already here — the write is
// `SetNodeLocals`, the record is a before/after pair — so what is missing is
// only the pairing, which is what these two do: they take the state captured
// before the first write and read the state after the last one. The gizmo does
// the same by hand (§8); the inspector's fields do it through these.

/// Pair @p before with what @p tree holds now. Empty when the gesture put
/// everything back, so a drag that returned to its start journals nothing.
///
/// Every field is compared: an Orient writes a bind frame alone, which no
/// function of `pivot` and `local` recovers.
NodeRestEdit MakeRestEdit(std::vector<NodeRestState> before, const wem::NodeTree& tree);

/// The same for a payload gesture. No rest fallout: a payload is the one thing
/// on a node that cannot move it.
NodePropsEdit MakePropsEdit(const wem::NodeTree& tree, u32 node, NodeProps before);

// ---- Stepping ---------------------------------------------------------------
//
// Each kind's own undo and redo. The journal holds them as an `EditStep`
// (edit_step.h), which dispatches here; these are named `Undo` / `Redo` rather
// than overloading `UndoEdit`, so a kind with no overload of its own can never
// convert to an `EditStep` and call the dispatcher back.

/// The edits that live in the tree alone.
void Undo(wem::NodeTree& tree, const NodeRestEdit& edit);
void Redo(wem::NodeTree& tree, const NodeRestEdit& edit);
void Undo(wem::NodeTree& tree, const NodePropsEdit& edit);
void Redo(wem::NodeTree& tree, const NodePropsEdit& edit);
void Undo(wem::NodeTree& tree, const NodeAddEdit& edit);
void Redo(wem::NodeTree& tree, const NodeAddEdit& edit);
/// A copy that carried animation is left alone here, for the reason a removal
/// has no tree overload at all.
void Undo(wem::NodeTree& tree, const NodeCopyEdit& edit);
void Redo(wem::NodeTree& tree, const NodeCopyEdit& edit);

/// Every kind, on the model it was made on. A removal or a link also rewrites
/// the meshes, channels and clips around the tree, so those two have no tree
/// overload: half-restored is worse than left alone.
void Undo(wem::Document& document, const NodeRestEdit& edit, u32 model);
void Redo(wem::Document& document, const NodeRestEdit& edit, u32 model);
void Undo(wem::Document& document, const NodePropsEdit& edit, u32 model);
void Redo(wem::Document& document, const NodePropsEdit& edit, u32 model);
void Undo(wem::Document& document, const NodeAddEdit& edit, u32 model);
void Redo(wem::Document& document, const NodeAddEdit& edit, u32 model);
void Undo(wem::Document& document, const NodeCopyEdit& edit, u32 model);
void Redo(wem::Document& document, const NodeCopyEdit& edit, u32 model);
void Undo(wem::Document& document, const NodeRemoveEdit& edit, u32 model);
void Redo(wem::Document& document, const NodeRemoveEdit& edit, u32 model);
void Undo(wem::Document& document, const NodeLinkEdit& edit, u32 model);
void Redo(wem::Document& document, const NodeLinkEdit& edit, u32 model);

} // namespace whiteout::flakes::edit

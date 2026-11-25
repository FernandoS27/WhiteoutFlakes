#pragma once

// ============================================================================
// The Animations workspace's reading and editing of a model's clips
// (EDIT_MODE_ANIMATIONS_DESIGN.md §1, §6, §7): which clips the timeline lists,
// what a clip holds, and where a node's transform keys are.
//
// Device-free and UI-free, as node_edits.h is: everything here takes the
// `wem::Document`, which is the truth the actor is a cached view of (§1.3).
// ============================================================================

#include "edit/anim_channels.h"
#include "edit/anim_curves.h"
#include "edit/anim_keys.h"
#include "edit/anim_sample.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/document.h>

#include <compare>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

// ---- Time -------------------------------------------------------------------

/// @p seconds as the whole millisecond `toMdx` writes (§1.2), rounded and
/// never below zero, and a clip's duration so (`wem/anim/track_read.h`).
using wem::ClipMs;
using wem::Milliseconds;

// ---- Clips --------------------------------------------------------------------

/// A global loop: an auto-play clip on a clock of its own, what Warcraft III
/// calls a global sequence (§1.1).
using wem::IsGlobalLoop;

/// The clips of @p model the way the timeline's combo and the dialog list them
/// (§6.1, §7.2): its animations in document order, then its global loops.
struct TimelineClips {
    std::vector<u32> animations;
    std::vector<u32> globalLoops;

    bool empty() const {
        return animations.empty() && globalLoops.empty();
    }
    /// Both, in the order listed.
    std::vector<u32> all() const {
        std::vector<u32> clips = animations;
        clips.insert(clips.end(), globalLoops.begin(), globalLoops.end());
        return clips;
    }
};
TimelineClips ListTimelineClips(const wem::Document& document, u32 model);

/// Whether @p clip names one of @p model's clips.
bool IsModelClip(const wem::Document& document, u32 model, u32 clip);

/// The clip that plays as the renderer's sequence @p sequence, through the
/// export's own map (`MdxExportMap::clipSequence`); `kInvalidIndex` for none.
u32 ClipOfSequence(std::span<const u32> clipSequence, i32 sequence);

// ---- Transform keys -------------------------------------------------------------

/// The bit of @p channel's target, or 0 for a channel that is not a node's
/// translation, rotation or scale.
u8 TrsBit(const wem::AnimChannel& channel);

/// The sub-track driving @p channelId in @p clip, or null. Every container is
/// read; a Warcraft III clip has exactly one (§1.1).
using wem::FindSubTrack;

/// How many transform keys @p clip holds inside `[0, duration]` — its own keys,
/// not the bracket keys it carries of its neighbours' (§1.5).
u32 TrsKeyCount(const wem::Document& document, u32 model, u32 clip);

/// One node's share of a column: which of its channels key that time.
struct ColumnHolder {
    u32 node = wem::kInvalidNode;
    u8 kinds = 0;
};

/// One mark on the track bar (§6.3): every key of the counted channels at one
/// millisecond.
struct TrackColumn {
    u32 ms = 0;
    u8 kinds = 0; ///< The union of `holders`' kinds.
    std::vector<ColumnHolder> holders;
};

/// The track bar's columns: the keys inside `[0, duration]` of @p clip that the
/// channels of @p nodes the @p filter lets through hold, ascending by time.
std::vector<TrackColumn> BuildTrackColumns(const wem::Document& document, u32 model, u32 clip,
                                           std::span<const u32> nodes, u8 filter);

/// One track on the bar when its subject is not the selected nodes
/// (EDIT_MODE_TVANIM_DESIGN.md §6.3): the track, and the lane it draws in, a
/// `kTrs` bit. A layer's texture animation is three of them, which is the
/// bar's own shape.
struct TrackLane {
    wem::TrackTarget target;
    u8 kind = 0;
};
/// The same columns over @p lanes. A column has no holders: there is no node
/// to name. Named apart from the node forms, here and below, so that a `{}`
/// for the nodes stays unambiguous.
std::vector<TrackColumn> BuildLaneColumns(const wem::Document& document, u32 model, u32 clip,
                                          std::span<const TrackLane> lanes, u8 filter);

// The overlay's two marks (EDIT_MODE_READABILITY_DESIGN.md §10.5) are folded
// from the columns above rather than read off the channel table again. That is
// not thrift: the pips, the ring and the track bar then cannot disagree about
// what moves in this clip, because there is one answer and three readers of it.

/// Which of T, R and S each node index below @p nodes is keyed on ANYWHERE in
/// @p columns — the channel pips. A node with a channel the clip never keys
/// reads as still here, which is the question the pips are asked.
std::vector<u8> TrsChannelMasks(std::span<const TrackColumn> columns, u32 nodes);

/// Which nodes hold a key at exactly @p ms — the keyed ring. 1 or 0 per node
/// index, so the marker draw can ask by index and not search.
std::vector<u8> KeyedAt(std::span<const TrackColumn> columns, u32 nodes, u32 ms);

/// A selected node's channel whose keys live in a global loop that is not the
/// timeline's clip (§6.3), which is why it turns with an empty track bar.
struct GlobalLoopNote {
    u32 node = wem::kInvalidNode;
    u8 kind = 0;
    u32 loop = wem::kInvalidIndex;
};
std::vector<GlobalLoopNote> GlobalLoopNotes(const wem::Document& document, u32 model, u32 clip,
                                            std::span<const u32> nodes, u8 filter);
/// The same over @p lanes; a note's node is `kInvalidNode`.
std::vector<GlobalLoopNote> LaneLoopNotes(const wem::Document& document, u32 model, u32 clip,
                                          std::span<const TrackLane> lanes, u8 filter);

// ---- The journal's entries (§8.1) -------------------------------------------------

/// A gesture's "before": the clips it may touch, and how long the channel table
/// was — captured on the press, before the first write (§5.4).
struct AnimCapture {
    std::vector<u32> clips;
    std::vector<wem::Clip> before;
    u32 channels = 0;
};
AnimCapture CaptureClips(const wem::Document& document, u32 model, std::vector<u32> clips);

/// One container an edit changed: its channel order before and after, and only
/// the sub-tracks that differ. Undoing rebuilds the list in the old order,
/// taking the unchanged sub-tracks from where they are.
struct ContainerChange {
    u32 container = 0;
    std::vector<u32> orderBefore;
    std::vector<u32> orderAfter;
    std::vector<wem::SubTrack> before;
    std::vector<wem::SubTrack> after;
};

/// One clip an edit changed: each container that differs, and the clip's own
/// fields whole, containers left out, when any of them changed.
struct ClipChange {
    u32 clip = wem::kInvalidIndex;
    std::vector<ContainerChange> containers;
    std::optional<wem::Clip> fieldsBefore;
    std::optional<wem::Clip> fieldsAfter;
};

/// A key a move or copy took from one time to another, which the key selection
/// follows (§6.4).
struct KeyMove {
    u32 channel = 0;
    u32 fromMs = 0;
    u32 toMs = 0;
};

/// Every key edit, in one shape (§8.1): these sub-tracks were this and are now
/// that; these clip fields were this and are now that; these channels were
/// appended. A drag, a key move, an erase, Set Key, a controller change, a
/// duration change, and the detach that rides along with the first of them.
struct AnimEdit {
    std::vector<ClipChange> clips;
    /// Channels the edit appended to the table: dropped on undo, which frees
    /// their ids, and re-appended with the same ids on redo.
    std::vector<wem::AnimChannel> appended;
    std::vector<KeyMove> moved;

    bool empty() const {
        return clips.empty() && appended.empty();
    }
};

/// Pairs @p capture with what the document holds now. Nothing is recorded for a
/// clip that ended where it began.
AnimEdit DiffClips(const wem::Document& document, u32 model, const AnimCapture& capture);
void Undo(wem::Document& document, const AnimEdit& edit, u32 model);
void Redo(wem::Document& document, const AnimEdit& edit, u32 model);

/// A clip appended (§7.3, §7.4). Undone by dropping the last clip, as Nodes'
/// `NodeAddEdit` drops the last node. A refused add carries no clip.
struct ClipAddEdit {
    wem::Clip clip;
    bool empty() const {
        return clip.model == wem::kInvalidIndex;
    }
};
void Undo(wem::Document& document, const ClipAddEdit& edit, u32 model);
void Redo(wem::Document& document, const ClipAddEdit& edit, u32 model);

/// A clip removed (§7.6): the clip, where it was, and the referencer rows the
/// removal rewrote — `AnimSet::byTag`, the only clip referencer WEM has.
struct ClipRemoveEdit {
    u32 index = wem::kInvalidIndex;
    wem::Clip clip;
    std::vector<wem::AnimSet> setsBefore;
    std::vector<wem::AnimSet> setsAfter;
    /// The model's saved test poses on either side: each names its base as a
    /// clip index, so a removal renumbers them and a pose whose clip went falls
    /// back to rest (EDIT_MODE_SKIN_DESIGN.md §11.5, C12). Captured whole, as
    /// the sets are, because the list is short and a field-by-field diff of it
    /// would be more code than the list.
    /// One list per model of the document: the clips are the document's, so a
    /// removal renumbers every model's poses past it, not only the edited one's.
    std::vector<std::vector<wem::TestPose>> posesBefore;
    std::vector<std::vector<wem::TestPose>> posesAfter;
    bool empty() const {
        return index == wem::kInvalidIndex;
    }
};
void Undo(wem::Document& document, const ClipRemoveEdit& edit, u32 model);
void Redo(wem::Document& document, const ClipRemoveEdit& edit, u32 model);

// ---- The first edit takes an animation off the MDX timeline (§1.5) ----------------

/// Whether @p clip still sits on the window it was imported with.
bool OnImportedTimeline(const wem::Clip& clip);

/// Detach @p clip, if it still has a window: every sub-track with a key inside
/// `[0, duration]` gets one at each edge it does not key, holding what the
/// renderer shows there — its wrap from the last key round to the first, split
/// exactly for a Hermite or Bezier stream — and the keys outside go, bracket
/// keys included; a sub-track with no key inside goes whole; and the window is
/// erased from the native bag. Writes the document; the caller's `AnimEdit`
/// journals it with the edit it rides along with. Global loops are never
/// detached.
void Detach(wem::Document& document, u32 model, u32 clip);

// ---- Clips (§7) ---------------------------------------------------------------------

struct NewClip {
    std::string name;
    f32 duration = 1.0f; ///< Seconds; written as a whole millisecond.
    bool globalLoop = false;
    bool looping = true;
};

/// A new clip for @p model, appended: one opaque container at priority 0 (the
/// shape every Warcraft III clip has), no window and no keys (§7.3).
ClipAddEdit AddClip(wem::Document& document, u32 model, const NewClip& spec);

/// A copy of @p clip named @p name, appended (§7.4): its sub-tracks, events and
/// native values except the window, taken off the timeline exactly as a detach
/// takes them. Refused for a global loop, whose channels would then run on a
/// second clock.
ClipAddEdit DuplicateClip(wem::Document& document, u32 model, u32 clip, const std::string& name);

/// @p clip removed (§7.6). The channels it keyed stay in the table.
ClipRemoveEdit RemoveClip(wem::Document& document, u32 model, u32 clip);

AnimEdit SetClipName(wem::Document& document, u32 model, u32 clip, const std::string& name);
AnimEdit SetClipLooping(wem::Document& document, u32 model, u32 clip, bool looping);
AnimEdit SetClipMoveSpeed(wem::Document& document, u32 model, u32 clip, f32 speed);
AnimEdit SetClipRarity(wem::Document& document, u32 model, u32 clip, f32 rarity);

/// StarCraft II's sequence fields beside rarity and move speed
/// (EDIT_MODE_SC2_PROFILE_PLAN.md S6.4), as the `.m3` export writes them.
struct Sc2SequenceFields {
    /// SEQS 0x2: started with the model, held through a state change, timed
    /// off the world clock (`ClipFlags` AutoPlay, Persistent, WorldClocked).
    bool alwaysGlobal = false;
    bool globalInPreviewer = false; ///< SEQS 0x8.
    u32 blendMs = 100;              ///< SEQS `blendTime`.
    u32 replayStart = 1;
    u32 replayEnd = 1;
};
Sc2SequenceFields Sc2FieldsOf(const wem::Clip& clip);
AnimEdit SetClipSc2Fields(wem::Document& document, u32 model, u32 clip, const Sc2SequenceFields& fields);

/// What a new duration does to the keys (§7.5).
enum class DurationMode : u8 {
    Extend,  ///< They keep their times.
    Stretch, ///< Every time scales with the length.
    Repeat,  ///< The clip plays again past its old end, as often as the new one holds.
};

/// A new duration for @p clip (§7.5), every sub-track and event of it along.
/// Stretch: every time scales by new length ÷ old, rounded to the millisecond,
/// and keys of one sub-track that land on one millisecond merge, the earlier
/// kept. Repeat, to a longer duration: the keys and events of `[0, old]` again
/// from each multiple of the old length, the last pass cut at the new end by
/// the exact split; a pass that ends on the value the next starts on shares
/// that key with it, and otherwise the next starts a millisecond on. Extend,
/// and Repeat to a shorter duration: keys keep their times; a shorter duration
/// first keys the new end with the curve's value there, by the exact split,
/// and then erases what lies past it. Detaches an animation first.
/// With @p trim off, and Extend, only the duration changes: keys past the new
/// end stay, and never play (MCP_NEXT_PLAN.md 7.8).
AnimEdit SetClipDuration(wem::Document& document, u32 model, u32 clip, f32 seconds, DurationMode mode,
                         bool trim = true);
inline AnimEdit SetClipDuration(wem::Document& document, u32 model, u32 clip, f32 seconds, bool stretch,
                                bool trim = true) {
    return SetClipDuration(document, model, clip, seconds, stretch ? DurationMode::Stretch : DurationMode::Extend,
                           trim);
}

/// The keys of @p clip after its end, as validate counts them: a key past the
/// duration by more than a tenth of a millisecond.
u32 KeysPastEnd(const wem::Clip& clip);

/// @p clip and @p with exchange places (7.6): each slot keeps its name, and
/// takes the other's keys, events, length and settings. What names a clip by
/// index (an animation set's tag, a test pose) or by name (a bake's *Comes
/// from*) stays with the slot. Empty for one clip, a clip of another model, or
/// a global loop paired with an animation.
AnimEdit SwapClips(wem::Document& document, u32 model, u32 clip, u32 with);

/// The model's clips put in a new order (§7.10): what the Sequences window
/// lists, and so what every export writes — the `.mdx` and `.mdl` SEQS and
/// global sequences, the `.m3` SEQS, the `.m2`, glTF and FBX animations. A
/// permutation of `Document::clips`, undone by its inverse: each clip keeps
/// its keys, and what names a clip by index (an animation set's tag, a test
/// pose) follows it.
struct ClipOrderEdit {
    /// Old index -> new, over every clip of the document.
    std::vector<u32> remap;
    bool empty() const {
        return remap.empty();
    }
};
void Undo(wem::Document& document, const ClipOrderEdit& edit, u32 model);
void Redo(wem::Document& document, const ClipOrderEdit& edit, u32 model);

/// @p order names each of @p model's clips once, first to last: its
/// animations fill again the places the animations hold among the document's
/// clips, in the order @p order gives them, and its global loops the loops'
/// places. Other models' clips keep theirs. Empty when @p order is not the
/// model's clips, or keeps their order.
ClipOrderEdit ReorderClips(wem::Document& document, u32 model, std::span<const u32> order);

/// @p list with @p moving taken out and put back as one run, in @p list's
/// order, where `list[at]` was (`at == list.size()`: at the end) — a drop
/// between two rows.
std::vector<u32> MovedOrder(std::span<const u32> list, std::span<const u32> moving, usize at);
/// @p list with each of @p moving one place up (@p step −1) or down (+1),
/// past the row beside it that is not moving; a run already at that end
/// stays.
std::vector<u32> NudgedOrder(std::span<const u32> list, std::span<const u32> moving, i32 step);

/// What `SetClipDuration` would erase or merge, asked before it does (§7.5).
struct DurationEffect {
    u32 erased = 0;
    u32 merged = 0;
};
DurationEffect PreviewDuration(const wem::Document& document, u32 model, u32 clip, f32 seconds,
                               DurationMode mode, bool trim = true);
inline DurationEffect PreviewDuration(const wem::Document& document, u32 model, u32 clip, f32 seconds,
                                      bool stretch, bool trim = true) {
    return PreviewDuration(document, model, clip, seconds, stretch ? DurationMode::Stretch : DurationMode::Extend,
                           trim);
}

/// @p clip played backwards: every key and event at `duration − t`, each
/// curve the same shape mirrored, and a held value holding over the mirror of
/// the span it held. The key selection follows the keys. Detaches an animation
/// first; a global loop is reversed in place.
AnimEdit ReverseClip(wem::Document& document, u32 model, u32 clip);

/// Whether another of @p model's clips is called @p name (§7.5): allowed, and
/// worth a warning.
bool ClipNameTaken(const wem::Document& document, u32 model, u32 clip, const std::string& name);

// ---- Keys (§5) ---------------------------------------------------------------------

/// The channel animating @p node's transform @p kind (a `kTrs*` bit), or null:
/// `FindChannel` on the node's transform target.
const wem::AnimChannel* TrsChannel(const wem::Model& model, u32 node, u8 kind);

/// @p node's transform @p kind as a track target.
wem::TrackTarget TrsTarget(u32 node, u8 kind);

/// Why a key cannot be written (§5.7). Asked before a drag starts: a gizmo that
/// grabs and then refuses is worse than one that never grabs.
enum class KeyRefusal : u8 {
    None,
    NoAnimation,  ///< The timeline shows no clip.
    OnGlobalLoop, ///< The channel's keys live in a global loop that is not the timeline's.
    OnAnimations, ///< The timeline shows a global loop, and the animations key the channel.
    Camera,       ///< A camera turns toward its target: it can only be moved.
};
struct KeyGate {
    KeyRefusal refusal = KeyRefusal::None;
    /// For `OnGlobalLoop`, the loop the channel runs on.
    u32 loop = wem::kInvalidIndex;
    bool ok() const {
        return refusal == KeyRefusal::None;
    }
};
/// One clock per channel (§1.4): whether @p node's @p kind may be keyed in
/// @p clip. The camera refusal is a transform rule, and lives here.
KeyGate CanKey(const wem::Document& document, u32 model, u32 clip, u32 node, u8 kind);

/// One clock per track, for any track (CURVE §11.2): whether @p target may be
/// keyed in @p clip.
KeyGate CanKeyTrack(const wem::Document& document, u32 model, u32 clip, const wem::TrackTarget& target);

/// The nodes a drag keys: @p selected, with every node whose ancestor is also
/// selected dropped — it already moves with that ancestor (§5.3,
/// EDIT_MODE_DESIGN.md §8.4).
std::vector<u32> DragRoots(const wem::NodeTree& tree, std::span<const u32> selected);

enum class KeyTool : u8 { Move, Rotate, Scale };
/// The channel @p tool writes, and nothing else (§5.1).
u8 KindOf(KeyTool tool);

/// §5.1: the value @p tool keys for a node posed as @p at, given the gizmo's
/// world @p delta (document space, row vectors) — or, for Scale, the
/// @p factors along the node's own axes. Move: `t + d · A_t⁻¹`. Rotate: `R · R̃`
/// with `R̃ = A_r · D · A_r⁻¹`, the nearest rotation when the parent's scale
/// makes that no rotation. Scale: `s ∘ k`.
std::vector<u8> SolveKey(const NodeSolveFrame& at, KeyTool tool, const Matrix44f& delta,
                         const Vector3f& factors);

/// §5.3: @p value keyed for @p node's @p kind at @p ms of @p clip —
/// `WriteTrackKey` on the node's transform target.
void WriteKey(wem::Document& document, u32 model, u32 clip, u32 node, u8 kind, u32 ms,
              std::span<const u8> value, std::span<const u8> before, bool onCurve = false, u32 container = 0);

/// §5.3 for any track (CURVE §11.2): @p value keyed for @p target, of value
/// @p type, at @p ms of @p clip.
///
/// The clip detaches first (§1.5). The channel is made when the track has none,
/// with CURVE §6.3's controller, and the sub-track when the clip keys it
/// nowhere, with the channel's. A key already at @p ms is replaced — a Hermite
/// vector keeps its tangents, a Bezier one's handles move with it, a rotation's
/// squad points are re-derived (§3.5) — and a new one is inserted smooth, or,
/// with @p onCurve, by the exact split, which leaves the curve as it was
/// (§5.6). A first key away from 0 brings a key at 0 holding @p before, what the
/// track showed before the edit; the end is not keyed. The hold keys of CURVE
/// §7.2 follow (`HoldOtherAnimations`); a caller that journals the write
/// captures `ClipsForTrack` first.
/// A channel @p clip keys nowhere yet goes into @p container (the timeline's
/// layer, S6.3), container 0 when it names none.
void WriteTrackKey(wem::Document& document, u32 model, u32 clip, const wem::TrackTarget& target,
                   wem::geom::AttrType type, u32 ms, std::span<const u8> value, std::span<const u8> before,
                   bool onCurve = false, u32 container = 0);

/// The clips an edit of @p target in @p clip may write: @p clip, and every
/// other animation of the model when the track's two rests differ, since its
/// first or last key there keys them all (CURVE §7.2). What a gesture captures
/// on its press.
std::vector<u32> ClipsForTrack(const wem::Document& document, u32 model, u32 clip, const wem::TrackTarget& target,
                               wem::geom::AttrType type);

/// CURVE §7.2: an edit made in one animation never changes what another shows.
/// @p wasKeyed is whether any clip keyed @p channel before the edit. When that
/// changed, and the track's two rests differ, every animation other than
/// @p clip that does not key the channel gets one key at 0 holding the rest it
/// showed before, detaching it. A global loop never needs one: a global track
/// plays through every animation on its own clock. None is exempt, by not
/// calling this. The hold keys take @p interp, or the channel's controller
/// where a clip still keys it — one key plays throughout whatever it says, and
/// the channel's keeps the track from reading Mixed.
void HoldOtherAnimations(wem::Document& document, u32 model, u32 clip, u32 channel, bool wasKeyed,
                         std::optional<wem::Interpolation> interp = std::nullopt);
/// The same after an edit of several: none of @p clips takes a hold key.
void HoldOtherAnimations(wem::Document& document, u32 model, std::span<const u32> clips, u32 channel, bool wasKeyed,
                         std::optional<wem::Interpolation> interp = std::nullopt);

/// Set Key (§5.6): every @p nodes' channel the @p filter lets through and
/// `CanKey` allows, keyed at @p ms with the value it shows in @p pose, which
/// leaves the picture as it is. One entry.
AnimEdit SetKeys(wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes, u8 filter,
                 u32 ms, const NodePose& pose);

/// A drag's state on the press (§5.4): what it restores on Esc and pairs with
/// on release, and the detached base every frame of it writes on top of.
struct KeyDrag {
    AnimCapture before;
    wem::Clip base;
    u32 clip = wem::kInvalidIndex;
};
/// Without @p detach the clip is left on its timeline: a drag of events alone,
/// which have no curve to hold at its edges.
KeyDrag BeginKeyDrag(wem::Document& document, u32 model, u32 clip, bool detach = true);
/// Back to the drag's base, so each frame writes its keys on the press's state
/// rather than on the last frame's.
void ResetKeyDrag(wem::Document& document, u32 model, const KeyDrag& drag);
/// Esc, or a drag that moved nothing: the document as it was before the press.
void CancelKeyDrag(wem::Document& document, u32 model, const KeyDrag& drag);

// ---- Blend ± ms (EDIT_MODE_AUTO_IK_DESIGN.md §7) ---------------------------------
//
// A drag fades across the keys already there either side of the playhead, so
// an edit to a baked clip does not play back as a one-frame twitch. The key at
// the playhead is written as ever; the window's own keys take the drag scaled
// by a cosine, 1 at the playhead and 0 at the window's edges, and nothing
// outside the window is touched.

/// Blend over the whole animation (EDIT_MODE_ANIMATION_NEXT_PLAN.md P4): a
/// half-width past any clip, where every key takes the drag whole.
inline constexpr u32 kBlendWhole = 0xFFFFFFFFu;

/// The weight a key @p ms away takes from a drag at @p centreMs: `½(1 + cos(π
/// |ms − centre| / halfMs))`, and 0 at and past the edges; 1 everywhere for
/// `kBlendWhole`.
f32 BlendWeight(u32 ms, u32 centreMs, u32 halfMs);

/// A gizmo delta taken by @p weight: its turn slerped from none, its step
/// scaled; Scale's @p factors lerped from 1.
Matrix44f WeighDelta(const Matrix44f& delta, f32 weight);
Vector3f WeighFactors(const Vector3f& factors, f32 weight);

/// One of the window's keys, read on the press: its time, the node's frame
/// there, and the value it held.
struct BlendKey {
    u32 ms = 0;
    NodeSolveFrame frame;
    std::vector<u8> before;
};

/// @p node's @p kind keys strictly inside @p centreMs ± @p halfMs, the centre
/// left out, each with the node's frame at its time. What an FK drag fades
/// across.
std::vector<BlendKey> BlendKeysOf(const wem::Document& document, u32 model, u32 clip, u32 node, u8 kind,
                                  u32 centreMs, u32 halfMs);

/// One frame of an FK drag's fade: each of @p keys written with @p delta (and
/// @p factors) weighed by its distance from @p centreMs.
void WriteBlendKeys(wem::Document& document, u32 model, u32 clip, u32 node, KeyTool tool,
                    std::span<const BlendKey> keys, u32 centreMs, u32 halfMs, const Matrix44f& delta,
                    const Vector3f& factors);

// ---- A trail's keys (EDIT_MODE_READABILITY_DESIGN.md §10.3) ---------------------
//
// A dot on a motion trail is a key, and dragging it moves that key's VALUE at
// that key's time — Max's Trajectories. No new edit and no new journal shape:
// it is the key drag above with the time taken from the dot rather than from
// the playhead, which is the whole of what these two add.

/// One frame of a dot's drag: @p node's translation keyed at @p ms to where
/// @p delta (document space, row vectors) takes the node as it stood at @p ms
/// on the press. Written over @p drag's base, like every frame of a key drag,
/// so frames replace each other rather than adding up.
void DragTrailKey(wem::Document& document, u32 model, const KeyDrag& drag, u32 node, u32 ms,
                  const Matrix44f& delta);

/// The release: the whole gesture as one entry — or, when @p delta moves
/// nothing, the document put back as it was on the press and an empty entry.
/// Decided on the value and not on the diff, because the first write detaches
/// a Warcraft III clip (§1.5) and a dot dragged away and back would otherwise
/// still leave an entry that undoes to the same picture.
AnimEdit EndTrailDrag(wem::Document& document, u32 model, const KeyDrag& drag,
                      const Matrix44f& delta);

// ---- The key selection (§6.4) -------------------------------------------------------

/// The keys at the times in @p columnMs that the track bar counts: those of
/// @p nodes' transform channels that @p filter lets through (§6.3), in @p clip.
std::vector<KeyRef> KeysAt(const wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes,
                           u8 filter, std::span<const u32> columnMs);
/// The same over @p lanes.
std::vector<KeyRef> LaneKeysAt(const wem::Document& document, u32 model, u32 clip, std::span<const TrackLane> lanes,
                               u8 filter, std::span<const u32> columnMs);

/// Whether @p clip holds @p key.
bool HasKey(const wem::Document& document, u32 clip, const KeyRef& key);

/// @p keys less the ones the track bar no longer shows: gone from @p clip —
/// an undo removed them — or on a channel that @p nodes and @p filter no longer
/// count (§6.4).
void PruneKeys(const wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes, u8 filter,
               std::vector<KeyRef>& keys);
/// The same over @p lanes.
void PruneLaneKeys(const wem::Document& document, u32 model, u32 clip, std::span<const TrackLane> lanes, u8 filter,
                   std::vector<KeyRef>& keys);

/// @p keys taken through @p moves, all at once, so a key moved onto another's
/// old time is not moved twice: forward from each move's old time to its new
/// one, or back.
void FollowMoves(std::vector<KeyRef>& keys, std::span<const KeyMove> moves, bool forward);

/// The moves @p keys make by @p offsetMs.
std::vector<KeyMove> MovesOf(std::span<const KeyRef> keys, i32 offsetMs);

// ---- Moving, copying and erasing keys (§6.5, §6.6) ------------------------------------

/// @p keys of @p clip moved by @p offsetMs — or, with @p copy, copied there —
/// with no journal entry: a key drag's write for one frame, on the base
/// `ResetKeyDrag` restores. A key that lands on one of its channel's keys that
/// is not moving replaces it, and keys stay ordered by time. Tangents follow
/// §3.5: kept, re-derived for a rotation's squad points and for TCB. The
/// offset is the caller's to clamp (`timeline::MoveOffsetMs`).
void ShiftKeys(wem::Document& document, u32 model, u32 clip, std::span<const KeyRef> keys, i32 offsetMs,
               bool copy);

/// The times at which that shift would replace a key it does not carry: the
/// columns drawn with the red outline (§6.5).
std::vector<u32> OverwrittenMs(const wem::Document& document, u32 clip, std::span<const KeyRef> keys,
                               i32 offsetMs, bool copy);

/// The shift as one entry: the clip detached first, and the moves recorded for
/// the selection to follow.
AnimEdit MoveKeys(wem::Document& document, u32 model, u32 clip, std::span<const KeyRef> keys, i32 offsetMs,
                  bool copy);

/// @p keys erased as one entry (§6.6). A sub-track left with no keys goes; its
/// channel stays in the table.
AnimEdit EraseKeys(wem::Document& document, u32 model, u32 clip, std::span<const KeyRef> keys);

/// What `ClearTracks` would erase, asked before it does: the clips' own keys
/// of the tracks, an event counting as one, and how many clips hold any.
struct ClearEffect {
    u32 keys = 0;
    u32 clips = 0;
};
ClearEffect PreviewClearTracks(const wem::Document& document, u32 model, std::span<const u32> clips,
                               std::span<const wem::TrackTarget> targets);

/// Every key each of @p targets has in each of @p clips erased, as one entry
/// (CURVE §5.6): the sub-track goes, the channel stays, and an events track
/// loses its events. A global loop is a clip like any other here. An animation
/// left out goes on showing what it did (CURVE §7.2); given every clip of the
/// model, none is left out and the track plays its rest, which is None's
/// result (CURVE §6.2) for the transforms that cannot pick None.
AnimEdit ClearTracks(wem::Document& document, u32 model, std::span<const u32> clips,
                     std::span<const wem::TrackTarget> targets);

// ---- Controllers and Key Properties (§3.6, §6.7) --------------------------------------

/// Channel @p channel's controller set to @p to in every clip that keys it
/// (§1.4), as one entry: every animation it touches detaches first, and a
/// global loop converts in place. None removes the channel's sub-track from
/// every clip, global loops included (CURVE §6.2). Empty where
/// `ControllerAllowed` refuses, and where no clip keys the channel — which is
/// `AnimateTrack`'s case.
AnimEdit SetController(wem::Document& document, u32 model, u32 channel, Controller to);

/// What None would remove (CURVE §6.2), for its confirmation.
struct NoneEffect {
    u32 keys = 0;
    u32 clips = 0;
};
NoneEffect PreviewNone(const wem::Document& document, u32 model, u32 channel);

/// Leaving None (CURVE §6.2): @p target, of value @p type, animated with
/// controller @p to — its channel made if it has none, and @p clip keyed at 0
/// with the track's rest — as one entry, the hold keys of §7.2 riding along.
/// Empty where `ControllerAllowed` refuses @p to, for None, and where the track
/// is keyed somewhere already (`SetController` is that case).
AnimEdit AnimateTrack(wem::Document& document, u32 model, u32 clip, const wem::TrackTarget& target,
                      wem::geom::AttrType type, Controller to);

// ---- A default value, in many animations (CURVE §7.3) -----------------------------------
//
// One value held through each of a set of animations: every one, or those
// named alike. How a visibility is set up before it is keyed by hand: hidden
// everywhere, then shown in every "Alternate".

/// @p model's animations whose name contains @p token, case ignored, and every
/// one for an empty token. Never a global loop.
std::vector<u32> AnimationsNamed(const wem::Document& document, u32 model, std::string_view token);

/// Whether @p clip's own keys of @p channel hold more than one value: it
/// animates the track, where one value however often keyed is only a default.
bool ChangesIn(const wem::Document& document, u32 clip, u32 channel);

/// What `SetTrackDefault` would do, asked before it does.
struct DefaultEffect {
    u32 set = 0;      ///< Animations that take the value on one of the tracks.
    u32 animated = 0; ///< Animations that animate one (`ChangesIn`), kept or replaced.
    u32 keys = 0;     ///< The keys of those, which a replace removes.
};
DefaultEffect PreviewTrackDefault(const wem::Document& document, u32 model, std::span<const u32> clips,
                                  std::span<const wem::TrackTarget> targets, bool replace);

/// Each of @p targets, of value @p type, holding @p value through each of
/// @p clips: one key at 0 in place of what the clip keyed of it. An animation
/// that animates a track (`ChangesIn`) keeps its keys unless @p replace. A
/// track's channel is made when it has none, each clip written detaches, and
/// the animations left out go on showing what they did (§7.2). One entry.
/// A track on a global loop's clock is passed over, as is a global loop among
/// @p clips.
AnimEdit SetTrackDefault(wem::Document& document, u32 model, std::span<const u32> clips,
                         std::span<const wem::TrackTarget> targets, wem::geom::AttrType type,
                         std::span<const u8> value, bool replace = false);

/// One key as Key Properties shows it.
struct KeyView {
    wem::geom::AttrType type = wem::geom::AttrType::F32;
    Controller controller = Controller::Linear;
    std::vector<u8> value;
    /// The tangents (Hermite) or controls (Bezier), when the key has its own.
    std::vector<u8> in;
    std::vector<u8> out;
    Vector3f tcb{};
    /// Where the key is among the clip's own keys of its channel.
    u32 index = 0;
    u32 count = 0;
};
std::optional<KeyView> ReadKey(const wem::Document& document, u32 model, u32 clip, const KeyRef& key);

/// The times of @p channel's own keys in @p clip, inside `[0, duration]`,
/// ascending: what Key Properties' ◂ and ▸ walk.
std::vector<u32> KeyTimes(const wem::Document& document, u32 clip, u32 channel);

// A Key Properties field is one entry per gesture (EDIT_MODE §11.2): these
// write with no entry, detaching first, and the caller captures the clip when
// the field is taken and diffs it when it is let go. Each returns whether it
// wrote.

/// The key's value, as a value change goes (§3.5): a Hermite key keeps its
/// derivatives, a Bezier key's handles move with it, a rotation is normalised
/// and its squad points re-derived. A visibility is held to [0, 1], here and
/// by every other write of a key's value: the game reads nothing past either.
bool WriteKeyValue(wem::Document& document, u32 model, u32 clip, const KeyRef& key,
                   std::span<const u8> value);
/// A Hermite or Bezier translation's or scale's own tangents or controls.
bool WriteKeyTangents(wem::Document& document, u32 model, u32 clip, const KeyRef& key,
                      std::span<const u8> in, std::span<const u8> out);
/// A TCB key's tension, continuity and bias, each clamped to [-1, 1]; the
/// tangents follow across the sub-track.
bool WriteKeyTcb(wem::Document& document, u32 model, u32 clip, const KeyRef& key, const Vector3f& tcb);

/// Smooth (§3.5): @p keys' tangents rewritten to the Catmull–Rom ones — a
/// rotation's squad points re-derived — as one entry. TCB's are always so.
AnimEdit SmoothKeys(wem::Document& document, u32 model, u32 clip, std::span<const KeyRef> keys);

// ---- The curve windows' key selection and tools (CURVE §5) ---------------------------------

/// A key as a curve window selects it (CURVE §5.1): the key, and which of its
/// components' dots are selected. A key's time is shared by its components;
/// its value is per component.
struct CurveKeyRef {
    KeyRef key;
    u8 components = 0; ///< Bit c: component c's dot.
    bool operator==(const CurveKeyRef&) const = default;
};

/// The keys @p refs name, once each.
std::vector<KeyRef> KeysOf(std::span<const CurveKeyRef> refs);

/// @p refs taken through @p moves, as `FollowMoves` takes key references; two
/// that land on one key merge their components.
void FollowMoves(std::vector<CurveKeyRef>& refs, std::span<const KeyMove> moves, bool forward);

/// Whether @p clip holds @p ref's key.
bool HasKey(const wem::Document& document, u32 clip, const CurveKeyRef& ref);

/// How many components a value of @p type has on a curve (CURVE §4.2): a
/// rotation's three Euler angles, not its four quaternion numbers.
u32 CurveComponents(wem::geom::AttrType type);

/// Smooth, Flat and Linear (CURVE §5.7) on @p refs' selected components of
/// Hermite and Bezier keys, each as one entry. A rotation has no handles and a
/// TCB key's tangents are its parameters', so both are left alone.
AnimEdit SmoothKeys(wem::Document& document, u32 model, u32 clip, std::span<const CurveKeyRef> refs);
AnimEdit FlattenKeys(wem::Document& document, u32 model, u32 clip, std::span<const CurveKeyRef> refs);
AnimEdit LinearizeKeys(wem::Document& document, u32 model, u32 clip, std::span<const CurveKeyRef> refs);

/// One component's tangents of a Hermite or Bezier key (CURVE §5.4), with no
/// journal entry: a handle drag's write for one frame. In the track's own
/// terms — a Hermite derivative, a Bezier control value. Refused on a rotation
/// and on TCB, whose tangents are derived.
bool WriteKeyComponentTangents(wem::Document& document, u32 model, u32 clip, const KeyRef& key, u32 component,
                               f32 in, f32 out);

/// @p keys' times scaled by @p factor about @p pivotMs (CURVE §5.3), with no
/// journal entry: a Scale Time drag's write for one frame. Rounded to the
/// millisecond and clamped to `[0, duration]`; a key landing on one that is not
/// moving replaces it, and two moving keys landing on one millisecond merge,
/// the earlier kept. Returns the moves, for the selection to follow.
std::vector<KeyMove> ScaleKeyTimes(wem::Document& document, u32 model, u32 clip, std::span<const KeyRef> keys,
                                   i32 pivotMs, f32 factor);

/// @p refs' selected components scaled by @p factor about 0 (CURVE §5.3), with
/// no journal entry: a Scale Values drag's write for one frame. A Hermite key's
/// tangents and a Bezier key's handles scale with it, so the curve scales whole;
/// a rotation scales its Euler angles; an integer rounds and never goes below 0.
void ScaleKeyValues(wem::Document& document, u32 model, u32 clip, std::span<const CurveKeyRef> refs, f32 factor);

/// @p refs' selected components moved by @p deltas, one per ref in the curve's
/// own unit (CURVE §5.3), with no journal entry: a value drag's write for one
/// frame. A key several refs name moves each component by the deltas of the
/// refs that select it, so Normalize can hand one ref per component. A Hermite key keeps its derivatives and a Bezier key's handles move
/// with it, so the curve is carried with the key. A rotation's Euler angles are
/// read as the curve shows them, nearest @p nearDegrees (one per ref; without,
/// `EulerOf`'s), moved in degrees, and stored back normalised, with the squad
/// points of the key and its neighbours re-derived. An integer moves in whole
/// steps and never below 0.
void OffsetKeyValues(wem::Document& document, u32 model, u32 clip, std::span<const CurveKeyRef> refs,
                     std::span<const f32> deltas, std::span<const Vector3f> nearDegrees = {});

// ---- Events (CURVE §4.11) ---------------------------------------------------------------
//
// An event is a time with no value: a `ClipEvent` at a node, which MDX writes as
// its EventObject's KEVT. It is named as a key is, by its owner and its whole
// millisecond; two at one time on one node under one name are one event, as the
// export writes them once. None of these detaches the clip: an event's time is
// the clip's own already, and it has no curve to hold at the edges. `EventRef` is
// in `edit/anim_keys.h`.

/// The times @p node fires in @p clip, in whole milliseconds, ascending, once each.
std::vector<u32> EventTimes(const wem::Document& document, u32 clip, u32 node);

/// Whether @p clip fires @p event.
bool HasEvent(const wem::Document& document, u32 clip, const EventRef& event);

/// One clock per event node, as per channel (§1.4): an EventObject has one
/// global sequence or none, so a node that fires in a global loop fires in no
/// other clip, and one that fires in the animations in no global loop.
KeyGate CanKeyEvents(const wem::Document& document, u32 model, u32 clip, u32 node);

/// An event at @p ms of @p clip for @p node, named for the node as the import
/// names it, as one entry. Empty where `CanKeyEvents` refuses or it fires there.
AnimEdit AddEvent(wem::Document& document, u32 model, u32 clip, u32 node, u32 ms);

/// @p events of @p clip moved by @p offsetMs — or, with @p copy, copied there —
/// with no journal entry: a drag's write for one frame, on the base
/// `ResetKeyDrag` restores. Clamped to `[0, duration]`; one landing on another
/// merges with it. Returns where each ended, for the selection to follow.
std::vector<EventRef> ShiftEvents(wem::Document& document, u32 clip, std::span<const EventRef> events,
                                  i32 offsetMs, bool copy);

/// @p events' times scaled by @p factor about @p pivotMs, rounded and clamped
/// as `ScaleKeyTimes` does keys', with no journal entry. Returns where each
/// ended.
std::vector<EventRef> ScaleEventTimes(wem::Document& document, u32 clip, std::span<const EventRef> events,
                                      i32 pivotMs, f32 factor);

/// @p events taken out of @p clip, with no journal entry.
void RemoveEvents(wem::Document& document, u32 clip, std::span<const EventRef> events);

/// The key bar's time field on events: `ShiftEvents` as one entry.
AnimEdit MoveEvents(wem::Document& document, u32 model, u32 clip, std::span<const EventRef> events,
                    i32 offsetMs);

/// @p events erased, as one entry.
AnimEdit EraseEvents(wem::Document& document, u32 model, u32 clip, std::span<const EventRef> events);

/// What the event form edits of a firing (EDIT_MODE_SC2_PROFILE_PLAN.md S6.5):
/// what the game hands its handler. The transform is carried as read.
struct EventFields {
    std::string name;
    std::string option; ///< An `.m3` key's option string.
    u32 value = 0;
    u32 extra = 0; ///< An `.m3` key's extra parameter.
};
/// @p event's fields: the first firing of its node at its time. None when
/// @p clip has none there. A StarCraft II event object's name and option are
/// its own, which every key of it fires.
std::optional<EventFields> EventFieldsOf(const wem::Document& document, u32 clip, const EventRef& event);
/// @p event's fields set, as one entry.
AnimEdit SetEventFields(wem::Document& document, u32 model, u32 clip, const EventRef& event,
                        const EventFields& fields);
/// @p node's payload where it is a StarCraft II event object
/// (`wem::EventPayload::sc2Event`), else null.
const wem::EventPayload* Sc2EventObject(const wem::Document& document, u32 model, u32 node);

} // namespace whiteout::flakes::edit

#pragma once

// ============================================================================
// The Animations workspace's reading and editing of a model's clips
// (EDIT_MODE_ANIMATIONS_DESIGN.md §1, §6, §7): which clips the timeline lists,
// what a clip holds, and where a node's transform keys are.
//
// Device-free and UI-free, as node_edits.h is: everything here takes the
// `wem::Document`, which is the truth the actor is a cached view of (§1.3).
// ============================================================================

#include "edit/anim_curves.h"
#include "edit/anim_sample.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/document.h>

#include <compare>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

// ---- Time -------------------------------------------------------------------

/// @p seconds as the whole millisecond `toMdx` writes (§1.2): rounded, and
/// never below zero.
u32 Milliseconds(f32 seconds);

/// A clip's duration in whole milliseconds.
u32 ClipMs(const wem::Clip& clip);

// ---- Clips --------------------------------------------------------------------

/// A global loop: an auto-play clip on a clock of its own, what Warcraft III
/// calls a global sequence (§1.1).
bool IsGlobalLoop(const wem::Clip& clip);

/// The clips of @p model the way the timeline's combo and the dialog list them
/// (§6.1, §7.2): its animations in document order, then its global loops.
struct TimelineClips {
    std::vector<u32> animations;
    std::vector<u32> globalLoops;

    bool empty() const {
        return animations.empty() && globalLoops.empty();
    }
};
TimelineClips ListTimelineClips(const wem::Document& document, u32 model);

/// Whether @p clip names one of @p model's clips.
bool IsModelClip(const wem::Document& document, u32 model, u32 clip);

/// The clip that plays as the renderer's sequence @p sequence, through the
/// export's own map (`MdxExportMap::clipSequence`); `kInvalidIndex` for none.
u32 ClipOfSequence(std::span<const u32> clipSequence, i32 sequence);

// ---- Transform keys -------------------------------------------------------------

/// The Animations workspace's T, R and S toggles (§6.3): which of a node's
/// transform channels count. A mask of these bits.
inline constexpr u8 kTrsTranslation = 1u << 0;
inline constexpr u8 kTrsRotation = 1u << 1;
inline constexpr u8 kTrsScale = 1u << 2;
inline constexpr u8 kTrsAll = kTrsTranslation | kTrsRotation | kTrsScale;

/// The bit of @p channel's target, or 0 for a channel that is not a node's
/// translation, rotation or scale.
u8 TrsBit(const wem::AnimChannel& channel);

/// The sub-track driving @p channelId in @p clip, or null. Every container is
/// read; a Warcraft III clip has exactly one (§1.1).
const wem::SubTrack* FindSubTrack(const wem::Clip& clip, u32 channelId);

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

/// A selected node's channel whose keys live in a global loop that is not the
/// timeline's clip (§6.3), which is why it turns with an empty track bar.
struct GlobalLoopNote {
    u32 node = wem::kInvalidNode;
    u8 kind = 0;
    u32 loop = wem::kInvalidIndex;
};
std::vector<GlobalLoopNote> GlobalLoopNotes(const wem::Document& document, u32 model, u32 clip,
                                            std::span<const u32> nodes, u8 filter);

// ---- The journal's entries (§8.1) -------------------------------------------------

/// A gesture's "before": the clips it may touch, and how long the channel table
/// was — captured on the press, before the first write (§5.4).
struct AnimCapture {
    std::vector<u32> clips;
    std::vector<wem::Clip> before;
    u32 channels = 0;
};
AnimCapture CaptureClips(const wem::Document& document, u32 model, std::vector<u32> clips);

/// One clip an edit changed. Container 0's channel order before and after, and
/// only the sub-tracks that differ: undoing rebuilds the list in the old order,
/// taking the unchanged sub-tracks from where they are. The clip's own fields
/// ride along whole, containers left out, when any of them changed.
struct ClipChange {
    u32 clip = wem::kInvalidIndex;
    std::vector<u32> orderBefore;
    std::vector<u32> orderAfter;
    std::vector<wem::SubTrack> before;
    std::vector<wem::SubTrack> after;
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

/// A key as the key selection names it (§6.4): its channel, and its time in
/// whole milliseconds. By time rather than index, because an insert renumbers
/// a sub-track's indices without moving any key's time.
struct KeyRef {
    u32 channel = 0;
    u32 ms = 0;
    bool operator==(const KeyRef&) const = default;
    auto operator<=>(const KeyRef&) const = default;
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

/// A new duration for @p clip (§7.5), every sub-track and event of it along.
/// With @p stretch, every time scales by new length ÷ old, rounded to the
/// millisecond, and keys of one sub-track that land on one millisecond merge,
/// the earlier kept. Without, keys keep their times; a shorter duration first
/// keys the new end with the curve's value there, by the exact split, and then
/// erases what lies past it. Detaches an animation first.
AnimEdit SetClipDuration(wem::Document& document, u32 model, u32 clip, f32 seconds, bool stretch);

/// What `SetClipDuration` would erase or merge, asked before it does (§7.5).
struct DurationEffect {
    u32 erased = 0;
    u32 merged = 0;
};
DurationEffect PreviewDuration(const wem::Document& document, u32 model, u32 clip, f32 seconds,
                               bool stretch);

/// Whether another of @p model's clips is called @p name (§7.5): allowed, and
/// worth a warning.
bool ClipNameTaken(const wem::Document& document, u32 model, u32 clip, const std::string& name);

// ---- Keys (§5) ---------------------------------------------------------------------

/// The channel animating @p node's transform @p kind (a `kTrs*` bit), or null.
const wem::AnimChannel* TrsChannel(const wem::Model& model, u32 node, u8 kind);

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
/// @p clip.
KeyGate CanKey(const wem::Document& document, u32 model, u32 clip, u32 node, u8 kind);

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

/// §5.3: @p value keyed for @p node's @p kind at @p ms of @p clip.
///
/// The clip detaches first (§1.5). The channel is made when the node has none,
/// as Linear (§3.7), and the sub-track when the clip keys it nowhere, with the
/// channel's controller. A key already at @p ms is replaced — a Hermite vector
/// keeps its tangents, a Bezier one's handles move with it, a rotation's squad
/// points are re-derived (§3.5) — and a new one is inserted smooth, or, with
/// @p onCurve, by the exact split, which leaves the curve as it was (§5.6). A
/// first key away from 0 brings a key at 0 holding @p before, what the channel
/// showed before the edit; the end is not keyed.
void WriteKey(wem::Document& document, u32 model, u32 clip, u32 node, u8 kind, u32 ms,
              std::span<const u8> value, std::span<const u8> before, bool onCurve = false);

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
KeyDrag BeginKeyDrag(wem::Document& document, u32 model, u32 clip);
/// Back to the drag's base, so each frame writes its keys on the press's state
/// rather than on the last frame's.
void ResetKeyDrag(wem::Document& document, u32 model, const KeyDrag& drag);
/// Esc, or a drag that moved nothing: the document as it was before the press.
void CancelKeyDrag(wem::Document& document, u32 model, const KeyDrag& drag);

// ---- The key selection (§6.4) -------------------------------------------------------

/// The keys at the times in @p columnMs that the track bar counts: those of
/// @p nodes' transform channels that @p filter lets through (§6.3), in @p clip.
std::vector<KeyRef> KeysAt(const wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes,
                           u8 filter, std::span<const u32> columnMs);

/// Whether @p clip holds @p key.
bool HasKey(const wem::Document& document, u32 clip, const KeyRef& key);

/// @p keys less the ones the track bar no longer shows: gone from @p clip —
/// an undo removed them — or on a channel that @p nodes and @p filter no longer
/// count (§6.4).
void PruneKeys(const wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes, u8 filter,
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

// ---- Controllers and Key Properties (§3.6, §6.7) --------------------------------------

/// Channel @p channel's controller set to @p to in every clip that keys it
/// (§1.4), as one entry: every animation it touches detaches first, and a
/// global loop converts in place. Empty where `ControllerAllowed` refuses.
AnimEdit SetController(wem::Document& document, u32 model, u32 channel, Controller to);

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
/// and its squad points re-derived.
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

} // namespace whiteout::flakes::edit

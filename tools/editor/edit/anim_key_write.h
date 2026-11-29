#pragma once

// The Animations workspace (anim_edits.h): writing a key: the gate, the solve, the drag and its
// fade, and a trail's keys.

#include "edit/anim_entries.h"
#include "edit/anim_sample.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/document.h>

#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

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

} // namespace whiteout::flakes::edit

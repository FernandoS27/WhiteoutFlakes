#pragma once

// The Animations workspace (anim_edits.h): what is done to keys already there: the selection, move
// and erase, controllers, a default in many animations and Key Properties.

#include "edit/anim_clip_read.h"
#include "edit/anim_curves.h"
#include "edit/anim_entries.h"
#include "edit/anim_keys.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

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

/// `SetController` in @p clip alone: its sub-track converted, or for None
/// removed as `ClearTracks` removes it. Empty where `ControllerAllowed` refuses
/// and where @p clip does not key the channel.
AnimEdit SetTrackController(wem::Document& document, u32 model, u32 channel, u32 clip, Controller to);

/// The edit a controller pick on a row showing @p clip makes, as
/// `ShownController` reads the row: `SetTrackController` in @p clip under
/// `ControllerPerAnimation`, `SetController` otherwise.
AnimEdit PickController(wem::Document& document, u32 model, u32 channel, u32 clip, Controller to);

/// What None would remove (CURVE §6.2), for its confirmation: in every clip,
/// or in @p clip alone when one is named.
struct NoneEffect {
    u32 keys = 0;
    u32 clips = 0;
};
NoneEffect PreviewNone(const wem::Document& document, u32 model, u32 channel, u32 clip = wem::kInvalidIndex);

/// Leaving None (CURVE §6.2): @p target, of value @p type, animated with
/// controller @p to — its channel made if it has none, and @p clip keyed at 0
/// with what it shows — as one entry, the hold keys of §7.2 riding along.
/// Empty where `ControllerAllowed` refuses @p to, for None, and where the track
/// is keyed somewhere already (`SetController` is that case); under
/// `ControllerPerAnimation`, only where @p clip keys it.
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

} // namespace whiteout::flakes::edit

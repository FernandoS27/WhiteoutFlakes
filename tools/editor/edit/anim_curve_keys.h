#pragma once

// The Animations workspace (anim_edits.h): the curve windows' key selection and tools.

#include "edit/anim_entries.h"
#include "edit/anim_keys.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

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

} // namespace whiteout::flakes::edit

#pragma once

// ============================================================================
// The curves between keys, as the Animations workspace reshapes them
// (EDIT_MODE_ANIMATIONS_DESIGN.md §3): the controllers, a key decoded out of a
// sub-track's bytes, a span's value the way the renderer plays it, the split
// that inserts a key without changing the curve, squad's inner points, TCB's
// tangents, and what changing a controller does to the keys.
//
// "The way the renderer plays it" is io/mdx_eval_math.h, called rather than
// copied. Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/curve_keys.h>
#include <whiteout/models/wem/document.h>

#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

// ---- Controllers (§3.1) -----------------------------------------------------------

/// The six controllers of §3.1, and what a channel whose clips disagree shows
/// (§1.4). The menu lists them in this order.
enum class Controller : u8 { None, Step, Linear, Hermite, Tcb, Bezier, Mixed };

/// @p track's controller: its interpolation, or TCB when it carries parameters.
Controller ControllerOfTrack(const wem::SubTrack& track);

/// @p channel's controller: the one every clip of @p model that keys it has,
/// `None` when no clip keys it, and `Mixed` when they disagree.
Controller ControllerOf(const wem::Document& document, u32 model, const wem::AnimChannel& channel);

/// Whether a controller is picked per animation (SC2_CURVE_LIFT_DESIGN.md
/// §3.3): under a StarCraft II main profile, whose writer tells only held from
/// interpolated per channel and bakes a smooth track to lines. Warcraft III
/// writes one controller a channel.
bool ControllerPerAnimation(const wem::Document& document);

/// The controller a track row shows for @p channel while @p clip is shown:
/// @p clip's own track's under `ControllerPerAnimation`, None where @p clip
/// does not key the channel; the channel's (`ControllerOf`) otherwise, and
/// where @p clip is none of @p model's.
Controller ShownController(const wem::Document& document, u32 model, const wem::AnimChannel& channel, u32 clip);

/// Where §3.1's table has a dash: None for a transform, which has no static
/// value to fall back to (§3.2), and Bezier for a rotation, which Warcraft III
/// plays exactly as Hermite (§3.4). An integer takes None and Don't Interpolate
/// alone (CURVE §6.1). `Mixed` is never a choice. A track the curve code has no
/// keys for (an `.m3` layer's two-number offset) and a soft body's own track,
/// whose readers draw lines between its values, take no tangents.
bool ControllerAllowed(Controller controller, const wem::AnimChannel& channel);
/// The same for a track by its target and value type, which a track at None
/// has before it has a channel.
bool ControllerAllowed(Controller controller, const wem::TrackTarget& target, wem::geom::AttrType type);

/// The interpolation @p controller stores on a channel of @p valueType: Linear
/// is Slerp on a quaternion, and TCB is Hermite.
wem::Interpolation InterpOf(Controller controller, wem::geom::AttrType valueType);

// ---- Keys ----------------------------------------------------------------------------

// A key decoded, a span's value, the exact split and the tangent rules live in
// the library (`wem/anim/curve_keys.h`), which the physics bake splices with.
using wem::CurveKey;
using wem::DecodeKeys;
using wem::DeriveSquadPoints;
using wem::EncodeKeys;
using wem::FlatTangent;
using wem::SmoothTangents;
using wem::SpanValue;
using wem::SplitSpan;
using wem::SubSpan;
using wem::TcbTangents;

// ---- Rotations as Euler angles (CURVE §4.4) ----------------------------------------

/// A rotation's Euler angles, X Y Z in radians, as Key Properties and the
/// Nodes inspector show them (`Quaternion::to_euler_angles`, YXZ).
Vector3f EulerOf(const Quaternion& q);

/// The exact inverse of `EulerOf`: `Ry(y) · Rx(x) · Rz(z)`. Not
/// `Quaternion::from_euler_angles`, which composes the other way round and so
/// turns a typed angle of a rotation about more than one axis into another
/// rotation altogether.
Quaternion QuatOfEuler(const Vector3f& radians);

/// The Euler triple, in degrees, that names @p q and lies nearest
/// @p previousDegrees (CURVE §4.4): each angle may move by whole turns, and a
/// YXZ rotation has a second triple, `(180° − x, y + 180°, z + 180°)`. What
/// keeps a turn through 360° a climbing line rather than a saw tooth.
Vector3f UnwrapEuler(const Vector3f& previousDegrees, const Quaternion& q);

// ---- Handles (CURVE §5.4) ------------------------------------------------------------

/// Which of a key's two handles: the one driving the span before it, or after.
enum class HandleSide : u8 { In, Out };

/// Where one component's handle is drawn, in value: a Hermite key's tangent is
/// a derivative over the span's own parameter, so its handle sits at
/// `value ± tangent / 3`; a Bezier key's is its control value. In time it sits
/// a third of the way along the span it drives — MDX runs each span's
/// parameter evenly from 0 to 1 — and can only move up and down.
f32 HandleValue(wem::Interpolation interp, HandleSide side, f32 value, f32 tangent);

/// The stored tangent that puts @p side's handle at @p handle: `3(h − p)` out
/// and `3(p − h)` in for Hermite, `h` itself for Bezier.
f32 TangentFromHandle(wem::Interpolation interp, HandleSide side, f32 value, f32 handle);

/// The curve's slope at its key, in value per second, on @p side, whose span
/// is @p spanSeconds long.
f32 HandleSlope(wem::Interpolation interp, HandleSide side, f32 value, f32 tangent, f32 spanSeconds);

/// The tangent on the side opposite @p moved that gives the curve the same
/// slope through the key (unified handles): the moved side's slope carried
/// over the other side's span, `h' = p ∓ s · Δ / 3`.
f32 MirroredTangent(wem::Interpolation interp, HandleSide moved, f32 value, f32 tangent, f32 movedSpan,
                    f32 otherSpan);

/// @p track rewritten for controller @p to (§3.6), every key keeping its time
/// and value: tangents dropped for Don't Interp and Linear; made smooth from
/// either of those; converted exactly between Hermite and Bezier; derived from
/// (0, 0, 0) into TCB; kept, with the parameters dropped, out of it. @p type is
/// the channel's. None and Mixed are not conversions, and do nothing.
void ConvertTrack(wem::SubTrack& track, wem::geom::AttrType type, Controller to);

} // namespace whiteout::flakes::edit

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

/// Where §3.1's table has a dash: None for a transform, which has no static
/// value to fall back to (§3.2), and Bezier for a rotation, which Warcraft III
/// plays exactly as Hermite (§3.4). An integer takes None and Don't Interpolate
/// alone (CURVE §6.1). `Mixed` is never a choice. Under a StarCraft II main
/// profile a track is Step or Linear, since an M3 stream has no tangents
/// (WEM_ANIMATION_RUNTIME_DESIGN.md §7.1).
bool ControllerAllowed(Controller controller, const wem::AnimChannel& channel,
                       wem::Game game = wem::Game::Warcraft);
/// The same for a track by its target and value type, which a track at None
/// has before it has a channel.
bool ControllerAllowed(Controller controller, const wem::TrackTarget& target, wem::geom::AttrType type,
                       wem::Game game = wem::Game::Warcraft);

/// The interpolation @p controller stores on a channel of @p valueType: Linear
/// is Slerp on a quaternion, and TCB is Hermite.
wem::Interpolation InterpOf(Controller controller, wem::geom::AttrType valueType);

// ---- Keys ----------------------------------------------------------------------------

/// One key, decoded: its time in seconds, and its value with the two tangents
/// a smooth controller carries — the sub-track's `{value, inTan, outTan}`. On
/// the other controllers the tangents are the value, and unused.
template <class T>
struct CurveKey {
    f32 time = 0.0f;
    T value{};
    T in{};
    T out{};
    /// Tension, continuity and bias, on a TCB sub-track (§3.3); zero otherwise.
    Vector3f tcb{};
};

// Each template below is defined for f32, Vector3f, Vector4f, Quaternion and
// u32: the value types a Warcraft III channel keys. A u32 is held from key to
// key — its span value is the "from" key, and it has no tangents (CURVE §8).

/// @p track's keys, with their TCB parameters when it carries them. Empty when
/// its values are not sized for @p T.
template <class T>
std::vector<CurveKey<T>> DecodeKeys(const wem::SubTrack& track);

/// Writes @p keys into @p track, with as many values per key as its `interp`
/// carries. A TCB sub-track (one that carries `tcb`) gets its parameters from
/// the keys and its tangents derived from them first: §3.3 recomputes them on
/// every write to the channel's keys, and this is the one place every write
/// passes through.
template <class T>
void EncodeKeys(wem::SubTrack& track, const std::vector<CurveKey<T>>& keys);

/// The span from @p a to @p b at @p u in [0, 1], as the renderer plays it:
/// held, a straight line (the short arc for a rotation), Hermite, Bezier, or —
/// for a rotation's Hermite or Bezier — squad.
template <class T>
T SpanValue(wem::Interpolation interp, const CurveKey<T>& a, const CurveKey<T>& b, f32 u);

/// The key that splits the span @p a -> @p b at @p u without changing the curve
/// (§3.5), with @p a's out-tangent and @p b's in-tangent rewritten to their
/// halves: a Hermite span's derivatives scaled by `u` and `1 - u`, a Bezier
/// span by de Casteljau. A squad span gets the curve's value, and its control
/// points are the caller's to re-derive (`DeriveSquadPoints`) — that split is
/// not exact (§12). The returned key's time is left to the caller.
template <class T>
CurveKey<T> SplitSpan(wem::Interpolation interp, CurveKey<T>& a, CurveKey<T>& b, f32 u);

/// The span @p a -> @p b's curve over its own parameter from @p f0 to @p f1, any
/// reals, outside `[0, 1]` included, restated as a span of its own: the two
/// ends' values, the first's out-tangent and the second's in-tangent. A Hermite
/// span's derivatives scale by `f1 - f0`; a Bezier span's handles are the
/// blossom's. What Warcraft III plays before a sequence's first key is its wrap
/// span at a negative parameter (§1.5), and this is how a detach writes it down
/// exactly. A squad span gets the values alone, as `SplitSpan` gives it.
template <class T>
std::pair<CurveKey<T>, CurveKey<T>> SubSpan(wem::Interpolation interp, const CurveKey<T>& a,
                                            const CurveKey<T>& b, f32 f0, f32 f1);

/// The tangent a hold takes (§1.5): zero where tangents are derivatives (a
/// Hermite vector), the key's own value where they are positions (a Bezier
/// handle, a squad control point).
template <class T>
T FlatTangent(wem::Interpolation interp, const T& value);

/// Key @p i's tangents set to follow its neighbours smoothly (§3.5): the
/// Catmull–Rom derivatives — TCB at (0, 0, 0) — adjusted for uneven spacing,
/// since each span runs its own parameter from 0 to 1; an end key takes the
/// one-sided difference. A Bezier key gets them as handles, `value ± tangent/3`.
/// A rotation's smooth controllers derive their points instead
/// (`DeriveSquadPoints`), and the other controllers have no tangents.
template <class T>
void SmoothTangents(wem::Interpolation interp, std::vector<CurveKey<T>>& keys, usize i);

/// Squad's inner control points for key @p i (§3.4), from its neighbours
/// flipped into its hemisphere: `s = q · exp(-(log(q⁻¹q₊) + log(q⁻¹q₋)) / 4)`.
/// An end key uses itself for the neighbour it lacks. Both tangents take it.
void DeriveSquadPoints(std::vector<CurveKey<Quaternion>>& keys, usize i);

/// Every key's tangents from its TCB parameters (§3.3): Kochanek–Bartels',
/// scaled by `2Δ₋/(Δ₋+Δ₊)` and `2Δ₊/(Δ₋+Δ₊)` for uneven spacing, since each
/// span runs its own parameter from 0 to 1; an end key takes the one-sided
/// `(1 − T)` difference. A rotation applies the same weights to the short-arc
/// logs and turns them into squad's control quaternions, which at (0, 0, 0)
/// are its inner points.
template <class T>
void TcbTangents(std::vector<CurveKey<T>>& keys);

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

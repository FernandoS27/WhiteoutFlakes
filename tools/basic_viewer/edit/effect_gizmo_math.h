#pragma once

// ============================================================================
// The Effects workspace's gizmo arithmetic (EDIT_MODE_EFFECTS_DESIGN.md §5):
// the frames the runtime emits in, the shapes it emits, and every handle's
// solve, as plain geometry the overlay draws and the gates check. Device-free:
// the overlay's only arithmetic.
//
// Everything here is in one space, render space, which the overlay hands it:
// the node frame the host sampler poses, composed with the stage actor's.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/emitters.h>

#include <array>
#include <optional>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// An origin and three unit axes.
struct Basis {
    Vector3f origin{0, 0, 0};
    Vector3f x{1, 0, 0};
    Vector3f y{0, 1, 0};
    Vector3f z{0, 0, 1};
};

/// A row-vector matrix's origin and its normalised axes.
Basis BasisOf(const Matrix44f& m);

/// The `PRE2` emission frame S (§5.3): the node's frame with the quarter turn
/// about Z the adapter applies first (`kPE2SpawnFrameRotation`). S's X is the
/// node's Y, which width runs along; S's Y the node's −X, length's.
Matrix44f Pre2Frame(const Matrix44f& nodeFrame);

/// The area's corners: ±width/2 along S's X, ±length/2 along S's Y.
std::array<Vector3f, 4> AreaCorners(const Basis& s, f32 width, f32 length);

/// A width (@p widthAxis) or a length from a ray meeting S's XY plane: twice
/// the hit's coordinate along that axis, since the area is centred. Nothing
/// when the ray runs along the plane.
std::optional<f32> SolveAreaSpan(const Basis& s, const Vector3f& rayOrigin, const Vector3f& rayDir, bool widthAxis);

/// The launch cone's half-angle in degrees as the runtime spreads it (§5.3 ②):
/// any value the field holds, drawn and dragged within [0°, 180°].
f32 EffectiveLatitude(f32 latitudeDeg);

/// The cone's rim, @p segments points round S's Z at @p slant from the apex.
std::vector<Vector3f> ConeRim(const Basis& s, f32 latitudeDeg, f32 slant, u32 segments);

/// The rim point on the side @p across points to: the latitude handle.
Vector3f ConeRimPoint(const Basis& s, f32 latitudeDeg, f32 slant, const Vector3f& across);

/// The cone's cap on the sphere of radius @p slant: @p meridians arcs from S's
/// Z down to the rim, evenly round the axis, @p segments steps each.
std::vector<std::vector<Vector3f>> ConeCap(const Basis& s, f32 latitudeDeg, f32 slant, u32 meridians, u32 segments);

/// A line emitter's fan on that sphere: the arc in S's X–Z plane from
/// −@p latitudeDeg to +@p latitudeDeg off Z.
std::vector<Vector3f> FanArc(const Basis& s, f32 latitudeDeg, f32 slant, u32 segments);

/// A closed circle of @p radius about @p centre in the plane of the unit axes
/// @p u and @p v: @p segments + 1 points.
std::vector<Vector3f> Circle(const Vector3f& centre, const Vector3f& u, const Vector3f& v, f32 radius, u32 segments);

/// The outline a sphere shows from @p eye: the circle where the lines of sight
/// graze it. Empty when the eye is inside.
std::vector<Vector3f> SphereOutline(const Vector3f& centre, f32 radius, const Vector3f& eye, u32 segments);

/// The latitude from a ray (§5.3 ②): the ray meets the plane of the axis and
/// the handle's side @p across, so the handle solves back to its own angle,
/// or the plane through the apex facing @p cameraForward (the physics cone
/// limit's drag) when that one is near edge-on. The angle is
/// `atan2(|out ⊥ z|, out · z)` of the hit, in degrees, clamped to [0, 180].
std::optional<f32> SolveLatitude(const Basis& s, const Vector3f& across, const Vector3f& cameraForward,
                                 const Vector3f& rayOrigin, const Vector3f& rayDir);

/// A `PREM`'s launch direction (§5.6), `ConeShape`'s turn in the node frame
/// @p s: tilted @p polar off Z towards X, then turned @p azimuth about Z, both
/// in radians.
Vector3f PremDirection(const Basis& s, f32 polar, f32 azimuth);

/// The `PREM` cone's rim at @p slant: the latitude a signed tilt reaches, over
/// the azimuths ±@p longitude about X and about −X, as two arcs, or one ring
/// once the longitude is a quarter turn. Radians.
std::vector<std::vector<Vector3f>> PremRim(const Basis& s, f32 latitude, f32 longitude, f32 slant, u32 segments);

/// The longitude from a ray (§5.6): the azimuth about S's Z, in [0, π], of
/// where the ray meets the plane across the axis @p height up it.
std::optional<f32> SolveLongitude(const Basis& s, f32 height, const Vector3f& rayOrigin, const Vector3f& rayDir);

/// Where a particle launched straight up S's Z is @p t seconds in (§5.3 ③),
/// `IntegrateWc3`'s closed form for constant gravity: `s·t·Z_S − ½·g·t²·Z_G`.
Vector3f FlightAt(const Basis& s, const Vector3f& gravityAxis, f32 speed, f32 gravity, f32 t);
/// The path from birth to @p lifespan in @p samples steps.
std::vector<Vector3f> FlightPath(const Basis& s, const Vector3f& gravityAxis, f32 speed, f32 gravity, f32 lifespan,
                                 u32 samples);
/// The frame gravity pulls in: world +Z, or S's own for a model-space emitter
/// whose particles live in its frame.
Vector3f GravityAxis(const Basis& s, bool modelSpace);

/// The distance along @p axis from @p origin to the point of that line nearest
/// the ray; nothing when the ray runs along it.
std::optional<f32> AlongAxis(const Vector3f& origin, const Vector3f& axis, const Vector3f& rayOrigin,
                             const Vector3f& rayDir);

/// The time, in [0, @p lifespan], of the flight path's point nearest the ray.
f32 NearestFlightTime(const Basis& s, const Vector3f& gravityAxis, f32 speed, f32 gravity, f32 lifespan,
                      const Vector3f& rayOrigin, const Vector3f& rayDir);

/// A segment square's corners: ±@p half along @p right and @p up, as the
/// runtime lays a Warcraft III quad, whose half-side is the segment's scaling.
std::array<Vector3f, 4> SquareCorners(const Vector3f& centre, const Vector3f& right, const Vector3f& up, f32 half);

/// A segment square's half-side from a ray: the ray meets the square's plane
/// (through @p centre, facing @p normal) and the size is the larger of the
/// hit's two coordinates along @p right and @p up (§5.3 ③).
std::optional<f32> SolveSquare(const Vector3f& centre, const Vector3f& right, const Vector3f& up,
                               const Vector3f& normal, const Vector3f& rayOrigin, const Vector3f& rayDir);

/// Whether a plane facing @p normal is seen within @p degrees of edge-on, or an
/// axis within @p degrees of end-on: such a handle is not offered (§5.1).
bool PlaneEdgeOn(const Vector3f& normal, const Vector3f& viewDir, f32 degrees = 8.0f);
bool AxisEndOn(const Vector3f& axis, const Vector3f& viewDir, f32 degrees = 8.0f);

/// The value a drag lands on: snapped to @p step when @p snap, as is.
f32 Snapped(f32 value, f32 step, bool snap);

// ---- StarCraft II (EDIT_MODE_SC2_PROFILE_PLAN.md S5.4) ----------------------

/// A `PAR_`'s launch direction in the emitter frame @p s (SC2_PARTICLE_RE.md
/// §5.7, velocity type 0): @p yaw and @p pitch aim it, and @p h and @p v are
/// the offsets the two spreads draw, all radians. At rest it is S's Z; pitch
/// tilts it toward X, yaw toward −Y.
Vector3f Sc2Direction(const Basis& s, f32 yaw, f32 pitch, f32 h, f32 v);

/// The spread's outline at @p slant: the directions where |h| reaches
/// @p horizontal or |v| @p vertical, as one closed line.
std::vector<Vector3f> Sc2SpreadOutline(const Basis& s, f32 yaw, f32 pitch, f32 horizontal, f32 vertical, f32 slant,
                                       u32 segments);

/// The angle from @p u toward @p w (unit, square) of where the ray meets
/// their plane through S's origin: a spread's sweep. Nothing when the ray
/// runs along the plane.
std::optional<f32> SolveSweep(const Basis& s, const Vector3f& u, const Vector3f& w, const Vector3f& rayOrigin,
                              const Vector3f& rayDir);

/// The pitch and the yaw (radians) that aim at the ray's hit on the sphere of
/// @p slant about S's origin, or on the plane through it facing
/// @p cameraForward when the ray misses the sphere.
std::optional<std::pair<f32, f32>> SolveSc2Aim(const Basis& s, f32 slant, const Vector3f& cameraForward,
                                               const Vector3f& rayOrigin, const Vector3f& rayDir);

/// A `PAR_` particle as the runtime's closed form moves it (VSElementUtils.fx,
/// `CalculateDisplacementAndVelocity`): launched along @p dir at @p speed,
/// pulled down @p zG by @p gravity, slowed by @p drag over @p mass, the drag
/// floored as the builder floors it. Speeds and gravity in render units.
struct Sc2Flight {
    Vector3f dir{0, 0, 1};
    Vector3f zG{0, 0, 1};
    f32 speed = 0.0f;
    f32 gravity = 0.0f;
    f32 mass = 1.0f;
    f32 drag = 0.0f;
    f32 lifetime = 0.0f;
};
Vector3f Sc2FlightAt(const Basis& s, const Sc2Flight& flight, f32 t);
std::vector<Vector3f> Sc2FlightPath(const Basis& s, const Sc2Flight& flight, u32 samples);
/// How far the flight's end drops down @p zG for each unit of gravity: the
/// closed form is linear in it.
f32 Sc2DropPerGravity(const Basis& s, const Sc2Flight& flight);

/// The distance from @p centre, in the plane through it facing @p normal, of
/// where the ray meets that plane: a ring's radius.
std::optional<f32> SolveRadius(const Vector3f& centre, const Vector3f& normal, const Vector3f& rayOrigin,
                               const Vector3f& rayDir);

/// Where the ray meets the plane through @p point facing @p normal.
std::optional<Vector3f> PlaneHit(const Vector3f& point, const Vector3f& normal, const Vector3f& rayOrigin,
                                 const Vector3f& rayDir);

} // namespace whiteout::flakes::edit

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

namespace whiteout::flakes::renderer::ribbon {
struct RibbonForecast;
struct Sc2SplineCurve;
}

#include <array>
#include <cmath>
#include <optional>
#include <span>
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

/// The half width a StarCraft II ribbon draws at Size @p size: a quarter of it,
/// halved by the head writer and again by the build (SC2_RIBBON_RE.md §4, A7).
inline f32 Sc2RibbonHalfWidth(f32 size) {
    return size * 0.25f;
}
/// The Size that draws @p halfWidth.
inline f32 Sc2RibbonSizeOf(f32 halfWidth) {
    return halfWidth * 4.0f;
}
/// The cross-section a StarCraft II ribbon draws: its +0x190 word, never the
/// cull method beside it.
inline wem::Sc2RibbonType Sc2RibbonSection(const wem::Sc2RibbonEmitterPayload& ribbon) {
    return ribbon.crossSection;
}

/// Where the ray meets the plane through @p point facing @p normal.
std::optional<Vector3f> PlaneHit(const Vector3f& point, const Vector3f& normal, const Vector3f& rayOrigin,
                                 const Vector3f& rayDir);

// ---- A StarCraft II trail's forecast (EDIT_MODE_SC2_EFFECTS_PLAN.md X8) ----

/// The forecast node nearest the pointer's ray, its extension included; -1
/// for none.
i32 NearestForecastNode(const renderer::ribbon::RibbonForecast& forecast, const Vector3f& rayOrigin,
                        const Vector3f& rayDir);
/// How long ago node @p node was laid, at the forecast's end.
f32 ForecastAge(const renderer::ribbon::RibbonForecast& forecast, usize node);
/// The newest node laid before now: the first tick behind the head, which the
/// live head and the element it re-stamps both stand in front of. -1: none.
i32 FirstTickBehindHead(const renderer::ribbon::RibbonForecast& forecast);
/// The strip's length from the head to node @p node.
f32 ForecastArc(const renderer::ribbon::RibbonForecast& forecast, usize node);
/// The age at the point of the strip nearest the pointer's ray, between the
/// nodes either side of it: Spacing's period.
std::optional<f32> ForecastAgeAt(const renderer::ribbon::RibbonForecast& forecast, const Vector3f& rayOrigin,
                                 const Vector3f& rayDir);

/// A ribbon segment's launch direction in the emitter's frame for yaw and
/// pitch in degrees, by the runtime's own basis (`YawPitchBasis`), with the
/// swap `RIB_.flags & 0x8000` makes; and back.
Vector3f RibbonLaunchDir(f32 yawDeg, f32 pitchDeg, bool swap);
std::pair<f32, f32> RibbonAimOf(const Vector3f& dir, bool swap);
/// How far along its launch a segment flies at @p age for each unit of launch
/// speed, and how far it falls for each unit of the record's gravity, by the
/// closed form the build runs (`CalculateDisplacementAndVelocity`). Both are
/// linear, so a handle's solve is one division. @p unit is render units per
/// the record's.
f32 RibbonReachPerSpeed(f32 age, f32 mass, f32 drag);
f32 RibbonDropPerGravity(f32 age, f32 mass, f32 drag, f32 unit);
/// Where a launch at @p speed stops under drag alone: `v₀·m ÷ drag`.
inline f32 RibbonAsymptote(f32 speed, f32 mass, f32 drag) {
    return drag > 0.0f ? speed * (mass > 0.0f ? mass : 1.0f) / drag : 0.0f;
}
/// Edges for a notch dragged to @p angle radians round the ring from its
/// first spoke: the side that spans it.
u32 EdgesForNotch(f32 angle);

// ---- A StarCraft II wave, as Waves reads it (EDIT_MODE_SC2_EFFECTS_PLAN.md X8b) ----

/// Seconds a cycle of a @p type wave at @p frequency takes: 2π ÷ frequency for
/// sine and cosine, 1 ÷ frequency for sawtooth, square and noise; 0 for none,
/// random, or no frequency. And back: the frequency a cycle of @p period takes.
f32 Sc2WavePeriod(wem::Sc2WaveCurve type, f32 frequency);
f32 Sc2WaveFrequency(wem::Sc2WaveCurve type, f32 period);
/// The four curves a crest can stand on.
inline bool Sc2WavePeriodic(wem::Sc2WaveCurve type) {
    return type == wem::Sc2WaveCurve::Sine || type == wem::Sc2WaveCurve::Cosine ||
           type == wem::Sc2WaveCurve::Sawtooth || type == wem::Sc2WaveCurve::Square;
}
/// The curve a segment born at @p birthU took, on the emitter's clock, at unit
/// amplitude: the runtime's `SampleWave(type, frequency·b + phase, 1)`.
f32 Sc2WaveCurveAt(wem::Sc2WaveCurve type, f32 frequency, f32 phase, f32 birthU);
/// How far a launch along @p dir (the emitter's frame) leaves the base aim on
/// a wave's channel, in degrees: its yaw's or its pitch's, by the runtime's
/// basis (`RibbonAimOf`).
f32 Sc2WaveSwing(const Vector3f& dir, f32 yawDeg, f32 pitchDeg, bool swap, bool pitchChannel);

/// What a crest's handle solves on, as it stood at the grab: the crest
/// segment's birth point and age, the curve it took there, the trail's aim
/// and flight, and the emitter's matrix inverted, which takes a launch back
/// into the frame it was turned from (a bone's scale bends it).
struct WaveCrestGrab {
    Vector3f birth{0, 0, 0};
    f32 age = 0.0f;
    f32 curve = 1.0f;
    f32 yaw = 0.0f, pitch = 0.0f;
    bool swap = false;
    f32 mass = 1.0f, drag = 1.0f, gravity = 0.0f;
    /// Render units per the record's.
    f32 unit = 1.0f;
    Matrix44f toLocal = Matrix44f::identity();
};
/// Crest: the amplitude that launches the crest segment toward where the
/// pointer meets the plane through @p at facing @p forward, its fall taken
/// off (degrees, as the record holds it).
std::optional<f32> SolveWaveCrest(const WaveCrestGrab& grab, bool pitchChannel, const Vector3f& at,
                                  const Vector3f& forward, const Vector3f& rayOrigin, const Vector3f& rayDir);
/// Period: the frequency whose cycle is the births between the crest and the
/// strip's point nearest the ray, twice them on a ruler to the trough; signed
/// as @p frequency was.
std::optional<f32> SolveWavePeriod(const renderer::ribbon::RibbonForecast& forecast, f32 crestBirthU, bool half,
                                   wem::Sc2WaveCurve type, f32 frequency, const Vector3f& rayOrigin,
                                   const Vector3f& rayDir);
/// Where along @p line the ray passes nearest: a point's index and the
/// fraction on to the next. None for a line of fewer than two points.
std::optional<f32> NearestAlongLine(const std::vector<Vector3f>& line, const Vector3f& rayOrigin,
                                    const Vector3f& rayDir);
/// A spline ribbon's control point @p point moved to @p target (X8c): the
/// record vector that puts it there, through the runtime's own map for it run
/// backwards (`Sc2SplineCurve::from`), its sag taken off.
Vector3f SolveSplinePoint(const renderer::ribbon::Sc2SplineCurve& curve, int point, const Vector3f& target);
/// Shift on C1 or C2: the factor that brings the point nearest @p target along
/// its own line, @p record kept, from @p factor.
f32 SolveSplineFactor(const renderer::ribbon::Sc2SplineCurve& curve, int point, const Vector3f& target,
                      const Vector3f& record, f32 factor);
/// Phase: the offset that moves the crest to the strip's point nearest the
/// ray, `phase + frequency·(b_crest − b_pointer)`.
std::optional<f32> SolveWavePhase(const renderer::ribbon::RibbonForecast& forecast, f32 crestBirthU, f32 phase,
                                  f32 frequency, const Vector3f& rayOrigin, const Vector3f& rayDir);

// ---- A StarCraft II particle's shape (EDIT_MODE_SC2_EFFECTS_PLAN.md X2) ----

/// `PAR_.flags`' cutout bit: the shape is hollow (D§3.3).
inline constexpr u32 kSc2ShapeCutout = 0x10u;

/// A `PAR_`'s shape as `SampleSpawnPosition` reads it: the record's units, its
/// emitter's frame.
struct Sc2Shape {
    wem::Sc2EmitterShape kind = wem::Sc2EmitterShape::Point;
    Vector3f outer{0, 0, 0};
    Vector3f inner{0, 0, 0};
    f32 outerRadius = 0.0f;
    f32 innerRadius = 0.0f;
    bool cutout = false;
    /// A spline's points, four a segment, and the part of it particles start on.
    std::vector<Vector3f> spline;
    f32 lower = 0.0f;
    f32 upper = 1.0f;
};
/// @p p's shape at rest.
Sc2Shape Sc2ShapeOf(const wem::Sc2ParticleEmitterPayload& p);
/// The sphere, box, cylinder, disc and spline read an inner shape; a point,
/// plane or mesh with the bit set is a dead shell.
bool Sc2ShapeReadsInner(wem::Sc2EmitterShape kind);
inline bool Sc2Shelled(const Sc2Shape& s) {
    return s.cutout && Sc2ShapeReadsInner(s.kind);
}
/// Whether @p p (the emitter's frame, the record's units) lies in the outer
/// shape, and outside the inner, within @p tolerance (G-X1).
bool Sc2InsideOuter(const Sc2Shape& s, const Vector3f& p, f32 tolerance);
bool Sc2OutsideInner(const Sc2Shape& s, const Vector3f& p, f32 tolerance);
/// A spline shape's point at @p t, by the runtime's segment map, in render space.
Vector3f Sc2SplineShapePoint(const Sc2Shape& s, const Basis& b, f32 unit, f32 t);
/// The t, in [0, 1], of the spline's point nearest the ray: a bound's slide.
std::optional<f32> NearestSplineShapeT(const Sc2Shape& s, const Basis& b, f32 unit, const Vector3f& rayOrigin,
                                       const Vector3f& rayDir);

/// What Shape draws (D§3.2-§3.4), in render space: @p b the emitter's frame,
/// @p unit render units per the record's, @p eye where the view stands.
struct Sc2ShapeLines {
    /// Solid, and the inner dashed.
    std::vector<std::vector<Vector3f>> outer, inner;
    /// Faint strokes across the shell, where particles start.
    std::vector<std::vector<Vector3f>> hatch;
    /// A spline's control polygons, thin; its curve outside the bounds,
    /// dashed; a tick at each tenth of t.
    std::vector<std::vector<Vector3f>> polygons, outside, ticks;
};
Sc2ShapeLines Sc2ShapeDrawing(const Sc2Shape& s, const Basis& b, f32 unit, const Vector3f& eye);

/// What a Shape handle drags (D§3.2-§3.3).
enum class Sc2ShapeValue : u8 {
    OuterX,
    OuterY,
    OuterZ,
    InnerX,
    InnerY,
    InnerZ,
    OuterRadius,
    InnerRadius,
    /// A box's corner: all three extents by one factor.
    Corner,
    /// A plane's corner: its width and its length.
    PlaneCorner,
    Lower,
    Upper,
};
struct Sc2ShapeHandle {
    Sc2ShapeValue value = Sc2ShapeValue::OuterX;
    Vector3f at{0, 0, 0};
    /// What its value is measured from: an extent's line from @ref from along
    /// @ref axis (a face's outward normal, a corner's diagonal), or a radius in
    /// the plane through @ref from facing @ref axis.
    Vector3f from{0, 0, 0};
    Vector3f axis{0, 0, 1};
    /// An inner handle waiting on the outer surface while the shell is off.
    bool hollow = false;
};
/// @p s's handles, seen along @p viewDir with @p viewRight and @p viewUp
/// across it: none on an axis seen end-on. @p corners: a box's and a plane's
/// corners, which a keyed extent offers none of.
std::vector<Sc2ShapeHandle> Sc2ShapeHandles(const Sc2Shape& s, const Basis& b, f32 unit, const Vector3f& viewDir,
                                            const Vector3f& viewRight, const Vector3f& viewUp, bool corners);
/// The value a handle's drag reaches, in the record's units: a centred extent
/// twice the reach along its line, a radius the distance in its plane, a
/// corner the factor of its reach along the diagonal, a plane's corner the
/// width (the length in @p second), a bound the t of the curve's nearest point.
std::optional<f32> SolveSc2ShapeHandle(const Sc2ShapeHandle& h, const Sc2Shape& s, const Basis& b, f32 unit,
                                       const Vector3f& rayOrigin, const Vector3f& rayDir, f32* second = nullptr);

// ---- A StarCraft II particle's Direction, Flight and Field (X4, D§4, §5, §10.3) ----

/// The `PAR_` bits the launch and the flight read: `flags`, `additionalFlags`
/// and `rotationFlags`.
inline constexpr u32 kSc2CollideTerrain = 0x2u;
inline constexpr u32 kSc2InheritVelocity = 0x40u;
inline constexpr u32 kSc2SpeedRandomize = 0x1u;
inline constexpr u32 kSc2LifespanRandomize = 0x2u;
inline constexpr u32 kSc2MassRandomize = 0x4u;
inline constexpr u32 kSc2WorldSpace = 0x8u;
inline constexpr u32 kSc2FlattenXY = 0x8u;
/// Look's and Models' (X5): `flags`' Use Model and Swap Y & Z, and
/// `rotationFlags`' random spin axis.
inline constexpr u32 kSc2ModelParticles = 0x400000u;
inline constexpr u32 kSc2SwapYZ = 0x800000u;
inline constexpr u32 kSc2RandomSpinAxis = 0x80u;

/// Render units per the record's for a `PAR_` (X4), from the emitter frame's
/// scale @p frameScale (its rows' mean length, a bone's scale and all) and the
/// host's @p unit. Where a particle is born goes through the emitter's matrix;
/// so does a local system's whole flight, and a world system's launch unless
/// it inherits velocity (the normalised basis then). A world system's gravity,
/// its kill sphere and every noise are the world's.
struct Sc2FlightUnits {
    f32 shape = 1.0f;
    f32 launch = 1.0f;
    f32 gravity = 1.0f;
    f32 kill = 1.0f;
};
Sc2FlightUnits Sc2FlightUnitsOf(const wem::Sc2ParticleEmitterPayload& p, f32 frameScale, f32 unit);
/// A frame's scale: its three rows' mean length.
f32 Sc2FrameScale(const Matrix44f& frame);

/// The spread offsets (h, v), radians, that give the launch @p dir (the
/// emitter's frame) at this yaw and pitch: the cone's formula turned back.
std::pair<f32, f32> Sc2SpreadOf(f32 yaw, f32 pitch, const Vector3f& dir);
/// XY only's fan (D§4.1): the azimuths, about the emitter's Z from its X, the
/// patch's launches keep once their z is dropped, `from` to `to` counter-
/// clockwise; the whole turn when the patch holds a vertical launch.
struct Sc2Fan {
    f32 from = 0.0f;
    f32 to = 0.0f;
    bool whole = false;
};
Sc2Fan Sc2FanOf(f32 yaw, f32 pitch, f32 horizontal, f32 vertical);
/// Whether @p azimuth lies in @p fan, within @p tolerance radians.
bool Sc2InFan(const Sc2Fan& fan, f32 azimuth, f32 tolerance);
/// The fan's arc at @p slant in the emitter's XY plane, closed through the origin.
std::vector<Vector3f> Sc2FanOutline(const Basis& s, const Sc2Fan& fan, f32 slant, u32 segments);

/// One of Direction's arrows (D§4.2): from a spawn sample along its launch,
/// @p length long, in render space; `down` an Axis launch toward −Z.
struct Sc2LaunchArrow {
    Vector3f from{0, 0, 0};
    Vector3f to{0, 0, 0};
    bool down = false;
};
struct SpawnSample; // effect_spawn_preview.h
/// The arrows of the rules other than the cone, from @p samples in the
/// emitter's frame @p b: a sample that launches with no speed draws none.
std::vector<Sc2LaunchArrow> Sc2LaunchArrows(std::span<const SpawnSample> samples, const Basis& b, f32 unit,
                                            f32 length);

/// A flight's position and velocity @p t seconds in, by the closed form.
struct Sc2FlightState {
    Vector3f position{0, 0, 0};
    Vector3f velocity{0, 0, 0};
};
Sc2FlightState Sc2FlightStateAt(const Basis& s, const Sc2Flight& flight, f32 t);
/// The time, in [0, @p until], of the flight's point nearest the ray.
f32 NearestSc2FlightTime(const Basis& s, const Sc2Flight& flight, f32 until, const Vector3f& rayOrigin,
                         const Vector3f& rayDir);
/// How far the flight's end travels along its launch for each unit of launch
/// speed with gravity off: the closed form is linear in the speed.
f32 Sc2ReachPerSpeed(const Basis& s, const Sc2Flight& flight, f32 t);

/// What Flight's band ranges over (D§5.1): each a range, or one value where
/// the record draws none. Speeds in render units a second; `life[0]` the base
/// life, `life[1]` the random end.
struct Sc2FlightRanges {
    f32 speed[2] = {0.0f, 0.0f};
    f32 mass[2] = {1.0f, 1.0f};
    f32 life[2] = {0.0f, 0.0f};
};
/// @p p's ranges with @p speed, @p speedRandom, @p life and @p lifeRandom as
/// they play (the record's units), @p unit render units per the record's.
Sc2FlightRanges Sc2RangesOf(const wem::Sc2ParticleEmitterPayload& p, f32 speed, f32 speedRandom, f32 life,
                            f32 lifeRandom, f32 unit);
/// The longest life a particle can have.
inline f32 Sc2LongestLife(const Sc2FlightRanges& r) {
    return r.life[0] > r.life[1] ? r.life[0] : r.life[1];
}
/// The band's four extreme flights (D§5.1), from @p base: slow and light,
/// fast and light, fast and heavy, slow and heavy, each to the longest life.
std::array<Sc2Flight, 4> Sc2BandFlights(const Sc2Flight& base, const Sc2FlightRanges& r);
/// How far @p offset, from a particle's spawn point, lies outside the band at
/// age @p t for a launch along @p dir: the band turned to the particle's own
/// launch, 0 inside it (G-X3).
f32 Sc2BandMiss(const Basis& s, const Sc2Flight& base, const Sc2FlightRanges& r, const Vector3f& dir, f32 t,
                const Vector3f& offset);
/// Drag's bar (D§5.2): the flight's travel across gravity stops at
/// `v₀·m ÷ drag`, the line a particle never crosses. Nothing for a launch
/// along gravity.
struct Sc2Asymptote {
    Vector3f at{0, 0, 0};
    Vector3f across{1, 0, 0};
    f32 reach = 0.0f;
};
std::optional<Sc2Asymptote> Sc2AsymptoteOf(const Basis& s, const Sc2Flight& flight);

/// The kill sphere's radius (D§5.4): the runtime keeps a particle while its
/// squared distance from the emitter is at most `killRadius`.
f32 Sc2KillSphereRadius(f32 killRadius);
/// Noise's mute at @p age, a fraction of the life: up to the edge it grows
/// from nothing, past it it holds full (`CpuVertexBody`).
inline f32 Sc2NoiseMute(f32 age, f32 edge) {
    return age < edge ? age / edge : 1.0f;
}
/// One noisy path through the tube (D§5.5): the base flight plus the runtime's
/// `Noise_Sample` at the fixed @p phase, @p amplitude in render units, in
/// world axes as the runtime adds it.
std::vector<Vector3f> Sc2NoisyPath(const Basis& s, const Sc2Flight& flight, f32 amplitude, f32 frequency,
                                   f32 coherence, f32 edge, f32 phase, u32 samples);

/// Terrain Collision's arcs (D§10.3): the base flight on past the ground plane
/// (render z = @p ground, facing up), and from each contact the runtime's
/// response (`BounceResponse`), for three bounces or as many as Die on Bounce
/// lets it live, within the life.
struct Sc2Bounce {
    /// The flight to the first contact, then each rebound.
    std::vector<std::vector<Vector3f>> arcs;
    std::vector<Vector3f> contacts;
    /// The first rebound's highest point and its landing.
    std::optional<Vector3f> apex, landing;
    /// The first contact's velocity, render units a second.
    Vector3f impact{0, 0, 0};
};
Sc2Bounce Sc2BounceArcs(const Basis& s, const Sc2Flight& flight, f32 ground, f32 bounce, f32 friction,
                        u32 dieOnBounce, f32 unit);
/// The bounce that lifts the first rebound's apex to @p height above its
/// contact, and the friction that lands it @p reach from it along its slide.
std::optional<f32> SolveSc2Bounce(const Basis& s, const Sc2Flight& flight, f32 ground, f32 friction, u32 dieOnBounce,
                                  f32 unit, f32 height);
std::optional<f32> SolveSc2Friction(const Basis& s, const Sc2Flight& flight, f32 ground, f32 bounce, u32 dieOnBounce,
                                    f32 unit, f32 reach);

// ---- A StarCraft II effect's body in Nodes (X2, D§16.1) ----

/// What Nodes draws for a StarCraft II effect at rest, in render space: its
/// lines, and the ones drawn dashed.
struct Sc2Body {
    std::vector<std::vector<Vector3f>> lines, dashed;
};
/// A `PAR_`'s: its shape as Shape draws it (@p shape), and an arrow @p arrow
/// long along its aim when it launches in a cone. A copy is its source's
/// shape at its own bone, all of it dashed (@p dashed).
Sc2Body Sc2ParticleBody(const wem::Sc2ParticleEmitterPayload& p, const Basis& b, f32 unit, const Vector3f& eye,
                        f32 arrow, bool shape, bool dashed);
/// A trail's: its section at the width it draws, across its launch, and an
/// arrow @p arrow long along the launch when it has a speed.
Sc2Body Sc2RibbonBody(const wem::Sc2RibbonEmitterPayload& r, const Basis& b, f32 unit, f32 arrow);
/// A spline ribbon's at rest: the curve from the emitter to its end bone's
/// frame @p end, by the runtime's turns (`YawPitchBasis`) with no wave, a cross
/// @p marker wide at each end, and each end's velocity as an arrow out to its
/// control point, as the Art Tools draw the emitter's and the end point's.
/// With no @p end (its end point not made yet), the start's arrow alone.
Sc2Body Sc2SplineRibbonBody(const wem::Sc2RibbonEmitterPayload& r, const Basis& b, const Basis* end, f32 unit,
                            f32 marker);

} // namespace whiteout::flakes::edit

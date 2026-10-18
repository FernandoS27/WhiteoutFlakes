#pragma once

// ============================================================================
// The ribbon forecast (EDIT_MODE_SC2_EFFECTS_DESIGN.md §12.4, PLAN X8): the
// strip a StarCraft II trail would draw now had it run, with the values it has
// now, along its whole length. A scratch emitter replays the window, fed the
// pose the actor had at each past step and ticked by the runtime's own tick,
// then taken through BUILD's node steps. One machine: the editor has no
// formula of its own.
//
// Device-free. The service (`RenderService::ForecastRibbon`) supplies the
// poses; a test supplies scripted ones.
// ============================================================================

#include "renderer/ribbon/ribbon_constants.h"
#include "renderer/ribbon/ribbon_desc.h"
#include "renderer/ribbon/ribbon_sc2_runtime.h"
#include "renderer/ribbon/ribbon_types.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer::sc2 {
struct ForceFieldInstance;
}

namespace whiteout::flakes::renderer::ribbon {

struct ForecastRequest {
    /// The window's steps in milliseconds, oldest first; the last ends now.
    std::vector<i32> steps;
    /// The live emitter's wall clock now, in milliseconds, where the replay's
    /// ends, and the lead its pre-roll gave it, in seconds: so each segment is
    /// born on the clock the live one was, and samples its waves there.
    i32 endWallMs = 0;
    f32 timeOffset = 0.0f;
    /// How far past the true death and cut the forecast runs on (§12.4).
    f32 extension = 2.0f;
    f32 divisionsScale = 1.0f;
    /// The sweep (§12.5): the true strip at this many instants over the
    /// window's last `sweepSpanMs`, newest first; 0 takes none. The window
    /// must reach a strip's time past the span for the oldest to be whole.
    u32 sweepSnapshots = 0;
    i32 sweepSpanMs = 0;
    /// The live segments whose flights are kept, at most (§12.5); 0 records
    /// none.
    u32 flightLines = 8;
    /// The live emitter's carried clocks after the window's first step, when
    /// it kept them: the replay continues from there as the live one did.
    /// Without, it starts on a fresh clock, and its segments may be laid up to
    /// a sub-step away from the live ones.
    bool seeded = false;
    ReplaySeed seed;
    /// The oldest birth the live trail holds. An element older than any the
    /// replay laid or was seeded with can still shape the live strip (a
    /// GPU-only front that outlives what follows it, a length floor's keep),
    /// so the forecast says it missed one.
    f32 liveOldestU = 3.0e38f;
    /// A spline ribbon (X8c): its age now, which its waves and sag read; and
    /// the cones its waves turn the control points through, with the grid
    /// over each that "inside" is measured on.
    f32 splineAge = 0.0f;
    bool cones = false;
    bool coneGrid = false;
};

/// The space a spline's waves turn one control point through (D§13.2): the
/// runtime's curve evaluated over each waving channel's ± amplitude.
struct SplineCone {
    /// The point over the whole range, round the patch's rim (a line when one
    /// channel waves); empty when no wave turns it.
    std::vector<Vector3f> rim;
    /// Each edge's point at amplitude 0°, 5°, … 180°: what its handle solves
    /// on. Yaw −, yaw +, pitch −, pitch +; empty for a channel with no wave.
    std::vector<Vector3f> reach[4];
    f32 yawAmplitude = 0.0f, pitchAmplitude = 0.0f;
    /// A 21 × 21 grid over the patch (`ForecastRequest::coneGrid`).
    std::vector<Vector3f> grid;
};
inline constexpr f32 kConeStepDeg = 5.0f;

struct ForecastNode {
    Vector3f position{0, 0, 0};
    Vector3f tangent{1, 0, 0};
    Vector3f up{0, 0, 1};
    f32 halfWidth = 0.0f;
    f32 twist = 0.0f;
    Vector4f colour{1, 1, 1, 1};
    /// Along the trail as BUILD measures it: 0 at the head, 1 at the true end.
    f32 age = 0.0f;
    f32 birthU = 0.0f;
    /// Past the true death or cut: the extension, drawn dashed.
    bool extended = false;
    /// The noise wobble already in `position`: the line before noise is
    /// `position − noise`.
    Vector3f noise{0, 0, 0};
};

/// A live segment: where it was born and how it was launched, in render space.
struct ForecastSegment {
    Vector3f birth{0, 0, 0};
    Vector3f launch{0, 0, 0};
    f32 birthU = 0.0f;
};

/// What made the runtime pick its technique: `SelectSc2SimTechnique`'s
/// operands, as bits.
enum ForecastReason : u32 {
    kForecastForceCpu = 1u << 0,
    kForecastNoise = 1u << 1,
    kForecastForces = 1u << 2,
    kForecastTerrain = 1u << 3,
    kForecastObjects = 1u << 4,
    kForecastLengthAndTime = 1u << 5,
    kForecastTangents = 1u << 6,
    kForecastLength = 1u << 7,
};

struct RibbonForecast {
    /// Oldest first, as `RibbonEmitter::Sc2Nodes`, in render space.
    std::vector<ForecastNode> nodes;
    /// A length-ended strip's cut: the oldest node of the true strip, which the
    /// live trail moves onto it, and where that is. -1 when the strip is
    /// shorter than its length.
    i32 cut = -1;
    Vector3f cutPoint{0, 0, 0};
    /// The live segments, oldest first.
    std::vector<ForecastSegment> segments;
    /// Every k-th live segment's flight from its birth to now (k so that at
    /// most `ForecastRequest::flightLines` are kept), in render space.
    std::vector<std::vector<Vector3f>> flightLines;
    /// The true strip's centre at each sweep instant, newest first, in render
    /// space (`ForecastRequest::sweepSnapshots`).
    std::vector<std::vector<Vector3f>> sweep;
    SimTechnique technique = SimTechnique::GpuOnly;
    u32 reasons = 0;
    /// The section BUILD draws the strip with (`Sc2SectionPoints`).
    Sc2Section section;
    f32 innerRadius = 0.5f;
    /// The emitter clock at the end: the head's birth.
    f32 headU = 0.0f;
    /// The live trail holds an element older than the replay ever did
    /// (`ForecastRequest::liveOldestU`): the window is too short to be it.
    bool missesLive = false;
    /// A spline ribbon's curve now and at each sweep instant, newest first; and
    /// its cones, C1's, C2's and C3's.
    std::vector<Sc2SplineCurve> splines;
    SplineCone cones[3];
};

/// The ribbon state the actor gave the emitter @p backMs before now; @p index
/// counts the calls, 0 at the window's opening and then one a step.
using ForecastPoseAt = std::function<RibbonState(usize index, i32 backMs)>;

/// The force fields each replayed tick collects from, as the ticker hands them.
struct ForecastFields {
    std::span<const ::whiteout::flakes::renderer::sc2::ForceFieldInstance> model;
    std::span<const ::whiteout::flakes::renderer::sc2::ForceFieldInstance* const> world;
};

/// Why @p desc's technique is the one it is (`ForecastReason` bits).
u32 Sc2TechniqueReasons(const RibbonDesc& desc);

/// Replays @p desc over @p request's window, posed by @p poseAt. False for
/// anything but a StarCraft II trail, or an empty window.
bool ForecastSc2(const RibbonDesc& desc, const ForecastPoseAt& poseAt, const ForecastRequest& request,
                 const ForecastFields& fields, RibbonForecast& out);

} // namespace whiteout::flakes::renderer::ribbon

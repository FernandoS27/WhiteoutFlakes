#pragma once

// ============================================================================
// The ribbon data model: what one element is, what arrives each frame, and
// what leaves for the draw queue.
//
// Three lifetimes, named for their home (SC2_PARTICLE_DESIGN.md R2): an
// ELEMENT is per segment, a STATE is per frame and is transport, a DRAW LIST is
// what BUILD hands back. The fourth home, the DESC, is fixed at load and lives
// in ribbon_desc.h; the fifth, the RUNTIME that persists across frames, is
// ribbon_sc2_runtime.h.
//
// No behaviour here — this header is vocabulary, so the desc, the kernels and
// the emitter can each include what they actually read.
// ============================================================================

#include "ground_query.h"
#include "renderer/ribbon/ribbon_constants.h"
#include "types.h"
#include "whiteout/flakes/model_types.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::ribbon {

/// The renderer's shared ground query: answers a surface HEIGHT under a point,
/// the grid unless a host registered real terrain through
/// `RenderSettings::SetGroundQuery`. The SC2 legacy integrator sweeps its
/// segments against it (the stand-in for the map colliders the viewer lacks).
/// Declared once in ground_query.h; `ribbon::GroundQuery` stays spellable
/// because that is how actor_eval names it.
using GroundQuery = ::whiteout::flakes::renderer::GroundQuery;

/// @brief One trail element, superset of both families.
///
/// WC3/WoW use the BAKED `top/bot/age` triple exactly as the old RibbonEdge
/// did — the client stores a ring of ages beside a ring of `CGxVertexPCT`
/// pairs. The extremes are derivable from a
/// center/up/extents form, but not float-order equal, and the WC3 path is
/// pixel-golden — so the baked pair stays (RIBBON_SERVICE.md §3.3).
///
/// The SC2 fields mirror the CRibbon segment element (SC2_RIBBON_RE.md §2.1);
/// idle for the WC3 family.
struct RibbonElement {
    Vector3f top = {0, 0, 0};
    Vector3f bot = {0, 0, 0};
    f32 age = 0;

    Vector3f birthPos = {0, 0, 0};
    Vector3f pos = {0, 0, 0};
    Vector3f velocity = {0, 0, 0};
    Vector3f up = {0, 0, 1};
    f32 birthU = 0, deathU = 0;
    Vector3f size3 = {1, 1, 1};
    Vector4f color3[ColorStop::kCount] = {{1, 1, 1, 1}, {1, 1, 1, 1}, {1, 1, 1, 1}};
    Vector3f rotation3 = {0, 0, 0};
    f32 invMass = 1.0f;
    /// How far the emitter had gone at its birth, in game units
    /// (@ref kUvByDistanceFlag).
    f32 travelled = 0.0f;
    /// Laid by the tick rather than by the rate (Warcraft III): for a host that
    /// shows what each lays. The build never reads it.
    bool byTick = false;
};

/// @brief Per-frame values sampled from the model's animation tracks.
struct RibbonState {
    Matrix44f transform = Matrix44f::identity();
    f32 above = 20.0f;
    f32 below = 20.0f;
    f32 alpha = 1.0f;
    Vector3f color = {1, 1, 1};
    f32 visibility = 1.0f;
    i32 slot = 0;
    /// Model units → renderer units. `above`/`below` and the desc's `gravity`
    /// are authored in model units while the edges live in renderer ones.
    /// World of Warcraft's `above` and `below` read the transform's own scale.
    f32 unitScale = 1.0f;
    /// World of Warcraft, per texture: the coordinates' scale, and how far they
    /// scroll a second. The emitter keeps the offset the scroll adds up to.
    Vector2f uvScale[3] = {{1, 1}, {1, 1}, {1, 1}};
    Vector2f uvScroll[3] = {{0, 0}, {0, 0}, {0, 0}};

    /// Terrain-collision ground query, pushed with the frame (the grid unless a
    /// host registered terrain). The SC2 legacy integrator sweeps segments
    /// against it when the emitter's terrain-collision flag is set; empty ⇒ no
    /// collision, so the WC3 family and non-colliding SC2 ribbons ignore it.
    GroundQuery groundQuery;

    /// @brief SC2 per-frame sampled block (`RIB_`/`SRIB` tracks), mirror of
    ///        `FrameState::RibbonFrameState::sc2`. Inert for the WC3 family.
    struct Sc2 {
        f32 speed = 0;
        f32 yawDeg = 0, pitchDeg = 0; ///< Degrees; the head kernel converts.
        f32 lifetime = 1.0f;
        f32 maxLength = 0;
        Vector3f size3 = {1, 1, 1};
        Vector4f color3[ColorStop::kCount] = {{1, 1, 1, 1}, {1, 1, 1, 1}, {1, 1, 1, 1}};
        Vector3f rotation3 = {0, 0, 0}; ///< Twist keys, radians.
        bool active = true;             ///< Gates NEW segments, never the trail.
        /// Spline block (Family::Sc2 + hasSpline). `splineNodeTransform` is the
        /// SRIB bone's world matrix (the Bezier end frame); the two yaw/pitch
        /// pairs rotate the start (RIB) and end (SRIB) tangents; the two factors
        /// scale them. All idle for non-spline ribbons.
        Matrix44f splineNodeTransform = Matrix44f::identity();
        f32 velocityBaseFactor = 1.0f, velocityEndFactor = 1.0f;
        f32 splineYawDeg = 0, splinePitchDeg = 0;
        /// Overlay waves (W6). Per-frame amplitude/frequency for the five main
        /// channels (yaw/pitch/speed/size/alpha) and the three spline ones
        /// (yaw/pitch/velocity); `overlayPhase` is the sampled `overlay` track.
        /// The static wave TYPES gate their use and live in the desc. Indexed
        /// by @ref WaveChannel and @ref SplineWaveChannel.
        f32 waveAmp[WaveChannel::kCount] = {0, 0, 0, 0, 0};
        f32 waveFreq[WaveChannel::kCount] = {0, 0, 0, 0, 0};
        f32 overlayPhase = 0;
        f32 splineWaveAmp[SplineWaveChannel::kCount] = {0, 0, 0};
        f32 splineWaveFreq[SplineWaveChannel::kCount] = {0, 0, 0};
        /// flags & 0x10 inherit-parent-velocity scale (0 when not inheriting).
        f32 parentVelocityScale = 0;
        /// The active sequence (CRibbon+0x450); -1 when nothing plays, which
        /// pre-rolls nothing.
        i32 sequence = -1;
    } sc2;
};
/// One centreline sample mid-construction: the displaced world position and
/// frame, then (once fAge is settled) the interpolated scalars. `src` INDEXES
/// the element list so the attribute pass can resample - length mode
/// reparameterises fAge by arc length, so the scalars cannot be sampled until
/// the strip has been measured and trimmed. An index, not a pointer: the live
/// head is a temporary, and a raw pointer to it asked every future reader to
/// keep that in mind.
/// Where a length-ended trail's strip is cut, when a replay runs it on past the
/// cut (`RibbonDesc::Sc2::Replay::extension`): the node the live strip would
/// move onto the cut, and the point it would move to. -1: no cut.
struct Sc2Cut {
    i32 node = -1;
    Vector3f point{0, 0, 0};
};

struct Sc2Node {
    Vector3f pos, tangent, up;
    /// `size` is the half width the strip draws: the sampled Size, halved
    /// twice (the head writer and the build), in render units.
    f32 fAge, twist, size, v;
    Vector4f color;
    usize src;
    /// The element's birth on the emitter's own clock, which fixes its wave
    /// phase (EDIT_MODE_SC2_EFFECTS_PLAN.md X0).
    f32 birthU = 0.0f;
    /// Its element's birth place and travelled distance, for Heroes' UV 2 and 3.
    Vector3f birthPos{0, 0, 0};
    f32 travelled = 0.0f;
    /// The noise wobble already in `pos` (RIBBON_RE §4.3): the line before
    /// noise is `pos − noise`.
    Vector3f noise{0, 0, 0};
};
/// A StarCraft II spline ribbon's curve as BUILD lays it (EDIT_MODE_SC2_EFFECTS_PLAN.md
/// X8c): the control points, the maps each record vector takes to its point (so
/// an editor runs them backwards), the samples and the noise BUILD adds to each,
/// and the section's up.
struct Sc2SplineCurve {
    Vector3f p[4] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
    /// `p[i] = transform_point(record, from[i]) + sag[i]`: emissionOffset by the
    /// emitter, emissionVector by the start turn and factor, endTangent by the
    /// end turn and factor, endOffset by the end turn.
    Matrix44f from[4] = {Matrix44f::identity(), Matrix44f::identity(), Matrix44f::identity(),
                         Matrix44f::identity()};
    Vector3f sag[4] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
    /// At `t = i / (samples − 1)`, without the noise; `noise` is what BUILD
    /// adds, and each sample's tangent, half width, twist and colour as it
    /// draws them. `rest` is the curve without its sag, when it has one.
    std::vector<Vector3f> samples;
    std::vector<Vector3f> noise;
    std::vector<Vector3f> tangents;
    std::vector<f32> halfWidths;
    std::vector<f32> twists;
    std::vector<Vector4f> colours;
    std::vector<Vector3f> rest;
    Vector3f up{0, 0, 1};
    /// The age its waves and sag read.
    f32 age = 0.0f;
};

/// @brief Per-frame camera state BUILD needs: billboard and camera-flattened
///        frames expand on the CPU here where retail's VS gets a constant.
///        The WC3 variant ignores it; headless callers pass a default.
struct RibbonBuildContext {
    Vector3f cameraDir = {0, -1, 0};
};

/// @brief One submittable ribbon: a vertex range plus the material state the
///        pipeline needs to pick a PSO. Emitted by the BUILD stage; the
///        service stamps `model`/`emitterId` after the fact.
struct RibbonDrawList {
    u32 model = 0;
    i32 emitterId = 0;
    i32 vertexOffset = 0;
    i32 vertexCount = 0;
    i32 priorityPlane = 0;
    i32 textureId = -1;
    i32 filterMode = 0;
    bool unshaded = false;
    bool twoSided = true;
    /// World of Warcraft: the strip's material and this frame's coordinates,
    /// `uv · uvScale − uvOffset` per texture.
    effects::WowRibbonMaterial wow;
    Vector2f uvScale[3] = {{1, 1}, {1, 1}, {1, 1}};
    Vector2f uvOffset[3] = {{0, 0}, {0, 0}, {0, 0}};
    /// SC2: index into the actor's M3SurfaceTable; -1 routes down the
    /// existing BLS path.
    i32 m3Surface = -1;
    /// The offsets index the SC2 stream (sc2::M3WorldVertex), not the
    /// `renderer::Vertex` one.
    bool sc2Stream = false;
    /// Strip head in world space — sort key for the back-to-front transparent
    /// pass, where ribbons interleave with geosets, particles and corn.
    Vector3f worldOrigin = {0, 0, 0};
};
} // namespace whiteout::flakes::renderer::ribbon

#pragma once

// ============================================================================
// The Effects workspace's gizmos (EDIT_MODE_EFFECTS_DESIGN.md §5): the active
// tool's shapes on the stage, drawn into the stage scene's overlay so they are
// depth-tested against what the stage draws, and its handles as marks in the
// view, the nearest one under the pointer taking the drag.
//
// A drag writes the payload field the form shows, live, and journals once on
// release (the form's recipe, §5.1); a keyed field is dragged as its whole
// track (§5.2). Handles are offered only on an effect that stands still:
// under Still, or with the stage held — a click on the effect holds it.
// Aim is the rotate gizmo for every kind, written through Turn Frame (§5.3 ④).
// ============================================================================

#include "edit/anim_sample.h"
#include "edit/effect_field_edit.h"
#include "edit/effect_gizmo_math.h"
#include "edit/effect_inspect.h"
#include "edit/node_edits.h"
#include "edit/ribbon_forecast_view.h"
#include "edit/scene_edits.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {
class EditSession;
struct StageDocument;
class WeightStroke; // effect_mesh_source.h
struct SpawnTriangle; // effect_spawn_preview.h
} // namespace whiteout::flakes::edit

namespace whiteout::flakes::tools {
struct CameraProjection;
}

namespace whiteout::flakes::renderer {
class SceneOverlay;
struct EffectInspect;
namespace model {
struct Actor;
}
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes {

struct UiContext;
class EffectStage;

class EffectOverlay {
public:
    EffectOverlay(UiContext& ctx, EffectStage& stage);
    ~EffectOverlay();

    /// One frame, after the panels have claimed their part of the mouse.
    void Build();
    /// Every frame Effects is not shown: the claim on the mouse goes, and a drag
    /// left in flight is put down, but in Nodes, where the drag is Nodes' half's.
    void StandDown();

    /// What Nodes hands Shape's handles (EDIT_MODE_SC2_EFFECTS_DESIGN.md
    /// §16.2): the selected system's frame in the main view, the view, and
    /// the transform gizmo's footprint on screen, which the handles give way to.
    struct NodesView {
        Matrix44f frame = Matrix44f::identity();
        const tools::CameraProjection* projection = nullptr;
        bool gizmo = false;
        ImVec2 gizmoCentre{0, 0};
        ImVec2 gizmoTips[3];
        bool gizmoRings = false;
        f32 gizmoRadius = 0.0f;
    };
    /// Nodes' half: the selected StarCraft II system's Shape handles, live
    /// beside the transform gizmo; null when the view has none to offer.
    void BuildNodes(const NodesView* view);
    /// A Shape handle under the pointer or held in Nodes last frame: the node
    /// overlay stands down for the frame, as it does for the wheel.
    bool ClaimsNodes() const {
        return nodesClaim_;
    }

    /// The left button is the overlay's: a handle under the pointer, a drag
    /// in flight, or a click that will hold the stage.
    bool WantsMouse() const {
        return wantsMouse_;
    }

    /// What the forecast found on the trail drawn last (X8b): the Warnings
    /// pane's list.
    const edit::TrailReport& Report() const {
        return report_;
    }

private:
    /// The value a handle edits: a `PRE2` payload field, and the property its
    /// track is keyed on. `Area` is a corner: width and length at once. Then a
    /// ribbon's: its span's two heights, its trail's life, its fall. Then a
    /// `PREM`'s longitude; its angles are dragged in degrees and stored in
    /// radians. Then a `PRE2`'s tail length, which no track keys.
    enum class Field : u8 {
        Width,
        Length,
        Latitude,
        Speed,
        Variation,
        Gravity,
        StartSize,
        MiddleSize,
        EndSize,
        Time,
        Area,
        Above,
        Below,
        TrailLife,
        Drop,
        Longitude,
        TailLength,
        // StarCraft II's (EDIT_MODE_SC2_PROFILE_PLAN.md S5.4): a `PAR_`'s shape,
        // spreads, aim and flight, a `RIB_`'s span and section, and a spline
        // ribbon's end tangent, whose three components one drag writes.
        Sc2OuterRadius,
        Sc2InnerRadius,
        Sc2ShapeX,
        Sc2ShapeY,
        Sc2ShapeZ,
        Sc2Horizontal,
        Sc2Vertical,
        Sc2Aim,
        Sc2Speed,
        Sc2Gravity,
        Sc2Span,
        Sc2Section,
        EndTangent,
        // A StarCraft II trail's (EDIT_MODE_SC2_EFFECTS_PLAN.md X8): Shape's tail
        // and spacing; Flight's aim, speed, gravity and drag; Look's three
        // sizes, its mid time, the end's twist and the section's edges.
        Sc2TrailLife,
        Sc2MaxLength,
        Sc2Divisions,
        Sc2LaunchAim,
        Sc2LaunchSpeed,
        Sc2LaunchGravity,
        Sc2LaunchDrag,
        Sc2SizeStart,
        Sc2SizeMiddle,
        Sc2SizeEnd,
        Sc2SizeMidTime,
        Sc2Twist,
        Sc2Edges,
        // Its Waves (X8b): each yaw or pitch wave's crest and period, the
        // trail's one phase, a noise or random wave's fan; and Field's noise.
        Sc2YawCrest,
        Sc2PitchCrest,
        Sc2YawPeriod,
        Sc2PitchPeriod,
        Sc2WavePhase,
        Sc2YawFan,
        Sc2PitchFan,
        Sc2NoiseAmplitude,
        Sc2NoiseEdge,
        // A spline ribbon's (X8c): its start, start tangent and end points (the
        // end tangent is EndTangent's), the two factors Shift drags, and the
        // cones' amplitudes, the start's waves and the end's.
        Sc2SplineStart,
        Sc2SplineStartTangent,
        Sc2SplineEnd,
        Sc2SplineStartFactor,
        Sc2SplineEndFactor,
        Sc2ConeStartYaw,
        Sc2ConeStartPitch,
        Sc2ConeEndYaw,
        Sc2ConeEndPitch,
        // A `PAR_`'s shape (X2): the inner extents, a box's corner, a plane's
        // corner, a spline's bounds, its points and the arrows that move them.
        Sc2InnerX,
        Sc2InnerY,
        Sc2InnerZ,
        Sc2ShapeCorner,
        Sc2PlaneCorner,
        Sc2SplineLower,
        Sc2SplineUpper,
        Sc2SplinePoint,
        Sc2SplineAxis,
        // A `PAR_`'s Flight and Field (X4): the speed range's diamond, drag's
        // bar, the two end dots, the kill sphere's radius, the noise's edge
        // along the flight, and the first rebound's apex and landing.
        Sc2SpeedRange,
        Sc2Drag,
        Sc2Lifetime,
        Sc2LifetimeRange,
        Sc2KillRadius,
        Sc2FlightNoiseEdge,
        Sc2Bounce,
        Sc2Friction,
        // Its Look (X5): each sample's size and turn, the size's mid time, a
        // tail's end, the facing arrow and a pinned quad's leading edge.
        Sc2LookSizeStart,
        Sc2LookSizeMiddle,
        Sc2LookSizeEnd,
        Sc2LookTurnStart,
        Sc2LookTurnMiddle,
        Sc2LookTurnEnd,
        Sc2LookMid,
        Sc2LookTail,
        Sc2LookFacing,
        Sc2LookOffset,
        Count
    };
    /// How a handle is drawn (§5.3's table); a ring is an inner handle
    /// waiting on the outer surface (X2).
    enum class Mark : u8 { Dot, Diamond, Arrow, Bar, Ring };

    struct Handle {
        Field field = Field::Width;
        Vector3f at{0, 0, 0};
        ImVec2 screen{0, 0};
        /// Which side of a two-sided handle: the opposite edge, the lower bar.
        bool mirrored = false;
        Mark mark = Mark::Dot;
        /// A square's own axes, the plane its size is solved in; for the
        /// others `up` is the handle's direction: the latitude handle's side,
        /// the gravity arrow's, the variation bars' axis and the tail's.
        Vector3f right{0, 0, 0};
        Vector3f up{0, 0, 0};
        /// A trail's Look handle: the node it stands on, and the strip's
        /// across there, which its size, twist and edges are solved by.
        Vector3f centre{0, 0, 0};
        Vector3f across{0, 0, 0};
        /// Which of its field's handles: a box's face, a spline's point.
        u32 index = 0;
        /// An inner handle on the outer surface while the shell is off.
        bool hollow = false;
        /// A spline point in the pick.
        bool picked = false;
    };

    /// What the flight is drawn from, captured at the grab with the frame.
    struct Flight {
        f32 speed = 0.0f;
        f32 gravity = 0.0f;
        f32 lifespan = 0.0f;
        f32 time = 0.0f;
        Vector3f zG{0, 0, 1};
        Vector3f forward{0, 0, 1};
    };

    void BuildPre2(edit::EditSession& session, u32 node, const edit::Basis& s, const ImVec2& pointer, bool offered);
    /// A `PREM`'s Spread and Flight (§5.6), in the node's frame @p s.
    void BuildPrem(edit::EditSession& session, u32 node, const edit::Basis& s, const ImVec2& pointer, bool offered);
    /// Aim (§5.3 ④): the rotate gizmo on the emitter's frame @p nodeFrame,
    /// its turn solved in the stage's parent basis at @p when.
    void BuildAim(edit::EditSession& session, u32 node, u32 stageNode, const Matrix44f& nodeFrame,
                  const Matrix44f& toRender, const edit::PoseTime& when, bool offered);
    /// Show's other effects (§3.6): a small beacon each, drawn in the scene so
    /// it hides behind what stands in front, a click selecting it. True while
    /// one is under the pointer.
    bool BuildBeacons(edit::EditSession& session, u32 effect, const edit::StageDocument& stage,
                      const edit::NodePose& pose, const Matrix44f& toRender, const ImVec2& pointer);
    /// A `PAR_`'s Shape, Spread and Flight (S5.4), in the emitter frame @p s,
    /// into @p overlay through @p projection: @p tool's handles, and with
    /// @p lines its shapes (Nodes draws them as the node's body).
    void BuildSc2Particle(edit::EditSession& session, u32 node, const edit::Basis& s, const ImVec2& pointer,
                          bool offered, renderer::SceneOverlay& overlay, const tools::CameraProjection& projection,
                          u32 tool, bool lines);
    /// A mesh emitter's sources on the stage (X3, D§3.5): Weight or Density
    /// over them as the stage poses them, Pick sections over the model's
    /// ghost, and Paint's brush; @p pose and @p toRender are the stage's.
    void BuildSc2Mesh(edit::EditSession& session, u32 node, u32 stageNode, const edit::StageDocument& stage,
                      const edit::NodePose& pose, const Matrix44f& toRender, const tools::CameraProjection& projection,
                      const ImVec2& pointer, bool offered);
    /// A mesh emitter's source triangles where the stage poses them, in the
    /// stage document's space, their red the model's (X3).
    std::vector<edit::SpawnTriangle> Sc2SourceTriangles(const edit::EditSession& session, u32 stageNode,
                                                        const edit::StageDocument& stage,
                                                        const edit::NodePose& pose) const;
    /// Direction (X4, D§4): the launch rule's drawing and the cone's handles.
    void BuildSc2Direction(edit::EditSession& session, u32 node, const edit::Basis& s, f32 slant,
                           renderer::SceneOverlay& overlay, const tools::CameraProjection& projection, u32 tool,
                           bool all, std::vector<Handle>& handles);
    /// Field (X4, D§5.4-§5.5, §10.3): the kill sphere, the noise's tube and a
    /// noisy flight, and the bounce's arcs.
    /// Look (X5, D§6-§7): the particle at birth, the size's mid and death as
    /// the runtime builds it, a model particle as it poses one; its handles.
    void BuildSc2Look(edit::EditSession& session, u32 node, const edit::Basis& s, const edit::Sc2Flight& flight,
                      renderer::SceneOverlay& overlay, const tools::CameraProjection& projection, u32 tool, bool all,
                      std::vector<Handle>& handles);
    void BuildSc2Field(edit::EditSession& session, u32 node, const edit::Basis& s, const edit::Sc2Flight& flight,
                       f32 longest, renderer::SceneOverlay& overlay, const tools::CameraProjection& projection, u32 tool,
                       bool all, std::vector<Handle>& handles);
    /// A spline shape's points grabbed (X2): the pick, what Joined and Smooth
    /// carry with it, and where the pointer took hold; then each drag frame.
    void BeginSplineDrag(edit::EditSession& session, u32 node, const Handle& handle, const Vector3f& rayOrigin,
                         const Vector3f& rayDir);
    /// @p step: the length snap, when @p snap.
    void MoveSplinePoints(f32 step, bool snap, const Vector3f& rayOrigin, const Vector3f& rayDir);
    /// A Shape handle's field, and back (X2).
    static Field ShapeField(edit::Sc2ShapeValue value);
    static edit::Sc2ShapeValue ShapeValue(Field field);
    /// A StarCraft II trail (X8): its forecast in every tool, and Shape's,
    /// Flight's and Look's shapes and handles, in the emitter frame @p s.
    void BuildSc2Trail(edit::EditSession& session, u32 node, u32 stageNode, const edit::Basis& s,
                       const ImVec2& pointer, bool offered);
    /// A StarCraft II spline ribbon (X8c): the runtime's curve in every tool,
    /// and Curve's, Waves', Look's and Field's shapes and handles.
    void BuildSc2Spline(edit::EditSession& session, u32 node, const edit::Basis& s, const ImVec2& pointer,
                        bool offered);
    /// The spline's curve at the playhead from the cache or the runtime; with
    /// @p waves its cones and its sweep too.
    const renderer::ribbon::RibbonForecast* Sc2SplineForecast(edit::EditSession& session, u32 node, bool waves);
    /// The trail's forecast at the playhead, from the cache or a fresh replay;
    /// null where there is none (Hand with the button down, no runtime). With
    /// @p divisionsScale, the strip laid that many times as densely, in
    /// @p cache: the wave as authored.
    const renderer::ribbon::RibbonForecast* Sc2Forecast(edit::EditSession& session, u32 node, u32 stageNode,
                                                        f32 divisionsScale = 1.0f, edit::ForecastCache* cache = nullptr);
    /// A ribbon's Span, Length and Fall (§5.4), in the node's own frame @p b.
    void BuildRibbon(edit::EditSession& session, u32 node, u32 stageNode, const edit::Basis& b,
                     renderer::model::Actor& actor, const ImVec2& pointer, bool offered);
    /// A PopcornFX effect's Scale ring (§5.5 ①): the measured radius, facing
    /// the eye, its drag a factor on the node's scale.
    void BuildCorn(edit::EditSession& session, u32 node, const edit::Basis& b, renderer::model::Actor& actor,
                   bool offered);
    /// Where the emitter's origin was, now and then back a step at a time for
    /// @p seconds: the route (§5.4), in render space.
    std::vector<Vector3f> RouteBack(u32 stageNode, const renderer::model::Actor& actor, f32 seconds) const;
    /// The handles projected, and the one under the pointer when they are
    /// offered; -1 for none.
    i32 PickHandle(std::vector<Handle>& handles, const ImVec2& pointer, bool offered,
                   const tools::CameraProjection& projection) const;
    /// The marks, the drag in flight or the one a click begins, and the
    /// readout plate; @p values holds what each field plays now.
    void RunHandles(edit::EditSession& session, u32 node, const std::vector<Handle>& handles, i32 hot,
                    const ImVec2& pointer, bool offered, const tools::CameraProjection& projection,
                    const f32 (&values)[static_cast<usize>(Field::Count)]);
    /// The lenses on (§6), over the stage (effect_lenses.cpp).
    void BuildLenses(edit::EditSession& session, u32 effect, u32 stageNode, const edit::Basis& s,
                     renderer::SceneOverlay& overlay, renderer::model::Actor& actor);
    /// A StarCraft II system's own lenses (X7, D§14): Births, Velocity,
    /// Collisions, Draw order and Children, from what E-S1 read.
    void BuildSc2Lenses(edit::EditSession& session, u32 effect, const edit::Basis& s,
                        const ::whiteout::models::wem::Sc2ParticleEmitterPayload& p,
                        const renderer::EffectInspect& inspect, const tools::CameraProjection& projection);
    /// @p node's @p property at the stage's playhead when it is keyed, else @p rest.
    f32 PlayingValue(const edit::EditSession& session, u32 node, u32 property, f32 rest) const;
    /// The value under the ray, as the handle reads it; for `Area`, `second`
    /// takes the length.
    std::optional<f32> Solve(const Handle& handle, const Vector3f& rayOrigin, const Vector3f& rayDir,
                             f32* second) const;
    void BeginDrag(edit::EditSession& session, u32 node, const Handle& handle, const Vector3f& rayOrigin,
                   const Vector3f& rayDir);
    void Drag(f32 value, f32 second);
    /// Ends a drag the workspace was left in: committed while its session is
    /// still the one edited, else dropped.
    void Drop(edit::EditSession* session);

    UiContext& ctx_;
    EffectStage& stage_;
    bool wantsMouse_ = false;

    /// Nodes' view while its half builds, and whether its handles held the
    /// mouse; a drag begun there.
    const NodesView* nodesView_ = nullptr;
    bool nodesClaim_ = false;
    bool dragInNodes_ = false;

    // ---- The drag in flight ----
    bool dragging_ = false;
    Handle held_;
    std::optional<edit::EffectFieldEdit> edit_;
    /// The field's value and the solve under the pointer at the grab: a drag
    /// moves the value by what the solve moves, so grabbing never jumps it.
    f32 grabValue_ = 0.0f;
    f32 grabSecond_ = 0.0f;
    f32 grabSolve_ = 0.0f;
    f32 grabSolveSecond_ = 0.0f;
    /// The frame and the flight the drag is solved in, as they stood at the
    /// grab (§5.1).
    edit::Basis grabFrame_;
    Flight grabFlight_;
    /// A ribbon's route, life and gravity at the grab.
    std::vector<Vector3f> grabRoute_;
    f32 grabLife_ = 0.0f;
    f32 grabGravity_ = 0.0f;
    /// A `PREM`'s longitude ring, its height up the axis at the grab.
    f32 grabRing_ = 0.0f;
    /// The held field is a `PREM` angle or a `PAR_` spread: the drag's degrees
    /// are stored as radians.
    bool radians_ = false;
    /// Render units per document unit: StarCraft II's numbers are its own.
    f32 unit_ = 1.0f;
    /// A `PAR_`'s flight, aim and reach at the grab, and the third component a
    /// vector handle solves to.
    edit::Sc2Flight grabSc2_;
    f32 grabYaw_ = 0.0f;
    f32 grabPitch_ = 0.0f;
    f32 grabSlant_ = 0.0f;
    f32 grabSectionSize_ = 0.0f;
    f32 grabThird_ = 0.0f;
    f32 grabSolveThird_ = 0.0f;
    f32 pendingThird_ = 0.0f;
    mutable f32 third_ = 0.0f;
    /// A spline ribbon's curve at the grab, which its points run backwards
    /// through; Shift's record and factor.
    renderer::ribbon::Sc2SplineCurve grabCurve_;
    Vector3f grabSplineRecord_{0, 0, 0};
    f32 grabSplineFactor_ = 1.0f;
    /// A `PAR_`'s shape at the grab (X2), which its handles solve against; a
    /// spline's points in flight, every point and the grabbed one's place at
    /// the grab, where the pointer took hold, and the tangent Smooth mirrors.
    edit::Sc2Shape grabShape_;
    std::optional<edit::SplinePointsDrag> splineDrag_;
    std::vector<Vector3f> splineGrabPoints_;
    Vector3f splineGrabAt_{0, 0, 0};
    Vector3f splineGrabHit_{0, 0, 0};
    f32 splineGrabT_ = 0.0f;
    std::optional<edit::SplineNeighbour> splineMirror_;
    u32 splineTangent_ = 0;
    /// The node a hollow handle turns the shell on for.
    u32 shapeNode_ = ~0u;
    /// A mesh emitter's Paint stroke in flight, and Pick's marquee.
    std::unique_ptr<edit::WeightStroke> weightStroke_;
    bool meshMarquee_ = false;
    ImVec2 meshMarqueeFrom_{0, 0};
    /// A `PAR_`'s Flight and Field at the grab (X4): the reach per unit of
    /// speed, the time a life's dot slides to, drag's bar and the speed across
    /// gravity it is solved with, the first contact and what bounces there.
    f32 grabPerSpeed_ = 1.0f;
    /// The emitter frame's scale the arm draws in, and its units at the grab.
    f32 sc2FrameScale_ = 1.0f;
    edit::Sc2FlightUnits grabUnits_;
    f32 grabUntil_ = 1.0f;
    edit::Sc2Asymptote grabAsymptote_;
    f32 grabAcrossSpeed_ = 0.0f;
    Vector3f grabContact_{0, 0, 0};
    f32 grabBounce_ = 0.0f;
    f32 grabFriction_ = 0.0f;
    u32 grabDie_ = 0;
    f32 grabLongest_ = 0.0f;
    /// Look's at the grab, per handle index (the three samples, then a tail,
    /// an offset or the facing): the record's value and the handle's reach.
    f32 grabLookKey_[4] = {0, 0, 0, 0};
    f32 grabLookReach_[4] = {1, 1, 1, 1};
    /// What Build hands the particle arm in the Effects workspace: the stage,
    /// its pose and the node, a mesh emitter's sources posed there (Direction's
    /// normals), the emitter's velocity, and the clock its waves read.
    struct Sc2StageView {
        const edit::StageDocument* stage = nullptr;
        const edit::NodePose* pose = nullptr;
        u32 stageNode = ~0u;
        Matrix44f toRender = Matrix44f::identity();
        Vector3f emitterVelocity{0, 0, 0};
        f32 waveClock = 0.0f;
        /// The matrix the runtime gave the emitter and the stage's view, which
        /// Look builds its samples for; the runtime id its children carry.
        Matrix44f frame = Matrix44f::identity();
        Matrix44f worldToView = Matrix44f::identity();
        /// A model particle's child alive on the stage: its box, and what it
        /// adds below the pose (its world scale and basis).
        bool child = false;
        Vector3f childMin{0, 0, 0};
        Vector3f childMax{0, 0, 0};
        Matrix44f childChain = Matrix44f::identity();
    };
    const Sc2StageView* sc2Stage_ = nullptr;
    std::string readout_;

    // ---- Aim, and the Scale ring: one placement capture, on the session that began it ----
    std::optional<edit::ScenePlaceEdit> aimCapture_;
    edit::NodeSolveFrame aimFrame_;
    Matrix44f aimToRender_ = Matrix44f::identity();
    edit::EditSession* captureSession_ = nullptr;

    // ---- The Scale ring: the radius over the last second, and its drag ----
    std::deque<std::pair<f64, f32>> cornRadii_;
    u32 cornEffect_ = ~0u;
    std::optional<edit::ScenePlaceEdit> cornCapture_;
    f32 cornGrab_ = 0.0f;
    f32 cornValue_ = 0.0f;

    // ---- A StarCraft II trail's forecast, and what its handles solve against ----
    edit::ForecastCache forecast_;
    /// The forecast at the grab, which every trail handle solves against.
    renderer::ribbon::RibbonForecast grabForecast_;
    /// The emitter matrix's scale (a length-ended cut scales with it), the
    /// launch at the grab, and the segment its speed and gravity solve on.
    f32 grabRowScale_ = 1.0f;
    f32 grabMass_ = 1.0f;
    f32 grabDrag_ = 1.0f;
    f32 grabLaunchSpeed_ = 0.0f;
    Vector3f grabLaunchDir_{0, 0, 1};
    Vector3f grabSegmentBirth_{0, 0, 0};
    f32 grabSegmentAge_ = 0.0f;
    bool grabSwap_ = false;
    /// Edges, a whole number: the node's properties at the grab, committed once.
    std::optional<edit::NodeProps> propsBefore_;
    u32 propsNode_ = ~0u;
    /// Waves' grab, yaw's and pitch's: the crest segment's birth point, its age
    /// and birth, the curve it took there, the wave's curve and frequency, and
    /// whether its ruler spans half a period. The phase, and the fan's apex.
    struct WaveGrab {
        Vector3f birth{0, 0, 0};
        f32 age = 0.0f;
        f32 birthU = 0.0f;
        f32 curve = 1.0f;
        ::whiteout::models::wem::Sc2WaveCurve type = ::whiteout::models::wem::Sc2WaveCurve::None;
        f32 frequency = 0.0f;
        bool half = false;
    };
    WaveGrab grabWaves_[2];
    /// The trail's emitter matrix inverted, as the runtime turned its
    /// launches: the aim's and the waves' solves undo a bone's scale too.
    Matrix44f grabToLocal_ = Matrix44f::identity();
    f32 grabTrailYaw_ = 0.0f;
    f32 grabPhase_ = 0.0f;
    /// The waves a phase drag moves, named for its readout.
    std::string phaseMoves_;
    Vector3f grabFanFrom_{0, 0, 0};
    /// Field's grab: the noise's mute at the amplitude handle's node.
    f32 grabNoiseMute_ = 1.0f;
    /// What the forecast found on the trail drawn last, and the wave as
    /// authored beside a coarse one: a forecast at 8 × Divisions.
    edit::TrailReport report_;
    edit::ForecastCache authored_;

    // ---- The Bounds lens's window; Paths' memory off the closed form ----
    edit::BoundsWindow bounds_;
    edit::SeenPaths seenPaths_;
    u32 boundsEffect_ = ~0u;
    /// The Births lens's last two seconds (X7): each birth by its identity
    /// (its birth time over its spawn point), where, and when it was first seen.
    struct Birth {
        u64 id = 0;
        Vector3f at{0, 0, 0};
        f64 seen = 0.0;
    };
    std::deque<Birth> births_;
    std::unordered_set<u64> birthIds_;
};

} // namespace whiteout::flakes

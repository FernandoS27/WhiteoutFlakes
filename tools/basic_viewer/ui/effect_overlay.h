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
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <deque>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {
class EditSession;
struct StageDocument;
} // namespace whiteout::flakes::edit

namespace whiteout::flakes::tools {
struct CameraProjection;
}

namespace whiteout::flakes::renderer {
class SceneOverlay;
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

    /// One frame, after the panels have claimed their part of the mouse.
    void Build();

    /// The left button is the overlay's: a handle under the pointer, a drag
    /// in flight, or a click that will hold the stage.
    bool WantsMouse() const {
        return wantsMouse_;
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
        Count
    };
    /// How a handle is drawn (§5.3's table).
    enum class Mark : u8 { Dot, Diamond, Arrow, Bar };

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
    /// A `PAR_`'s Shape, Spread and Flight (S5.4), in the emitter frame @p s.
    void BuildSc2Particle(edit::EditSession& session, u32 node, const edit::Basis& s, const ImVec2& pointer,
                          bool offered);
    /// A `RIB_`'s Span and Section, and a spline ribbon's curve and end
    /// tangent, its bone posed as the stage plays it.
    void BuildSc2Ribbon(edit::EditSession& session, u32 node, u32 stageNode, const edit::StageDocument& stage,
                        const edit::NodePose& pose, const Matrix44f& nodeFrame, const Matrix44f& toRender,
                        const edit::Basis& s, const ImVec2& pointer, bool offered);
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
    /// A spline ribbon's end tangent at the grab: where it stood, its bone's
    /// frame inverted, the SRIB turn, and the factor it is drawn at.
    Vector3f grabTangentAt_{0, 0, 0};
    Matrix44f grabBoneInverse_ = Matrix44f::identity();
    Matrix44f grabSribInverse_ = Matrix44f::identity();
    f32 grabEndFactor_ = 0.0f;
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

    // ---- The Bounds lens's window ----
    edit::BoundsWindow bounds_;
    u32 boundsEffect_ = ~0u;
};

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// RibbonEmitter — one trail, simulated the way Blizzard's CRibbonEmitter does.
//
// Warcraft III and World of Warcraft 12.1 share the element, the lifespan and
// the strip; how a trail takes its points and how the strip is mapped differ,
// and core::RibbonBehavior (core/ribbon_dialect.h), which rides on the desc,
// names those differences.
//
// StarCraft II is the general form of the same machine (RIBBON_SERVICE.md §1),
// so it is a second set of stage variants rather than a second class: emitters
// stay value-stored in the service's ordered map, and which variant runs is
// DATA — `desc_.family`, read once per tick in Update and once in BuildStage.
//
// Where the pieces live:
//   ribbon_constants.h    named literals, channel orders, technique enums
//   ribbon_types.h        element / state / draw-list
//   ribbon_desc.h         the statics + the two DescFrom*Config converters
//   ribbon_sc2_runtime.h  what an SC2 ribbon keeps between frames
//   ribbon_stages_sc2.h   the oracle-gated kernels
//   ribbon_emitter.cpp    Update/SetState + the WC3 stages and the WoW tick
//   ribbon_tick_sc2.cpp   the SC2 tick stages and the spline tick
//   ribbon_build.cpp      all three BUILD paths + the shared section expander
// ============================================================================

#include "constants.h"
#include "renderer/ribbon/ribbon_constants.h"
#include "renderer/ribbon/ribbon_desc.h"
#include "renderer/ribbon/ribbon_sc2_runtime.h"
#include "renderer/ribbon/ribbon_stages_sc2.h"
#include "renderer/ribbon/ribbon_types.h"
#include "renderer/sc2/sc2_world_vertex.h"
#include "types.h"
#include "whiteout/flakes/types.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace whiteout::flakes::renderer::ribbon {

using M3WorldVertex = ::whiteout::flakes::renderer::sc2::M3WorldVertex;

/// @brief One step of `InitInterpDeltas`' fractional edge carry (the WC3
///        family; SC2 runs the game's sub-step clock instead, O5d): accumulate
///        `rate·dt`, lay `floor()` of it, keep the fraction.
///
/// Operand order is the client's, because it is pixel-golden: the span is a
/// reciprocal MULTIPLY, not a divide, and edge *n* takes
/// `(f32)n - carryAtEntry` exactly as the client's `newEdgeTime` accumulator
/// does. @p carry is advanced whether or not the caller lays anything.
struct EmissionBurst {
    i32 count = 0;          ///< Segments whose interval lapsed this step.
    f32 carryAtEntry = 0;
    f32 ooSpan = 1.0f;      ///< Reciprocal of `rate·dt`, or 1 for a degenerate step.

    /// Where edge @p n (1-based) falls between the previous and current pose.
    f32 Fraction(i32 n) const {
        return std::clamp((static_cast<f32>(n) - carryAtEntry) * ooSpan, 0.0f, 1.0f);
    }
};

inline EmissionBurst AdvanceEmissionCarry(f32& carry, f32 dt, f32 rate) {
    EmissionBurst b;
    b.carryAtEntry = carry;
    const f32 end = carry + dt * rate;
    const f32 span = end - carry;
    b.count = static_cast<i32>(std::floor(end));
    b.ooSpan = (span > kVectorEpsilon) ? 1.0f / span : 1.0f;
    carry = end - std::floor(end);
    return b;
}

/// @brief The SC2 resume joint (`AppendAndMaintain` 0x1029615C0, oracle O17):
///        an emitter starting again over a live trail appends a copy of the
///        trail's newest element and a copy of the new head, both at zero size
///        and zero alpha, then the head. The strip bridges the gap at zero width.
inline void AppendResumeJoint(std::vector<RibbonElement>& trail, const RibbonElement& head) {
    const auto invisible = [](RibbonElement e) {
        e.size3 = {0, 0, 0};
        for (Vector4f& c : e.color3)
            c.w = 0.0f;
        return e;
    };
    const RibbonElement tail = invisible(trail.back());
    trail.push_back(tail);
    trail.push_back(invisible(head));
    trail.push_back(head);
}

/// @brief The emitter matrix's scale as the SC2 ribbon reads it: the length of
///        its longest row (`CRibbon_Init` and the head stage; oracle O4c).
inline f32 MaxRowLength(const Matrix44f& m) {
    f32 best = 0.0f;
    for (int r = 0; r < 3; ++r)
        best = (std::max)(best, m.data[r][0] * m.data[r][0] + m.data[r][1] * m.data[r][1] +
                                    m.data[r][2] * m.data[r][2]);
    return std::sqrt(best);
}

class RibbonEmitter {
public:
    RibbonEmitter() = default;
    explicit RibbonEmitter(const RibbonDesc& desc) {
        SetDesc(desc);
    }

    /// @brief Install the statics. Allocates the SC2 runtime block for an SC2
    ///        desc and drops it otherwise, so `sc2_` and `desc_.family` cannot
    ///        disagree about which machine this emitter is.
    void SetDesc(const RibbonDesc& d);
    const RibbonDesc& Desc() const {
        return desc_;
    }
    const RibbonBehavior& Behavior() const {
        return desc_.behavior;
    }

    /// @brief Push this frame's sampled pose. Shifts curr → prev; the first
    ///        call seeds both and arms emission (the client's `posSet` flag).
    void SetState(const RibbonState& st);
    const RibbonState& State() const {
        return state_;
    }

    /// @brief One simulation tick. Runs the family's stage variants — the WC3
    ///        family in the client's own order (retire → emit → move).
    void Update(f32 dt);

    /// @brief One SC2 tick on an explicit clock: the frame's whole
    ///        milliseconds, the wall clock and the frame number
    ///        `CElementBased_Tick` reads. Update(dt) makes them from the
    ///        emitter's own counters; the oracle replays hand the game's in.
    void UpdateSc2At(i32 dtMs, i32 nowMs, i32 frameIndex);

    /// @brief The SC2 runtime block, read-only (null for the WC3 family).
    const Sc2Runtime* Sc2State() const {
        return sc2_.get();
    }

    /// @brief The force fields the next SC2 tick collects from: this ribbon's
    ///        own model's and the scene's whole list. Good for that tick alone.
    /// The scene's graphics quality for the next tick (E-S3).
    void SetQualitySc2(i32 quality) {
        if (sc2_)
            sc2_->quality = quality;
    }
    void SetForceFieldsSc2(
        std::span<const ::whiteout::flakes::renderer::sc2::ForceFieldInstance> model,
        std::span<const ::whiteout::flakes::renderer::sc2::ForceFieldInstance* const> world) {
        if (!sc2_)
            return;
        sc2_->modelFields = model;
        sc2_->worldFields = world;
    }
    /// @brief Keep the replay seed after each of the last @p ticks ticks
    ///        (EDIT_MODE_SC2_EFFECTS_PLAN.md X8), for a forecast to start from
    ///        mid-run. 0 keeps none; a reset keeps the setting, not the seeds.
    void KeepReplayHistory(u32 ticks) {
        historyTicks_ = ticks;
    }
    /// @brief The seed @p ticksBack ticks before the latest (0: after the
    ///        latest tick). False when it is not kept that far back.
    bool ReplaySeedAt(u32 ticksBack, ReplaySeed& out) const;
    /// @brief Overwrite this emitter's carried clocks with @p seed: a replay's
    ///        first tick, so the rest continues as the live emitter did.
    void ApplyReplaySeed(const ReplaySeed& seed);

    /// @brief Record every EmitSegments call into @p sink (null stops). For
    ///        the O5d replay; nothing else reads it.
    void TraceSc2(std::vector<sc2::EmitSegmentsRecord>* sink) {
        sc2Trace_ = sink;
    }

    /// @brief The BUILD stage: append this emitter's triangles and one draw
    ///        record per pass (WC3: one per layer; SC2: one, with m3Surface).
    ///        Returns the vertex count added; records carry offsets relative
    ///        to `out`'s state at entry and zeroed model/emitterId for the
    ///        caller to stamp.
    /// An SC2 emitter writes into @p sc2Out when it is given one (the M3
    /// material's own vertex, SC2_RENDER_PLAN.md D1) and marks its draws so;
    /// without one, its strip is projected onto @p out.
    i32 BuildStage(const RibbonBuildContext& ctx, std::vector<Vertex>& out,
                   std::vector<RibbonDrawList>& outDraws,
                   std::vector<M3WorldVertex>* sc2Out = nullptr) const;

    /// @brief Append this emitter's WC3-family triangles. Returns the vertex
    ///        count added.
    i32 BuildStrip(std::vector<Vertex>& out) const;

    const std::vector<RibbonElement>& Edges() const {
        return edges_;
    }
    /// @brief An SC2 trail's nodes as BUILD makes them, oldest first, before
    ///        the cross-section: the four node steps over a copy of the live
    ///        elements (the live head appended while it emits). Empty when the
    ///        strip has fewer than two, and for a WC3 ribbon or a spline.
    void Sc2Nodes(std::vector<Sc2Node>& nodes) const;
    /// @brief The same, and where a replay past the cut (`Replay::extension`)
    ///        finds the true one. With @p trueStrip, a replay's strip as the
    ///        live trail holds it: what it kept past the true end left out,
    ///        cut where the live one is.
    void Sc2Nodes(std::vector<Sc2Node>& nodes, Sc2Cut& cut, bool trueStrip = false) const;
    /// @brief An SC2 spline ribbon's curve as BUILD lays it this frame; false
    ///        for a trail.
    bool SplineCurveSc2(Sc2SplineCurve& out) const;
    /// @brief Where an SC2 segment is now, in its own space: the stored
    ///        position on Legacy, the closed form otherwise.
    Vector3f Sc2SegmentPosition(const RibbonElement& e) const {
        return ElementMotionSc2(e).pos;
    }
    bool PositionSeeded() const {
        return posSet_;
    }

    /// @brief The lifespan the simulation actually uses — floored or raw per
    ///        RibbonBehavior::floorLifespan.
    f32 SimLifespan() const;

    /// @brief World of Warcraft: where the coordinate offsets of the second and
    ///        third texture start, which the client draws at random for each
    ///        emitter (`0x1419B45F0`). The first starts at 0.
    void SeedUvOffsets(u32 seed);

    /// @brief Drop the live trail and re-arm seeding, keeping the emitter
    ///        registered. What a rewind needs: emitters are registered once at
    ///        spawn, so RibbonService::Clear would retire them for good.
    void ResetTrail() {
        edges_.clear();
        accumEmission_ = 0;
        posSet_ = false;
        updatedOnce_ = false;
        std::copy(std::begin(uvStart_), std::end(uvStart_), std::begin(uvOffset_));
        // Every SC2 clock at once — the block IS the list, so a field added to
        // the runtime cannot be forgotten here.
        if (sc2_)
            *sc2_ = Sc2Runtime{};
    }

private:
    bool ShouldEmit(f32 dt) const;

    /// Shared per-tick context the stages hand each other. `emittedHead` is
    /// written by EMIT and read by MOVE (a head placed this frame is not aged).
    struct TickCtx {
        f32 dt = 0;
        f32 lifeSpan = 0;
        bool emittedHead = false;
    };

    // -- WC3 family (ribbon_emitter.cpp) --------------------------------------
    void TickWc3(f32 dt);
    void PrepWc3(TickCtx& t, f32 dt);
    void RetireWc3(const TickCtx& t);
    void EmitWc3(TickCtx& t);
    void MoveWc3(const TickCtx& t);
    /// An edge at the current pose, as wide as the state says.
    RibbonElement EdgeAtPose() const;
    i32 BuildStageWc3(std::vector<Vertex>& out,
                      std::vector<RibbonDrawList>& outDraws) const;

    // -- World of Warcraft 12.1 (RibbonBehavior::pointPerUpdate) ---------------
    /// `CRibbonEmitter_Update` 0x1419B5D70 and its caller: a point while
    /// visible, the ages, the retirement and the coordinates' scroll.
    void TickWow(f32 dt);
    /// 0x1419B4990: the newest point follows the pose, and stays where it was
    /// once the emitter has moved on from the one before it.
    void LayPointWow();
    /// The strip mapped by length (RibbonBehavior::mapByLength).
    i32 BuildStripByLength(std::vector<Vertex>& out) const;

    // -- SC2 family (ribbon_tick_sc2.cpp) -------------------------------------
    // The game's clock (O5c/O5d): `CElementBased_Tick` (sc2::TickRibbon) plans
    // the frame's 60/30/15 Hz sub-steps, EmitSegments marches headU and the
    // head through them, UpdateEmit (sc2::EmitGate) says each step how many
    // elements to append, and Update runs the technique's simulator on them.
    void TickSc2(f32 dt);
    /// EmitSegments (slot 28): the sub-steps of one plan.
    void EmitSegmentsSc2(const sc2::StepPlan& plan);
    /// UpdateEmit's inputs at this sub-step.
    sc2::EmitGateInputs GateInputsSc2(f32 dt) const;
    /// Update (slot 29) → Simulate_TypeN: append @p tiles elements, integrate
    /// a CPU technique, retire.
    void SimulateSc2(f32 dt, i32 tiles);
    /// `Tick`'s force-field collection (OP16b), once per tick that runs: armed
    /// by a nonzero fallback pair, moved into emitter space for a local trail
    /// unless @p worldRecords (the spline, which sags in world space).
    void CollectFieldsSc2(bool worldRecords);
    /// The emitter matrix in SC2 units, which the fields are measured against.
    std::array<f32, 16> Sc2WorldMatrix() const;
    /// AppendAndMaintain: one head, or the resume joint and the head (O17),
    /// within the game's element cap.
    void AppendSc2(i32 tiles);
    /// Time mode retires on deathU per technique; length mode walks the arc.
    void RetireSc2();
    void RetireLengthSc2();
    /// A replay past the true end: what the retirement took of `retiring` (the
    /// trail before it) moves to `beyond`, which then retires at the farther
    /// death or cut.
    void KeepBeyondSc2(bool lengthMode);
    /// Legacy per-segment Euler integration (Simulate_Type4): advance each
    /// element's velocity/position semi-implicitly under gravity, then
    /// (CollideTerrain) sweep it against the ground query and reflect off the
    /// surface, then apply drag damping — the binary's integrate/collide/drag
    /// order. Collision is the grid stand-in for the map colliders. The newest
    /// is the head and sits still while the ribbon emits (O7).
    void IntegrateLegacySc2(f32 dt);
    /// An element's position and velocity now, in its own space: the stored
    /// ones for Legacy, the closed-form drag displacement otherwise.
    struct ElementMotion {
        Vector3f pos, vel;
    };
    ElementMotion ElementMotionSc2(const RibbonElement& e) const;
    /// Push this tick's emitter motion into the 8-tap ring and recompute the
    /// runtime's smoothed velocity. No-op unless inheriting.
    void UpdateSmoothedVelocitySc2(f32 dt);
    /// Build one segment at the live emitter pose, birthU-stamped (the
    /// UpdateHeadSegment field write). Used both for committed history and for
    /// the live head BUILD synthesises each frame.
    RibbonElement MakeSegmentSc2(f32 birthU) const;
    /// Fold the inherited parent velocity in, then apply the stationary floor —
    /// the two steps both anchoring modes run, in the binary's order. @p dir is
    /// the emission direction in the ELEMENT's own space, which is what a
    /// degenerate velocity is replaced by.
    void ApplyInheritAndStationaryFloor(Vector3f& velocity, const Vector3f& dir,
                                        SimTechnique tech) const;
    /// Spline tick (Simulate_Spline, RIBBON_SERVICE_PLAN.md W5): advance the
    /// whole-ribbon age clock, accumulate the persistent quadratic sag, loop on
    /// lifetime. A spline has no per-segment emission — the strip is rebuilt
    /// from the four control points every frame — so it replaces the emit/move
    /// stages rather than augmenting them.
    void TickSplineSc2(f32 dt);

    // -- BUILD (ribbon_build.cpp) ---------------------------------------------
    /// Per-element the vertex shader math on the CPU (drag displacement,
    /// camera/planar frame, size/colour interpolation, V = fAge), then the
    /// emitter world transform. Four steps, in the order the data settles.
    i32 BuildStripSc2(const RibbonBuildContext& ctx, std::vector<M3WorldVertex>& out) const;
    void CollectNodesSc2(std::vector<RibbonElement>& elements,
                         std::vector<Sc2Node>& nodes) const;
    void ResolveTangentsSc2(std::vector<Sc2Node>& nodes, bool velTangent) const;
    void ResolveAgeSc2(const std::vector<RibbonElement>& elements,
                       std::vector<Sc2Node>& nodes, Sc2Cut* cut = nullptr, bool trueStrip = false) const;
    void SampleAttributesSc2(const std::vector<RibbonElement>& elements,
                             std::vector<Sc2Node>& nodes) const;
    /// One cubic Bezier from the SRIB control points, sampled at
    /// @ref kSplineSamples points, expanded through the shared cross-section.
    i32 BuildStripSplineSc2(const RibbonBuildContext& ctx,
                            std::vector<M3WorldVertex>& out) const;
    /// The four world-space control points this frame, plus the two overlay-wave
    /// channels the SAMPLING loop applies rather than the control points.
    struct Sc2SplineFrame {
        Vector3f p[4] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
        f32 sizeWave = 0, alphaWave = 0;
        /// The record vectors' maps to the points, before sag (`Sc2SplineCurve::from`).
        Matrix44f from[4] = {Matrix44f::identity(), Matrix44f::identity(), Matrix44f::identity(),
                             Matrix44f::identity()};
    };
    Sc2SplineFrame BuildSplineFrameSc2() const;
    Vector3f SplineUpSc2(const Sc2SplineFrame& f) const;
    i32 BuildStageSc2(const RibbonBuildContext& ctx, std::vector<Vertex>& out,
                      std::vector<RibbonDrawList>& outDraws,
                      std::vector<M3WorldVertex>* sc2Out) const;

    RibbonDesc desc_;
    RibbonState state_;

    std::vector<RibbonElement> edges_;
    f32 accumEmission_ = 0;  ///< The client's `m_startTime`: fractional edge carry.
    bool posSet_ = false;
    bool updatedOnce_ = false; ///< SC2: past its first tick.
    u32 historyTicks_ = 0;
    /// World of Warcraft: each texture's coordinate offset, and where it started.
    Vector2f uvOffset_[3] = {{0, 0}, {0, 0}, {0, 0}};
    Vector2f uvStart_[3] = {{0, 0}, {0, 0}, {0, 0}};

    Vector3f prevPos_ = {0, 0, 0};
    Vector3f currPos_ = {0, 0, 0};
    Vector3f prevDir_ = {0, 0, 1};
    Vector3f currDir_ = {0, 0, 1};
    Vector3f prevVertical_ = {0, 1, 0};
    Vector3f currVertical_ = {0, 1, 0};

    /// Everything the SC2 stages keep between frames, or null for a WC3 ribbon
    /// (R8: the class grows by a handle, not by fields).
    std::unique_ptr<Sc2Runtime> sc2_;
    std::vector<sc2::EmitSegmentsRecord>* sc2Trace_ = nullptr;
};

} // namespace whiteout::flakes::renderer::ribbon

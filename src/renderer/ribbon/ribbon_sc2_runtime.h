#pragma once

// ============================================================================
// Sc2Runtime — everything an SC2 ribbon keeps between frames, in one block.
//
// The emitter owns it through `std::unique_ptr<Sc2Runtime> sc2_`, allocated by
// SetDesc when `desc.family == Family::Sc2` and freed otherwise. That pointer
// is then the family test wherever a stage needs one, and `sizeof(RibbonEmitter)`
// grows by a pointer rather than by a dozen fields for every WC3 ribbon on
// screen.
//
// One block rather than twelve `sc2*_` members on the emitter — which is the
// shape `particle/sc2_runtime.h` cites this module for and declined to repeat.
// The concrete cost of the old shape was `ResetTrail`: a hand-written list of
// every clock, in the header, that a new field had to be remembered into. A
// rewind that forgot one kept last life's clock. `*sc2_ = Sc2Runtime{}` cannot
// forget.
//
// Grouped by the stage that reads it, as the desc is.
// ============================================================================

#include "renderer/ribbon/ribbon_stages_sc2.h"
#include "renderer/sc2/sc2_element.h"
#include "types.h"
#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::renderer::ribbon {

/// What a tick carries into the next that no state the host sets restores:
/// the sub-step phase, where the last sweep ended, UpdateEmit's accumulator,
/// the two newest elements its re-emission gate reads, and the inherit ring.
/// None of them converges on its own, so a replay that starts mid-run (the
/// ribbon forecast, EDIT_MODE_SC2_EFFECTS_PLAN.md X8) takes them from the live
/// emitter's history to lay its segments where the live one did.
struct ReplaySeed {
    /// The clock whole, not the sub-step phase alone: the phase is a
    /// difference of two accumulations, which rounds as the live one's does
    /// only at the live one's magnitude.
    f32 emitterTime = 0.0f, variationTime = 0.0f, lastSubStepTime = 0.0f;
    Vector3f prevPos{0, 0, 0};
    Vector3f headPos{0, 0, 0};
    sc2::EmitClock emit{0.0f, static_cast<u16>(kEmittingFlag), 0};
    /// The head and the element laid before it, oldest first, `count` of them,
    /// and the lifetime they were laid under.
    RibbonElement newest[2];
    u8 count = 0;
    f32 lifetime = 0.0f;
    u32 appended = 0;
    ::whiteout::flakes::renderer::sc2::SmoothedVelocity smoothed;
};

struct Sc2Runtime {
    // ---- EMIT ----------------------------------------------------------
    /// `CElementBased_Tick`'s clock, the particles' own (R6). Its
    /// `emitterTime` is headU between frames and its `prevPos` the ribbon's
    /// `prevEmitPos`.
    sc2::ElementClock clock;
    /// The emission-time clock, in seconds. Every element's `birthU`/`deathU`
    /// is stamped against it and BUILD measures age from it. EmitSegments
    /// marches it per sub-step; between frames it is `clock.emitterTime`.
    f32 headU = 0;
    /// CRibbon headPos, marched per sub-step from `clock.prevPos`, in the
    /// elements' space: the emitter's world position, or the local origin.
    Vector3f headPos = {0, 0, 0};
    /// UpdateEmit's accumulator and the emitting bit, which `CRibbon_Init`
    /// sets (O5d: renderFlags 2 before the first lapse). While it holds the
    /// live head is drawn and shielded from retirement (R3).
    sc2::EmitClock emit{0.0f, static_cast<u16>(kEmittingFlag), 0};
    /// How far the pre-roll ran the clock ahead of the scene.
    f32 timeOffset = 0;
    /// Elements appended (`rpEmitCounter`); Type3 walks its length only once
    /// one has been.
    u32 appended = 0;
    /// The wall clock and frame number the tick reads, which the host does not
    /// hand an emitter, and the fraction of a millisecond not yet handed on.
    i32 wallMs = 0, frameIndex = 0;
    f32 msCarry = 0.0f;
    /// The length walk's current positions, kept to spare an allocation a step.
    std::vector<Vector3f> walk;
    /// A replay past the true end (`RibbonDesc::Sc2::Replay::extension`): what
    /// the trail retired, in birth order, flying on until the farther death or
    /// cut. The trail itself stays as the live one holds it.
    std::vector<RibbonElement> beyond, retiring;
    /// The seed after each recent tick, a ring, newest at `historyNext − 1`;
    /// empty unless the emitter keeps it (`RibbonEmitter::KeepReplayHistory`).
    std::vector<ReplaySeed> history;
    usize historyNext = 0, historyCount = 0;

    /// How far the emitter has gone, in game units; kept under
    /// @ref kUvByDistanceFlag alone.
    f32 travelled = 0.0f;

    bool Emitting() const {
        return (emit.renderFlags & kEmittingFlag) != 0;
    }

    // ---- SPLINE (W5) ---------------------------------------------------
    /// The whole-ribbon clock. A spline has no per-segment aging: it is rebuilt
    /// from four control points every frame.
    f32 splineAge = 0;
    /// A time-mode spline past its lifetime: it draws nothing until the trail
    /// is reset, and never re-arms on its own (`0x10295DF10`).
    bool splineDead = false;
    /// Per-control-point gravity offset, `accel·age²`. Simulate_Spline
    /// recomputes these from the age each frame rather than integrating.
    Vector3f sag[4] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}};

    // ---- MOVE ----------------------------------------------------------
    /// What the host hands the next tick: this ribbon's own model's force
    /// fields and the scene's whole list, good for that tick alone.
    /// The scene's graphics quality (E-S3), handed over before each tick.
    i32 quality = ::whiteout::flakes::renderer::sc2::kViewerQuality;
    std::span<const ::whiteout::flakes::renderer::sc2::ForceFieldInstance> modelFields;
    std::span<const ::whiteout::flakes::renderer::sc2::ForceFieldInstance* const> worldFields;
    /// What `Tick` collected, in the elements' space (SC2 units).
    ::whiteout::flakes::renderer::sc2::CollectedFields fields;
    std::vector<const ::whiteout::flakes::renderer::sc2::ForceFieldInstance*> localFields;

    /// 8-tap inherit-velocity smoothing (CRibbon+0x1B0/0x230/0x250): a ring of
    /// recent per-tick position deltas and dt weights, `smoothedVel =
    /// Σ posDelta / Σ dt`. Retail pushes one tap per emission sub-step; a
    /// per-tick tap is the CPU-side approximation.
    ::whiteout::flakes::renderer::sc2::SmoothedVelocity smoothed;

    // The overlay-wave clock (CRibbon+0x184) is `clock.variationTime`. The head
    // still runs a segment's waves on its own birthU, which advances by the
    // same dt: only the phase's origin differs (RIBBON_REVIEW_FINDINGS A1).
};

} // namespace whiteout::flakes::renderer::ribbon

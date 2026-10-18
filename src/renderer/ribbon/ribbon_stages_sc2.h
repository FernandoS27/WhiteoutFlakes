#pragma once

// ============================================================================
// The SC2 CPU stage kernels: pure functions over explicit input structs, each
// measured against its own Unicorn golden (tools/sc2_ribbon_oracle).
//
// Kernels are pure and loops are members (SC2_PARTICLE_DESIGN.md R3): the
// emitter's stage methods and the oracle replay call the SAME symbol, so a
// divergence is a red gate rather than a silent drift. What nothing here
// measures is the ORDER these run in — that is the tick's job, and it is
// tested structurally.
//
// Inside this namespace the family token is dropped: `sc2::WriteHead`, not
// `sc2::WriteHead`, matching `sc2::SampleWave` and every result type.
// ============================================================================

#include "renderer/ribbon/ribbon_constants.h"
#include "renderer/ribbon/ribbon_types.h"
#include "renderer/sc2/sc2_element.h"
#include "renderer/sc2/sc2_element_math.h"
#include "renderer/sc2/sc2_force_field.h"
#include "types.h"
#include "whiteout/flakes/types.h"
#include "whiteout/models/m3/structures/base.h"

#include <span>
#include <vector>

namespace whiteout::flakes::renderer::ribbon {

namespace m3 = ::whiteout::m3;


// ---- SC2 time-mode stage kernels (RIBBON_SERVICE_PLAN.md W3) ----------------
// Pure reproductions of the shipped CPU stages, replayed at their stated
// tolerances against the Unicorn goldens: the emit clock (O3 `UpdateEmit`), the
// head-element writer (O4 `UpdateHeadSegment`, emitter-LOCAL subset), and the
// pre-roll clock (O5 `CatchUpEmission`). The emitter's stage methods and the
// oracle-replay test call this SAME code, so a divergence shows up as a red
// gate rather than a silent drift.
namespace sc2 {

/// UpdateEmit's mutable clock state (the CRibbon fields it carries frame to
/// frame). renderFlags bit 1 is the "emitting" flag.
struct EmitClock {
    f32 dtAccumulator = 0; ///< CRibbon+0x3F0.
    u16 renderFlags = 0;   ///< CRibbon+0x444.
    u8 renderFlagsHi = 0;  ///< CRibbon+0x446.
};

/// Everything UpdateEmit reads that is not in EmitClock.
struct EmitGateInputs {
    bool splinePresent = false;
    bool active = false;      ///< CRibbon activeFlag.
    bool worldReemit = false; ///< RIB_ additionalFlags & 8 (re-emission gates).
    SimTechnique simTechnique = SimTechnique::GpuOnly;
    bool haveHead = false;           ///< a live head element exists to gate on.
    f32 headU = 0, headBirthU = 0;   ///< head element birthU (byte 112).
    Vector3f headElemPos = {0, 0, 0};///< head element pos (byte 100).
    Vector3f headPos = {0, 0, 0};    ///< CRibbon headPos.
    i32 quality = 0, lodCut = 0, lodReduce = 0;
    CullMethod cullMethod = CullMethod::Time;
    f32 emissionScale = 1.0f, divisions = 1.0f;
    f32 lifetimeAux = 0, maxLengthAux = 0;
    f32 dt = 0;
    bool sampledActive = true; ///< what the RIB_.active Bool32 sample reports.
    bool nodeActive = true;    ///< transform-node byte & 2.
    u32 elementCount = 0;
};

struct EmitGateResult {
    f32 ret = 0;          ///< 0 no-emit / 1 startBlend / 3 re-activation.
    bool sampled = false; ///< the active sample ran (a period lapsed).
    u32 activeState = 0;
};

/// One UpdateEmit call; mutates `clk`. EmitSegments asks it once per sub-step
/// (O3, O5d), and its 0 / 1 / 3 is the number of elements that step appends.
EmitGateResult EmitGate(EmitClock& clk, const EmitGateInputs& in);

/// The head element's launch state in emitter-LOCAL space (identity basis),
/// as UpdateHeadSegment writes it for the W3 subset (local, no inherit, no
/// overlay waves). The world transform is applied later by BUILD.
struct HeadElement {
    Vector3f velocity = {0, 0, 0}; ///< element +16 == +184 in this subset.
    /// The emission direction (YPR row2), local space and pre-speed. The caller
    /// needs it because the 1e-4 stationary floor runs AFTER the world transform
    /// and inherit add, replacing velocity with the (transformed) direction·1e-4
    /// (UpdateHeadSegment step 5, DRIFT-1) — it cannot be applied here.
    Vector3f dir = {0, 0, 1};
    Vector3f up = {0, 0, 1};
    Vector3f size3 = {0, 0, 0};
    Vector3f rotation3 = {0, 0, 0};
    f32 invMass = 1.0f;
    f32 birthU = 0, deathU = 0;
    /// The frame the element expires on. Part of the O4 golden's field set and
    /// written for that gate; production reads none of it, and never sets the
    /// `nowMs`/`prevExpireMs` it is derived from.
    u32 expireFrameMs = 0;
    /// The alpha overlay wave (0 when no alpha wave); the caller adds it to each
    /// colour stop's alpha and clamps [0,1]. Colours are not the head kernel's
    /// to own, so it hands this back rather than mutating them.
    f32 alphaWave = 0;
};

struct HeadInputs {
    SimTechnique simTechnique = SimTechnique::GpuOnly;
    m3::RibbonType ribbonType = m3::RibbonType::Billboard;
    CullMethod cullMethod = CullMethod::Time;
    bool swapYawPitch = false; ///< Sc2RibbonDesc::SwapsYawPitch.
    f32 headU = 0;
    f32 yawDeg = 0, pitchDeg = 0, speed = 0, lifetime = 1.0f;
    Vector3f size3 = {1, 1, 1};
    /// The half-width factor the head stores the size by: 0.5 in local space,
    /// 0.5 x the emitter matrix's longest row in world space (R7, O4c), so a
    /// scaled bone widens the segments it lays.
    f32 widthScale = kSizeHalfScale;
    Vector3f rotation3 = {0, 0, 0};
    f32 mass = 1.0f, maxLengthBound = 0;
    u32 nowMs = 0, prevExpireMs = 0;
    /// Overlay waves (W6). `waveTypes` gate per channel (0 = inert, so the W3
    /// oracle subset that leaves them 0 is byte-identical); `overlayTime` is the
    /// emission clock the phase runs on. yaw/pitch/speed/size ADD to their base;
    /// the alpha wave comes back on the HeadElement. Indexed by @ref WaveChannel.
    u32 waveTypes[WaveChannel::kCount] = {0, 0, 0, 0, 0};
    f32 waveAmp[WaveChannel::kCount] = {0, 0, 0, 0, 0};
    f32 waveFreq[WaveChannel::kCount] = {0, 0, 0, 0, 0};
    f32 overlayPhase = 0, overlayTime = 0;
};

HeadElement WriteHead(const HeadInputs& in);

/// The emission basis `Math_MatrixFromYawPitchRoll(a2, a3, 0)` builds, as a
/// row-major 3×3 so `v·M` (vs::MulVecMat3) matches the engine. Row 2 is the
/// emission DIRECTION, which is all the head writer takes; the spline path
/// rotates its tangents by the whole matrix. `swap` exchanges the two operands
/// (@ref RibbonDesc::Sc2::SwapsYawPitch).
///
/// One definition: it used to exist twice — here for the spline and inline in
/// `WriteHead` for the head — with a comment in one asking the reader to
/// keep them in sync by hand.
::whiteout::flakes::renderer::sc2::vs::Mat3 YawPitchBasis(f32 yawDeg, f32 pitchDeg,
                                                          bool swap);

/// The overlay-wave sampler, moved to `sc2/sc2_element.h` — it samples an
/// ELEMENT's wave and a `PAR_` needs it as much as a `RIB_` does (R6). Named
/// here so ribbon code keeps spelling it `sc2::SampleWave`; there is one
/// definition.
using ::whiteout::flakes::renderer::sc2::SampleWave;

/// CatchUpEmission's pre-roll duration expressed as 33 ms tick count. `speed`
/// and `lifetime` are the ALREADY-SAMPLED reduced values (min speed / max
/// lifetime) — the track reduction stays out of here per the emulation
/// contract. `earlyOut` is the length-mode too-slow skip (speed < 1e-3).
///
/// The duration is capped by the tick gap @p gapMs only when it fits in the
/// wall clock @p nowMs: a duration longer than the session so far runs whole
/// (O5c `early-game`). The defaults cap nothing, as O5's cold clock does.
struct CatchUpResult {
    i32 ticks = 0;
    bool earlyOut = false;
};
CatchUpResult CatchUpTicks(CullMethod cullMethod, f32 speed, f32 lifetime,
                              f32 maxLengthBound, u32 gapMs = 0xFFFFFFFFu, u32 nowMs = 0);

// ---- the frame driver (`CElementBased_Tick` as a ribbon runs it, O5c/O5d) ----

using ::whiteout::flakes::renderer::sc2::ClockInputs;
using ::whiteout::flakes::renderer::sc2::ElementClock;
using ::whiteout::flakes::renderer::sc2::StepPlan;

/// What the pre-roll budgets from (CatchUpEmission 0x102954480).
struct CatchUpInputs {
    CullMethod cullMethod = CullMethod::Time;
    /// The active sequence slot 13 stored; -1 pre-rolls nothing.
    i32 sequence = -1;
    /// That sequence's lifetime peak and launch-speed trough.
    f32 lifetime = 0, speed = 0;
    f32 maxLengthBound = 0;
    /// The trail has never ticked. The game's wall clock is the session's, so
    /// a new ribbon's gap to its zeroed last tick is the whole session; ours
    /// starts with the emitter. A fresh trail is therefore owed its pre-roll
    /// and its gap caps nothing.
    bool fresh = false;
};

/// What one frame's tick did, as O5c records it.
struct RibbonTick {
    bool armed = false;   ///< the restart check consumed bit 31
    bool entered = false; ///< CatchUpEmission ran
    u32 gapMs = 0;        ///< its cap argument
    i32 blocks = 0;       ///< catch-up ticks
};

/// One EmitSegments call: the plan it was handed, each UpdateEmit return and
/// the element count each Update appended (O5d's `calls`).
struct EmitSegmentsRecord {
    StepPlan plan;
    std::vector<f32> uvSteps;
    std::vector<i32> appends;
};

/// `--lastFrameIndex` before a catch-up block, on the game's UNSIGNED stamp: a
/// never-ticked ribbon's zero wraps to the largest frame, which the
/// skipped-frame test reads as no gap at all (O5c `spawn`: its first block is
/// sub-stepped). Our never-ticked stamp is -1, so that case lands on frame - 1.
inline void RewindFrameStamp(ElementClock& clock, i32 frameIndex) {
    clock.lastFrameIndex = (clock.lastFrameIndex < 0) ? frameIndex - 1 : clock.lastFrameIndex - 1;
}

/// `CElementBased_Tick` for a ribbon: the restart check ahead of the
/// once-per-frame test, the catch-up's 33 ms blocks (each a whole tick, the
/// clock running ahead by `timeOffset`), then the frame, which a catch-up has
/// already stamped. @p emitSegments(const StepPlan&) is slot 28.
template <class EmitSegments>
RibbonTick TickRibbon(ElementClock& clock, f32& timeOffset, ClockInputs in,
                      const CatchUpInputs& cu, EmitSegments&& emitSegments) {
    namespace element = ::whiteout::flakes::renderer::sc2;
    RibbonTick out;
    const element::RestartCheck rc = element::TickRestartCheck(clock, in);
    out.armed = rc.armed;
    if (rc.armed && (rc.owed || cu.fresh)) {
        out.entered = true;
        out.gapMs = cu.fresh ? 0xFFFFFFFFu : rc.gapMs;
        const CatchUpResult plan = CatchUpTicks(cu.cullMethod, cu.speed, cu.lifetime,
                                                cu.maxLengthBound, out.gapMs,
                                                static_cast<u32>(in.nowMs));
        if (cu.sequence >= 0 && !plan.earlyOut) {
            clock.stateFlags |= element::kStateRestartBusy;
            for (i32 k = 0; k < plan.ticks; ++k) {
                RewindFrameStamp(clock, in.frameIndex);
                timeOffset = timeOffset + kCatchUpTickSeconds;
                ClockInputs block = in;
                block.dtMs = static_cast<i32>(kCatchUpTickMs);
                block.timeOffset = timeOffset;
                // What the call site leaves in the register: a scaled-time
                // block steps nothing (O5c `timescale-half-gap-40`, dt 0).
                block.timeScale = 0.0f;
                const StepPlan p = element::TickClock(clock, block);
                if (p.ticked)
                    emitSegments(p);
                ++out.blocks;
            }
            clock.stateFlags &= ~static_cast<u32>(element::kStateRestartBusy);
        }
    }
    in.timeOffset = timeOffset;
    const StepPlan p = element::TickClock(clock, in);
    if (p.ticked)
        emitSegments(p);
    return out;
}

// ---- retirement (Simulate_Type0/2/3/4, O15) ------------------------------------

/// Time-mode retirement on @p trail (oldest first): every element whose deathU
/// @p headU has passed — Type0 stops at the first live one, Type3/4 take every
/// expired one, Type2 has no deathU test. The newest is skipped while
/// @p shieldNewest (the ribbon emits and is not attached).
void RetireByDeathU(std::vector<RibbonElement>& trail, SimTechnique tech, f32 headU,
                    bool shieldNewest);

/// The length-mode arc walk: from @p headPos through @p pos (oldest first,
/// walked newest first) until the arc reaches @p maxLen.
struct ArcCut {
    bool cut = false;
    usize crossing = 0;   ///< the element the arc reaches maxLen on
    f32 t = 0;            ///< from its newer neighbour (the head for the newest) toward it
    Vector3f pos{0, 0, 0}; ///< the cut point
};
/// @p arc, when given, receives each walked element's arc from the head.
ArcCut WalkArc(const Vector3f& headPos, std::span<const Vector3f> pos, f32 maxLen,
               f32* arc = nullptr);

/// Length-mode recycling: what lies beyond the cut goes, nearest first, while
/// three or more elements remain — the floor is two. A legacy trail's crossing
/// element moves onto the cut, and the ones the floor keeps beyond it snap to
/// their newer neighbour, which is the cut. @p current holds each element's
/// position now. @p arcNorm, when given, receives the survivors' arc / maxLen
/// (Type4's V).
ArcCut RetireByLength(std::vector<RibbonElement>& trail, std::span<const Vector3f> current,
                      const Vector3f& headPos, f32 maxLen, bool legacy,
                      std::vector<f32>* arcNorm = nullptr);

/// `CRibbon_Init`'s maxLengthBound (O16): the largest of the per-sequence
/// maxLength peaks, from zero. A time-mode trail and a spline have none.
f32 MaxLengthBound(CullMethod cullMethod, bool spline, std::span<const f32> sequencePeaks);

using ::whiteout::flakes::renderer::sc2::CollectedField;
using ::whiteout::flakes::renderer::sc2::RsqrtSeedFn;

/// `Simulate_Type4`'s integrate for one element (O7, OP16 `op16_type4`): the
/// accumulator starts at @p gravity, each of @p fields runs on it in list order
/// (Drag and Vortex on the velocity as well), then `pos += (½·a·dt + v)·dt`
/// and `v += a·dt` on the velocity the fields left. Collision and drag follow,
/// the caller's. Gravity and the fields are in SC2 units; a world trail's
/// elements are in the host's, @p hostScale times larger, and only what the
/// fields read and write crosses between the two.
void IntegrateLegacyElement(Vector3f& pos, Vector3f& vel, f32 invMass, const Vector3f& gravity,
                            std::span<const CollectedField> fields, f32 dt, f32 hostScale = 1.0f,
                            RsqrtSeedFn seed = ::whiteout::flakes::renderer::sc2::HardwareRsqrtSeed);

/// @brief The animated vertex fillers' noise offset (SC2_RIBBON_RE §4.3, gate
///        O13) at trail parameter @p t.
///
/// The particle system's seed-0 table sampled in 3-D at `(t·frequency,
/// coherence·headU, {0, kNoiseZ1, kNoiseZ2})`, times an amplitude muted by
/// `t/edge` below the edge — or, only on a spline, by `(1−t)/edge` above
/// `1 − edge`. The two mutes are alternatives, never a product, and an edge of
/// 0 mutes nothing. Returned in the ribbon's own space.
Vector3f NoiseDisplacement(f32 t, f32 headU, f32 amplitude, f32 frequency,
                              f32 coherence, f32 edge, bool spline);
/// The amplitude's mute at @p t, the factor `NoiseDisplacement` scales it by.
f32 NoiseMute(f32 t, f32 edge, bool spline);

} // namespace sc2
} // namespace whiteout::flakes::renderer::ribbon

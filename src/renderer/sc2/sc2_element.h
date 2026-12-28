#pragma once

// ============================================================================
// Shared StarCraft II element kernels.
//
// A `RIB_` segment and a `PAR_` particle are the same runtime object under two
// names — the engine calls both an "element", stores both in the same arrays
// and runs the same LOD, overlay-wave, terrain and parent-velocity code over
// them. The ribbon dialect got here first and grew these kernels; the particle
// dialect needs them unchanged, so they live here and both include this
// (SC2_PARTICLE_DESIGN.md R6: `particle/` and `ribbon/` never include each
// other).
//
// Everything below is a reproduction of one shipped routine, gated against its
// Unicorn golden. The float operation ORDER is part of the contract — the
// arithmetic is written in the binary's order, not the algebraically tidy one.
// ============================================================================

#include "renderer/ground_query.h"
#include "renderer/sc2/sc2_constants.h"
#include "renderer/sc2/sc2_rng.h"
#include "whiteout/flakes/types.h"

#include <array>

namespace whiteout::flakes::renderer::sc2 {

using whiteout::Vector3f;

// -- 4x4 matrices, row-major ----------------------------------------------------

/// `Mat4Adjugate` (`0x10056A760`), term for term: the transposed cofactors,
/// before any division.
std::array<f32, 16> Mat4Adjugate(const std::array<f32, 16>& a);

/// `Mat4Inverse` (`0x10055B8C0`): the adjugate times one reciprocal of a
/// determinant built in the routine's own grouping. No singular guard: a
/// collapsed matrix comes back infinite, as retail's does.
std::array<f32, 16> Mat4Inverse(const std::array<f32, 16>& m);

// The runtime bit names (`SystemStateFlag`, `EmitStateFlag`, `ElementFlag`)
// live in `sc2_constants.h` with the rest of the vocabulary.

// -- LOD tables (O3 golden o3_lodtables) -------------------------------------
// Indexed [5*row + quality]. The reduce row scales the emission rate; a nonzero
// cut byte suppresses emission whole.
inline constexpr f32 kLodReduce[20] = {
    1.0f, 1.0f, 1.0f, 1.0f, 1.0f,   // row 0
    0.75f, 1.0f, 1.0f, 1.0f, 1.0f,  // row 1
    0.5f, 0.75f, 1.0f, 1.0f, 1.0f,  // row 2
    0.25f, 0.5f, 0.75f, 1.0f, 1.0f, // row 3
};
inline constexpr u8 kLodCut[20] = {
    0, 0, 0, 0, 0, //
    1, 0, 0, 0, 0, //
    1, 1, 0, 0, 0, //
    1, 1, 1, 0, 0, //
};

inline constexpr i32 LodIndex(i32 row, i32 quality) {
    return 5 * row + quality;
}

/// `M3_SampleAnimValue` (0x1028022f0), the overlay-wave sampler: type 1 =
/// sin(phase)·amp, 2 = cos(phase)·amp, 3 = sawtooth, 4 = square (±amp about
/// frac 0.5), 5 = `Rand_RangeF(−amp, amp)`, 6 = `Noise1D_Sample(table)·amp`.
/// `phase` is `freq·time + phaseOffset`.
///
/// **Type 5 consumes a draw**, which is why `rng` is here at all: OP5 measured
/// a type-5 overlay leaving the generator exactly one draw further on than an
/// unarmed one, so an emitter carrying one shifts every later draw in the
/// frame. An earlier note called the stand-in below "curve-shape only"; it is
/// not — a caller that passes no generator desynchronises the stream. Pass one
/// wherever the caller has one. Where it does not (the ribbon dialect, which
/// has no generator plumbed yet) the fallback is a deterministic hash of the
/// phase: the right SHAPE, the wrong stream, and owed work rather than a
/// harmless deviation.
///
/// Type 6 samples a seed-0 `NoiseTable`. Not `g_NoiseTable`: retail reads a
/// SECOND instance (`0x108254834`, built by `InitFunc_3733` with the same
/// seed), so the numbers are identical and @ref GlobalNoiseTable serves.
f32 SampleWave(u32 type, f32 phase, f32 amp, Rng* rng = nullptr);

// -- terrain collision --------------------------------------------------------
// `CRibbon_CollideSegment_Terrain`'s response, replayed against the ground
// query. The engine sweeps a step through the map colliders (radius 0.03,
// dword_103C2C9D0) and on contact reflects the post-integrate velocity off the
// hit surface as v' = -bounce·v_norm + friction·v_tan (friction only above a
// speed floor, dword_103C458F8 = 0.01), then advances from the contact point
// for the rest of the step. The query stands in for the colliders and answers a
// HEIGHT, so the surface is horizontal (normal = up); the dual query's
// forward-particle-system half has nothing to hit in the viewer. Positions and
// velocity are in the space the query answers (scene).
// The radius and the speed floor are `kRibbonCollideRadius` / `kCollideSpeedSq`
// in `sc2_constants.h`.

struct GroundHit {
    Vector3f pos;
    Vector3f vel;
    bool hit = false;
};

GroundHit GroundCollide(const Vector3f& oldPos, const Vector3f& newPos,
                        const Vector3f& vel, f32 dt, f32 friction, f32 bounce,
                        const GroundQuery& query);

// -- the element clock (`CElementBased::Tick`, vtable slot 2) -----------------
// One function drives both dialects: a `PAR_` hands its plan to EmitParticles,
// a `RIB_` to EmitSegments. Gated by OP3 (particles) and O5c/O5d (ribbons).

/// Everything `Tick` carries between frames, passed by reference because the
/// kernel mutates it exactly as retail does and the goldens record the mutated
/// fields, not just the return.
struct ElementClock {
    /// Pinned to the scene clock every frame, never accumulated: outside the
    /// local-time arm `catchUp` is itself `now - emitterTime`, so `emitterTime`
    /// ends at `now` and any drift is erased. RE §3.6. A ribbon's `headU`.
    f32 emitterTime = 0.0f;
    /// The overlay-wave phase clock, which IS an accumulation of `dt`.
    f32 variationTime = 0.0f;
    /// Where the previous sub-step sweep ended, in `variationTime`.
    f32 lastSubStepTime = 0.0f;
    /// The model frame this emitter last ticked on; a second tick in the same
    /// frame returns without touching anything.
    i32 lastFrameIndex = -1;
    /// Wall clock at the last tick — the pre-roll gap is measured from it.
    i32 lastTimeMs = 0;
    /// Where the last sweep ended: `Tick` refreshes it on the full step, the
    /// dialect's emit stage on every sub-stepped frame that runs its loop (a
    /// ribbon's `prevEmitPos`).
    Vector3f prevPos{0, 0, 0};
    /// `+0x120`, the derived state word (`SystemStateFlag`). Carried here
    /// because the tick clears bit 31 on the restart check.
    u32 stateFlags = 0;
};

/// The per-frame inputs. `dtMs` is the host's milliseconds and stays an
/// integer through the time-scale multiply, which is where a negative scale
/// stops being a small negative step and becomes a 4.29-billion-ms one.
struct ClockInputs {
    i32 dtMs = 0;
    f32 timeScale = 1.0f;
    /// Only ever tested against zero — never used as a rate (RE §5.1).
    f32 subStepRate = 1.0f;
    f32 timeOffset = 0.0f;
    i32 nowMs = 0;
    i32 frameIndex = 0;
    Vector3f worldPos{0, 0, 0};
    /// `pModel[921]` — a paused model takes the full-step path.
    bool modelPaused = false;
    /// The `g_force60Hz` byte: pins the ladder at 60 Hz whatever `dt` says.
    bool force60Hz = false;
};

/// What `Tick` hands to the emit stage — the whole observable output, which is
/// why the gates capture the argument tuple rather than the object.
struct StepPlan {
    /// False when the emitter already ticked this frame: nothing ran and the
    /// clock is untouched.
    bool ticked = false;
    /// One step covering the whole frame: first frame, skipped frame, paused
    /// model, `subStepRate == 0`, or the explicit bit.
    bool fullStep = false;
    /// Legitimately **zero** on a frame shorter than one sub-step. Retail still
    /// calls the emit stage, runs no `Update`, and carries the whole elapsed
    /// time as the remainder — so a viewer above 60 Hz simulates on some
    /// frames only, and that is retail behaviour, not something to smooth.
    u32 nSteps = 0;
    /// The per-step emitter move. The particle sweep measures its own from
    /// `prevPos`; a ribbon marches its head by it.
    Vector3f displacement{0, 0, 0};
    f32 subDt = 0.0f;
    f32 dt = 0.0f;
    f32 catchUp = 0.0f;
    f32 remainder = 0.0f;
    /// `emitterTime` as the emit stage sees it: after the seed, before the
    /// frame's advance (a ribbon marches `headU` from here).
    f32 startTime = 0.0f;
    /// A scaled frame of 0 ms: `Tick` leaves the clock where the emit stage
    /// left it instead of overwriting it with `startTime + catchUp`, so a
    /// particle emitter's per-spawn advance stays (0x102801B9C).
    bool clockKept = false;
};

/// `CElementBased::Tick(dtMs, timeScale)` — RE §5.1, gate OP3. Advances
/// @p clock and returns the plan the emit stage walks; `nSteps` is capped at
/// 100 only AFTER the displacement is divided, and the seed tests `== 0`
/// exactly. See SC2_PARTICLE_RE.md §17.5.
StepPlan TickClock(ElementClock& clock, const ClockInputs& in);

/// `EmitBurst`'s `--lastFrameIndex` on a never-ticked stamp. Retail's stamp is
/// unsigned and starts at 0, which the decrement wraps to the largest frame:
/// the skipped-frame test reads that as no gap at all, so the block sub-steps,
/// and on that −1 `Tick` starts the sweep where the emitter is. Ours starts at
/// −1, and the wrapped stamp is frame − 1 with `prevPos` already there.
inline void WrapNeverTickedStamp(ElementClock& clock, i32 frameIndex, const Vector3f& worldPos) {
    clock.lastFrameIndex = frameIndex - 1;
    clock.prevPos = worldPos;
}

/// What `Tick` does FIRST: before its once-per-frame test, so it runs even on
/// a frame the emitter has already ticked.
struct RestartCheck {
    /// Bit 31 was set and the busy bit was not, so the check consumed it.
    bool armed = false;
    /// Armed, and more than two frames of wall time have passed since the last
    /// tick.
    bool owed = false;
    /// `nowMs − lastTimeMs`, what the pre-roll is asked for.
    u32 gapMs = 0;
};

/// Consumes `stateFlags` bit 31 when it is set and the busy bit (0x800) is
/// not, and reports whether a pre-roll is owed. Both sides of the gap compare
/// are UNSIGNED, as retail's are, and the frame length is the scaled one.
/// The caller brackets the pre-roll blocks with the busy bit, so a block's own
/// tick never re-enters the check.
RestartCheck TickRestartCheck(ElementClock& clock, const ClockInputs& in);

// -- parent velocity ----------------------------------------------------------

/// The 8-tap emitter-motion ring behind inherit-parent-velocity: push the
/// world translation delta and its dt each tick, read back the dt-weighted
/// average velocity (Σ delta / Σ dt) over the window.
///
/// The gate that decides whether to push at all belongs to the CALLER — for
/// ribbons it is `flags & 0x10` and it does NOT test world/local, so a local
/// ribbon also accumulates a nonzero direction (DRIFT-2).
class SmoothedVelocity {
public:
    static constexpr u8 kTaps = 8;

    void Reset() {
        for (Vector3f& p : pos_)
            p = {0, 0, 0};
        for (f32& w : dt_)
            w = 0.0f;
        slot_ = 0;
        count_ = 0;
        value_ = {0, 0, 0};
    }

    void Push(const Vector3f& delta, f32 dt);

    const Vector3f& Value() const {
        return value_;
    }

private:
    Vector3f pos_[kTaps] = {};
    f32 dt_[kTaps] = {};
    u8 slot_ = 0, count_ = 0;
    Vector3f value_ = {0, 0, 0};
};

// -- noise (RE §8.5) ----------------------------------------------------------

/// `g_NoiseTable`, regenerated rather than extracted.
///
/// The engine builds one 12860-byte table at static init with seed 0
/// (`NoiseTable_ctor(&g_NoiseTable, 0)`), and every gradient in it comes out of
/// an MS LCG seeded from that 0 — so the table is a pure function of the
/// algorithm and a port reproduces it bit for bit instead of shipping a dump.
/// OP2 is what turns that claim into a check.
///
/// The shipped table also carries 258-entry wrap copies of each array. The 1-D
/// and 2-D samplers mask every index to u8 and never read them; the 3-D sampler
/// does, and since a copy is `array[i % 256]` it folds its index back instead.
/// They are not reproduced here.
class NoiseTable {
public:
    explicit NoiseTable(u32 seed = 0);

    /// `Noise_Sample` — THREE 2-D Perlin values from one call, at `y`, `y−100`
    /// and `y−200`. The three rows come from three different `+bias` constants
    /// (4096 / 3996 / 3896), which is also what makes the negative-x behaviour
    /// row-dependent (RE §16.3: the instruction is `cvttss2si`, a truncation,
    /// and the bias is what makes truncation and floor agree over the expected
    /// range).
    void Sample(f32 x, f32 y, f32 out[3]) const;

    /// `Noise1D_Sample` — the 1-D variant over the unnormalised `grad1` row.
    f32 Sample1D(f32 phase) const;

    /// `sub_100D69F60`, the 3-D variant the ribbon's animated vertex fillers
    /// call (gate O13): one value over `grad3`. The corner gradient is a
    /// permutation hash PLUS the z byte with no mask, so its index runs to 510
    /// — into the shipped wrap copy, which is why this folds it.
    f32 Sample3D(f32 x, f32 y, f32 z) const;

    /// The tables as the samplers index them, for an exporter that restates
    /// the samplers (the ribbon crossing's noise curves).
    u8 PermEntry(u32 i) const {
        return Perm(static_cast<i32>(i));
    }
    f32 Grad1Entry(u32 i) const {
        return grad1_[i & 0xFFu];
    }
    Vector2f Grad2Entry(u32 i) const {
        const u32 k = 2 * (i & 0xFFu);
        return {grad2_[k], grad2_[k + 1]};
    }
    Vector3f Grad3Entry(u32 i) const {
        const u32 k = 3 * (i & 0xFFu);
        return {grad3_[k], grad3_[k + 1], grad3_[k + 2]};
    }

private:
    /// `perm[(u8)(seed + i)]` — the seed offset is part of the index, not a
    /// separate shuffle.
    u8 Perm(i32 i) const {
        return perm_[static_cast<u8>(static_cast<i32>(seed_) + i)];
    }

    u32 seed_ = 0;
    u8 perm_[256] = {};
    f32 grad1_[256] = {};  ///< the raw draw in [−1,1): deliberately NOT unit.
    f32 grad2_[512] = {};  ///< 256 unit float2.
    f32 grad3_[768] = {};  ///< 256 unit float3 (unused by the two samplers).
};

/// The seed-0 table the engine keeps as `g_NoiseTable`, built on first use.
const NoiseTable& GlobalNoiseTable();

/// The wind of a map that sets none of its own (`CTerrain`'s defaults, alike in
/// both games), in game units a second: a steady 0.75 along x and a slow
/// turbulence of 2 on every axis. @p ms the scene's clock.
Vector3f SceneWind(i32 ms);

// -- authored mid key → Bezier control point (OP10) ---------------------------
// A Bezier channel does not store its control point: it stores the value the
// curve should PASS THROUGH at `midTime`, and `M3_ConvertColorNode` solves for
// the control point that puts it there —
// `c = (k1 − (1−t)²·k0 − t²·k2) / (2t(1−t))`. `UpdateAnimatedParams` runs it on
// the sampled keys whenever a channel's smoothing is Bezier (2); the port's
// caller is `particle::sc2::ConvertBezierKeys`.
//
// Note whose `midTime`: the emitter passes `sizeMidTime` for size, rotation AND
// colour (RE §5.4), so a model whose `colorMidTime` differs gets a control
// point solved for the wrong t. That is the caller's bug to reproduce, not
// this function's to fix.

/// In place, on `keys[1]`.
void ConvertColorNode(f32 keys[3], f32 midTime);

/// The packed-BGRA variant, per channel, returning the rewritten mid word.
///
/// Each channel goes through a `max(·, 0)` floor and a `·255 + 0.5` truncate
/// with **no upper clamp**, so a control point above 1.0 wraps in the byte pack
/// rather than saturating — reproduced, not repaired.
u32 ConvertColorNode3(u32 c0, u32 c1, u32 c2, f32 midTime);

} // namespace whiteout::flakes::renderer::sc2

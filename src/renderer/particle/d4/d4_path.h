#pragma once

// ============================================================================
// Diablo IV's InterpolationPath runtime. D3's multiply-with-carry and its
// distributions 0-8 carry over unchanged (d3_path.h); D4 adds distributions 9
// and 10, its own time rule and node scan, eased scalar inputs and the min/max
// lanes. Addresses are Diablo IV 3.3.0's. See D4_SUPPORT_PLAN.md §9 (P6).
// ============================================================================

#include "renderer/particle/d3/d3_path.h"
#include "types.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <vector>

namespace whiteout::flakes::renderer::particle::d4 {

using d3::MwcRng;

/// `InterpolationScalar`: an input (a gameplay value, mostly) remapped and
/// eased into a multiplier, or into the path's time with path flag 0x10.
struct Scalar {
    i32 function = 0;
    u32 flags = 0; ///< 1 cache once, 2 clamp, 4 invert
    f32 inA = 0.0f, inB = 1.0f;
    f32 remapA = 0.0f, remapB = 1.0f;
    i32 easing = 0;
};

struct PathNode {
    Vector4f min{0, 0, 0, 0};
    Vector4f max{0, 0, 0, 0};
    f32 time = 0.0f;
};

/// One path as the definition stores it. Colours keep their bytes 0-255.
struct Path {
    std::vector<PathNode> nodes;
    std::vector<Scalar> scalars; ///< a vector path with flag 2 has one per axis
    f32 loopStart = 0.0f;
    f32 loopEnd = 1.0f;
    i32 distribution = 0;
    i32 minMax = 0; ///< 1: the two lanes, scaled by the scalar
    u32 flags = 0;  ///< 1/0x20 outro, 4 no draw, 8 constant, 0x10 scalar time, 0x40 ctx gain

    bool Empty() const {
        return nodes.empty();
    }
    /// Smallest min and largest max over the nodes, component @p c: the range
    /// `ParticleSystem_Init` (0x1407D7150) tests for each capability bit.
    void Range(f32& lo, f32& hi, i32 c = 0) const;
};

/// A `DT_RANGE`: a draw is `min + unit * delta`, no step when delta is 0.
struct DrawRange {
    f32 min = 0.0f, delta = 0.0f;
};

/// The context every evaluation reads (`sub_140FE1540` builds a particle's).
struct EvalCtx {
    bool looped = true;
    f32 time = 0.0f;
    f32 period = 1.0f;
    f32 outroWeight = 0.0f; ///< ctx+12
    f32 outroT = 0.0f;      ///< ctx+16
    bool outro = false;     ///< ctx+20
    Vector3f vec{1, 1, 1};  ///< inputs 13-20
    f32 spawn1 = 1.0f, spawn2 = 1.0f;
    f32 input7 = 0.0f;
    f32 gain = 1.0f; ///< ctx+100, applied with path flag 0x40
};

/// `ParticleRng_DrawDistributed`: one MWC step remapped by @p distribution;
/// 9 takes a second step.
f32 DrawDistributed(MwcRng& rng, i32 distribution);

/// Easings 1-37 (the table at 0x1427F9D70), at b = 0, c = 1, d = 1.
f32 Ease(i32 easing, f32 t);

/// The time rule at 0x1417E8CA0: the path's normalised time.
f32 NormalisedTime(const Path& p, const EvalCtx& c);

/// `InterpScalar_EvaluateInput`: false when the input is gameplay state a
/// viewer does not have, @p out then 1.
bool ScalarOut(const Scalar& s, const EvalCtx& c, f32& out);

/// The evaluators with the random given: `InterpPathFloat_Evaluate`
/// (0x1417EBC40's tail), the vec3 one (0x1417EA490), the colour one
/// (0x1417E8DA0, bytes in 8.8 fixed point), the int one (0x1417EC8F0) and the
/// vec4 one (0x1417ED510: one random and the first scalar for all four).
f32 EvalFloat(const Path& p, f32 r, const EvalCtx& c);
Vector3f EvalVec3(const Path& p, const Vector3f& r, const EvalCtx& c);
Vector4f EvalVec4(const Path& p, f32 r, const EvalCtx& c);
std::array<u8, 4> EvalColor(const Path& p, f32 r, const EvalCtx& c);
i32 EvalInt(const Path& p, f32 r, const EvalCtx& c);

/// `sub_1417EB950`: a float path's min and max lanes at the time, without a
/// draw; the emitter shape's radius and height bounds.
void EvalLanes(const Path& p, const EvalCtx& c, f32& lo, f32& hi);
/// `sub_1417E9850`: the same for a vec3 path; the noise range.
void EvalLanes3(const Path& p, const EvalCtx& c, Vector3f& lo, Vector3f& hi);

/// Channel @p k's draw and evaluation, seeded `(k * seed, 666)`; @p def when
/// the definition has no such path.
f32 DrawFloat(const Path& p, i32 k, u32 seed, const EvalCtx& c, f32 def);
Vector3f DrawVec3(const Path& p, i32 k, u32 seed, const EvalCtx& c, const Vector3f& def);
Vector4f DrawVec4(const Path& p, i32 k, u32 seed, const EvalCtx& c, const Vector4f& def);
std::array<u8, 4> DrawColor(const Path& p, i32 k, u32 seed, const EvalCtx& c);
i32 DrawInt(const Path& p, i32 k, u32 seed, const EvalCtx& c, i32 def);

/// `InterpPathInt_EvalBurst` (0x1417ECB80): the nodes whose time falls in
/// this step, [t(time - dt), t(time)) across the loop's wrap, summed with one
/// draw from @p rng, then scaled. False when no node falls there.
bool EvalBurst(const Path& p, MwcRng& rng, const EvalCtx& c, f32 dt, f32 outroDuration, i32& out);

} // namespace whiteout::flakes::renderer::particle::d4

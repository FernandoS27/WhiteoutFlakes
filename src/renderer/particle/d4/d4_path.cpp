#include "renderer/particle/d4/d4_path.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace whiteout::flakes::renderer::particle::d4 {

namespace {

constexpr f32 kPi = 3.1415927f;

f32 Comp(const Vector4f& v, i32 c) {
    return c == 0 ? v.x : c == 1 ? v.y : c == 2 ? v.z : v.w;
}

f32 Clamp01(f32 v) {
    return std::min(std::max(v, 0.0f), 1.0f);
}

// sub_140B8C460: the bounce every other bounce is made of.
f32 BounceOut(f32 t) {
    if (t < 0.36363637f)
        return t * (t * 7.5625f);
    if (t < 0.72727275f)
        return (t + -0.54545456f) * 7.5625f * (t + -0.54545456f) + 0.75f;
    // The last threshold is a double in the game.
    if (static_cast<double>(t) >= 0.9090909090909091)
        return (t + -0.95454544f) * 7.5625f * (t + -0.95454544f) + 0.984375f;
    return (t + -0.81818181f) * 7.5625f * (t + -0.81818181f) + 0.9375f;
}

// The segment `sub_1417EBF20` and its siblings pick: the last node at or
// before t, scanned only past three nodes.
i32 Segment(const Path& p, f32 t) {
    const i32 n = static_cast<i32>(p.nodes.size());
    if (n > 3) {
        i32 i = 0;
        while (t >= p.nodes[i].time) {
            if (++i >= n)
                return n - 2;
        }
        return std::max(i - 1, 0);
    }
    return n == 3 && t >= p.nodes[1].time ? 1 : 0;
}

// How far into the segment: the time clamped into it, a zero span a step.
f32 SegmentU(const PathNode& a, const PathNode& b, f32 t) {
    const f32 tc = t >= a.time ? std::min(b.time, t) : a.time;
    const f32 span = b.time - a.time;
    if (span <= 0.0f)
        return t >= a.time ? 1.0f : 0.0f;
    return (tc - a.time) / span;
}

// `sub_1417EBF20`: each node's own min-max lerp by r, then the segment lerp.
f32 SampleNodes(const Path& p, i32 c, f32 r, f32 t) {
    if (p.nodes.size() < 2) {
        const PathNode& n = p.nodes[0];
        return Comp(n.min, c) + (Comp(n.max, c) - Comp(n.min, c)) * r;
    }
    const i32 s = Segment(p, t);
    const PathNode& a = p.nodes[s];
    const PathNode& b = p.nodes[s + 1];
    const f32 u = SegmentU(a, b, t);
    const f32 va = (Comp(a.max, c) - Comp(a.min, c)) * r + Comp(a.min, c);
    return ((Comp(b.max, c) - Comp(b.min, c)) * r + Comp(b.min, c) - va) * u + va;
}

// `sub_1417EC070`: the min lane and the max lane, each lerped on its own.
void SampleLanes(const Path& p, i32 c, f32 t, f32& lo, f32& hi) {
    if (p.nodes.size() < 2) {
        lo = Comp(p.nodes[0].min, c);
        hi = Comp(p.nodes[0].max, c);
        return;
    }
    const i32 s = Segment(p, t);
    const PathNode& a = p.nodes[s];
    const PathNode& b = p.nodes[s + 1];
    const f32 u = SegmentU(a, b, t);
    lo = (Comp(b.min, c) - Comp(a.min, c)) * u + Comp(a.min, c);
    hi = (Comp(b.max, c) - Comp(a.max, c)) * u + Comp(a.max, c);
}

bool OutroApplies(const Path& p, const EvalCtx& c) {
    if (!c.outro || c.outroWeight <= 0.000001f)
        return false;
    return c.looped ? (p.flags & 1u) == 0 : (p.flags & 0x20u) != 0;
}

f32 OutroTime(const Path& p, const EvalCtx& c) {
    return c.looped ? p.loopEnd + (1.0f - p.loopEnd) * c.outroT : 1.0f;
}

// The scalar-time branch (path flag 0x10): the scalar's output clamped; a
// failed input reads 0.
f32 ScalarTime(const Path& p, const EvalCtx& c) {
    if (p.scalars.empty())
        return 0.0f;
    f32 s = 1.0f;
    if (!ScalarOut(p.scalars[0], c, s))
        return 0.0f;
    return Clamp01(s);
}

const Scalar* AxisScalar(const Path& p, i32 axis) {
    if (p.scalars.empty())
        return nullptr;
    if ((p.flags & 2u) && axis < static_cast<i32>(p.scalars.size()))
        return &p.scalars[axis];
    return &p.scalars[0];
}

f32 EvalComponent(const Path& p, i32 comp, const Scalar* sc, f32 r, const EvalCtx& c, bool vec3) {
    if (p.flags & 8u) {
        const PathNode& n = p.nodes[0];
        return (Comp(n.max, comp) - Comp(n.min, comp)) * r + Comp(n.min, comp);
    }
    const bool scalarTime = (p.flags & 0x10u) != 0;
    const f32 t = scalarTime ? ScalarTime(p, c) : NormalisedTime(p, c);
    f32 v = 0.0f;
    if (p.minMax == 1) {
        // `InterpPathFloat_EvalMinMaxCurves`: the scalar scales the lanes,
        // unless it drives the time.
        f32 s = 1.0f;
        if (sc && !scalarTime)
            ScalarOut(*sc, c, s);
        f32 lo = 0.0f, hi = 0.0f;
        SampleLanes(p, comp, t, lo, hi);
        v = ((hi - lo) + s * lo - s * lo) * r + s * lo;
        if (OutroApplies(p, c)) {
            SampleLanes(p, comp, OutroTime(p, c), lo, hi);
            // The vec3 evaluator (0x1417E92B0) tests the wrong flag here and
            // never scales the outro's min lane.
            const f32 slo = vec3 ? lo : s * lo;
            const f32 v2 = ((hi - lo) + slo - slo) * r + slo;
            v = (v2 - v) * c.outroWeight + v;
        }
    } else {
        v = SampleNodes(p, comp, r, t);
        if (OutroApplies(p, c))
            v = (SampleNodes(p, comp, r, OutroTime(p, c)) - v) * c.outroWeight + v;
        f32 s = 1.0f;
        if (!scalarTime && sc && ScalarOut(*sc, c, s))
            v *= s;
    }
    if (p.flags & 0x40u)
        v *= c.gain;
    return v;
}

using Rgba = std::array<u8, 4>;

// The game's byte lerp: the 8.8 product wraps in 16 bits before the shift.
u8 Lerp8(u8 a, u8 b, i32 q) {
    const u16 d = static_cast<u16>(q * (static_cast<i32>(b) - static_cast<i32>(a)));
    return static_cast<u8>(a + (d >> 8));
}

u8 Byte(const Vector4f& v, i32 c) {
    return static_cast<u8>(std::clamp(static_cast<i32>(Comp(v, c)), 0, 255));
}

// `sub_1417EE560`: each node's bytes by the random, then by the segment.
Rgba SampleColor(const Path& p, f32 r, f32 t) {
    const i32 q = static_cast<i32>(r * 256.0f);
    Rgba out{};
    if (p.nodes.size() < 2) {
        for (i32 i = 0; i < 4; ++i)
            out[i] = Lerp8(Byte(p.nodes[0].min, i), Byte(p.nodes[0].max, i), q);
        return out;
    }
    const i32 s = Segment(p, t);
    const PathNode& a = p.nodes[s];
    const PathNode& b = p.nodes[s + 1];
    const i32 qu = static_cast<i32>(SegmentU(a, b, t) * 256.0f);
    for (i32 i = 0; i < 4; ++i) {
        const u8 va = Lerp8(Byte(a.min, i), Byte(a.max, i), q);
        const u8 vb = Lerp8(Byte(b.min, i), Byte(b.max, i), q);
        out[i] = Lerp8(va, vb, qu);
    }
    return out;
}

// sub_1406FA830, the game's float to int: half-even through the 2^23 trick
// within +-8388607; beyond it x +- 0.5 (a float add, so its ties go to even)
// truncated, and cvtt's 0x80000000 past the int range.
i32 GameRound(f32 v) {
    if (std::fabs(v) <= 8388607.0f)
        return static_cast<i32>(std::nearbyint(v));
    const f32 y = v >= 0.0f ? v + 0.5f : v - 0.5f;
    if (!(std::fabs(y) < 2147483648.0f))
        return std::numeric_limits<i32>::min();
    return static_cast<i32>(y);
}

// The int node scan (`sub_1417ECF80`): integers at every stage.
i32 SampleInt(const Path& p, f32 r, f32 t) {
    auto node = [&](const PathNode& n) {
        const i32 a = static_cast<i32>(n.min.x);
        return a + GameRound(static_cast<f32>(static_cast<i32>(n.max.x) - a) * r);
    };
    if (p.nodes.size() < 2)
        return node(p.nodes[0]);
    const i32 s = Segment(p, t);
    const i32 va = node(p.nodes[s]);
    const i32 vb = node(p.nodes[s + 1]);
    return va + GameRound(SegmentU(p.nodes[s], p.nodes[s + 1], t) * static_cast<f32>(vb - va));
}

} // namespace

void Path::Range(f32& lo, f32& hi, i32 c) const {
    lo = 0.0f;
    hi = 0.0f;
    for (usize i = 0; i < nodes.size(); ++i) {
        const f32 a = Comp(nodes[i].min, c);
        const f32 b = Comp(nodes[i].max, c);
        lo = i == 0 ? a : std::min(lo, a);
        hi = i == 0 ? b : std::max(hi, b);
    }
}

f32 DrawDistributed(MwcRng& rng, i32 distribution) {
    const f32 u = rng.NextUnit();
    if (distribution == 9) {
        const f32 u2 = rng.NextUnit();
        return u2 >= 0.5f ? 0.8f : u * 0.8f;
    }
    if (distribution == 10)
        return u < 0.5f ? 0.0f : 1.0f;
    return d3::ApplyDistribution(distribution, u);
}

namespace {

f32 EaseCore(i32 e, f32 t) {
    switch (e) {
    case 1:
        return (t * 2.70158f - 1.70158f) * t * t;
    case 2:
        return (t - 1.0f) * (t - 1.0f) * ((t - 1.0f) * 2.70158f + 1.70158f) + 1.0f;
    case 3:
    case 34: {
        const f32 k1 = e == 3 ? 3.5949094f : 1.35079f;
        const f32 k0 = e == 3 ? 2.5949094f : 0.85079002f;
        if (e == 34) {
            const f32 v5 = t + t;
            if (t >= 0.5f) {
                const f32 x = v5 - 1.0f;
                return (x * k1 - k0) * 1.0f * (x * x) + 0.5f;
            }
            return ((v5 - 1.0f) * (v5 - 1.0f) * ((v5 - 1.0f) * k1 + k0) + 0.5f);
        }
        const f32 v7 = 2.0f * t;
        if (v7 >= 1.0f)
            return ((v7 + -2.0f) * k1 + k0) * ((v7 + -2.0f) * (v7 + -2.0f)) * 0.5f + 1.0f;
        return (v7 * k1 - k0) * v7 * (v7 * 0.5f);
    }
    case 4:
        return 1.0f - BounceOut(1.0f - t);
    case 5:
        return BounceOut(t);
    case 6:
        return t >= 0.5f ? (BounceOut(t + t - 1.0f) + 1.0f) * 0.5f : (1.0f - BounceOut(1.0f - (t + t))) * 0.5f;
    case 7: {
        const f32 v = t * t;
        return v <= 1.0f ? 0.0f - (std::sqrt(1.0f - v) - 1.0f) : 1.0f;
    }
    case 8:
        return t * 0.5f <= 1.0f ? std::sqrt(1.0f - (t - 1.0f) * (t - 1.0f)) : 0.0f;
    case 9: {
        const f32 v7 = t * 2.0f;
        if (v7 < 1.0f)
            return 0.0f - ((std::sqrt(1.0f - v7 * v7) - 1.0f) * 0.5f);
        const f32 v10 = (v7 - 2.0f) * (v7 - 2.0f);
        return v10 <= 1.0f ? (std::sqrt(1.0f - v10) + 1.0f) * 0.5f : 0.5f;
    }
    case 10:
        return t * (t * t);
    case 11:
        return (t - 1.0f) * (t - 1.0f) * (t - 1.0f) + 1.0f;
    case 12: {
        const f32 v7 = 2.0f * t;
        if (v7 >= 1.0f)
            return ((v7 + -2.0f) * (v7 + -2.0f) * (v7 + -2.0f) + 2.0f) * 0.5f;
        return 0.5f * v7 * (v7 * v7);
    }
    case 13:
    case 14:
    case 15: {
        // Penner's elastic, period 0.3 (0.45 in-out), amplitude 1.
        if (t == 0.0f)
            return 0.0f;
        constexpr f32 kTwoPi = 6.2831855f;
        if (e != 15) {
            if (t == 1.0f)
                return 1.0f;
            const f32 p = 0.3f, s = p * 0.25f;
            if (e == 13)
                return 0.0f - (std::pow(2.0f, 10.0f * (t - 1.0f)) * std::sin(((t - 1.0f) - s) * kTwoPi / p));
            return std::sin((t - s) * kTwoPi / p) * std::pow(2.0f, -10.0f * t) + 1.0f;
        }
        const f32 v6 = t * 2.0f;
        if (v6 == 2.0f)
            return 1.0f;
        // In-out multiplies by 1/p where in and out divide; its period is
        // 0.3f * 1.5f, one ulp above 0.45f.
        const f32 p = 0.3f * 1.5f, s = p * 0.25f;
        const f32 x = v6 - 1.0f;
        const f32 sn = std::sin((x - s) * kTwoPi * (1.0f / p));
        if (v6 >= 1.0f)
            return sn * std::pow(2.0f, x * -10.0f) * 0.5f + 1.0f;
        return 0.0f - sn * std::pow(2.0f, x * 10.0f) * 0.5f;
    }
    case 16:
        return t == 0.0f ? 0.0f : std::pow(2.0f, 10.0f * (t - 1.0f));
    case 17:
        return t == 1.0f ? 1.0f : 1.0f - std::pow(2.0f, -10.0f * t);
    case 18: {
        if (t == 0.0f)
            return 0.0f;
        if (t == 1.0f)
            return 1.0f;
        const f32 v8 = t * 2.0f;
        if (v8 >= 1.0f)
            return (2.0f - std::pow(2.0f, -10.0f * (v8 - 1.0f))) * 0.5f;
        return std::pow(2.0f, 10.0f * (v8 - 1.0f)) * 0.5f;
    }
    case 19:
        return t * t;
    case 20:
        return 0.0f - (t * (t - 2.0f));
    case 21: {
        const f32 v6 = t * 2.0f;
        if (v6 >= 1.0f)
            return 0.0f - (((v6 - 1.0f) * (v6 - 3.0f) - 1.0f) * 0.5f);
        return v6 * v6 * 0.5f;
    }
    case 22:
        return t * t * t * t;
    case 23:
        return 0.0f - ((t - 1.0f) * (t - 1.0f) * ((t - 1.0f) * (t - 1.0f)) - 1.0f);
    case 24: {
        const f32 v6 = 2.0f * t;
        if (v6 >= 1.0f)
            return 0.0f - (((v6 - 2.0f) * (v6 - 2.0f) * ((v6 - 2.0f) * (v6 - 2.0f)) - 2.0f) * 0.5f);
        return v6 * v6 * v6 * (0.5f * v6);
    }
    case 25:
        return t * t * (t * t * t);
    case 26:
        return (t - 1.0f) * (t - 1.0f) * (t - 1.0f) * ((t - 1.0f) * (t - 1.0f)) + 1.0f;
    case 27: {
        const f32 v7 = 2.0f * t;
        if (v7 >= 1.0f)
            return ((v7 - 2.0f) * (v7 - 2.0f) * (v7 - 2.0f) * ((v7 - 2.0f) * (v7 - 2.0f)) + 2.0f) * 0.5f;
        return v7 * v7 * v7 * (v7 * v7 * 0.5f);
    }
    case 28:
        return 1.0f - std::cos(t * (kPi * 0.5f));
    case 29:
        return std::sin(t * (kPi * 0.5f));
    case 30:
        return 0.0f - ((std::cos(kPi * t) - 1.0f) * 0.5f);
    case 31:
        return t >= 1.0f ? 1.0f : 0.0f;
    case 32:
        return t > 0.0f ? 1.0f : 0.0f;
    case 33:
        return t > 0.5f ? 1.0f : 0.0f;
    case 35:
        if (t >= 0.5f)
            return ((1.0f - BounceOut(1.0f - (t + t - 1.0f))) + 1.0f) * 0.5f;
        return BounceOut(t + t) * 0.5f;
    case 36: {
        const f32 v4 = t + t;
        if (t >= 0.5f) {
            const f32 v9 = (v4 - 1.0f) * (v4 - 1.0f);
            if (v9 > 1.0f)
                return (1.0f + 1.0f) * 0.5f;
            return (1.0f + (1.0f - std::sqrt(1.0f - v9))) * 0.5f;
        }
        return t <= 1.0f ? std::sqrt(1.0f - (v4 - 1.0f) * (v4 - 1.0f)) * 0.5f : 0.0f;
    }
    case 37: {
        const f32 x = (t + t) - 1.0f;
        return (x * x * x + 1.0f) * 0.5f;
    }
    default:
        return t;
    }
}

} // namespace

f32 Ease(i32 e, f32 t) {
    // Every easing ends by adding to its start b = 0 or subtracting from it,
    // which turns -0 into +0 and keeps a NaN's sign.
    return EaseCore(e, t) + 0.0f;
}

f32 NormalisedTime(const Path& p, const EvalCtx& c) {
    if (c.period == 0.0f)
        return 0.0f;
    if (!c.looped)
        return c.time / c.period;
    if (p.loopStart < 0.000001f && p.loopEnd > 0.999999f) {
        const f32 x = c.time / c.period;
        return x - std::trunc(x);
    }
    f32 time = c.time;
    const f32 hiT = c.period * p.loopEnd;
    if (time > hiT) {
        const f32 loT = p.loopStart * c.period;
        const f32 span = hiT - loT;
        if (span == 0.0f)
            time = loT;
        else
            time = std::max((time - loT) - std::trunc((time - loT) / span) * span, 0.0f) + loT;
    }
    return time / c.period;
}

bool ScalarOut(const Scalar& s, const EvalCtx& c, f32& out) {
    out = 1.0f;
    f32 x = 0.0f;
    const Vector3f& v = c.vec;
    switch (s.function) {
    case 1: x = c.spawn1; break;
    case 2: x = c.spawn2; break;
    case 7: x = c.input7; break;
    case 13: x = v.x; break;
    case 14: x = v.y; break;
    case 15: x = v.z; break;
    case 16: x = v.x + v.y + v.z; break;
    case 17: x = std::max(std::max(v.x, v.y), v.z); break;
    case 18: x = v.x * v.y * v.z; break;
    case 19: x = std::max(v.x, v.y); break;
    case 20: x = v.x * v.y; break;
    default: return false; // none, or gameplay state
    }
    f32 t = (x - s.inA) / s.inB;
    if (s.flags & 2u)
        t = Clamp01(t);
    if (s.flags & 4u)
        t = 1.0f - t;
    if (s.easing != 0)
        t = Ease(s.easing, t);
    out = ((s.remapA + s.remapB) - s.remapA) * t + s.remapA;
    return true;
}

f32 EvalFloat(const Path& p, f32 r, const EvalCtx& c) {
    return p.nodes.empty() ? 0.0f : EvalComponent(p, 0, AxisScalar(p, 0), r, c, false);
}

Vector3f EvalVec3(const Path& p, const Vector3f& r, const EvalCtx& c) {
    if (p.nodes.empty())
        return {0, 0, 0};
    const auto axis = [&](i32 i, f32 u) { return EvalComponent(p, i, AxisScalar(p, i), u, c, true); };
    return {axis(0, r.x), axis(1, r.y), axis(2, r.z)};
}

Vector4f EvalVec4(const Path& p, f32 r, const EvalCtx& c) {
    if (p.nodes.empty())
        return {0, 0, 0, 0};
    const auto lane = [&](i32 i) { return EvalComponent(p, i, AxisScalar(p, 0), r, c, false); };
    return {lane(0), lane(1), lane(2), lane(3)};
}

std::array<u8, 4> EvalColor(const Path& p, f32 r, const EvalCtx& c) {
    if (p.nodes.empty())
        return {255, 255, 255, 255};
    if (p.flags & 8u)
        return SampleColor(Path{{p.nodes[0]}}, r, 0.0f);
    const bool scalarTime = (p.flags & 0x10u) != 0;
    const f32 t = scalarTime ? ScalarTime(p, c) : NormalisedTime(p, c);
    Rgba v = SampleColor(p, r, t);
    if (OutroApplies(p, c)) {
        const Rgba v2 = SampleColor(p, r, OutroTime(p, c));
        const i32 q = static_cast<i32>(c.outroWeight * 256.0f);
        for (i32 i = 0; i < 4; ++i)
            v[i] = Lerp8(v[i], v2[i], q);
    }
    f32 s = 1.0f;
    if (!scalarTime && !p.scalars.empty() && ScalarOut(p.scalars[0], c, s)) {
        // sub_1417EECD0: each byte scaled, rounded half-even, and stored
        // as its low byte, unclamped.
        for (u8& b : v)
            b = static_cast<u8>(GameRound(static_cast<f32>(b) * s));
    }
    return v;
}

void EvalLanes(const Path& p, const EvalCtx& c, f32& lo, f32& hi) {
    if (p.flags & 8u) {
        lo = p.nodes[0].min.x;
        hi = p.nodes[0].max.x;
        return;
    }
    const bool scalarTime = (p.flags & 0x10u) != 0;
    const f32 t = scalarTime ? ScalarTime(p, c) : NormalisedTime(p, c);
    f32 s = 1.0f;
    if (!scalarTime && !p.scalars.empty())
        ScalarOut(p.scalars[0], c, s);
    f32 a = 0.0f, b = 0.0f;
    SampleLanes(p, 0, t, a, b);
    if (p.minMax == 1) {
        // sub_1417EC180: the scalar scales the min lane and carries the max
        // with it; no gain.
        const f32 l = a * s, h = (b - a) + l;
        lo = l;
        hi = h;
        if (OutroApplies(p, c)) {
            SampleLanes(p, 0, OutroTime(p, c), a, b);
            const f32 l2 = a * s;
            lo = (l2 - l) * c.outroWeight + l;
            hi = (((b - a) + l2) - h) * c.outroWeight + h;
        }
        return;
    }
    lo = a;
    hi = b;
    if (OutroApplies(p, c)) {
        SampleLanes(p, 0, OutroTime(p, c), a, b);
        lo = (a - lo) * c.outroWeight + lo;
        hi = (b - hi) * c.outroWeight + hi;
    }
    lo = s * lo;
    hi = s * hi;
    if (p.flags & 0x40u) {
        lo = c.gain * lo;
        hi = c.gain * hi;
    }
}

void EvalLanes3(const Path& p, const EvalCtx& c, Vector3f& lo, Vector3f& hi) {
    const PathNode& n0 = p.nodes[0];
    if (p.flags & 8u) {
        lo = {n0.min.x, n0.min.y, n0.min.z};
        hi = {n0.max.x, n0.max.y, n0.max.z};
        return;
    }
    const bool scalarTime = (p.flags & 0x10u) != 0;
    // sub_1417E9CF0 (the min/max form) reads the scalars under scalar time too.
    const bool scaled = p.minMax == 1 || !scalarTime;
    const f32 t = scalarTime ? ScalarTime(p, c) : NormalisedTime(p, c);
    const bool outro = OutroApplies(p, c);
    const f32 to = outro ? OutroTime(p, c) : 0.0f;
    f32 l[3], h[3];
    for (i32 i = 0; i < 3; ++i) {
        f32 s = 1.0f;
        if (scaled && !p.scalars.empty())
            ScalarOut(*AxisScalar(p, i), c, s);
        f32 a = 0.0f, b = 0.0f;
        SampleLanes(p, i, t, a, b);
        if (p.minMax == 1) {
            const f32 sl = a * s, sh = (b - a) + sl;
            l[i] = sl;
            h[i] = sh;
            if (outro) {
                SampleLanes(p, i, to, a, b);
                const f32 l2 = a * s;
                l[i] = (l2 - sl) * c.outroWeight + sl;
                h[i] = (((b - a) + l2) - sh) * c.outroWeight + sh;
            }
            continue;
        }
        l[i] = a;
        h[i] = b;
        if (outro) {
            SampleLanes(p, i, to, a, b);
            l[i] = (a - l[i]) * c.outroWeight + l[i];
            h[i] = (b - h[i]) * c.outroWeight + h[i];
        }
        l[i] = s * l[i];
        h[i] = s * h[i];
    }
    if (p.flags & 0x40u) {
        for (i32 i = 0; i < 3; ++i) {
            l[i] = c.gain * l[i];
            h[i] = c.gain * h[i];
        }
    }
    lo = {l[0], l[1], l[2]};
    hi = {h[0], h[1], h[2]};
}

i32 EvalInt(const Path& p, f32 r, const EvalCtx& c) {
    if (p.nodes.empty())
        return 0;
    if (p.flags & 8u) {
        const i32 a = static_cast<i32>(p.nodes[0].min.x);
        return GameRound(static_cast<f32>(static_cast<i32>(p.nodes[0].max.x) - a) * r) + a;
    }
    const bool scalarTime = (p.flags & 0x10u) != 0;
    const f32 t = scalarTime ? ScalarTime(p, c) : NormalisedTime(p, c);
    i32 v = SampleInt(p, r, t);
    if (OutroApplies(p, c))
        v += GameRound(c.outroWeight * static_cast<f32>(SampleInt(p, r, OutroTime(p, c)) - v));
    f32 s = 1.0f;
    if (!scalarTime && !p.scalars.empty() && ScalarOut(p.scalars[0], c, s))
        v = GameRound(static_cast<f32>(v) * s);
    if (p.flags & 0x40u)
        v = GameRound(static_cast<f32>(v) * c.gain);
    return v;
}

namespace {

f32 DrawFor(const Path& p, MwcRng& rng) {
    return (p.flags & 4u) ? 0.0f : DrawDistributed(rng, p.distribution);
}

} // namespace

f32 DrawFloat(const Path& p, i32 k, u32 seed, const EvalCtx& c, f32 def) {
    if (p.nodes.empty())
        return def;
    MwcRng rng = MwcRng::ForChannel(k, seed);
    return EvalFloat(p, DrawFor(p, rng), c);
}

Vector3f DrawVec3(const Path& p, i32 k, u32 seed, const EvalCtx& c, const Vector3f& def) {
    if (p.nodes.empty())
        return def;
    MwcRng rng = MwcRng::ForChannel(k, seed);
    Vector3f r{0, 0, 0};
    if (!(p.flags & 4u)) {
        r.x = DrawDistributed(rng, p.distribution);
        r.y = DrawDistributed(rng, p.distribution);
        r.z = DrawDistributed(rng, p.distribution);
    }
    return EvalVec3(p, r, c);
}

Vector4f DrawVec4(const Path& p, i32 k, u32 seed, const EvalCtx& c, const Vector4f& def) {
    if (p.nodes.empty())
        return def;
    MwcRng rng = MwcRng::ForChannel(k, seed);
    return EvalVec4(p, DrawFor(p, rng), c);
}

std::array<u8, 4> DrawColor(const Path& p, i32 k, u32 seed, const EvalCtx& c) {
    if (p.nodes.empty())
        return {255, 255, 255, 255};
    MwcRng rng = MwcRng::ForChannel(k, seed);
    return EvalColor(p, DrawFor(p, rng), c);
}

i32 DrawInt(const Path& p, i32 k, u32 seed, const EvalCtx& c, i32 def) {
    if (p.nodes.empty())
        return def;
    MwcRng rng = MwcRng::ForChannel(k, seed);
    return EvalInt(p, DrawFor(p, rng), c);
}

bool EvalBurst(const Path& p, MwcRng& rng, const EvalCtx& c, f32 dt, f32 outroDuration, i32& out) {
    const f32 r = DrawFor(p, rng);
    EvalCtx before = c;
    before.time = c.time - dt;
    f32 t1 = NormalisedTime(p, c);
    f32 t0 = NormalisedTime(p, before);
    if (OutroApplies(p, c)) {
        // The outro's window, over the path's [loopEnd, 1].
        f32 u = c.outroT;
        if (outroDuration > 0.0f)
            u = c.outroT - dt / outroDuration;
        u = u >= 0.0f ? std::min(u, 1.0f) : 0.0f;
        t1 = c.looped ? OutroTime(p, c) : 1.0f;
        t0 = c.looped ? (1.0f - p.loopEnd) * u + p.loopEnd : 1.0f;
    }
    out = 0;
    bool found = false;
    // A node's time is tested as the game's comiss does: a NaN is skipped.
    auto sum = [&](f32 from, f32 to) {
        for (const PathNode& n : p.nodes) {
            if (!(n.time >= from))
                continue;
            if (n.time >= to)
                break;
            const i32 a = static_cast<i32>(n.min.x);
            const i32 v = GameRound(static_cast<f32>(static_cast<i32>(n.max.x) - a) * r) + a;
            out = found ? out + v : v;
            found = true;
        }
    };
    if (t1 >= t0) {
        sum(t0, t1);
    } else {
        sum(t0, p.loopEnd);
        sum(p.loopStart, t1);
    }
    // `sub_1417EF220`, the int scalar, on the sum whatever the time flag.
    f32 s = 1.0f;
    if (!p.scalars.empty() && ScalarOut(p.scalars[0], c, s))
        out = GameRound(static_cast<f32>(out) * s);
    return found;
}

} // namespace whiteout::flakes::renderer::particle::d4

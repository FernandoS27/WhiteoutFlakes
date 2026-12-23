// A particle's texture animations: the flipbooks' init and step
// (`sub_1413915D0`, `sub_141391210`; the curve's `sub_141391380`,
// `sub_141391000`), the scrolls' (`sub_140D55F20`, `sub_140D56710`) and the
// quad UVs `sub_140FEA910` makes of `TexAnim_Evaluate` (0x140D57240), each in
// the game's float order.
#include "renderer/particle/d4/d4_emitter.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace whiteout::flakes::renderer::particle::d4 {

namespace {

constexpr f32 kWord = 2.3283064e-10f; // 2^-32

// cvttss2si: out of range and NaN give INT_MIN.
i32 TruncToInt(f32 x) {
    return x > -2147483648.0f && x < 2147483648.0f ? static_cast<i32>(x) : INT32_MIN;
}

// `sub_141391830`: an int range's draw, on the stream.
u32 PickStart(u32 word, u32 min, u32 span) {
    return min + ((span & (span + 1u)) ? word % (span + 1u) : word & span);
}

// A span the draws skip: ucomiss + jz, so NaN counts as zero.
bool NoSpan(f32 span) {
    return !(span < 0.0f || span > 0.0f);
}

// `sub_1407D0810`: a float range's draw; a zero span draws nothing.
f32 RangeDraw(f32 lo, f32 span, MwcRng& rng) {
    if (NoSpan(span))
        return lo;
    return static_cast<f32>(rng.Next()) * kWord * span + lo;
}

i32 FrameCount(const TexAnim& t) {
    return static_cast<i32>(t.frames.size());
}

const TexFrame& FrameAt(const TexAnim& t, i32 i) {
    const i32 n = FrameCount(t);
    return t.frames[static_cast<usize>(i < 0 ? 0 : (i > n - 1 ? n - 1 : i))];
}

void InitFrames(const TexAnim& t, u32 seed, MwcRng& global, TexAnimState& s) {
    const i32 n = FrameCount(t);
    if (n == 0)
        return; // zeroed: its rate stops it at once
    u32 start = 0;
    f32 rate = t.rateLo, delay = t.delayLo;
    if (t.randomSeed != 0) {
        // The game mixes in its start time in milliseconds; 0 here.
        const u32 word = (666u + seed) * 1791398085u + 666u;
        start = PickStart(word, t.startMin, t.startSpan);
        rate = RangeDraw(t.rateLo, t.rateSpan, global);
        delay = RangeDraw(t.delayLo, t.delaySpan, global);
    } else if (seed != 0) {
        MwcRng r{seed, 666u};
        start = PickStart(r.Next(), t.startMin, t.startSpan);
        if (!NoSpan(t.rateSpan))
            rate = static_cast<f32>(r.Next()) * kWord * t.rateSpan + t.rateLo;
        if (!NoSpan(t.delaySpan))
            delay = static_cast<f32>(r.Next()) * kWord * t.delaySpan + t.delayLo;
    } else {
        start = PickStart(global.Next(), t.startMin, t.startSpan);
        rate = RangeDraw(t.rateLo, t.rateSpan, global);
        delay = RangeDraw(t.delayLo, t.delaySpan, global);
    }
    const i32 first = static_cast<i32>(start) < n - 1 ? static_cast<i32>(start) : n - 1;
    s.frameInt = first;
    s.frame = s.start = static_cast<f32>(first);
    s.limit = static_cast<f32>(n) - 0.0001f;
    s.rate = t.overLife ? 3.4028235e38f : rate;
    s.delay = delay;
}

void InitCurve(const TexAnim& t, u32 seed, MwcRng& global, TexAnimState& s) {
    const i32 n = FrameCount(t);
    // Its seed's hashing rotates back to the word itself.
    s.seed = seed != 0 ? seed : global.Next();
    f32 r = 0.0f;
    if (!(t.framesOverTime.flags & 4u)) {
        MwcRng d{s.seed, 666u};
        r = DrawDistributed(d, t.framesOverTime.distribution);
    }
    EvalCtx c;
    c.looped = false;
    c.time = 0.0f;
    c.period = 1.0f;
    const u32 frame = static_cast<u32>(EvalInt(t.framesOverTime, r, c));
    s.frameInt = n ? static_cast<i32>(frame % static_cast<u32>(n)) : 0;
    s.rate = 3.4028235e38f;
    s.frame = 0.0f;
    s.limit = t.overLife ? 0.0f : RangeDraw(t.durationLo, t.durationSpan, global);
    s.delay = static_cast<f32>(n);
    s.start = 0.0f;
}

u32 StepFrames(const TexAnim& t, TexAnimState& s, f32 dt, f32 age, f32 life) {
    if (!(std::fabs(s.rate) >= 0.000001f))
        return 3;
    f32 f = 0.0f;
    if (t.overLife) {
        if (!(life < 0.0f || life > 0.0f))
            return 0;
        const f32 x = age / life;
        f = x > 2.0f ? ((x - std::trunc(x)) + 1.0f) * s.limit + s.start : x * s.limit + s.start;
        s.frame = f;
    } else {
        if (s.delay > 0.0f) {
            s.delay = s.delay - dt;
            if (s.delay > 0.0f)
                return 0;
            s.delay = 0.0f;
        }
        s.prev = s.frame;
        f = s.rate * dt + s.frame;
        s.frame = f;
    }
    u32 out = 0;
    if (t.playbackMode == 2) {
        if (f >= s.limit) {
            do {
                f = f - s.limit;
                out |= 1u;
            } while (f >= s.limit);
            s.frame = f;
        }
    } else if (t.playbackMode == 0 && f >= s.limit) {
        f = s.limit < f ? s.limit : f;
        s.rate = 0.0f;
        out = 3;
        s.frame = f;
    } // mode 1: the game asserts
    s.frameInt = TruncToInt(f);
    return out;
}

u32 StepCurve(const TexAnim& t, TexAnimState& s, f32 dt, f32 age, f32 life) {
    if (!(std::fabs(s.rate) >= 0.000001f))
        return 3;
    s.frame = dt + s.frame;
    EvalCtx c;
    c.looped = t.playbackMode == 2;
    c.time = t.overLife ? age : s.frame;
    c.period = t.overLife ? life : s.limit;
    f32 r = 0.0f;
    if (!(t.framesOverTime.flags & 4u)) {
        MwcRng d{s.seed, 666u};
        r = DrawDistributed(d, t.framesOverTime.distribution);
    }
    const i32 frame = EvalInt(t.framesOverTime, r, c);
    const i32 n = TruncToInt(s.delay);
    s.frameInt = n > 0 ? frame % n : 0;
    if (!(c.time >= c.period))
        return 0;
    if (t.playbackMode == 2)
        return 1;
    if (t.playbackMode == 0) {
        s.rate = 0.0f;
        return 3;
    }
    return 0;
}

constexpr u32 kMwcMul = 1791398085u;
// The two words a scroll's seeded start mixes in (0x1435EF688), which the
// game sets at run time; 0 and 666 stand for them, as in the recorder.
constexpr u32 kSeedMixLo = 0u, kSeedMixHi = 666u;
constexpr f32 kTurnPerWord = std::bit_cast<f32>(0x30C90FDBu); // 2π / 2^32

// A scroll's random start word: its own seed (mixed with the particle's by
// murmur3's finaliser under @p mix), else the particle's, else the stream.
// The game converts it unsigned.
u32 ScrollWord(u32 own, bool mix, u32 seed, MwcRng& global) {
    if (own != 0) {
        if (mix && seed != 0) {
            u32 h = (own ^ (own >> 16)) * 0x85EBCA6Bu;
            h = (h ^ (h >> 13)) * 0xC2B2AE35u;
            own = (h ^ (h >> 16)) ^ seed;
        }
        return kSeedMixLo * own * kMwcMul + kSeedMixHi;
    }
    if (seed != 0)
        return seed * kMwcMul + 666u; // after the start time's two calls
    return global.Next();
}

void InitScroll(const TexAnim& t, u32 seed, MwcRng& global, const EvalCtx* c, ScrollState& s) {
    const u32 f = t.animFlags;
    if (t.kind == TexAnimKind::TranslationCurve) {
        s.uRandom = DrawDistributed(global, t.pathU.distribution);
        s.vRandom = DrawDistributed(global, t.pathV.distribution);
        if (c) {
            ScalarOut(t.uScaleScalar, *c, s.uScale);
            ScalarOut(t.vScaleScalar, *c, s.vScale);
        }
        return;
    }
    s.u = ((f & 1u) ? static_cast<f32>(ScrollWord(t.uSeed, (f & 0x20u) != 0, seed, global)) * kWord : t.uInitial) /
          t.uScale;
    s.v = ((f & 2u) ? static_cast<f32>(ScrollWord(t.vSeed, (f & 0x40u) != 0, seed, global)) * kWord : t.vInitial) /
          t.vScale;
    s.turn = (f & 0x10u) ? static_cast<f32>(ScrollWord(t.turnSeed, (f & 0x80u) != 0, seed, global)) * kTurnPerWord
                         : t.turnInitial;
    s.uSpeedBase = RangeDraw(t.uSpeedLo, t.uSpeedSpan, global) * 0.1f;
    s.vSpeedBase = RangeDraw(t.vSpeedLo, t.vSpeedSpan, global) * 0.1f;
    s.uSpeed = s.uSpeedBase;
    s.vSpeed = s.vSpeedBase;
    if (c) {
        f32 ku = 1.0f, kv = 1.0f;
        ScalarOut(t.uSpeedScalar, *c, ku);
        ScalarOut(t.vSpeedScalar, *c, kv);
        s.uSpeed = ku * s.uSpeedBase;
        s.vSpeed = kv * s.vSpeedBase;
        ScalarOut(t.uScaleScalar, *c, s.uScale);
        ScalarOut(t.vScaleScalar, *c, s.vScale);
    }
    s.turnSpeed = RangeDraw(t.turnSpeedLo, t.turnSpeedSpan, global);
}

// A UV scale times its scalar's, rounded (`roundf`) under its flag when the
// scalar's is not 1.
f32 ScrollScale(f32 scalar, f32 scale, bool round) {
    const f32 x = scalar * scale;
    return round && scalar != 1.0f ? std::round(x) : x;
}

// The game's wrap a step at a time; a value it could never bring in (it
// would spin there) is left where it is.
f32 WrapBy(f32 x, f32 lo, f32 hi, f32 step) {
    while (x < lo) {
        const f32 n = x + step;
        if (n == x)
            break;
        x = n;
    }
    while (x > hi) {
        const f32 n = x - step;
        if (n == x)
            break;
        x = n;
    }
    return x;
}

u32 StepScroll(const TexAnim& t, ScrollState& s, f32 dt, f32 clock, const EvalCtx* c) {
    const f32 step = t.kind == TexAnimKind::Translation && (t.animFlags & 4u) ? clock - s.clock : dt;
    s.clock = clock;
    const auto scalar = [&](const Scalar& sc, f32& out) {
        if (c && !(sc.flags & 1u)) // flag 1: kept from the birth
            ScalarOut(sc, *c, out);
    };
    if (t.kind == TexAnimKind::TranslationCurve) {
        s.u = s.v = 0.0f;
        scalar(t.uScaleScalar, s.uScale);
        scalar(t.vScaleScalar, s.vScale);
        return 0;
    }
    scalar(t.uScaleScalar, s.uScale);
    scalar(t.vScaleScalar, s.vScale);
    if (c && !(t.uSpeedScalar.flags & 1u)) {
        f32 k = 1.0f;
        ScalarOut(t.uSpeedScalar, *c, k);
        s.uSpeed = k * s.uSpeedBase;
    }
    if (c && !(t.vSpeedScalar.flags & 1u)) {
        f32 k = 1.0f;
        ScalarOut(t.vSpeedScalar, *c, k);
        s.vSpeed = k * s.vSpeedBase;
    }
    const f32 su = ScrollScale(s.uScale, t.uScale, (t.animFlags & 0x100u) != 0);
    const f32 sv = ScrollScale(s.vScale, t.vScale, (t.animFlags & 0x200u) != 0);
    f32 u = step * s.uSpeed + s.u;
    f32 v = step * s.vSpeed + s.v;
    switch (t.pin) {
    case 0:
        u = u >= 0.0f ? (u < 1.0f ? u : 1.0f) : 0.0f;
        v = v >= 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;
        break;
    case 1:
        u = WrapBy(u, 0.0f, 1.0f, 1.0f);
        v = WrapBy(v, 0.0f, 1.0f, 1.0f);
        break;
    case 2:
        u = WrapBy(u, -16.0f, 16.0f, 32.0f);
        v = WrapBy(v, -16.0f, 16.0f, 32.0f);
        break;
    case 3: {
        // One tile of the scaled texture, at most 16.
        const f32 tu = su > 0.000001f ? std::min(1.0f / su, 16.0f) : 1.0f;
        const f32 tv = sv > 0.000001f ? std::min(1.0f / sv, 16.0f) : 1.0f;
        u = WrapBy(u, 0.0f, tu, tu);
        v = WrapBy(v, 0.0f, tv, tv);
        break;
    }
    default: break;
    }
    s.u = u;
    s.v = v;
    s.turn = Wrap2Pi(step * s.turnSpeed + s.turn);
    return 0;
}

} // namespace

Mat4 Mul(const Mat4& a, const Mat4& b) {
    Mat4 o{};
    for (usize i = 0; i < 4; ++i)
        for (usize j = 0; j < 4; ++j)
            o[i * 4 + j] = (a[i * 4 + 3] * b[12 + j] + a[i * 4 + 2] * b[8 + j]) +
                           (a[i * 4 + 0] * b[j] + a[i * 4 + 1] * b[4 + j]);
    return o;
}

namespace {

Mat4 Scroll(f32 su, f32 sv, f32 u, f32 v) {
    return {su, 0, 0, 0, 0, sv, 0, 0, 0, 0, 1, 0, u * su, v * sv, 0, 1};
}

// `TexAnim_Evaluate`: the texture's UV transform and its kind (0 none, 1 a
// frame's offset, 3 a matrix, 4 a turned one), which picks the flips.
i32 Evaluate(const TexAnim& t, const TexAnimState& s, const EvalCtx* c, Mat4& m) {
    m = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    switch (t.kind) {
    case TexAnimKind::FrameByFrame:
    case TexAnimKind::FrameByFrameCurve: {
        // `sub_140D56D50`: the frame's corner, in the first frame's size
        // when the layer scales its UVs to a frame.
        if (!t.bound || t.frames.empty())
            return 0;
        const TexFrame& f = FrameAt(t, s.frameInt);
        m[12] = f.u0;
        m[13] = f.v0;
        if (!t.scaleUVsToFrame)
            return 1;
        m[0] = t.frames[0].u1;
        m[5] = t.frames[0].v1;
        return 3;
    }
    case TexAnimKind::Scale:
        m[0] = t.uScale;
        m[5] = t.vScale;
        return t.uScale != 1.0f || t.vScale != 1.0f ? 3 : 0;
    case TexAnimKind::TranslationCurve: {
        const ScrollState& r = s.scroll;
        const f32 u = c ? EvalFloat(t.pathU, r.uRandom, *c) : r.u;
        const f32 v = c ? EvalFloat(t.pathV, r.vRandom, *c) : r.v;
        m = Scroll(ScrollScale(r.uScale, t.uScale, (t.animFlags & 0x100u) != 0),
                   ScrollScale(r.vScale, t.vScale, (t.animFlags & 0x200u) != 0), u, v);
        return 3;
    }
    case TexAnimKind::Translation: {
        const ScrollState& r = s.scroll;
        m = Scroll(ScrollScale(r.uScale, t.uScale, (t.animFlags & 0x100u) != 0),
                   ScrollScale(r.vScale, t.vScale, (t.animFlags & 0x200u) != 0), r.u, r.v);
        if (!(r.turn < 0.0f || r.turn > 0.0f))
            return 3;
        // `sub_140D56B90`: the turn about the pivot.
        f32 sn = 0.0f, cs = 1.0f;
        SinCos(r.turn, sn, cs);
        const f32 px = t.pivot.x, py = t.pivot.y;
        const Mat4 turn{cs, sn, 0, 0, -sn, cs, 0, 0, 0, 0, 1, 0,
                        (px - cs * px) - (-sn * py), (py - sn * px) - cs * py, 0, 1};
        m = t.order == 0 ? Mul(turn, m) : Mul(m, turn);
        return 4;
    }
    default: return 0;
    }
}

} // namespace

void TexAnimInit(const TexAnim& t, u32 seed, MwcRng& global, TexAnimState& s, const EvalCtx* c) {
    s = {};
    if (!t.bound)
        return;
    if (t.kind == TexAnimKind::FrameByFrame)
        InitFrames(t, seed, global, s);
    else if (t.kind == TexAnimKind::FrameByFrameCurve)
        InitCurve(t, seed, global, s);
    else if (t.kind == TexAnimKind::Translation || t.kind == TexAnimKind::TranslationCurve)
        InitScroll(t, seed, global, c, s.scroll);
}

u32 TexAnimStep(const TexAnim& t, TexAnimState& s, f32 dt, f32 age, f32 life, const EvalCtx* c, f32 clock) {
    if (t.kind == TexAnimKind::FrameByFrame)
        return StepFrames(t, s, dt, age, life);
    if (t.kind == TexAnimKind::FrameByFrameCurve)
        return StepCurve(t, s, dt, age, life);
    if (t.kind == TexAnimKind::Translation || t.kind == TexAnimKind::TranslationCurve)
        return StepScroll(t, s.scroll, dt, clock, c);
    return 0;
}

std::array<f32, 6> TexAnimRows(const TexAnim& t, const TexAnimState& s, const EvalCtx* c) {
    Mat4 m;
    Evaluate(t, s, c, m);
    return {m[0], m[4], m[12], m[1], m[5], m[13]};
}

Vector2f DecalTrim(const TexAnim& t, const TexAnimState& s, bool crossFade) {
    if (t.frames.empty())
        return {1.0f, 1.0f};
    TexFrame f;
    switch (t.kind) {
    case TexAnimKind::FrameByFrame:
    case TexAnimKind::FrameByFrameCurve: {
        // `sub_140FEB760`.
        f = FrameAt(t, s.frameInt);
        if (!crossFade || std::fabs(s.rate) < 0.000001f)
            break;
        const i32 count = static_cast<i32>(t.frames.size());
        const i32 after = s.frameInt + 1;
        const TexFrame& n = FrameAt(t, t.playbackMode == 2 && after >= count ? 0 : after);
        const TexFrame whole = f;
        f.trimU0 = std::fmin(n.trimU0 - n.u0, whole.trimU0 - whole.u0) + whole.u0;
        f.trimU1 = whole.u1 - std::fmin(n.u1 - n.trimU1, whole.u1 - whole.trimU1);
        f.trimV0 = std::fmin(n.trimV0 - n.v0, whole.trimV0 - whole.v0) + whole.v0;
        f.trimV1 = whole.v1 - std::fmin(n.v1 - n.trimV1, whole.v1 - whole.trimV1);
        break;
    }
    case TexAnimKind::Scale:
    case TexAnimKind::Translation:
    case TexAnimKind::TranslationCurve:
        if (t.uScale != 1.0f || t.vScale != 1.0f)
            return {1.0f, 1.0f};
        f = t.kind == TexAnimKind::Scale ? FrameAt(t, s.frameInt) : t.frames[0];
        break;
    default: return {1.0f, 1.0f};
    }
    const f32 cu = (f.u1 + f.u0) * 0.5f, cv = (f.v1 + f.v0) * 0.5f;
    const f32 u = std::fmax(f.trimU1 - cu, cu - f.trimU0), v = std::fmax(f.trimV1 - cv, cv - f.trimV0);
    return {(u + u) / (f.u1 - f.u0), (v + v) / (f.v1 - f.v0)};
}

QuadUv TexAnimUv(const TexAnim& t, const TexAnimState& s, const TexFrame& rect, bool flipU, bool flipV,
                 const EvalCtx* c) {
    const f32 du = rect.u1 - rect.u0, dv = rect.v1 - rect.v0;
    Mat4 m;
    const i32 kind = Evaluate(t, s, c, m);
    QuadUv q;
    auto& k = q.corner;
    const f32 tx = m[12], ty = m[13];
    if (kind == 1) {
        k[0] = {tx + du, ty + dv};
        k[1] = {tx, ty + dv};
        k[2] = {tx + du, ty};
        k[3] = {tx, ty};
        q.centre = {du * 0.5f + tx, dv * 0.5f + ty};
    } else if (kind >= 2) {
        const f32 au = m[4] * dv, bu = m[0] * du, av = m[5] * dv, bv = m[1] * du;
        k[0] = {(au + bu) + tx, (av + bv) + ty};
        k[1] = {tx + au, ty + av};
        k[2] = {tx + bu, ty + bv};
        k[3] = {tx, ty};
        q.centre = {(au + bu) * 0.5f + tx, (av + bv) * 0.5f + ty};
    } else {
        k[0] = {du, dv};
        k[1] = {0.0f, dv};
        k[2] = {du, 0.0f};
        k[3] = {0.0f, 0.0f};
        q.centre = {du * 0.5f, dv * 0.5f};
    }
    // `sub_140FEA830`: a turned or kind-2 transform mirrors in [0, 1]; the
    // others swap within the rect.
    const bool mirror = kind == 2 || kind == 4;
    if (flipU) {
        if (mirror) {
            for (Vector2f& p : k)
                p.x = 1.0f - p.x;
            q.centre.x = 1.0f - q.centre.x;
        } else {
            std::swap(k[0].x, k[1].x);
            std::swap(k[2].x, k[3].x);
        }
    }
    if (flipV) {
        if (mirror) {
            for (Vector2f& p : k)
                p.y = 1.0f - p.y;
            q.centre.y = 1.0f - q.centre.y;
        } else {
            const f32 hi = k[0].y, lo = k[2].y;
            k[0].y = k[1].y = lo;
            k[2].y = k[3].y = hi;
        }
    }
    return q;
}

Vector2f BillboardHalfSize(f32 size, f32 axisX, f32 axisY, const TexAnim* primary, const TexAnimState* state,
                           TexFrame& frame) {
    f32 aspect = 1.0f;
    if (primary && state && !primary->frames.empty()) {
        frame = FrameAt(*primary, state->frameInt);
        aspect = ((frame.v1 - frame.v0) * static_cast<f32>(static_cast<i32>(primary->height))) /
                 ((frame.u1 - frame.u0) * static_cast<f32>(static_cast<i32>(primary->width)));
    }
    const f32 half = size * 0.5f;
    return {half * axisX, (half * aspect) * axisY};
}

QuadUv PlainQuadUv(const TexFrame& rect, bool flipU, bool flipV) {
    const f32 w = rect.u1 - rect.u0, h = rect.v1 - rect.v0;
    QuadUv q;
    q.corner = {Vector2f{w, h}, Vector2f{0.0f, h}, Vector2f{w, 0.0f}, Vector2f{0.0f, 0.0f}};
    q.centre = {w * 0.5f, h * 0.5f};
    if (flipU) {
        std::swap(q.corner[0].x, q.corner[1].x);
        std::swap(q.corner[2].x, q.corner[3].x);
    }
    if (flipV) {
        // The game sets each pair from the other's first corner.
        const f32 top = q.corner[0].y, bottom = q.corner[2].y;
        q.corner[0].y = q.corner[1].y = bottom;
        q.corner[2].y = q.corner[3].y = top;
    }
    return q;
}

f32 VertexHalf(f32 x) {
    const u32 h = VertexHalfBits(x);
    // The GPU's read: a half widens exactly.
    const u32 he = (h >> 10) & 0x1Fu, hm = h & 0x3FFu;
    const f32 s = (h & 0x8000u) ? -1.0f : 1.0f;
    if (he == 0)
        return s * static_cast<f32>(hm) * 0x1p-24f;
    if (he == 31)
        return hm ? std::numeric_limits<f32>::quiet_NaN() : s * std::numeric_limits<f32>::infinity();
    return std::bit_cast<f32>(((h & 0x8000u) << 16) | ((he + 112u) << 23) | (hm << 13));
}

u16 VertexHalfBits(f32 x) {
    const u32 b = std::bit_cast<u32>(x);
    const u32 sign = (b >> 16) & 0x8000u;
    const u32 mant = b & 0x7FFFFFu;
    const u32 exp = b & 0x7F800000u;
    u32 h = sign;
    if ((b & 0x7FFFFFFFu) == 0 || exp == 0) {
        h = sign;
    } else if (exp == 0x7F800000u) {
        h = mant ? 0xFE00u : sign | 0x7C00u;
    } else {
        const i32 e = static_cast<i32>(exp >> 23) - 112;
        if (e >= 31)
            h = sign | 0x7C00u;
        else if (e > 0)
            h = (sign | (static_cast<u32>(e) << 10) | (mant >> 13)) + ((mant & 0x1000u) ? 1u : 0u);
        else if (14 - e <= 24)
            h = sign | (((mant | 0x800000u) >> (14 - e)) + (((mant | 0x800000u) >> (13 - e)) & 1u));
    }
    return static_cast<u16>(h);
}

} // namespace whiteout::flakes::renderer::particle::d4

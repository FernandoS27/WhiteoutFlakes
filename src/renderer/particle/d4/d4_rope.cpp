// A rope's runtime: Rope_Create's flip pick, Rope_Begin, Rope_InitKnots and
// the tick, Rope_Update (0x140E029F0) with Rope_ResolveLinks, Rope_PlaceKnots
// and the VerletChain it steps, Rope_BuildRenderPoints, then Rope_Submit's
// four builders, their static index buffers (0x140DFF3C0) expanded into
// triangle lists. The expressions keep the binary's operand order.
#include "renderer/particle/d4/d4_rope.h"
#include "renderer/particle/d4/d4_trail.h"
#include "renderer/particle/output/particle_draw.h"
#include "renderer/particle/output/particle_geometry.h"

#include <algorithm>
#include <climits>
#include <cmath>

namespace whiteout::flakes::renderer::particle::d4 {

namespace {

constexpr f32 kTwoPi = 6.2831855f;
constexpr f32 kSixtieth = 0.016666668f;
/// `sub_140752210()+120` picks 50 pre-roll steps, else 10 [inferred: 50].
constexpr i32 kPreRoll = 50;
constexpr usize kMaxConstraints = 512;

// cvttss2si: INT_MIN out of range or NaN.
i32 Trunc(f32 x) {
    return std::fabs(x) < 2147483648.0f ? static_cast<i32>(x) : INT_MIN;
}

// `GameRound` (0x1406FA830): half to even.
i32 GameRound(f32 x) {
    return static_cast<i32>(std::nearbyint(x));
}

// `GameRound`'s low byte, for an alpha under 1.
u8 RoundByte(f32 x) {
    return static_cast<u8>(GameRound(x));
}

// (a·b·0x10203) >> 24, the game's a·b/255.
u8 Mul8(u8 a, u8 b) {
    return static_cast<u8>((u32{a} * u32{b} * 66051u) >> 24);
}

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return (a.x * b.x + a.y * b.y) + a.z * b.z;
}

Vector3f Cross(const Vector3f& a, const Vector3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

f32 Magnitude(const Vector3f& d) {
    return std::sqrt((d.y * d.y + d.x * d.x) + d.z * d.z);
}

bool Zero(const Vector3f& v) {
    return v.x == 0.0f && v.y == 0.0f && v.z == 0.0f;
}

// `sub_1406FA110`: in place past 1e-6; false, and unchanged, otherwise.
bool Normalise(Vector3f& v) {
    const f32 l = std::sqrt((v.x * v.x + v.y * v.y) + v.z * v.z);
    if (!(l > 1e-6f))
        return false;
    const f32 inv = 1.0f / l;
    v = {v.x * inv, v.y * inv, v.z * inv};
    return true;
}

// The builders' normalise: past 1.1754944e-35, else unchanged.
Vector3f Unit(const Vector3f& v) {
    const f32 d = (v.y * v.y + v.x * v.x) + v.z * v.z;
    if (!(d > 1.1754944e-35f))
        return v;
    const f32 inv = 1.0f / std::sqrt(d);
    return {v.x * inv, v.y * inv, v.z * inv};
}

// The vertex's snorm8, read back as the program reads it.
f32 Snorm(f32 v) {
    f32 x = v * 127.99f;
    x = x >= -128.0f ? std::fmin(x, 127.0f) : -128.0f;
    return std::max(static_cast<f32>(static_cast<i32>(x)) / 127.0f, -1.0f);
}

f32 Clamp01(f32 x) {
    return x >= 0.0f ? std::fmin(x, 1.0f) : 0.0f;
}

// The rule the motion paths and the curve's tangents share: the direction
// A→B (+Z when they meet) and a perpendicular, across Z unless the direction
// is nearly Z. @p d is the direction before it is normalised.
void PerpRule(const Vector3f& a, const Vector3f& b, Vector3f& dn, Vector3f& p, Vector3f& d) {
    d = {b.x - a.x, b.y - a.y, b.z - a.z};
    if (Dot(d, d) < 9.99999905e-9f)
        d = {0, 0, 1};
    const f32 inv = 1.0f / std::sqrt(Dot(d, d));
    dn = {d.x * inv, d.y * inv, d.z * inv};
    p = Dot(dn, {0, 0, 1}) <= 0.999f ? Cross(dn, {0, 0, 1}) : Cross(dn, {0, 1, 0});
    if (Magnitude(p) > 1e-6f) {
        const f32 ip = 1.0f / Magnitude(p);
        p = {p.x * ip, p.y * ip, p.z * ip};
    }
}

// `sub_140829550`'s frame for a direction: Z along it, Y = normalize(d × Z),
// X = Y × d; identity, or a half turn about Y, when it is along Z.
void FrameAxes(const Vector3f& dir, Vector3f& x, Vector3f& y) {
    Vector3f d = dir;
    Normalise(d);
    Vector3f s = Cross(d, {0, 0, 1});
    if (Magnitude(s) < 1e-6f) {
        x = d.z >= 0.0f ? Vector3f{1, 0, 0} : Vector3f{-1, 0, 0};
        y = {0, 1, 0};
        return;
    }
    Normalise(s);
    y = s;
    x = Cross(s, d);
}

} // namespace

Rope::Rope(std::shared_ptr<const RopeDesc> desc, u32 seed, std::vector<Link> links, Vector2f scalar)
    : desc_(std::move(desc)), links_(std::move(links)), seed_(seed), scalar_(scalar) {
    l_ = static_cast<i32>(links_.size());
    if (desc_->width < 2 || l_ < 2 || l_ > kMaxLinks) {
        dead_ = true;
        return;
    }
    rng_ = MwcRng::Seed(seed_);
    physicsRng_ = MwcRng::Seed(~seed_);
    Begin();
}

void Rope::Begin() {
    const RopeDesc& d = *desc_;
    // Particle_PickUVFlip (0x1407E49F0); a drawn flip is the step's low bit.
    flipU_ = flipV_ = false;
    switch (d.uvFlip) {
    case 1:
        flipU_ = flipV_ = true;
        break;
    case 2:
        flipU_ = true;
        break;
    case 3:
        flipV_ = true;
        break;
    case 4:
        flipU_ = flipV_ = (rng_.Next() & 1u) != 0;
        break;
    case 5:
        flipU_ = (rng_.Next() & 1u) != 0;
        break;
    case 6:
        flipV_ = (rng_.Next() & 1u) != 0;
        break;
    case 7:
        flipU_ = (rng_.Next() & 1u) != 0;
        flipV_ = (rng_.Next() & 1u) != 0;
        break;
    default:
        break;
    }
    // Rope_Begin (0x140E04A00), its draws in order.
    const auto draw = [&](const DrawRange& r) { return r.delta != 0.0f ? (rng_.NextUnit() * r.delta) + r.min : r.min; };
    inOutro_ = freeze_ = false;
    age_ = 0.0f;
    outroTime_ = 0.0f;
    outroT_ = 0.0f;
    duration_ = draw(d.systemDuration);
    outroDuration_ = d.outroDuration;
    ctx_ = EvalCtx{};
    ctx_.looped = (d.flags & 8u) != 0;
    ctx_.time = 0.0f;
    ctx_.period = duration_;
    ctx_.spawn1 = scalar_.x;
    ctx_.spawn2 = scalar_.y;
    f32 s = 1.0f;
    if (ScalarOut(d.systemDurationScalar, ctx_, s))
        duration_ = duration_ * s;
    duration_ = std::max(duration_, kSixtieth);
    ctx_.period = duration_;
    const auto dd = [&](const Path& p) { return DrawDistributed(rng_, p.distribution); };
    const auto dd3 = [&](const Path& p) {
        const f32 x = dd(p);
        const f32 y = dd(p);
        return Vector3f{x, y, dd(p)};
    };
    rColorT_ = dd(d.colorOverTime);
    rColorL_ = dd(d.colorOverLength);
    rAlpha_ = dd(d.alpha);
    rAlphaL_ = dd(d.alphaOverLength);
    rAlpha2T_ = dd(d.alpha2OverTime);
    rAlpha2L_ = dd(d.alpha2OverLength);
    rDistT_ = dd(d.distortionOverTime);
    rDistL_ = dd(d.distortionOverLength);
    rIntT_ = dd(d.intensityOverTime);
    rIntL_ = dd(d.intensityOverLength);
    rGradT_ = dd(d.gradientOverTime);
    rGradL_ = dd(d.gradientOverLength);
    rKnot_ = dd(d.knotValue);
    rWidthT_ = dd(d.widthOverTime);
    rWidthL_ = dd(d.widthOverLength);
    rSrcUp_ = dd(d.sourceUp);
    rSrcAlong_ = dd(d.sourceAlong);
    rSrcPerp_ = dd(d.sourcePerpendicular);
    rStretch_ = dd(d.destStretch);
    rDstUp_ = dd(d.destUp);
    rDstAlong_ = dd(d.destAlong);
    rDstPerp_ = dd(d.destPerpendicular);
    rSrcFollow_ = dd(d.sourceFollow);
    rDstFollow_ = dd(d.destFollow);
    rSeparation_ = dd(d.separation);
    rXAmpL_ = dd(d.xAmpOverLength);
    rYAmpL_ = dd(d.yAmpOverLength);
    rXAmpT_ = dd(d.xAmpOverTime);
    rYAmpT_ = dd(d.yAmpOverTime);
    rFreqT_ = dd(d.frequencyOverTime);
    rPhaseT_ = dd(d.phaseSpeedOverTime);
    rSineWidthL_ = dd(d.sineWidthOverLength);
    rSineWidthT_ = dd(d.sineWidthOverTime);
    sineWidthFreq_ = draw(d.sineWidthFrequency);
    sineWidthSpeed_ = draw(d.sineWidthSpeed);
    sineWidthPhase_ = 0.0f;
    rSineOffsetL_ = dd(d.sineOffsetOverLength);
    rSineOffsetT_ = dd(d.sineOffsetOverTime);
    sineOffsetFreq_ = draw(d.sineOffsetFrequency);
    sineOffsetSpeed_ = draw(d.sineOffsetSpeed);
    sineOffsetPhase_ = 0.0f;
    rTanS_ = dd3(d.tangentSource);
    rTanD_ = dd3(d.tangentDest);
    rTanSW_ = dd3(d.tangentSourceWorld);
    rTanDW_ = dd3(d.tangentDestWorld);
    random_ = rng_.NextUnit();
    k_ = 0;
    n_ = 0;
    awake_ = false;
    begun_ = false;
}

void Rope::ResetParticles() {
    if (desc_->width < 2 || l_ < 2 || l_ > kMaxLinks)
        return;
    rng_ = MwcRng::Seed(seed_);
    physicsRng_ = MwcRng::Seed(~seed_);
    dead_ = false;
    linked_ = false;
    cur_ = {};
    raw_ = {};
    smooth_ = {};
    resolved_ = {};
    Begin();
}

void Rope::SetPoses(const std::vector<Pose>& poses) {
    for (i32 j = 0; j < l_ && j < static_cast<i32>(poses.size()); ++j)
        pending_[static_cast<usize>(j)] = poses[static_cast<usize>(j)];
    havePoses_ = true;
}

void Rope::StartOutro() {
    const RopeDesc& d = *desc_;
    if (d.flags & 8u) {
        outroDuration_ = d.outroDuration;
    } else {
        const f32 rem = duration_ - age_;
        if (rem <= 1.1920929e-7f)
            return;
        outroDuration_ = std::min(d.outroDuration, rem);
    }
    inOutro_ = true;
    if (d.flags & 0x200u)
        freeze_ = true;
}

EvalCtx Rope::LengthCtx(i32 idx, i32 cnt) const {
    EvalCtx c = ctx_;
    c.looped = false;
    c.time = static_cast<f32>(idx);
    c.period = static_cast<f32>(cnt);
    c.outroWeight = 0.0f;
    c.outroT = 0.0f;
    c.outro = false;
    return c;
}

void Rope::InitKnots() {
    const RopeDesc& d = *desc_;
    i32 K = 0;
    if (d.flags & 0x400u) {
        K = std::clamp(d.traversalWidth, 2, 32);
    } else if (d.flags & 0x20u) {
        const Poses L = ResolveLinks(1, true);
        f32 sum = 0.0f;
        for (i32 i = 0; i + 1 < l_; ++i) {
            const Vector3f& a = L[static_cast<usize>(i)].p;
            const Vector3f& b = L[static_cast<usize>(i + 1)].p;
            sum = sum + Magnitude({b.x - a.x, b.y - a.y, b.z - a.z});
        }
        K = std::clamp(Trunc(sum * d.knotsPerMeter), 2, 16);
    } else {
        K = std::clamp(d.width, 2, 16);
    }
    if (K == k_)
        return;
    k_ = K;
    i32 P = d.noiseFrequency;
    if (P <= 0 || P > 4)
        P = 4;
    n_ = K * P;

    // Each link pins a knot: the ends the end knots, the middle ones spread.
    knotLink_.assign(static_cast<usize>(K), -1);
    knotLink_[0] = 0;
    knotLink_[static_cast<usize>(K - 1)] = l_ - 1;
    const i32 lim = ((2 <= l_ && l_ <= K) ? l_ : K) - 2;
    i32 prev = 0;
    for (i32 j = 1; j <= lim; ++j) {
        const i32 k = GameRound(
            ((static_cast<f32>(j - 1) + 1.0f) * (1.0f / (static_cast<f32>(l_ - 2) + 1.0f))) * static_cast<f32>(K - 1));
        if (k != prev && k < K) {
            knotLink_[static_cast<usize>(k)] = j;
            prev = k;
        }
    }

    // Every knot starts on link 0; a pinned one is massless to the chain.
    const Poses L = ResolveLinks(K, true);
    pm_.assign(static_cast<usize>(K), {});
    for (Mass& m : pm_) {
        m.pos = L[0].p;
        m.prev = m.pos;
    }
    const f32 per = d.mass / static_cast<f32>(K);
    for (i32 i = 0; i < K; ++i) {
        Mass& m = pm_[static_cast<usize>(i)];
        const i32 li = knotLink_[static_cast<usize>(i)];
        if (li != -1 && links_[static_cast<usize>(li)].placed) {
            m.invMass = 0.0f;
            continue;
        }
        const f32 mass = (i == K - 1 && (d.flags & 1u))
                             ? d.massEnd
                             : (1.0f - (static_cast<f32>(i) * d.massTaper) / static_cast<f32>(K - 1)) * per;
        m.invMass = mass >= 1e-6f ? 1.0f / mass : 3.4028235e38f;
    }
    BuildConstraints();
    points_.assign(static_cast<usize>(n_), {});
    // The pre-roll steps the knots stacked on link 0; the placement below
    // overwrites them, so only their velocities and the sleep carry over.
    if (!awake_ && d.simulated) {
        awake_ = true;
        for (i32 s = 0; s < kPreRoll; ++s)
            ChainStep(kSixtieth);
    }
    if (!Tick(kSixtieth, true)) {
        dead_ = true;
        return;
    }
    Step(kSixtieth, true);
}

bool Rope::Tick(f32 dt, bool init) {
    const RopeDesc& d = *desc_;
    if (!init)
        age_ = age_ + dt;
    if (inOutro_) {
        outroTime_ = outroTime_ + dt;
        if (!(outroTime_ < outroDuration_))
            return false;
        outroT_ = Clamp01(outroTime_ / outroDuration_);
        return true;
    }
    outroT_ = 0.0f;
    // A natural end deletes; only an outside call winds it down.
    return (d.flags & 8u) != 0 || duration_ > age_;
}

void Rope::Update(f32 elapsed, f32 /*emissionScaler*/) {
    if (dead_ || elapsed <= 0.0f || !havePoses_)
        return;
    // A detached rope keeps the links it first took.
    if (!(detached_ && linked_)) {
        cur_ = pending_;
        linked_ = true;
    }
    if (!begun_) {
        // Rope_Create's knots, at the first frame the links are known; the
        // warm-up an actor's creation gives the ropes it starts.
        begun_ = true;
        InitKnots();
        for (i32 s = 0; !dead_ && warmUp_ && s < desc_->warmUpSteps; ++s) {
            if (!Tick(kSixtieth, false))
                dead_ = true;
            else
                Step(kSixtieth, false);
        }
        if (dead_)
            return;
    }
    const f32 dt = std::min(elapsed, 0.1f);
    if (!Tick(dt, false)) {
        dead_ = true;
        return;
    }
    Step(dt, false);
}

Rope::Poses Rope::ResolveLinks(i32 count, bool init) {
    const RopeDesc& d = *desc_;
    // Frozen in an outro under flag 0x200.
    if (inOutro_ && freeze_)
        return resolved_;
    const f32 segLen = (d.flags & 0x20u) ? EvalFloat(d.separation, rSeparation_, ctx_)
                                         : d.length / static_cast<f32>(count);
    Poses L{};
    for (i32 i = 0; i < l_; ++i) {
        const usize u = static_cast<usize>(i);
        if (links_[u].placed) {
            L[u] = cur_[u];
            continue;
        }
        // Type 0: link 0 stays where it was; a later one hangs off its
        // pinned knot, or lies along the link before it.
        if (i == 0) {
            L[0] = init ? Pose{} : smooth_[0];
            continue;
        }
        L[u].q = init ? Quat{} : smooth_[u].q;
        i32 pinned = -1;
        if (d.simulated && !init)
            for (i32 k = 0; k < k_; ++k)
                if (knotLink_[static_cast<usize>(k)] == i) {
                    pinned = k;
                    break;
                }
        if (pinned >= 0) {
            L[u].p = pm_[static_cast<usize>(pinned)].pos;
        } else {
            const f32 spacing = (static_cast<f32>(k_) * segLen) / static_cast<f32>(l_ - 1);
            const Vector3f ax = QuatRotate(L[u - 1].q, {1, 0, 0});
            const Vector3f& b = L[u - 1].p;
            L[u].p = {ax.x * spacing + b.x, ax.y * spacing + b.y, ax.z * spacing + b.z};
        }
    }
    resolved_ = L;
    return L;
}

void Rope::Step(f32 dt, bool init) {
    const RopeDesc& d = *desc_;
    ctx_ = EvalCtx{};
    ctx_.looped = (d.flags & 8u) != 0;
    ctx_.time = age_;
    ctx_.period = duration_;
    ctx_.spawn1 = scalar_.x;
    ctx_.spawn2 = scalar_.y;
    ctx_.outro = inOutro_;
    ctx_.outroWeight = inOutro_ ? outroT_ : 0.0f;
    ctx_.outroT = ctx_.outroWeight;
    Poses L = ResolveLinks(k_, init);

    // The over-time values.
    const std::array<u8, 4> colT = EvalColor(d.colorOverTime, rColorT_, ctx_);
    alphaT_ = EvalFloat(d.alpha, rAlpha_, ctx_);
    const f32 alpha2T = EvalFloat(d.alpha2OverTime, rAlpha2T_, ctx_);
    const f32 intT = EvalFloat(d.intensityOverTime, rIntT_, ctx_);
    const f32 distT = EvalFloat(d.distortionOverTime, rDistT_, ctx_);
    const f32 gradT = EvalFloat(d.gradientOverTime, rGradT_, ctx_);
    freqT_ = EvalFloat(d.frequencyOverTime, rFreqT_, ctx_);
    phaseT_ = EvalFloat(d.phaseSpeedOverTime, rPhaseT_, ctx_);
    sineWidthPhase_ = (dt * sineWidthSpeed_) + sineWidthPhase_;
    sineOffsetPhase_ = (dt * sineOffsetSpeed_) + sineOffsetPhase_;
    // The actor's fade (sub_140E02770) is 1 in a viewer.
    const u8 aTb = alphaT_ >= 0.999999f ? colT[3] : RoundByte(alphaT_ * 255.0f);
    const u8 a2Tb = alpha2T >= 0.999999f ? colT[3] : RoundByte(alpha2T * 255.0f);
    const f32 widthT = EvalFloat(d.widthOverTime, rWidthT_, ctx_);
    const f32 swMulT = EvalFloat(d.sineWidthOverTime, rSineWidthT_, ctx_);
    const f32 soMulT = EvalFloat(d.sineOffsetOverTime, rSineOffsetT_, ctx_);

    // Each render point's width, sideways offset and colours.
    const f32 inv = 1.0f / (static_cast<f32>(n_) - 1.0f);
    for (i32 i = 0; i < n_; ++i) {
        Point& p = points_[static_cast<usize>(i)];
        const f32 tw = (static_cast<f32>(i) * inv) * kTwoPi;
        const EvalCtx c = LengthCtx(i, n_ - 1);
        f32 w = EvalFloat(d.widthOverLength, rWidthL_, c) * widthT;
        if (d.sineWidthAmplitude.delta != 0.0f) {
            const f32 ml = EvalFloat(d.sineWidthOverLength, rSineWidthL_, c);
            const f32 s = Clamp01((std::sin(tw * sineWidthFreq_ - sineWidthPhase_ * kTwoPi) + 1.0f) * 0.5f);
            w = ((((s * d.sineWidthAmplitude.delta) * ml) * swMulT) + d.sineWidthAmplitude.min) * w;
        } else {
            w = w * d.sineWidthAmplitude.min;
        }
        f32 off = 0.0f;
        if (d.sineOffsetAmplitude.delta != 0.0f) {
            const f32 ol = EvalFloat(d.sineOffsetOverLength, rSineOffsetL_, c);
            const f32 s = Clamp01((std::sin(tw * sineOffsetFreq_ - sineOffsetPhase_ * kTwoPi) + 1.0f) * 0.5f);
            off = ((((s * d.sineOffsetAmplitude.delta) + d.sineOffsetAmplitude.min) * ol) * soMulT) + off;
        } else {
            off = d.sineOffsetAmplitude.min;
        }
        // The noise: a fresh draw a point a frame.
        if (d.noiseFrequency > 0) {
            const f32 r = DrawDistributed(rng_, d.noiseOverLength.distribution);
            off = EvalFloat(d.noiseOverLength, r, c) + off;
        }
        const std::array<u8, 4> cL = EvalColor(d.colorOverLength, rColorL_, c);
        const f32 aL = EvalFloat(d.alphaOverLength, rAlphaL_, c);
        const f32 a2L = EvalFloat(d.alpha2OverLength, rAlpha2L_, c);
        const f32 dL = EvalFloat(d.distortionOverLength, rDistL_, c);
        const f32 iL = EvalFloat(d.intensityOverLength, rIntL_, c);
        const f32 uL = EvalFloat(d.gradientOverLength, rGradL_, c);
        const u8 aLb = aL >= 0.999999f ? cL[3] : RoundByte(aL * 255.0f);
        const u8 a2Lb = a2L >= 0.999999f ? cL[3] : RoundByte(a2L * 255.0f);
        for (usize k = 0; k < 3; ++k)
            p.c0[k] = p.c1[k] = Mul8(cL[k], colT[k]);
        p.c0[3] = Mul8(aLb, aTb);
        p.c1[3] = Mul8(a2Lb, a2Tb);
        p.width = w;
        p.offset = off;
        p.intensity = iL * intT;
        p.distortion = distT * dL;
        p.gradient = gradT * uL;
        p.random = random_;
    }

    // The ends' motion paths.
    const f32 sU = EvalFloat(d.sourceUp, rSrcUp_, ctx_);
    const f32 sA = EvalFloat(d.sourceAlong, rSrcAlong_, ctx_);
    const f32 sP = EvalFloat(d.sourcePerpendicular, rSrcPerp_, ctx_);
    Vector3f& first = L[0].p;
    first.z = sU + first.z;
    const f32 dU = EvalFloat(d.destUp, rDstUp_, ctx_);
    const f32 dA = EvalFloat(d.destAlong, rDstAlong_, ctx_);
    const f32 dP = EvalFloat(d.destPerpendicular, rDstPerp_, ctx_);
    Vector3f& last = L[static_cast<usize>(l_ - 1)].p;
    last.z = dU + last.z;
    Vector3f dn, perp, dv;
    const auto move = [](Vector3f& p, const Vector3f& dir, f32 a, const Vector3f& side, f32 s) {
        p = {((dir.x * a) + p.x) + side.x * s, ((dir.y * a) + p.y) + side.y * s, ((dir.z * a) + p.z) + side.z * s};
    };
    if (l_ == 2) {
        PerpRule(first, last, dn, perp, dv);
        move(first, dn, sA, perp, sP);
        const f32 k = EvalFloat(d.destStretch, rStretch_, ctx_);
        if (k != 1.0f)
            last = {dv.x * k + first.x, dv.y * k + first.y, dv.z * k + first.z};
        move(last, dn, -dA, perp, dP);
    } else {
        PerpRule(first, L[1].p, dn, perp, dv);
        move(first, dn, sA, perp, sP);
        PerpRule(L[static_cast<usize>(l_ - 2)].p, last, dn, perp, dv);
        move(last, dn, -dA, perp, dP);
    }
    // The ground snap: a trace from 0.1 m above, 3.1 m down [inferred]; the
    // viewer's ground is the plane z = 0.
    if (d.flags & 0x40u) {
        const f32 top = last.z + 0.1f;
        if (top >= 0.0f && top - 3.1f <= 0.0f)
            last.z = 0.0f;
    }

    PlaceKnots(L, init);
    BuildConstraints();
    ChainStep((d.flags & 0x400u) ? kSixtieth : dt);
    BuildRenderPoints();
}

void Rope::PlaceKnots(Poses& L, bool init) {
    const RopeDesc& d = *desc_;
    raw_ = L;
    const f32 fs = EvalFloat(d.sourceFollow, rSrcFollow_, ctx_);
    const f32 fd = EvalFloat(d.destFollow, rDstFollow_, ctx_);
    const Vector3f Ts = EvalVec3(d.tangentSource, rTanS_, ctx_);
    const Vector3f Td = EvalVec3(d.tangentDest, rTanD_, ctx_);
    const Vector3f Tsw = EvalVec3(d.tangentSourceWorld, rTanSW_, ctx_);
    const Vector3f Tdw = EvalVec3(d.tangentDestWorld, rTanDW_, ctx_);
    const usize e = static_cast<usize>(l_ - 1);
    // The ends follow their links at their rates; the middle ones at once.
    if (init) {
        smooth_ = L;
    } else {
        const auto follow = [](Pose& s, const Pose& l, f32 f) {
            s.q = QuatSlerp(s.q, l.q, f);
            s.p = {(l.p.x - s.p.x) * f + s.p.x, (l.p.y - s.p.y) * f + s.p.y, (l.p.z - s.p.z) * f + s.p.z};
        };
        follow(smooth_[0], L[0], fs);
        follow(smooth_[e], L[e], fd);
        for (usize i = 1; i < e; ++i)
            smooth_[i] = L[i];
    }
    centre_ = {(smooth_[0].p.x + smooth_[e].p.x) * 0.5f, (smooth_[0].p.y + smooth_[e].p.y) * 0.5f,
               (smooth_[0].p.z + smooth_[e].p.z) * 0.5f};
    // A chain moves its pinned knots alone, in link order.
    if (d.simulated && !init) {
        usize c = 0;
        for (i32 k = 0; k < k_ && c < static_cast<usize>(l_); ++k)
            if (knotLink_[static_cast<usize>(k)] != -1)
                pm_[static_cast<usize>(k)].pos = smooth_[c++].p;
        return;
    }
    // Laid out: along a line (a Bézier between two links with tangents),
    // with the sine in each span's frame.
    const f32 xT = EvalFloat(d.xAmpOverTime, rXAmpT_, ctx_);
    const f32 yT = EvalFloat(d.yAmpOverTime, rYAmpT_, ctx_);
    const f32 phase = (phaseT_ * kTwoPi) * age_;
    const bool bezier = (!Zero(Ts) || !Zero(Td) || !Zero(Tsw) || !Zero(Tdw)) && l_ == 2;
    const auto pinOf = [&](i32 link, i32 fallback) {
        for (i32 k = 0; k < k_; ++k)
            if (knotLink_[static_cast<usize>(k)] == link)
                return k;
        return fallback;
    };
    i32 g = 0;
    for (i32 seg = 0; seg + 1 < l_; ++seg) {
        const usize s0 = static_cast<usize>(seg), s1 = s0 + 1;
        const Vector3f A = smooth_[s0].p, B = smooth_[s1].p;
        const Vector3f rawA = L[s0].p, rawB = L[s1].p;
        const i32 from = pinOf(seg, g);
        const i32 to = pinOf(seg + 1, k_ - 1);
        const i32 cnt = to - from + 1;
        Vector3f C1 = A, C2 = B;
        if (bezier) {
            Vector3f f, r, dv;
            PerpRule(A, B, f, r, dv);
            const Vector3f w = Cross(r, f);
            C1 = {((r.x * Ts.y + f.x * Ts.x) + ((w.x * Ts.z) + A.x)) + Tsw.x,
                  ((r.y * Ts.y + f.y * Ts.x) + ((w.y * Ts.z) + A.y)) + Tsw.y,
                  ((r.z * Ts.y + f.z * Ts.x) + ((w.z * Ts.z) + A.z)) + Tsw.z};
            C2 = {((r.x * Td.y + f.x * Td.x) + ((w.x * Td.z) + B.x)) + Tdw.x,
                  ((r.y * Td.y + f.y * Td.x) + ((w.y * Td.z) + B.y)) + Tdw.y,
                  ((r.z * Td.y + f.z * Td.x) + ((w.z * Td.z) + B.z)) + Tdw.z};
        }
        Vector3f ax, ay;
        FrameAxes({B.x - A.x, B.y - A.y, B.z - A.z}, ax, ay);
        for (i32 j = seg == 0 ? 0 : 1; j < cnt && g < k_; ++j) {
            const f32 u = cnt > 1 ? static_cast<f32>(j) / static_cast<f32>(cnt - 1) : 0.0f;
            const f32 gk = static_cast<f32>(g) / static_cast<f32>(k_ - 1);
            const f32 f = (d.flags & 0x800u) ? (gk * (fd - fs)) + fs : 0.0f;
            const Vector3f P0{(rawA.x - A.x) * f + A.x, (rawA.y - A.y) * f + A.y, (rawA.z - A.z) * f + A.z};
            const Vector3f P3{(rawB.x - B.x) * f + B.x, (rawB.y - B.y) * f + B.y, (rawB.z - B.z) * f + B.z};
            Vector3f pos;
            if (bezier) {
                const f32 u2 = u * u, u3 = u2 * u;
                const f32 b0 = ((1.0f - u * 3.0f) + u2 * 3.0f) - u3;
                const f32 b1 = (u * 3.0f - u2 * 6.0f) + u3 * 3.0f;
                const f32 b2 = u2 * 3.0f - u3 * 3.0f;
                const f32 b3 = u3;
                pos = {(((P0.x * b0) + (C1.x * b1)) + (C2.x * b2)) + (P3.x * b3),
                       (((P0.y * b0) + (C1.y * b1)) + (C2.y * b2)) + (P3.y * b3),
                       (((P0.z * b0) + (C1.z * b1)) + (C2.z * b2)) + (P3.z * b3)};
            } else {
                pos = {(P3.x - P0.x) * u + P0.x, (P3.y - P0.y) * u + P0.y, (P3.z - P0.z) * u + P0.z};
            }
            const EvalCtx c = LengthCtx(g, k_ - 1);
            const f32 xa = EvalFloat(d.xAmpOverLength, rXAmpL_, c) * xT;
            const f32 ya = EvalFloat(d.yAmpOverLength, rYAmpL_, c) * yT;
            const f32 ang = (gk * (freqT_ * kTwoPi)) + phase;
            f32 sn = 0.0f, cs = 1.0f;
            SinCos(ang, sn, cs);
            const f32 a = cs * xa, b = sn * ya;
            pm_[static_cast<usize>(g)].pos = {pos.x + (ax.x * a + ay.x * b), pos.y + (ax.y * a + ay.y * b),
                                              pos.z + (ax.z * a + ay.z * b)};
            ++g;
        }
    }
}

void Rope::BuildConstraints() {
    const RopeDesc& d = *desc_;
    // The rest is flLength / K, not / (K - 1); skip spans use s times it.
    const f32 rest = (d.flags & 0x20u) ? EvalFloat(d.separation, rSeparation_, ctx_)
                                       : d.length / static_cast<f32>(k_);
    cons_.clear();
    for (i32 i = 0; i + 1 < k_; ++i)
        cons_.push_back({i, i + 1, rest});
    for (i32 s = Trunc(static_cast<f32>(k_) * d.stiffness); s >= 2; --s)
        for (i32 i = 0; i < k_ - s && cons_.size() < kMaxConstraints; ++i)
            cons_.push_back({i, i + s, static_cast<f32>(s) * rest});
}

void Rope::ChainStep(f32 dt) {
    const RopeDesc& d = *desc_;
    if (!awake_ || !d.simulated || k_ == 0)
        return;
    for (Mass& m : pm_)
        m.prev = m.pos;
    Integrate(dt);
    i32 it = d.physics.maxIterations;
    f32 err = 0.0f;
    do {
        err = Solve();
        for (Mass& m : pm_)
            m.pos = {std::clamp(m.pos.x, -100000.0f, 100000.0f), std::clamp(m.pos.y, -100000.0f, 100000.0f),
                     std::clamp(m.pos.z, -100000.0f, 100000.0f)};
    } while (--it > 0 && std::fabs(err) > 0.1f);
    const f32 invDt = 1.0f / dt;
    f32 sum = 0.0f;
    for (Mass& m : pm_) {
        m.vel = {(m.pos.x - m.prev.x) * invDt, (m.pos.y - m.prev.y) * invDt, (m.pos.z - m.prev.z) * invDt};
        sum = sum + Dot(m.vel, m.vel);
    }
    // A still chain sleeps; nothing found wakes it.
    if (!(d.physics.flags & 2u) && sum <= 9.9999997e-5f)
        awake_ = false;
}

void Rope::Integrate(f32 dt) {
    const RopePhysics& ph = desc_->physics;
    const Vector3f base = (ph.flags & 0x40000u) ? Vector3f{0, 0, ph.airBuoyancy} : Vector3f{0, 0, 0};
    f32 az = base.z;
    if (ph.flags & 4u)
        az = base.z - (ph.gravityMultiplier * 9.8000002f);
    const Vector3f wind{0, 0, 0}; // the world's; a viewer has none
    const auto draw = [&](const DrawRange& r) {
        return r.delta != 0.0f ? (physicsRng_.NextUnit() * r.delta) + r.min : r.min;
    };
    for (Mass& m : pm_) {
        if (!(m.invMass > 1e-6f))
            continue;
        Vector3f a{base.x, base.y, az};
        if (ph.flags & 0x4000u) {
            const f32 rx = draw(ph.randomAccel);
            const f32 ry = draw(ph.randomAccel);
            a = {a.x + rx, a.y + ry, a.z + draw(ph.randomAccel)};
        }
        // The knot weights' force (traversal) is 0 here.
        if (ph.dragCoeff > 0.0f) {
            const Vector3f rv = (ph.flags & 8u) ? Vector3f{m.vel.x - wind.x, m.vel.y - wind.y, m.vel.z - wind.z} : m.vel;
            const f32 lr = Magnitude(rv);
            if (lr > 1e-6f && lr > 0.00050000002f) {
                const f32 mag = std::min((m.invMass * ph.dragCoeff) * (lr * lr), lr) / dt;
                a = {a.x - (rv.x / lr) * mag, a.y - (rv.y / lr) * mag, a.z - (rv.z / lr) * mag};
            }
        }
        if (ph.flags & 0x100u) {
            const f32 la = Magnitude(a);
            if (la > ph.accelerationMax && la > 0.0f) {
                const f32 s = ph.accelerationMax / la;
                a = {a.x * s, a.y * s, a.z * s};
            }
        }
        m.vel = {a.x * dt + m.vel.x, a.y * dt + m.vel.y, a.z * dt + m.vel.z};
        if (ph.flags & 0x200u) {
            const f32 lv = Magnitude(m.vel);
            if (lv > ph.speedMax && lv > 0.0f) {
                const f32 s = ph.speedMax / lv;
                m.vel = {m.vel.x * s, m.vel.y * s, m.vel.z * s};
            }
        }
        const f32 big = 3.4028235e38f;
        m.pos = {std::clamp(m.vel.x * dt + m.pos.x, -big, big), std::clamp(m.vel.y * dt + m.pos.y, -big, big),
                 std::clamp(m.vel.z * dt + m.pos.z, -big, big)};
    }
}

f32 Rope::Solve() {
    f32 sum = 0.0f;
    for (const Constraint& c : cons_) {
        Mass& a = pm_[static_cast<usize>(c.a)];
        Mass& b = pm_[static_cast<usize>(c.b)];
        const f32 wa = a.invMass, wb = b.invMass;
        if (wa < 1e-6f && wb < 1e-6f)
            continue;
        f32 r = 0.0f;
        const f32 dx = b.pos.x - a.pos.x, dy = b.pos.y - a.pos.y, dz = b.pos.z - a.pos.z;
        const f32 ld = std::sqrt((dy * dy + dx * dx) + dz * dz);
        if (ld >= 1e-6f) {
            const f32 den = (wa + wb) * ld;
            if (den > 1e-6f) {
                r = (ld - c.rest) / den;
                const f32 mx = dx * r, my = dy * r, mz = dz * r;
                a.pos = {wa * mx + a.pos.x, my * wa + a.pos.y, mz * wa + a.pos.z};
                b.pos = {b.pos.x - wb * mx, b.pos.y - my * wb, b.pos.z - mz * wb};
            }
        } else {
            // Stacked: half the rest each way along a's velocity, or up, and
            // without the masses.
            r = c.rest * 0.5f;
            if (c.rest > 1e-6f) {
                Vector3f dir{0, 0, 0.001f};
                const f32 lv = std::sqrt((a.vel.x * a.vel.x + a.vel.y * a.vel.y) + a.vel.z * a.vel.z);
                if (lv > 1e-6f) {
                    const f32 inv = 1.0f / lv;
                    dir = {a.vel.x * inv, a.vel.y * inv, a.vel.z * inv};
                }
                const Vector3f m{dir.x * r, dir.y * r, dir.z * r};
                a.pos = {m.x + a.pos.x, m.y + a.pos.y, m.z + a.pos.z};
                b.pos = {b.pos.x - m.x, b.pos.y - m.y, b.pos.z - m.z};
            }
        }
        sum = sum + r;
    }
    return sum;
}

void Rope::BuildRenderPoints() {
    // Rope_BuildRenderPoints (0x140E06820): Catmull-Rom through the knots.
    const i32 last = k_ - 1;
    const auto P = [&](i32 k) -> const Vector3f& { return pm_[static_cast<usize>(std::clamp(k, 0, last))].pos; };
    total_ = 0.0f;
    for (i32 i = 0; i < n_; ++i) {
        const f32 f = (static_cast<f32>(i) / static_cast<f32>(n_ - 1)) * static_cast<f32>(last);
        const i32 k = std::min(static_cast<i32>(f), last);
        const f32 fr = f - static_cast<f32>(k);
        const Vector3f &p0 = P(k - 1), &p1 = P(k), &p2 = P(k + 1), &p3 = P(k + 2);
        const f32 t2 = fr * fr, t3 = t2 * fr;
        const f32 b3 = (t3 - t2) * 0.5f;
        const f32 b2 = ((t2 + t2) - (t3 * 3.0f) * 0.5f) + fr * 0.5f;
        const f32 b0 = (((t2 + t2) - t3) - fr) * 0.5f;
        const f32 b1 = (((t3 * 3.0f) - t2 * 5.0f) * 0.5f) + 1.0f;
        Point& o = points_[static_cast<usize>(i)];
        o.pos = {(b2 * p2.x + b3 * p3.x) + (b0 * p0.x + b1 * p1.x), (b2 * p2.y + b3 * p3.y) + (b0 * p0.y + b1 * p1.y),
                 (b2 * p2.z + b3 * p3.z) + (b0 * p0.z + b1 * p1.z)};
        if (i > 0) {
            const Vector3f& q = points_[static_cast<usize>(i - 1)].pos;
            total_ = total_ + Magnitude({o.pos.x - q.x, o.pos.y - q.y, o.pos.z - q.z});
        }
    }
}

EmitterDrawHeader Rope::DrawHeader() const {
    EmitterDrawHeader h;
    h.priorityPlane = desc_->material.d4Plane;
    h.output = ParticleOutput::Billboard;
    h.material = &desc_->material;
    h.d4Rope = {total_, 0.0f};
    return h;
}

void RopeBuildMesh(const RopeMeshInput& in, std::vector<RopeMeshVertex>& mesh, std::vector<u32>& tris) {
    const i32 N = static_cast<i32>(in.points.size());
    if (N < 1)
        return;
    const f32 bend = in.normalBend;
    std::vector<Vector3f> P(static_cast<usize>(N));
    for (i32 i = 0; i < N; ++i)
        P[static_cast<usize>(i)] = in.points[static_cast<usize>(i)].pos;
    // V runs along the pre-offset curve; U across, flipped.
    const f32 u0 = in.flipU ? 1.0f : 0.0f, u2 = 1.0f - u0;
    f32 acc = 0.0f;
    Vector3f prevPos = P[0];
    const auto along = [&](i32 i) {
        const Vector3f& p = P[static_cast<usize>(i)];
        const f32 dx = p.x - prevPos.x, dy = p.y - prevPos.y, dz = p.z - prevPos.z;
        acc = acc + std::sqrt((dy * dy + dx * dx) + dz * dz);
        prevPos = p;
        const f32 v = in.total > 1e-6f ? (in.textureRepeat * acc) / in.total : 0.0f;
        return in.flipV ? v : 1.0f - v;
    };
    // The direction a point's frame and normals take: to the next point, or
    // from the one before at the end.
    const auto dirAt = [&](i32 i) {
        if (i != N - 1) {
            const Vector3f &a = P[static_cast<usize>(i)], &b = P[static_cast<usize>(i + 1)];
            return Vector3f{b.x - a.x, b.y - a.y, b.z - a.z};
        }
        if (i == 0)
            return Vector3f{0, 0, 1};
        const Vector3f &a = P[static_cast<usize>(i - 1)], &b = P[static_cast<usize>(i)];
        return Vector3f{b.x - a.x, b.y - a.y, b.z - a.z};
    };
    // sub_140E081E0: the normal across the two sides' span and the direction,
    // and the tangent across the direction and that normal.
    const auto spanFrame = [&](i32 i, const Vector3f& sa, const Vector3f& sb, Vector3f& n, Vector3f& t) {
        const Vector3f s{sb.x - sa.x, sb.y - sa.y, sb.z - sa.z};
        const Vector3f d = dirAt(i);
        n = Cross(s, d);
        if (!Normalise(n))
            n = {0, 0, 1};
        t = Cross(d, n);
        const f32 l = std::sqrt((t.y * t.y + t.x * t.x) + t.z * t.z);
        if (l > 1e-6f) {
            const f32 inv = 1.0f / l;
            t = {t.x * inv, t.y * inv, t.z * inv};
        } else {
            t = {0, 1, 0};
        }
    };
    // sub_140E07D60: the side across up and the direction, which is also the
    // vertices' tangent, and the second axis.
    const Vector3f& up = in.up;
    const auto frame = [&](i32 i, Vector3f& side, Vector3f& second, Vector3f& axis) {
        const Vector3f a = dirAt(i);
        side = Cross(up, a);
        if (!Normalise(side))
            side = {0, 1, 0};
        second = Cross(a, side);
        if (!Normalise(second))
            second = {1, 0, 0};
        axis = Unit(a);
    };
    // One strip of three: the sides about the offset centre, the edges'
    // normals leaning out by the bend.
    const auto strip = [&](i32 i, const Vector3f& c, const Vector3f& sa, const Vector3f& sb, const Vector3f& n,
                           const Vector3f& t, f32 v) {
        const Vector3f na = Unit(sa), nb = Unit(sb);
        const Vector3f ea = Unit({bend * na.x + n.x, bend * na.y + n.y, bend * na.z + n.z});
        const Vector3f eb = Unit({bend * nb.x + n.x, bend * nb.y + n.y, bend * nb.z + n.z});
        mesh.push_back({{sa.x + c.x, sa.y + c.y, sa.z + c.z}, ea, t, u0, v, i});
        mesh.push_back({c, n, t, 0.5f, v, i});
        mesh.push_back({{sb.x + c.x, sb.y + c.y, sb.z + c.z}, eb, t, u2, v, i});
    };
    const auto offsetCentre = [&](i32 i, const Vector3f& sa, const Vector3f& sb) {
        const Vector3f e = Unit({sa.x - sb.x, sa.y - sb.y, sa.z - sb.z});
        const Vector3f& p = P[static_cast<usize>(i)];
        const f32 off = in.points[static_cast<usize>(i)].offset;
        return Vector3f{off * e.x + p.x, off * e.y + p.y, off * e.z + p.z};
    };
    // Index buffer 1: per span, four triangles split on the 1-3 diagonal.
    const auto ribbonIndices = [&] {
        for (u32 s = 0; s + 1 < static_cast<u32>(N); ++s) {
            const u32 b = 3 * s;
            tris.insert(tris.end(), {b + 3, b, b + 1, b + 3, b + 1, b + 4, b + 4, b + 1, b + 2, b + 4, b + 2, b + 5});
        }
    };

    if (in.type == 0) {
        // sub_140E09B00: across the frame's side, facing its second axis.
        for (i32 i = 0; i < N; ++i) {
            const f32 v = along(i);
            Vector3f side, second, axis;
            frame(i, side, second, axis);
            const f32 w = in.points[static_cast<usize>(i)].width;
            const Vector3f sa{side.x * w, side.y * w, side.z * w};
            const Vector3f sb{-sa.x, -sa.y, -sa.z};
            strip(i, offsetCentre(i, sa, sb), sa, sb, second, side, v);
        }
        ribbonIndices();
    } else if (in.type == 1) {
        // sub_140E08C60: the ribbon, and a second strip across the frame's
        // second axis with its own normals and tangent.
        for (i32 i = 0; i < N; ++i) {
            const f32 v = along(i);
            Vector3f side, second, axis;
            frame(i, side, second, axis);
            const f32 w = in.points[static_cast<usize>(i)].width;
            const Vector3f sa{side.x * w, side.y * w, side.z * w};
            const Vector3f sb{-sa.x, -sa.y, -sa.z};
            const Vector3f c = offsetCentre(i, sa, sb);
            strip(i, c, sa, sb, second, side, v);
            const Vector3f ba{w * second.x, w * second.y, w * second.z};
            const Vector3f bb{-ba.x, -ba.y, -ba.z};
            Vector3f n, t;
            spanFrame(i, ba, bb, n, t);
            strip(i, c, ba, bb, n, t, v);
        }
        // Index buffer 2: the two strips interleaved, stride 6.
        for (u32 q = 0; q + 2 < static_cast<u32>(2 * N); ++q) {
            const u32 b = 3 * q;
            tris.insert(tris.end(), {b, b + 1, b + 7, b, b + 7, b + 6, b + 1, b + 2, b + 7, b + 2, b + 8, b + 7});
        }
    } else if (in.type == 2) {
        // sub_140E0A410: each point's side across its screen direction, back
        // in the world through the inverse view's rows 0 and 1. It writes the
        // offset centre back, so the last point's direction sees it.
        if (!in.view || !in.viewInverse || N < 2)
            return;
        const Matrix44f &view = *in.view, &inv = *in.viewInverse;
        const Vector3f right{inv.data[0][0], inv.data[0][1], inv.data[0][2]};
        const Vector3f vup{inv.data[1][0], inv.data[1][1], inv.data[1][2]};
        std::vector<f32> X(static_cast<usize>(N)), Y(static_cast<usize>(N));
        for (i32 i = 0; i < N; ++i) {
            const Vector3f& w = P[static_cast<usize>(i)];
            X[static_cast<usize>(i)] =
                ((view.data[0][0] * w.x + view.data[1][0] * w.y) + view.data[2][0] * w.z) + view.data[3][0];
            Y[static_cast<usize>(i)] =
                ((view.data[0][1] * w.x + view.data[1][1] * w.y) + view.data[2][1] * w.z) + view.data[3][1];
        }
        const auto norm2 = [](f32& a, f32& b) {
            const f32 l = std::sqrt(a * a + b * b);
            if (l > 1e-6f) {
                const f32 il = 1.0f / l;
                a = il * a;
                b = b * il;
                return true;
            }
            return false;
        };
        f32 s24 = 0.0f, s28 = 0.0f; // the previous point's side, times its width
        for (i32 i = 0; i < N; ++i) {
            const usize u = static_cast<usize>(i);
            f32 a = 1.0f, b = 0.0f;
            bool fallback = false;
            if (i == 0) {
                f32 x = X[1] - X[0], y = Y[0] - Y[1];
                if (norm2(x, y)) {
                    a = x;
                    b = y;
                }
            } else if (i == N - 1) {
                a = X[u] - X[u - 1];
                b = Y[u - 1] - Y[u];
                norm2(a, b);
                fallback = !norm2(a, b);
            } else {
                f32 fa = X[u + 1] - X[u], fb = Y[u] - Y[u + 1];
                norm2(fa, fb);
                f32 ba = X[u] - X[u - 1], bb = Y[u - 1] - Y[u];
                norm2(ba, bb);
                a = ba + fa;
                b = bb + fb;
                fallback = !norm2(a, b);
            }
            if (fallback) {
                b = s24;
                a = s28;
                norm2(a, b);
            }
            const f32 w = in.points[u].width;
            s24 = b * w;
            s28 = a * w;
            const Vector3f sa{vup.x * s28 + right.x * s24, vup.y * s28 + right.y * s24, vup.z * s28 + right.z * s24};
            const Vector3f sb{vup.x * -s28 + right.x * -s24, vup.y * -s28 + right.y * -s24,
                              vup.z * -s28 + right.z * -s24};
            Vector3f n, t;
            spanFrame(i, sa, sb, n, t);
            const f32 v = along(i);
            const Vector3f c = offsetCentre(i, sa, sb);
            P[u] = c;
            strip(i, c, sa, sb, n, t, v);
        }
        ribbonIndices();
    } else if (in.type == 3) {
        // sub_140E08550: a ring of sides + 1 turned about the direction, its
        // normals the unnormalised offsets, its tangent the frame's side.
        const i32 circ = std::clamp(in.circleSegments, 3, 12); // the index buffers' range [port guard]
        const f32 invC = 1.0f / static_cast<f32>(circ);
        for (i32 i = 0; i < N; ++i) {
            const f32 v = along(i);
            Vector3f side, second, A;
            frame(i, side, second, A);
            const f32 w = in.points[static_cast<usize>(i)].width;
            const Vector3f sa{side.x * w, side.y * w, side.z * w};
            const Vector3f o{((-sa.x) - sa.x) * 0.5f, ((-sa.y) - sa.y) * 0.5f, ((-sa.z) - sa.z) * 0.5f};
            const Vector3f c = offsetCentre(i, sa, {-sa.x, -sa.y, -sa.z});
            for (i32 j = 0; j <= circ; ++j) {
                const f32 th = (static_cast<f32>(j) * 3.1415927f) * invC;
                f32 sn = 0.0f, cs = 1.0f;
                SinCos(th, sn, cs);
                const Vector3f q{A.x * sn, A.y * sn, A.z * sn};
                const Vector3f t{(q.y * o.z - q.z * o.y) + cs * o.x, (q.z * o.x - q.x * o.z) + cs * o.y,
                                 (q.x * o.y - q.y * o.x) + cs * o.z};
                const f32 rx = q.y * t.z - q.z * t.y, ry = q.z * t.x - q.x * t.z, rz = q.x * t.y - q.y * t.x;
                const Vector3f r{(rx + rx) + o.x, (ry + ry) + o.y, (rz + rz) + o.z};
                const f32 uu = invC * static_cast<f32>(j);
                mesh.push_back({{c.x + r.x, c.y + r.y, c.z + r.z}, r, side, in.flipU ? 1.0f - uu : uu, v, i});
            }
        }
        // One strip down the rings, rows chained: its turns fall on the seam.
        const u32 ring = static_cast<u32>(circ + 1);
        std::vector<u32> chain;
        for (u32 i = 0; i + 1 < static_cast<u32>(N); ++i)
            for (u32 j = 0; j < ring; ++j)
                chain.insert(chain.end(), {i * ring + j, (i + 1) * ring + j});
        for (usize t = 0; t + 2 < chain.size(); ++t) {
            if (t & 1)
                tris.insert(tris.end(), {chain[t + 1], chain[t], chain[t + 2]});
            else
                tris.insert(tris.end(), {chain[t], chain[t + 1], chain[t + 2]});
        }
    }
}

D4GameTrailVertex RopeRecord(const RopeMeshVertex& m, const Rope::Point& p) {
    return TrailVertexRecord(m.pos, m.normal, m.tangent, p.c0, p.c1, m.u, m.v,
                             {p.intensity, p.distortion, p.gradient, p.random});
}

i32 Rope::BuildGeometry(const BuildGeometryInput& in, std::vector<Vertex>& out) const {
    const RopeDesc& d = *desc_;
    if (dead_ || !begun_ || n_ < 2 || alphaT_ < 1e-6f)
        return 0;
    if (d.type == 2 && !in.worldToView)
        return 0;
    const f32 units = UnitScale();
    // Rope_Submit's up: the first link's z, normalised.
    const Vector3f upRaw = QuatRotate(smooth_[0].q, {0, 0, 1});
    const f32 iu = 1.0f / std::sqrt((upRaw.x * upRaw.x + upRaw.y * upRaw.y) + upRaw.z * upRaw.z);
    RopeMeshInput mi{d.type, d.circleSegments, d.normalBend, d.textureRepeat, total_, flipU_, flipV_,
                     {upRaw.x * iu, upRaw.y * iu, upRaw.z * iu}, points_};
    // The camera in game metres: the view's translation over the units.
    Matrix44f view, inverse;
    if (d.type == 2) {
        view = *in.worldToView;
        for (i32 c = 0; c < 3; ++c)
            view.data[3][c] = view.data[3][c] / units;
        inverse = Matrix44f::inverse(view);
        mi.view = &view;
        mi.viewInverse = &inverse;
    }
    std::vector<RopeMeshVertex> mesh;
    std::vector<u32> tris;
    RopeBuildMesh(mi, mesh, tris);

    const i32 before = static_cast<i32>(in.d4GameTrail ? in.d4GameTrail->size()
                                        : in.d4        ? in.d4->size()
                                                       : out.size());
    for (const u32 ix : tris) {
        if (ix >= mesh.size())
            continue;
        const RopeMeshVertex& m = mesh[ix];
        const Point& p = points_[static_cast<usize>(m.point)];
        if (in.d4GameTrail) {
            in.d4GameTrail->push_back(RopeRecord(m, p));
            continue;
        }
        const Vector3f pos{m.pos.x * units, m.pos.y * units, m.pos.z * units};
        const Vector3f n{Snorm(m.normal.x), Snorm(m.normal.y), Snorm(m.normal.z)};
        const Vector4f color{p.c0[0] / 255.0f, p.c0[1] / 255.0f, p.c0[2] / 255.0f, p.c0[3] / 255.0f};
        if (in.d4) {
            D4ParticleVertex v{};
            v.position = pos;
            v.normal = n;
            v.color = color;
            // The draw record's total length rides beside the UV: the
            // program's per-metre V (cb4[25]) [inferred].
            v.uv[0] = {VertexHalf(m.u), VertexHalf(m.v), total_, 0.0f};
            v.extra = {p.intensity, p.distortion, p.gradient, p.random};
            v.dissolve = p.c1[3] / 255.0f;
            in.d4->push_back(v);
        } else {
            Vertex v{};
            v.position = pos;
            v.normal = n;
            v.color = {color.x * p.intensity, color.y * p.intensity, color.z * p.intensity, color.w};
            v.uv = {m.u, m.v};
            out.push_back(v);
        }
    }
    const i32 after = static_cast<i32>(in.d4GameTrail ? in.d4GameTrail->size()
                                       : in.d4        ? in.d4->size()
                                                      : out.size());
    return after - before;
}

} // namespace whiteout::flakes::renderer::particle::d4

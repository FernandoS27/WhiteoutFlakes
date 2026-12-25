// A trail's runtime: Trail_InitSystem, Trail_TickTime and Trail_Update
// (0x141393F60) with the knot functions it calls, then Trail_Submit's four
// builders, their static index buffers expanded into triangle lists. The
// expressions keep the binary's operand order.
#include "renderer/particle/d4/d4_trail.h"
#include "renderer/particle/output/particle_draw.h"
#include "renderer/particle/output/particle_geometry.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

namespace whiteout::flakes::renderer::particle::d4 {

namespace {

constexpr f32 kTwoPi = 6.2831855f;

// cvttss2si: INT_MIN out of range or NaN.
i32 Trunc(f32 x) {
    return std::fabs(x) < 2147483648.0f ? static_cast<i32>(x) : INT_MIN;
}

// `GameRound`'s low byte, for an alpha under 1.
u8 RoundByte(f32 x) {
    return static_cast<u8>(static_cast<i32>(std::nearbyint(x)));
}

bool Same(const Vector3f& a, const Vector3f& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
bool Zero(const Vector3f& v) {
    return v.x == 0.0f && v.y == 0.0f && v.z == 0.0f;
}

// `sub_1417EE0E0`: a path with no nodes, or nodes all zero [inferred].
bool ZeroPath(const Path& p) {
    for (const PathNode& n : p.nodes)
        if (n.min.x != 0.0f || n.min.y != 0.0f || n.min.z != 0.0f || n.max.x != 0.0f || n.max.y != 0.0f ||
            n.max.z != 0.0f)
            return false;
    return true;
}

Vector3f Normalised(const Vector3f& v) {
    const f32 inv = 1.0f / std::sqrt((v.x * v.x + v.y * v.y) + v.z * v.z);
    return {v.x * inv, v.y * inv, v.z * inv};
}

// n × d as the builders write it.
Vector3f Side(const Vector3f& n, const Vector3f& d) {
    return {d.z * n.y - d.y * n.z, d.x * n.z - d.z * n.x, d.y * n.x - d.x * n.y};
}

// The mean of two unit vectors, renormalised: (sum·0.5)·(1/sqrt(|sum|²·0.25)).
Vector3f Mean(const Vector3f& a, const Vector3f& b) {
    const Vector3f s{a.x + b.x, a.y + b.y, a.z + b.z};
    const f32 inv = 1.0f / std::sqrt(((s.y * s.y + s.x * s.x) + s.z * s.z) * 0.25f);
    return {(s.x * 0.5f) * inv, (s.y * 0.5f) * inv, (s.z * 0.5f) * inv};
}

f32 Magnitude(const Vector3f& d) {
    return std::sqrt((d.y * d.y + d.x * d.x) + d.z * d.z);
}

// The vertex's snorm8, read back as the program reads it.
f32 Snorm(f32 v) {
    f32 x = v * 127.99f;
    x = x >= -128.0f ? std::fmin(x, 127.0f) : -128.0f;
    return std::max(static_cast<f32>(static_cast<i32>(x)) / 127.0f, -1.0f);
}

// Trail_Relength (and _RelengthVec): @p a moved to |q - p| from @p p.
void Relength(Vector3f& a, const Vector3f& p, const Vector3f& q) {
    const Vector3f d{a.x - p.x, a.y - p.y, a.z - p.z};
    const f32 qx = q.x - p.x, qy = q.y - p.y, qz = q.z - p.z;
    const f32 len = std::sqrt((qy * qy + qx * qx) + qz * qz);
    const f32 a2 = (d.y * d.y + d.x * d.x) + d.z * d.z;
    Vector3f o{0, 0, 0};
    if (!(a2 <= 0.0001f)) {
        const f32 inv = 1.0f / std::sqrt(a2);
        o = {(inv * d.x) * len, (inv * d.y) * len, (inv * d.z) * len};
    }
    a = {p.x + o.x, p.y + o.y, p.z + o.z};
}

void Unitise(Vector3f& v) {
    const f32 len = std::sqrt((v.x * v.x + v.y * v.y) + v.z * v.z);
    if (len > 1e-6f) {
        const f32 inv = 1.0f / len;
        v = {v.x * inv, v.y * inv, v.z * inv};
    }
}

// Trail_LerpKnot: (b - a)·t + a, normals and directions renormalised.
Trail::Knot LerpKnot(const Trail::Knot& a, const Trail::Knot& b, f32 t, i32 links) {
    Trail::Knot o;
    const auto lerp = [t](const Vector3f& x, const Vector3f& y) {
        return Vector3f{(y.x - x.x) * t + x.x, (y.y - x.y) * t + x.y, (y.z - x.z) * t + x.z};
    };
    for (i32 j = 0; j < links; ++j) {
        o.pos[j] = lerp(a.pos[j], b.pos[j]);
        o.normal[j] = lerp(a.normal[j], b.normal[j]);
        o.dir[j] = lerp(a.dir[j], b.dir[j]);
        Unitise(o.normal[j]);
        Unitise(o.dir[j]);
    }
    return o;
}

} // namespace

Trail::Trail(std::shared_ptr<const TrailDesc> desc, u32 seed, std::vector<Link> links, Vector2f scalar)
    : desc_(std::move(desc)), links_(std::move(links)), seed_(seed), scalar_(scalar) {
    if (links_.size() > kMaxLinks)
        links_.resize(kMaxLinks);
    if (links_.empty())
        links_.push_back({});
    l_ = static_cast<i32>(links_.size());
    rng_ = MwcRng::Seed(seed_);
    InitSystem();
}

void Trail::InitSystem() {
    const TrailDesc& d = *desc_;
    const auto draw = [&](const DrawRange& r) { return r.delta != 0.0f ? (rng_.NextUnit() * r.delta) + r.min : r.min; };
    f32 sysDur = draw(d.systemDuration);
    n_ = std::clamp(d.segments + 3, 3, 128);
    m_ = 4 * n_ - 12;
    length_ = 0.0f;
    travel_ = 0.0f;
    // Its own context, time 1 (xmmword_1429322B0); a viewer's scalars fail.
    EvalCtx cs;
    cs.looped = false;
    cs.time = 1.0f;
    cs.period = 0.0f;
    f32 s = 1.0f;
    if (ScalarOut(d.systemDurationScalar, cs, s))
        sysDur = sysDur * s;
    if (d.spawnType == 2) {
        trailDuration_ = draw(d.duration);
        if (ScalarOut(d.durationScalar, cs, s))
            trailDuration_ = trailDuration_ * s;
    } else {
        trailDuration_ = static_cast<f32>(n_) * 0.016666668f;
    }
    if (d.spawnType == 1) {
        trailLength_ = draw(d.length);
        if (ScalarOut(d.lengthScalar, cs, s))
            trailLength_ = trailLength_ * s;
    } else {
        trailLength_ = 0.0f;
    }
    age_ = 0.0f;
    inOutro_ = false;
    outroTime_ = 0.0f;
    sysDuration_ = std::max(sysDur, 0.016666668f);
    outroDuration_ = d.outroDuration;
    knots_.assign(static_cast<usize>(n_), {});
    points_.assign(static_cast<usize>(m_), {});
    used_ = 0;
    tangentRef_ = {0, 0, 1};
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
    rDistortL_ = dd(d.distortionOverLength);
    rIntT_ = dd(d.intensityOverTime);
    rIntL_ = dd(d.intensityOverLength);
    rGradT_ = dd(d.gradientOverTime);
    rGradL_ = dd(d.gradientOverLength);
    rScaleT_ = dd(d.scaleOverTime);
    rScaleL_ = dd(d.scaleOverLength);
    rSineL_ = dd(d.sineOverLength);
    rSineT_ = dd(d.sineOverTime);
    rHeadLag_ = dd(d.headLag);
    rWorldT_ = dd3(d.worldVelocityOverTime);
    rWorldL_ = dd3(d.worldVelocityOverLength);
    rLocalT_ = dd3(d.localVelocityOverTime);
    rLocalL_ = dd3(d.localVelocityOverLength);
    sineFreq_ = draw(d.sineFrequency);
    sineSpeed_ = draw(d.sineSpeed);
    random_ = rng_.NextUnit();
    sinePhase_ = 0.0f;
    anim_ = MaterialAnim(d.materialAnim, seed_, nullptr); // `Trail_Create`'s, with no context
}

void Trail::ResetParticles() {
    rng_ = MwcRng::Seed(seed_);
    InitSystem();
    dead_ = false;
    resetPending_ = true;
    headFloating_ = false;
    clock_ = 0.0f;
    freeze_ = false;
    linked_ = false;
    outroLength_ = 0.0f;
    cur_ = {};
    prev_ = {};
    headOffset_ = {};
}

void Trail::SetPoses(const std::vector<Pose>& poses) {
    for (i32 j = 0; j < l_ && j < static_cast<i32>(poses.size()); ++j)
        pending_[static_cast<usize>(j)] = poses[static_cast<usize>(j)];
    havePoses_ = true;
}

void Trail::StartOutro() {
    inOutro_ = true;
    outroTime_ = 0.0f;
    outroLength_ = (desc_->flags & 4u) ? length_ : 0.0f;
    freeze_ = (desc_->flags & 2u) != 0;
}

f32 Trail::OutroFactor() const {
    return TrailOutroFactor(ctx_.outro, length_, outroLength_);
}

bool Trail::TickTime(f32 dt) {
    age_ = dt + age_;
    ctx_ = EvalCtx{};
    ctx_.looped = true;
    ctx_.time = age_;
    ctx_.period = sysDuration_;
    ctx_.spawn1 = scalar_.x;
    ctx_.spawn2 = scalar_.y;
    if (inOutro_) {
        const f32 t = std::fmin(dt + outroTime_, outroDuration_);
        outroTime_ = t;
        const f32 r = t / outroDuration_;
        const f32 w = r >= 0.0f ? std::fmin(r, 1.0f) : 0.0f;
        if (t >= outroDuration_)
            return false;
        ctx_.outroWeight = w;
        ctx_.outroT = w;
        ctx_.outro = true;
    }
    // Expiry deletes; only an outro winds it down.
    return (desc_->flags & 1u) != 0 || sysDuration_ >= age_;
}

void Trail::Update(f32 elapsed, f32 /*emissionScaler*/) {
    if (dead_ || elapsed <= 0.0f || !havePoses_)
        return;
    const f32 dt = std::min(elapsed, 0.1f);
    if (!TickTime(dt)) {
        dead_ = true;
        return;
    }
    // `Trail_Update` steps them with no context; the draw reads the trail's
    // (`Trail_Submit`).
    anim_.Step(dt, clock_ + dt, nullptr);
    anim_.Evaluate(ctx_);
    Step(dt);
}

void Trail::HeadLag(const Vector3f& wvT, const Vector3f& lvT) {
    const TrailDesc& d = *desc_;
    if (d.headLag.Empty())
        return;
    const f32 k = EvalFloat(d.headLag, rHeadLag_, ctx_);
    if (std::fabs(k) <= 1e-6f) {
        headOffset_ = {};
        return;
    }
    EvalCtx c = ctx_;
    c.looped = false;
    c.time = 0.0f;
    c.period = static_cast<f32>(n_);
    c.outroWeight = 0.0f;
    c.outroT = 0.0f;
    c.outro = false;
    const Vector3f wvL = EvalVec3(d.worldVelocityOverLength, rWorldL_, c);
    const Vector3f lvL = EvalVec3(d.localVelocityOverLength, rLocalL_, c);
    for (i32 j = 0; j < l_; ++j) {
        const Pose& cu = cur_[static_cast<usize>(j)];
        const Pose& pr = prev_[static_cast<usize>(j)];
        const Vector3f r = QuatRotate(cu.q, {lvL.x + lvT.x, lvL.y + lvT.y, lvL.z + lvT.z});
        const Vector3f v{((r.x + wvT.x) + wvL.x) + (cu.p.x - pr.p.x), ((r.y + wvT.y) + wvL.y) + (cu.p.y - pr.p.y),
                         ((r.z + wvT.z) + wvL.z) + (cu.p.z - pr.p.z)};
        const f32 len = std::sqrt((v.y * v.y + v.x * v.x) + v.z * v.z);
        Vector3f& o = headOffset_[static_cast<usize>(j)];
        if (len > 1e-6f) {
            const f32 inv = 1.0f / len;
            o = {(v.x * inv) * -k, (v.y * inv) * -k, (v.z * inv) * -k};
        } else {
            o = {0, 0, 0};
        }
    }
}

f32 Trail::Drift(const Vector3f& wvT, const Vector3f& lvT, f32 dt) {
    const TrailDesc& d = *desc_;
    if (Zero(wvT) && Zero(lvT) && ZeroPath(d.worldVelocityOverLength) && ZeroPath(d.localVelocityOverLength))
        return 0.0f;
    f32 maxMove = 0.0f;
    f32 fi = 0.0f;
    for (i32 i = 0; i < n_; ++i) {
        EvalCtx c = ctx_;
        c.looped = false;
        c.time = std::fmin(fi, static_cast<f32>(used_));
        c.period = static_cast<f32>(n_);
        c.outroWeight = 0.0f;
        c.outroT = 0.0f;
        c.outro = false;
        const Vector3f wvL = EvalVec3(d.worldVelocityOverLength, rWorldL_, c);
        const Vector3f lvL = EvalVec3(d.localVelocityOverLength, rLocalL_, c);
        const Vector3f lv{lvL.x + lvT.x, lvL.y + lvT.y, lvL.z + lvT.z};
        const Vector3f wv{wvL.x + wvT.x, wvL.y + wvT.y, wvL.z + wvT.z};
        Knot& k = knots_[static_cast<usize>(i)];
        for (i32 j = 0; j < l_; ++j) {
            const Vector3f r = QuatRotate(cur_[static_cast<usize>(j)].q, lv);
            const Vector3f m{(wv.x + r.x) * dt, (wv.y + r.y) * dt, (wv.z + r.z) * dt};
            Vector3f& p = k.pos[static_cast<usize>(j)];
            p = {m.x + p.x, m.y + p.y, m.z + p.z};
            maxMove = std::fmax(std::sqrt((m.y * m.y + m.x * m.x) + m.z * m.z), maxMove);
        }
        fi = fi + 1.0f;
    }
    return maxMove;
}

void Trail::SetHeadKnot(const std::array<Pose, kMaxLinks>& pose) {
    const TrailDesc& d = *desc_;
    Knot& k0 = knots_[0];
    for (i32 j = 0; j < l_; ++j) {
        const usize u = static_cast<usize>(j);
        const Vector3f& p = pose[u].p;
        const Vector3f& off = headOffset_[u];
        k0.pos[u] = {p.x + off.x, p.y + off.y, off.z + p.z};
        const f32 x = pose[u].q.x, y = pose[u].q.y, z = pose[u].q.z, w = pose[u].q.w;
        switch (d.normalAxis) {
        case 0:
            k0.normal[u] = {1.0f - ((y * y + y * y) + (z * z + z * z)), (w * z + w * z) + (x * y + x * y),
                            (x * z - w * y) + (x * z - w * y)};
            break;
        case 1:
            k0.normal[u] = {(x * y - w * z) + (x * y - w * z), 1.0f - ((x * x + x * x) + (z * z + z * z)),
                            (x * w + x * w) + (z * y + z * y)};
            break;
        case 2:
            k0.normal[u] = {(x * z + x * z) + (w * y + w * y), (z * y - x * w) + (z * y - x * w),
                            1.0f - ((x * x + x * x) + (y * y + y * y))};
            break;
        default:
            break; // not written: the shifted value stays
        }
        k0.dir[u] = {0, 0, 0};
        if (d.flags & 0x10u) {
            // The game's ray down from 1.5 m above; the viewer's ground is the
            // plane z = 0 [inferred]. A miss leaves the knot at the ray's end.
            const f32 top = k0.pos[u].z + 1.5f;
            const f32 end = top - d.groundProbeOffset;
            k0.pos[u].z = end;
            if (top >= 0.0f && end <= 0.0f && top > end) {
                k0.pos[u] = {k0.pos[u].x, k0.pos[u].y, 0.0f};
                k0.normal[u] = {0, 0, 1};
                k0.pos[u] = {0.0f * 0.07f + k0.pos[u].x, 0.0f * 0.07f + k0.pos[u].y, 1.0f * 0.07f + k0.pos[u].z};
            }
        }
        // The direction toward the first knot that has moved off the head.
        i32 k = 1;
        while (k < n_ && Same(knots_[static_cast<usize>(k)].pos[u], k0.pos[u]))
            ++k;
        if (k < n_) {
            const Vector3f& q = knots_[static_cast<usize>(k)].pos[u];
            const Vector3f dv{q.x - k0.pos[u].x, q.y - k0.pos[u].y, q.z - k0.pos[u].z};
            const f32 inv = 1.0f / std::sqrt((dv.y * dv.y + dv.x * dv.x) + dv.z * dv.z);
            k0.dir[u] = {inv * dv.x, dv.y * inv, dv.z * inv};
            for (i32 m = k; m < n_ && Zero(knots_[static_cast<usize>(m)].dir[u]); ++m)
                knots_[static_cast<usize>(m)].dir[u] = k0.dir[u];
        }
    }
}

void Trail::PushKnot() {
    for (i32 i = n_ - 2; i >= 0; --i)
        knots_[static_cast<usize>(i + 1)] = knots_[static_cast<usize>(i)];
    used_ = std::min(used_ + 1, n_ - 1);
}

void Trail::ResetKnots(f32 spawnClock) {
    for (i32 k = 1; k < n_; ++k)
        knots_[static_cast<usize>(k)] = knots_[static_cast<usize>(k - 1)];
    resetPending_ = false;
    headFloating_ = false;
    if (desc_->spawnType == 1)
        carry_ = 0.0f;
    else
        lastSpawn_ = spawnClock;
    frac_ = 0.0f;
    used_ = 1;
}

void Trail::Step(f32 dt) {
    const TrailDesc& d = *desc_;
    // Trail_UpdateLinks: frozen in an outro under flag 2; a detached trail
    // keeps the links it first took.
    if (!(inOutro_ && freeze_) && !(detached_ && linked_)) {
        for (i32 j = 0; j < l_; ++j)
            cur_[static_cast<usize>(j)] = pending_[static_cast<usize>(j)];
        linked_ = true;
    }
    const Vector3f wvT = EvalVec3(d.worldVelocityOverTime, rWorldT_, ctx_);
    const Vector3f lvT = EvalVec3(d.localVelocityOverTime, rLocalT_, ctx_);
    HeadLag(wvT, lvT);
    f32 maxMove = Drift(wvT, lvT, dt);

    const f32 spawnClock = clock_ + dt;
    bool reset = false;
    if (resetPending_) {
        reset = true;
        travel_ = 0.0f;
        SetHeadKnot(cur_);
        for (i32 j = 0; j < l_; ++j)
            knots_[0].dir[static_cast<usize>(j)] = {0, 0, 0};
        ResetKnots(spawnClock);
    } else {
        i32 count = 0;
        if (d.spawnType == 1) {
            for (i32 j = 0; j < l_; ++j) {
                const Vector3f& c = cur_[static_cast<usize>(j)].p;
                const Vector3f& p = prev_[static_cast<usize>(j)].p;
                const f32 dx = c.x - p.x, dy = c.y - p.y, dz = c.z - p.z;
                maxMove = std::fmax(std::sqrt((dy * dy + dx * dx) + dz * dz), maxMove);
            }
            const f32 mv = maxMove + carry_;
            const f32 seg = trailLength_ / static_cast<f32>(d.segments);
            if (seg <= 0.0f) {
                frac_ = 0.0f;
                carry_ = 0.0f;
            } else {
                const f32 x = mv / seg;
                count = Trunc(x);
                frac_ = x - static_cast<f32>(count);
                carry_ = mv - (static_cast<f32>(count) * seg);
            }
        } else {
            const f32 seg = trailDuration_ / static_cast<f32>(d.segments);
            const f32 e = spawnClock - lastSpawn_;
            if (seg <= 0.0f) {
                frac_ = 0.0f;
            } else {
                const f32 x = e / seg;
                count = Trunc(x);
                frac_ = x - static_cast<f32>(count);
                lastSpawn_ = (static_cast<f32>(count) * seg) + lastSpawn_;
            }
        }
        // Past N sub-steps the oldest are pushed out anyway [port guard].
        count = std::min(count, 4096);
        std::array<Pose, kMaxLinks> tmp{};
        for (i32 k = 0; k < count; ++k) {
            const f32 t = (static_cast<f32>(k) + 1.0f) / (static_cast<f32>(count) + frac_);
            for (i32 j = 0; j < l_; ++j) {
                const Pose& p = prev_[static_cast<usize>(j)];
                const Pose& c = cur_[static_cast<usize>(j)];
                const f32 u = 1.0f - t;
                tmp[static_cast<usize>(j)] = {QuatSlerp(p.q, c.q, t),
                                              {t * c.p.x + u * p.p.x, t * c.p.y + u * p.p.y, u * p.p.z + t * c.p.z}};
            }
            if (!headFloating_)
                PushKnot();
            SetHeadKnot(tmp);
            headFloating_ = false;
        }
        // K0 is the floating head at the current pose; K1.. are committed.
        if (!headFloating_) {
            PushKnot();
            headFloating_ = true;
        }
        SetHeadKnot(cur_);
    }

    // The system paths.
    colorT_ = EvalColor(d.colorOverTime, rColorT_, ctx_);
    alphaT_ = EvalFloat(d.alpha, rAlpha_, ctx_);
    alpha2T_ = EvalFloat(d.alpha2OverTime, rAlpha2T_, ctx_);
    intensityT_ = EvalFloat(d.intensityOverTime, rIntT_, ctx_);
    gradientT_ = EvalFloat(d.gradientOverTime, rGradT_, ctx_);
    scaleT_ = EvalFloat(d.scaleOverTime, rScaleT_, ctx_);
    sinePhase_ = (dt * sineSpeed_) + sinePhase_;
    sineT_ = EvalFloat(d.sineOverTime, rSineT_, ctx_);
    color2T_ = colorT_;
    // The actor's fade (sub_141393DF0) is 1 in a viewer.
    if (alphaT_ < 0.999999f)
        colorT_[3] = RoundByte(alphaT_ * 255.0f);
    if (alpha2T_ < 0.999999f)
        color2T_[3] = RoundByte(alpha2T_ * 255.0f);

    prev_ = cur_;
    Curve(reset);
    PointPaths();
    clock_ = spawnClock;
}

void Trail::EvalPoint(i32 i, i32 seg, f32 t, const Knot& ph, const Knot& pt, const Knot& pb) {
    TrailEvalPoint(knots_, used_, l_, seg, t, ph, pt, pb, points_[static_cast<usize>(i)]);
}

void TrailEvalPoint(std::span<const Trail::Knot> knots, i32 used, i32 links, i32 seg, f32 t, const Trail::Knot& ph,
                    const Trail::Knot& pt, const Trail::Knot& pb, Trail::Point& o) {
    using Knot = Trail::Knot;
    const i32 last = used - 1;
    const auto K = [&](i32 k) -> const Knot& { return knots[static_cast<usize>(k)]; };
    Knot p0 = seg > 0 ? K(seg - 1) : ph;
    const Knot& p1 = K(seg);
    const Knot& p2 = seg == last ? pt : K(seg + 1);
    Knot p3 = seg == last ? pb : (seg == last - 1 ? pt : K(seg + 2));
    for (i32 j = 0; j < links; ++j) {
        const usize u = static_cast<usize>(j);
        Relength(p0.pos[u], p1.pos[u], p2.pos[u]);
        Relength(p0.normal[u], p1.normal[u], p2.normal[u]);
        Relength(p0.dir[u], p1.dir[u], p2.dir[u]);
        Relength(p3.pos[u], p2.pos[u], p1.pos[u]);
        Relength(p3.normal[u], p2.normal[u], p1.normal[u]);
        Relength(p3.dir[u], p2.dir[u], p1.dir[u]);
    }
    const f32 t2 = t * t, t3 = t2 * t;
    const f32 c0 = (((t2 + t2) - t3) - t) * 0.5f;
    const f32 c1 = (((t3 * 3.0f) - (t2 * 5.0f)) * 0.5f) + 1.0f;
    const f32 c2 = ((t2 + t2) - ((t3 * 3.0f) * 0.5f)) + (t * 0.5f);
    const f32 c3 = (t3 - t2) * 0.5f;
    const auto cr = [&](const Vector3f& a, const Vector3f& b, const Vector3f& c, const Vector3f& e) {
        return Vector3f{(((c0 * a.x) + (c1 * b.x)) + (c2 * c.x)) + (c3 * e.x),
                        (((c0 * a.y) + (c1 * b.y)) + (c2 * c.y)) + (c3 * e.y),
                        (((c0 * a.z) + (c1 * b.z)) + (c2 * c.z)) + (c3 * e.z)};
    };
    for (i32 j = 0; j < links; ++j) {
        const usize u = static_cast<usize>(j);
        o.pos[u] = cr(p0.pos[u], p1.pos[u], p2.pos[u], p3.pos[u]);
        o.normal[u] = cr(p0.normal[u], p1.normal[u], p2.normal[u], p3.normal[u]);
        o.dir[u] = cr(p0.dir[u], p1.dir[u], p2.dir[u], p3.dir[u]);
        Unitise(o.normal[u]);
        Unitise(o.dir[u]);
    }
}

void Trail::Curve(bool resetThisFrame) {
    if (m_ <= 0)
        return;
    const auto K = [&](i32 k) -> const Knot& { return knots_[static_cast<usize>(k)]; };
    // The phantom knots past either end.
    Knot ph, pt, pb;
    if (used_ <= 1) {
        ph = pt = pb = K(0);
    } else {
        ph = LerpKnot(K(0), K(1), -1.0f, l_);
        pt = used_ >= n_ - 1 ? K(n_ - 1) : LerpKnot(K(used_ - 2), K(used_ - 1), 2.0f, l_);
        pb = LerpKnot(K(used_ - 1), pt, 2.0f, l_);
    }
    const f32 f0 = used_ == 1 ? 1.0f : frac_;
    f32 span = static_cast<f32>(std::min(n_ - 3, used_ - 2));
    if (used_ < n_ - 1)
        span = span + f0;
    const f32 firstFrac = f0 / span;
    const f32 invL = 1.0f / static_cast<f32>(l_);
    const auto tail = [&] {
        Vector3f s{0, 0, 0};
        for (i32 j = 0; j < l_; ++j) {
            const Vector3f& p = points_[static_cast<usize>(m_ - 1)].pos[static_cast<usize>(j)];
            s = {s.x + p.x, s.y + p.y, s.z + p.z};
        }
        return Vector3f{s.x * invL, s.y * invL, s.z * invL};
    };
    const Vector3f oldTail = tail();
    const f32 inv = 1.0f / static_cast<f32>(m_ - 1);
    f32 fi = 0.0f;
    f32 dist = 0.0f;
    for (i32 i = 0; i < m_; ++i) {
        const f32 u = inv * fi;
        i32 seg = 0;
        f32 t = 0.0f;
        if (u >= firstFrac) {
            const f32 x = (u * span) - f0;
            seg = std::max(std::min(Trunc(x) + 1, used_ - 1), 0);
            t = x - std::floor(x);
        } else {
            t = u / firstFrac;
        }
        EvalPoint(i, seg, t, ph, pt, pb);
        if (i > 0) {
            f32 s = 0.0f;
            for (i32 j = 0; j < l_; ++j) {
                const Vector3f& a = points_[static_cast<usize>(i - 1)].pos[static_cast<usize>(j)];
                const Vector3f& b = points_[static_cast<usize>(i)].pos[static_cast<usize>(j)];
                const f32 dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
                s = s + std::sqrt((dx * dx + dy * dy) + dz * dz);
            }
            dist = dist + (s / static_cast<f32>(l_));
        }
        points_[static_cast<usize>(i)].dist = dist;
        fi = fi + 1.0f;
    }
    const Vector3f newTail = tail();
    const f32 dx = newTail.x - oldTail.x, dy = newTail.y - oldTail.y, dz = newTail.z - oldTail.z;
    const f32 d2 = (dx * dx + dy * dy) + dz * dz;
    if (d2 > 0.0f && !resetThisFrame)
        travel_ = std::sqrt(d2) + travel_;
    length_ = dist;
}

void Trail::PointPaths() {
    const TrailDesc& d = *desc_;
    const f32 ldiv = std::fmax(length_, 0.0001f);
    EvalCtx c = ctx_;
    c.looped = false;
    c.period = 1.0f;
    for (Point& p : points_) {
        const f32 t = (1.0f / ldiv) * p.dist;
        p.dist = t;
        c.time = t;
        std::array<u8, 4> col = EvalColor(d.colorOverLength, rColorL_, c);
        const f32 aL = EvalFloat(d.alphaOverLength, rAlphaL_, c);
        const f32 a2L = EvalFloat(d.alpha2OverLength, rAlpha2L_, c);
        const f32 dis = EvalFloat(d.distortionOverLength, rDistortL_, c);
        const f32 intL = EvalFloat(d.intensityOverLength, rIntL_, c);
        p.width = EvalFloat(d.scaleOverLength, rScaleL_, c);
        if (d.sineAmplitude.delta == 0.0f) {
            p.width = p.width * d.sineAmplitude.min;
        } else {
            const f32 sL = EvalFloat(d.sineOverLength, rSineL_, c);
            const f32 arg = ((t * kTwoPi) * sineFreq_) - (sinePhase_ * kTwoPi);
            f32 s = (std::sin(arg) + 1.0f) * 0.5f;
            s = s >= 0.0f ? std::fmin(s, 1.0f) : 0.0f;
            p.width = ((((s * d.sineAmplitude.delta) * sL) * sineT_) + d.sineAmplitude.min) * p.width;
        }
        const std::array<u8, 4> col2 = col;
        if (aL < 0.999999f)
            col[3] = RoundByte(aL * 255.0f);
        const u8 alpha2 = a2L < 0.999999f ? RoundByte(a2L * 255.0f) : col2[3];
        const f32 gradL = EvalFloat(d.gradientOverLength, rGradL_, c);
        // (a·b·0x10203) >> 24, the game's a·b/255.
        const auto mul = [](u8 a, u8 b) { return static_cast<u8>((u32{a} * u32{b} * 66051u) >> 24); };
        for (usize k = 0; k < 4; ++k)
            p.c0[k] = mul(col[k], colorT_[k]);
        for (usize k = 0; k < 3; ++k)
            p.c1[k] = mul(col2[k], color2T_[k]);
        p.c1[3] = mul(alpha2, color2T_[3]);
        p.intensity = intL * intensityT_;
        p.distortion = dis;
        p.gradient = gradientT_ * gradL;
        p.random = random_;
    }
}

EmitterDrawHeader Trail::DrawHeader() const {
    EmitterDrawHeader h;
    h.priorityPlane = desc_->material.d4Plane;
    h.output = ParticleOutput::Billboard;
    h.material = &desc_->material;
    h.d4Rope = {length_, travel_}; // Trail_SetDrawConstants_q's param 124
    h.d4Motion = anim_.Motion();
    return h;
}

i32 Trail::BuildGeometry(const BuildGeometryInput& in, std::vector<Vertex>& out) const {
    const TrailDesc& d = *desc_;
    // Trail_Submit draws nothing faded out, or before every link has moved.
    if (dead_ || m_ <= 1 || used_ < 1 || alphaT_ < 1e-6f)
        return 0;
    for (i32 j = 0; j < l_; ++j)
        if (Zero(knots_[0].dir[static_cast<usize>(j)]))
            return 0;
    if (d.type == 2 && !in.worldToView)
        return 0;

    const std::span<const Point> points(points_.data(), static_cast<usize>(m_));
    std::vector<Vector3f> sides;
    if (d.type == 2)
        TrailScreenSides(points, l_, *in.worldToView, UnitScale(), sides);
    else if (d.type == 3)
        TrailTubeFrames(points, l_, tangentRef_, sides);
    std::vector<TrailMeshVertex> mesh;
    std::vector<u32> tris;
    TrailBuildMesh({d.type, l_, d.circleSegments, d.baseWidth, scaleT_, points, sides}, tangentRef_, mesh, tris);

    const f32 f = OutroFactor();
    const f32 repeat = d.textureRepeat;
    const f32 units = UnitScale();
    const i32 before = static_cast<i32>(in.d4GameTrail ? in.d4GameTrail->size()
                                        : in.d4        ? in.d4->size()
                                                       : out.size());
    // U along the trail: 1 - repeat at the head, 1 at the tail, shrinking in
    // an outro under flag 4.
    const auto along = [&](const Point& p) { return ((repeat * p.dist) * f) + (1.0f - (f * repeat)); };
    for (const u32 ix : tris) {
        if (ix >= mesh.size())
            continue;
        const TrailMeshVertex& m = mesh[ix];
        const Point& p = points_[static_cast<usize>(m.point)];
        if (in.d4GameTrail) {
            in.d4GameTrail->push_back(TrailRecord(m, p, repeat, f));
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
            // The draw record's length and tail travel ride beside the UV:
            // the program's cb4[25].
            v.uv[0] = {VertexHalf(m.across), VertexHalf(along(p)), length_, travel_};
            v.extra = {p.intensity, p.distortion, p.gradient, p.random};
            v.dissolve = p.c1[3] / 255.0f;
            in.d4->push_back(v);
        } else {
            Vertex v{};
            v.position = pos;
            v.normal = n;
            v.color = {color.x * p.intensity, color.y * p.intensity, color.z * p.intensity, color.w};
            v.uv = {m.across, along(p)};
            out.push_back(v);
        }
    }
    return static_cast<i32>(in.d4GameTrail ? in.d4GameTrail->size()
                            : in.d4        ? in.d4->size()
                                           : out.size()) -
           before;
}

namespace {

// The point centre: link 0, or the middle of links 0 and 1.
Vector3f Centre(const Trail::Point& p, i32 links) {
    if (links == 1)
        return p.pos[0];
    return Vector3f{(p.pos[1].x + p.pos[0].x) * 0.5f, (p.pos[0].y + p.pos[1].y) * 0.5f,
                    (p.pos[0].z + p.pos[1].z) * 0.5f};
}

// Trail_PointTangent: false at point 0 when no later point has moved off it.
bool PointTangent(std::span<const Trail::Point> pts, i32 links, i32 i, Vector3f& ref, Vector3f& v) {
    const i32 M = static_cast<i32>(pts.size());
    const Vector3f c = Centre(pts[static_cast<usize>(i)], links);
    if (i == 0) {
        bool found = false;
        for (i32 k = 1; k < M; ++k) {
            const Vector3f ck = Centre(pts[static_cast<usize>(k)], links);
            v = {ck.x - c.x, ck.y - c.y, ck.z - c.z};
            const f32 l = std::sqrt((v.x * v.x + v.y * v.y) + v.z * v.z);
            if (l > 1e-6f) {
                const f32 inv = 1.0f / l;
                v = {v.x * inv, v.y * inv, v.z * inv};
                if (l >= 1e-4f) {
                    found = true;
                    break;
                }
            }
        }
        if (!found)
            return false;
        if ((v.y * ref.y + v.x * ref.x) + v.z * ref.z < 0.0f)
            v = {-v.x, -v.y, -v.z};
        ref = v;
        return true;
    }
    const Vector3f b = Centre(pts[static_cast<usize>(i - 1)], links);
    if (i < M - 1) {
        const Vector3f a = Centre(pts[static_cast<usize>(i + 1)], links);
        v = {(c.x - b.x) + (a.x - c.x), (c.y - b.y) + (a.y - c.y), (c.z - b.z) + (a.z - c.z)};
    } else {
        v = {c.x - b.x, c.y - b.y, c.z - b.z};
    }
    return true;
}

// Snorm8Bytes of a direction, its w byte @p w / 127.
u32 Snorm8Dir(const Vector3f& v, f32 w) {
    return Snorm8Bytes(Quat{v.x, v.y, v.z, w});
}

} // namespace

void TrailScreenSides(std::span<const Trail::Point> pts, i32 links, const Matrix44f& view, f32 units,
                      std::vector<Vector3f>& sides) {
    const i32 M = static_cast<i32>(pts.size());
    const Vector3f right{view.data[0][0], view.data[1][0], view.data[2][0]};
    const Vector3f up{view.data[0][1], view.data[1][1], view.data[2][1]};
    std::vector<f32> X(static_cast<usize>(M)), Y(static_cast<usize>(M));
    for (i32 i = 0; i < M; ++i) {
        const Vector3f c = Centre(pts[static_cast<usize>(i)], links);
        const Vector3f w{c.x * units, c.y * units, c.z * units};
        X[static_cast<usize>(i)] =
            ((w.y * view.data[1][0] + w.x * view.data[0][0]) + w.z * view.data[2][0]) + view.data[3][0];
        Y[static_cast<usize>(i)] =
            ((w.y * view.data[1][1] + w.x * view.data[0][1]) + w.z * view.data[2][1]) + view.data[3][1];
    }
    sides.assign(static_cast<usize>(M), Vector3f{0, 0, 0});
    i32 next = 0; // the first point not yet given a side
    const auto norm2 = [](f32& a, f32& b) {
        const f32 l = std::sqrt(b * b + a * a);
        if (l > 1e-6f) {
            const f32 inv = 1.0f / l;
            a = a * inv;
            b = b * inv;
        }
    };
    for (i32 i = 0; i < M; ++i) {
        const usize u = static_cast<usize>(i);
        f32 a = 0.0f, b = 0.0f;
        if (i == 0) {
            a = X[1] - X[0];
            b = Y[0] - Y[1];
            if (b * b + a * a < 1e-6f)
                continue;
            norm2(a, b);
        } else if (i == M - 1) {
            a = X[u] - X[u - 1];
            b = Y[u - 1] - Y[u];
            if (b * b + a * a < 1e-6f) {
                if (next > 0)
                    continue;
                b = 0.0f;
                a = 1.0f;
            }
            norm2(a, b);
        } else {
            f32 fa = X[u + 1] - X[u], fb = Y[u] - Y[u + 1];
            if (fa * fa + fb * fb >= 1e-6f)
                norm2(fa, fb);
            else
                fa = fb = 0.0f;
            f32 ba = X[u] - X[u - 1], bb = Y[u - 1] - Y[u];
            if (ba * ba + bb * bb >= 1e-6f) {
                norm2(ba, bb);
                a = fa + ba;
                b = fb + bb;
            } else {
                a = fa;
                b = fb;
            }
            if (a * a + b * b < 1e-6f)
                continue;
            norm2(a, b);
        }
        const Vector3f s3{a * up.x + b * right.x, a * up.y + b * right.y, a * up.z + b * right.z};
        for (; next <= i; ++next)
            sides[static_cast<usize>(next)] = s3;
    }
    if (next == 0)
        sides[0] = up;
    for (i32 k = std::max(next, 1); k < M; ++k)
        sides[static_cast<usize>(k)] = sides[static_cast<usize>(k - 1)];
}

void TrailTubeFrames(std::span<const Trail::Point> pts, i32 links, Vector3f& tangentRef,
                     std::vector<Vector3f>& F) {
    // The tangent with its part along the side taken out, the last good axis
    // where that fails.
    const i32 M = static_cast<i32>(pts.size());
    F.assign(static_cast<usize>(M), Vector3f{0, 0, 1});
    Vector3f prevF{0, 0, 1};
    i32 firstValid = -1;
    for (i32 i = 0; i < M; ++i) {
        const Trail::Point& p = pts[static_cast<usize>(i)];
        Vector3f S;
        if (links == 1) {
            S = Side(Normalised(p.normal[0]), Normalised(p.dir[0]));
        } else {
            const Vector3f mid{(p.pos[1].x + p.pos[0].x) * 0.5f, (p.pos[1].y + p.pos[0].y) * 0.5f,
                               (p.pos[1].z + p.pos[0].z) * 0.5f};
            S = {p.pos[1].x - mid.x, p.pos[1].y - mid.y, p.pos[1].z - mid.z};
            const f32 l = std::sqrt((S.x * S.x + S.y * S.y) + S.z * S.z);
            if (l > 1e-6f) {
                const f32 inv = 1.0f / l;
                S = {S.x * inv, S.y * inv, S.z * inv};
            } else {
                S = Side(Mean(p.normal[0], p.normal[1]), Mean(p.dir[1], p.dir[0]));
            }
        }
        Vector3f T{0, 0, 0};
        if (!PointTangent(pts, links, i, tangentRef, T)) {
            F[static_cast<usize>(i)] = {0, 0, 1};
            continue;
        }
        const Vector3f C{T.z * S.y - T.y * S.z, T.x * S.z - T.z * S.x, T.y * S.x - T.x * S.y};
        const Vector3f G{S.y * C.z - S.z * C.y, S.z * C.x - S.x * C.z, S.x * C.y - S.y * C.x};
        const f32 l = std::sqrt((G.y * G.y + G.x * G.x) + G.z * G.z);
        if (l <= 1e-6f || l < 1e-4f) {
            F[static_cast<usize>(i)] = prevF;
        } else {
            const f32 inv = 1.0f / l;
            F[static_cast<usize>(i)] = {G.x * inv, G.y * inv, G.z * inv};
            if (firstValid == -1 && i > 0)
                for (i32 k = 0; k < i; ++k)
                    F[static_cast<usize>(k)] = F[static_cast<usize>(i)];
            firstValid = i;
        }
        prevF = F[static_cast<usize>(i)];
    }
}

void TrailBuildMesh(const TrailMeshInput& in, Vector3f& tangentRef, std::vector<TrailMeshVertex>& mesh,
                    std::vector<u32>& tris) {
    const std::span<const Trail::Point> pts = in.points;
    const i32 M = static_cast<i32>(pts.size());
    const i32 L = in.links;
    const f32 base = in.base;
    const auto P = [&](i32 i) -> const Trail::Point& { return pts[static_cast<usize>(i)]; };
    // A vertex's tangent is the direction that goes with its normal.
    const auto emit = [&](const Vector3f& pos, const Vector3f& n, const Vector3f& t, f32 across, i32 i) {
        mesh.push_back({pos, n, t, across, i});
    };
    // Trail_FillSheetIndices: rows @p width wide, two columns a block.
    const auto sheet = [&](i32 width) {
        for (i32 i = 0; i + 1 < M; ++i) {
            const u32 a = static_cast<u32>(i * width), s = static_cast<u32>(width);
            for (u32 m = 0; m + 1 < s; m += 2)
                tris.insert(tris.end(), {a + m, a + m + 1, a + s + 1 + m, a + m, a + s + 1 + m, a + s + m,
                                         a + m + 1, a + m + 2, a + s + 1 + m, a + m + 2, a + s + 2 + m,
                                         a + s + 1 + m});
        }
    };

    if (in.type == 0 && L >= 2) {
        // Trail_BuildRibbon across the links: the across fractions are point
        // 0's link spacing.
        std::array<f32, Trail::kMaxLinks> D{};
        f32 tot = 0.0f;
        for (i32 j = 0; j + 1 < L; ++j) {
            const Vector3f& a = P(0).pos[static_cast<usize>(j)];
            const Vector3f& b = P(0).pos[static_cast<usize>(j + 1)];
            D[static_cast<usize>(j)] = Magnitude({b.x - a.x, b.y - a.y, b.z - a.z});
            tot = tot + D[static_cast<usize>(j)];
        }
        for (i32 i = 0; i < M; ++i) {
            const Trail::Point& p = P(i);
            const f32 wT = p.width * in.scaleT;
            const f32 invT = 1.0f / tot;
            f32 vs = 0.0f;
            for (i32 j = 0; j + 1 < L; ++j) {
                const usize u = static_cast<usize>(j);
                const f32 fr = invT * D[u];
                const f32 vEnd = fr + vs;
                const f32 vMid = ((fr + vs) + vs) * 0.5f;
                const Vector3f& a = p.pos[u];
                const Vector3f& b = p.pos[u + 1];
                const Vector3f mid{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f};
                const Vector3f dl{b.x - a.x, b.y - a.y, b.z - a.z};
                const f32 len = std::sqrt((dl.x * dl.x + dl.y * dl.y) + dl.z * dl.z);
                const f32 wv = (base != 0.0f ? base : len) * wT;
                const Vector3f nA = Mean(p.normal[u], p.normal[u + 1]);
                const Vector3f dA = Mean(p.dir[u + 1], p.dir[u]);
                Vector3f side = Side(nA, dA);
                if (len > 1e-6f) {
                    const f32 inv = 1.0f / len;
                    side = {inv * dl.x, inv * dl.y, inv * dl.z};
                }
                const Vector3f s{(side.x * wv) * 0.5f, (side.y * wv) * 0.5f, (side.z * wv) * 0.5f};
                if (j == 0)
                    emit({mid.x - s.x, mid.y - s.y, mid.z - s.z}, p.normal[0], p.dir[0], vs, i);
                emit(mid, nA, dA, vMid, i);
                emit({s.x + mid.x, s.y + mid.y, s.z + mid.z}, p.normal[u + 1], p.dir[u + 1], vEnd, i);
                vs = fr; // the game's: the running sum is lost from the third link on
            }
        }
        sheet(2 * L - 1);
    } else if (in.type == 0) {
        // Trail_BuildRibbon, one link: across the normal and the direction.
        for (i32 i = 0; i < M; ++i) {
            const Trail::Point& p = P(i);
            const f32 w = base * (p.width * in.scaleT);
            const Vector3f& n = p.normal[0];
            const Vector3f& dv = p.dir[0];
            const Vector3f s{((n.y * dv.z - n.z * dv.y) * w) * 0.5f, ((dv.x * n.z - n.x * dv.z) * w) * 0.5f,
                             ((n.x * dv.y - dv.x * n.y) * w) * 0.5f};
            const Vector3f& c = p.pos[0];
            emit({c.x - s.x, c.y - s.y, c.z - s.z}, n, dv, 0.0f, i);
            emit(c, n, dv, 0.5f, i);
            emit({s.x + c.x, s.y + c.y, s.z + c.z}, n, dv, 1.0f, i);
        }
        sheet(3);
    } else if (in.type == 2) {
        // Trail_BuildCameraRibbon: links 0 and 1 only, three vertices a point.
        for (i32 i = 0; i < M; ++i) {
            const Trail::Point& p = P(i);
            const f32 wT = p.width * in.scaleT;
            Vector3f c = p.pos[0];
            f32 w = base * wT;
            Vector3f nA = Normalised(p.normal[0]), dA = Normalised(p.dir[0]);
            usize right = 0;
            if (L >= 2) {
                c = Centre(p, L);
                const Vector3f dl{p.pos[1].x - p.pos[0].x, p.pos[1].y - p.pos[0].y, p.pos[1].z - p.pos[0].z};
                w = (base != 0.0f ? base : Magnitude(dl)) * wT;
                nA = Mean(p.normal[0], p.normal[1]);
                dA = Mean(p.dir[1], p.dir[0]);
                right = 1;
            }
            const Vector3f& S = in.sides[static_cast<usize>(i)];
            const Vector3f s{(w * S.x) * 0.5f, (w * S.y) * 0.5f, (w * S.z) * 0.5f};
            emit({c.x - s.x, c.y - s.y, c.z - s.z}, p.normal[0], p.dir[0], 0.0f, i);
            emit(c, nA, dA, 0.5f, i);
            emit({s.x + c.x, s.y + c.y, s.z + c.z}, p.normal[right], p.dir[right], 1.0f, i);
        }
        // The game draws (4M - 4)·(L - 1) triangles off a 3-wide buffer
        // when L > 2, reading past what it wrote; the three-wide sheet here.
        sheet(3);
    } else if (in.type == 1) {
        // Trail_BuildCross: sheet A across the side, sheet B across the
        // tangent and the side, its sign kept from point to point.
        Vector3f prevB{0, 0, 1};
        for (i32 i = 0; i < M; ++i) {
            const Trail::Point& p = P(i);
            const f32 wT = p.width * in.scaleT;
            Vector3f c = p.pos[0], nA, dA, sideA;
            f32 w = 0.0f;
            if (L == 1) {
                nA = Normalised(p.normal[0]);
                dA = Normalised(p.dir[0]);
                sideA = Side(nA, dA);
                w = base * wT;
            } else {
                c = Centre(p, L);
                const Vector3f dl{p.pos[1].x - p.pos[0].x, p.pos[1].y - p.pos[0].y, p.pos[1].z - p.pos[0].z};
                const f32 len = Magnitude(dl);
                w = (base != 0.0f ? base : len) * wT;
                nA = Mean(p.normal[0], p.normal[1]);
                dA = Mean(p.dir[1], p.dir[0]);
                if (len > 1e-6f) {
                    const f32 inv = 1.0f / len;
                    sideA = {dl.x * inv, dl.y * inv, dl.z * inv};
                } else {
                    sideA = Side(nA, dA);
                }
            }
            const usize right = L == 1 ? 0 : 1;
            const Vector3f s{(sideA.x * w) * 0.5f, (sideA.y * w) * 0.5f, (sideA.z * w) * 0.5f};
            emit({c.x - s.x, c.y - s.y, c.z - s.z}, p.normal[0], p.dir[0], 0.0f, i);
            emit(c, nA, dA, 0.5f, i);
            emit({s.x + c.x, s.y + c.y, s.z + c.z}, p.normal[right], p.dir[right], 1.0f, i);

            // Trail_CrossSide: the tangent's return is ignored, so a stale one
            // stays.
            Vector3f T{0, 0, 0};
            PointTangent(pts, L, i, tangentRef, T);
            const Vector3f& S = sideA;
            Vector3f B{T.y * S.z - T.z * S.y, T.z * S.x - T.x * S.z, T.x * S.y - T.y * S.x};
            const f32 ib = 1.0f / std::sqrt((B.y * B.y + B.x * B.x) + B.z * B.z);
            B = {B.x * ib, B.y * ib, B.z * ib};
            const f32 dot = (prevB.x * B.x + prevB.y * B.y) + prevB.z * B.z;
            prevB = B;
            if (!(dot >= 0.0f) && i > 0) {
                B = {-B.x, -B.y, -B.z};
                prevB = B;
            }
            const Vector3f sb{(B.x * w) * 0.5f, (B.y * w) * 0.5f, (B.z * w) * 0.5f};
            const auto across = [](const Vector3f& n, const Vector3f& dv) {
                const Vector3f x{n.y * dv.z - n.z * dv.y, dv.x * n.z - n.x * dv.z, n.x * dv.y - dv.x * n.y};
                const f32 inv = 1.0f / std::sqrt((x.y * x.y + x.x * x.x) + x.z * x.z);
                return Vector3f{x.x * inv, x.y * inv, x.z * inv};
            };
            const Vector3f bn0 = across(p.normal[0], p.dir[0]);
            const Vector3f bn1 = L == 1 ? bn0 : across(p.normal[1], p.dir[1]);
            emit({c.x - sb.x, c.y - sb.y, c.z - sb.z}, bn0, p.dir[0], 0.0f, i);
            emit(c, Mean(bn1, bn0), dA, 0.5f, i);
            emit({sb.x + c.x, sb.y + c.y, sb.z + c.z}, bn1, p.dir[right], 1.0f, i);
        }
        // The cross buffer: the two 3-wide sheets interleaved, stride 6.
        for (u32 q = 0; q + 2 < static_cast<u32>(2 * M); ++q) {
            const u32 b = 3 * q;
            tris.insert(tris.end(), {b, b + 1, b + 7, b, b + 7, b + 6, b + 1, b + 2, b + 7, b + 2, b + 8, b + 7});
        }
    } else if (in.type == 3) {
        // Trail_BuildTube: a ring of circ + 1 turned about the axis, its
        // normals the unnormalised offsets; the tangent link 0's direction.
        const i32 circ = std::clamp(in.circleSegments, 3, 12); // the index buffers' range [port guard]
        const f32 invC = 1.0f / static_cast<f32>(circ);
        for (i32 i = 0; i < M; ++i) {
            const Trail::Point& p = P(i);
            const f32 wT = p.width * in.scaleT;
            Vector3f c = p.pos[0];
            Vector3f S;
            f32 w = 0.0f;
            if (L == 1) {
                S = Side(Normalised(p.normal[0]), Normalised(p.dir[0]));
                w = (base != 0.0f ? base : Magnitude(S)) * wT;
            } else {
                c = {(p.pos[0].x + p.pos[1].x) * 0.5f, (p.pos[0].y + p.pos[1].y) * 0.5f,
                     (p.pos[0].z + p.pos[1].z) * 0.5f};
                const Vector3f dl{p.pos[1].x - p.pos[0].x, p.pos[1].y - p.pos[0].y, p.pos[1].z - p.pos[0].z};
                const f32 len = Magnitude(dl);
                w = (base != 0.0f ? base : len) * wT;
                if (len > 1e-6f) {
                    const f32 inv = 1.0f / len;
                    S = {dl.x * inv, dl.y * inv, dl.z * inv};
                } else {
                    S = Side(Mean(p.normal[0], p.normal[1]), Mean(p.dir[1], p.dir[0]));
                }
            }
            S = Normalised(S);
            const Vector3f o{(S.x * w) * 0.5f, (S.y * w) * 0.5f, (S.z * w) * 0.5f};
            const Vector3f& Fi = in.sides[static_cast<usize>(i)];
            for (i32 k = 0; k <= circ; ++k) {
                const f32 a = (static_cast<f32>(k) * 3.1415927f) * invC;
                f32 sn = 0.0f, cs = 1.0f;
                SinCos(a, sn, cs);
                const Vector3f q{sn * Fi.x, sn * Fi.y, sn * Fi.z};
                const Vector3f t{(q.y * o.z - q.z * o.y) + cs * o.x, (q.z * o.x - q.x * o.z) + cs * o.y,
                                 (q.x * o.y - q.y * o.x) + cs * o.z};
                const f32 rx = q.y * t.z - q.z * t.y, ry = q.z * t.x - q.x * t.z, rz = q.x * t.y - q.y * t.x;
                const Vector3f r{(rx + rx) + o.x, (ry + ry) + o.y, (rz + rz) + o.z};
                emit({c.x + r.x, c.y + r.y, c.z + r.z}, r, p.dir[0], invC * static_cast<f32>(k), i);
            }
        }
        // One strip down the rings, rows chained: its turns fall on the seam.
        const u32 ring = static_cast<u32>(circ + 1);
        std::vector<u32> strip;
        for (u32 i = 0; i + 1 < static_cast<u32>(M); ++i)
            for (u32 j = 0; j < ring; ++j)
                strip.insert(strip.end(), {i * ring + j, (i + 1) * ring + j});
        for (usize t = 0; t + 2 < strip.size(); ++t) {
            if (t & 1)
                tris.insert(tris.end(), {strip[t + 1], strip[t], strip[t + 2]});
            else
                tris.insert(tris.end(), {strip[t], strip[t + 1], strip[t + 2]});
        }
    }
}

f32 TrailOutroFactor(bool outro, f32 length, f32 outroLength) {
    f32 f = 1.0f;
    if (outro && outroLength > 0.0f) {
        f = length / outroLength;
        f = f >= 0.0f ? std::fmin(f, 1.0f) : 0.0f;
    }
    return f;
}

D4GameTrailVertex TrailVertexRecord(const Vector3f& pos, const Vector3f& normal, const Vector3f& tangent,
                                    const std::array<u8, 4>& c0, const std::array<u8, 4>& c1, f32 u, f32 v,
                                    const Vector4f& values) {
    D4GameTrailVertex r{};
    r.position[0] = pos.x;
    r.position[1] = pos.y;
    r.position[2] = pos.z;
    r.normal = Snorm8Dir(normal, 0.0f);
    std::memcpy(&r.color0, c0.data(), 4);
    std::memcpy(&r.color1, c1.data(), 4);
    r.uv = HalfPair({u, v});
    r.values[0] = values.x;
    r.values[1] = values.y;
    r.values[2] = values.z;
    r.values[3] = values.w;
    r.tangent = Snorm8Dir(tangent, 1.0f);
    return r;
}

D4GameTrailVertex TrailRecord(const TrailMeshVertex& m, const Trail::Point& p, f32 repeat, f32 f) {
    const f32 along = ((repeat * p.dist) * f) + (1.0f - (f * repeat));
    return TrailVertexRecord(m.pos, m.normal, m.tangent, p.c0, p.c1, m.across, along,
                             {p.intensity, p.distortion, p.gradient, p.random});
}

} // namespace whiteout::flakes::renderer::particle::d4

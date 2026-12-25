#include "renderer/particle/d4/d4_emitter.h"

#include "renderer/animation/anim_math.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::particle::d4 {

namespace {

constexpr i32 kMaxParticles = 4096;
constexpr f32 kTwoPiPerWord = 1.4629179e-9f; // 2π / 2^32
constexpr f32 kPiPerWord = 7.3145895e-10f;   // π / 2^32

// The step a spawn and a particle pass take: [1/720, 0.1] s.
f32 ClampStep(f32 dt) {
    return dt >= 0.0013888889f ? std::fmin(dt, 0.1f) : 0.0013888889f;
}

f32 Length(const Vector3f& v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

bool AnyNonZero(const Path& p, i32 comps) {
    for (i32 c = 0; c < comps; ++c) {
        f32 lo = 0.0f, hi = 0.0f;
        p.Range(lo, hi, c);
        if (lo != 0.0f || hi != 0.0f)
            return true;
    }
    return false;
}

bool AboveEpsilon(const Path& p) {
    f32 lo = 0.0f, hi = 0.0f;
    p.Range(lo, hi);
    return std::fabs(lo) > 0.000001f || std::fabs(hi) > 0.000001f;
}

// `sub_14182A320`: uniform on the sphere of @p r off two draws, the elevation
// asin(z) built from the game's acos.
Vector3f RandomOnSphere(MwcRng& rng, f32 r) {
    constexpr f32 kHalfPi = 1.5707964f;
    f32 z = static_cast<f32>(rng.Next()) * 2.3283064e-10f;
    z = (z + z) - 1.0f;
    const f32 ac = AcosApprox(std::fabs(z));
    const f32 el = z >= 0.0f ? kHalfPi - ac : Wrap2Pi(ac - kHalfPi);
    const auto sc = SinCos2(static_cast<f32>(rng.Next()) * kTwoPiPerWord, el);
    return {(sc[0] * r) * sc[3], (sc[1] * r) * sc[3], sc[2] * r};
}

// sub_1407F7790: @p v tilted by @p spread about its cross with X (else with
// Y), then turned by @p twist about itself.
Vector3f SpreadTurn(const Vector3f& v, f32 spread, f32 twist) {
    const auto unit = [](Vector3f& a) {
        const f32 l = std::sqrt((a.y * a.y + a.x * a.x) + a.z * a.z);
        if (l > 0.000001f) {
            const f32 k = 1.0f / l;
            a = {a.x * k, a.y * k, a.z * k};
            return true;
        }
        return false;
    };
    Vector3f d = v;
    unit(d);
    // Against the axes as constants, so a zero keeps the game's sign.
    const auto across = [&](f32 x, f32 y, f32 z) {
        return Vector3f{d.y * z - d.z * y, d.z * x - d.x * z, d.x * y - d.y * x};
    };
    Vector3f n = across(1.0f, 0.0f, 0.0f);
    if (!unit(n)) {
        n = across(0.0f, 1.0f, 0.0f);
        unit(n);
    }
    const auto sc = SinCos2(spread * 0.5f, twist * 0.5f);
    const Quat tilt{n.x * sc[0], n.y * sc[0], n.z * sc[0], sc[1]};
    const Quat spin{sc[2] * d.x, sc[2] * d.y, sc[2] * d.z, sc[3]};
    return QuatRotate(QuatMul(spin, tilt), v);
}

// A unit value as an instance row's byte reads it: (int)(x · 255) held to
// 0..255, a NaN or overflow 0 (sub_1407E9FD0).
f32 TruncatedUnit(f32 x) {
    const f32 s = x * 255.0f;
    if (!(s > -2147483648.0f && s < 2147483648.0f))
        return 0.0f;
    return static_cast<f32>(std::clamp(static_cast<i32>(s), 0, 255)) / 255.0f;
}

// The same off [0, 1], ties to even (sub_1406FA830 in sub_140C88720).
f32 RoundedUnit(f32 x) {
    const f32 c = x >= 0.0f ? std::fmin(x, 1.0f) : 0.0f;
    return std::nearbyint(c * 255.0f) / 255.0f;
}

} // namespace

// ---- quaternions ----

// `Quat_Mul_q` (0x1407D0F20), in its order.
Quat QuatMul(const Quat& a, const Quat& b) {
    return {((a.x * b.w + b.x * a.w) + a.y * b.z) - a.z * b.y, ((b.y * a.w - b.z * a.x) + a.y * b.w) + a.z * b.x,
            ((b.y * a.x + b.z * a.w) - a.y * b.x) + a.z * b.w, ((b.w * a.w - a.x * b.x) - b.y * a.y) - a.z * b.z};
}

// `Quat_RotateVector_q` (0x14067EC00): v + 2·q×(w·v + q×v), in its order.
Vector3f QuatRotate(const Quat& q, const Vector3f& v) {
    const f32 a = (v.z * q.y - v.y * q.z) + v.x * q.w;
    const f32 b = (v.x * q.z - v.z * q.x) + v.y * q.w;
    const f32 c = (v.y * q.x - v.x * q.y) + v.z * q.w;
    const f32 x = c * q.y - b * q.z;
    const f32 y = a * q.z - c * q.x;
    const f32 z = b * q.x - a * q.y;
    return {(x + x) + v.x, (y + y) + v.y, (z + z) + v.z};
}

Quat QuatNormalize(const Quat& q) {
    const f32 n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (n <= 0.000001f)
        return {};
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}

Vector3f AttractorOffset(const Attractor& a, MwcRng& rng) {
    if (a.volume == 1) {
        const f32 r = rng.NextUnit() * a.radius;
        return r > 1.1920929e-7f ? RandomOnSphere(rng, r) : Vector3f{0, 0, 0};
    }
    if (a.volume != 2)
        return {0, 0, 0};
    const f32 r = rng.NextUnit() * a.radius;
    const f32 z = rng.NextUnit() * a.height;
    f32 s = 0.0f, c = 1.0f;
    SinCos(static_cast<f32>(rng.Next()) * 1.4629181e-9f - 3.1415927f, s, c); // its own 2π / 2^32
    return {c * r, s * r, z};
}

// ---- capabilities ----

u32 ComputeCaps(const EmitterDesc& d) {
    u32 caps = 0;
    if (AnyNonZero(d.cylRadialPos, 1) || AnyNonZero(d.cylRadialVel, 1) || AnyNonZero(d.cylAngleVel, 1))
        caps |= kCapCylinder;
    if (AnyNonZero(d.sphereRadialPos, 1) || AnyNonZero(d.sphereRadialVel, 1))
        caps |= kCapSphere;
    if (AnyNonZero(d.worldPos, 3) || AnyNonZero(d.worldVel, 3) || AnyNonZero(d.worldAcc, 3))
        caps |= kCapWorld;
    if (AnyNonZero(d.relPos, 3) || AnyNonZero(d.relVel, 3) || AnyNonZero(d.relAcc, 3))
        caps |= kCapRelative;
    const bool second = (d.flagsEx & 0x800u) != 0;
    if (AboveEpsilon(d.orientVelocity) || AboveEpsilon(d.orientPosition) ||
        (second && (AboveEpsilon(d.orientVelocity2) || AboveEpsilon(d.orientPosition2))))
        caps |= kCapOrientation;
    if (AnyNonZero(d.orientAxis, 3))
        caps |= kCapAxis;
    if (second && AnyNonZero(d.orientAxis2, 3))
        caps |= kCapAxis2;
    if (AboveEpsilon(d.angularPosition) || AboveEpsilon(d.angularVelocity))
        caps |= kCapRoll;
    if (AnyNonZero(d.noiseAmplitude, 1))
        caps |= kCapNoise;
    if (AnyNonZero(d.cameraOffset, 1))
        caps |= kCapCameraOffset;
    if (AnyNonZero(d.normalVelocity, 1))
        caps |= kCapNormalVelocity;
    if (d.type == 1 || d.type == 3 || (d.type == 8 && (d.flags & 0x4000u)))
        caps |= kCapScaleClamp;
    return caps;
}

// ---- the system ----

Emitter::Emitter(std::shared_ptr<const EmitterDesc> desc, u32 seed)
    : desc_(std::move(desc)), baseSeed_(seed), global_(MwcRng::Seed(~seed)) {
    const usize n = std::min(desc_->texAnims.size(), kMaxTexAnims);
    for (usize i = 0; i < n; ++i) {
        if (desc_->texAnims[i].slot == desc_->uvSlot && uvTex_ < 0)
            uvTex_ = static_cast<i32>(i);
        if (desc_->texAnims[i].slot == 1 && primaryTex_ < 0)
            primaryTex_ = static_cast<i32>(i);
        for (usize k = 0; k < kProgramSlots.size(); ++k)
            if (desc_->texAnims[i].slot == kProgramSlots[k] && mapTex_[k] < 0)
                mapTex_[k] = static_cast<i32>(i);
    }
    gameSets_ = MakeGameUvSets(std::span(desc_->texAnims).first(n), desc_->uvSlots, desc_->flipbookSlots);
}

void Emitter::SetPlacement(const Vector3f& pos, const Quat& q) {
    if (!placed_)
        prevPos_ = pos;
    else
        CarryParticles(particles_, *desc_, attach_.turn == Attach::Turn::World, pos_, quat_, pos, q);
    placed_ = true;
    pos_ = pos;
    quat_ = q;
}

void CarryParticles(std::span<Particle> ps, const EmitterDesc& d, bool worldTurn, const Vector3f& from,
                    const Quat& fromQ, const Vector3f& pos, const Quat& q) {
    // 0x100 carries the live particles; with 0x20000000 they turn about the
    // system too, unless the trigger holds the world's turn. 0x20000000 alone
    // turns only their birth frame and direction. Types 2 and 3 are left.
    if (d.type == 2 || d.type == 3 || d.type == 4)
        return;
    const bool local = (d.flags & 0x100u) != 0, turns = (d.flags & 0x20000000u) != 0;
    const bool turned = fromQ.x != q.x || fromQ.y != q.y || fromQ.z != q.z || fromQ.w != q.w;
    const bool mesh = d.type == 1;
    if (local && (!turns || worldTurn || !turned)) {
        const f32 dx = from.x - pos.x, dy = from.y - pos.y, dz = from.z - pos.z;
        if ((dy * dy + dx * dx) + dz * dz == 0.0f)
            return;
        const auto move = [&](const Vector3f& v) {
            return Vector3f{(v.x - from.x) + pos.x, (v.y - from.y) + pos.y, (v.z - from.z) + pos.z};
        };
        for (Particle& p : ps) {
            p.pos = move(p.pos);
            if (mesh)
                p.actorPos = move(p.actorPos);
        }
        return;
    }
    if (!turns || !turned)
        return;
    const Quat dq = QuatMul(q, {-fromQ.x, -fromQ.y, -fromQ.z, fromQ.w});
    const auto about = [&](const Vector3f& v) {
        const Vector3f r = QuatRotate(dq, {v.x - from.x, v.y - from.y, v.z - from.z});
        return Vector3f{r.x + pos.x, r.y + pos.y, r.z + pos.z};
    };
    for (Particle& p : ps) {
        if (local) {
            p.pos = about(p.pos);
            if (mesh)
                p.actorPos = about(p.actorPos);
        }
        p.birthQuat = q;
        p.dir = QuatRotate(dq, p.dir);
    }
}

void PlaceFrameB(const Vector3f& at, const Quat& atQ, const Quat& actorQ, Emitter::Attach::Turn turn,
                 const Vector3f& bPos, const Quat& bQ, f32 bScale, Vector3f& pos, Quat& q) {
    using Turn = Emitter::Attach::Turn;
    const Quat t = turn == Turn::World ? Quat{} : turn == Turn::Actor ? actorQ : atQ;
    const Vector3f r = QuatRotate(t, bPos);
    pos = {r.x * bScale + at.x, r.y * bScale + at.y, r.z * bScale + at.z};
    q = QuatMul(t, bQ);
}

void Emitter::ResetParticles() {
    for (Particle& p : particles_)
        EndChild(p);
    particles_.clear();
    started_ = false;
}

EvalCtx Emitter::SystemCtx() const {
    EvalCtx c;
    c.looped = desc_->Looped();
    c.time = age_;
    c.period = desc_->duration;
    c.outro = stopping_;
    c.outroWeight = c.outroT = outroFraction_;
    c.vec = attach_.inputScale;
    c.spawn1 = attach_.scalar.x;
    c.spawn2 = attach_.scalar.y;
    return c;
}

EvalCtx Emitter::ParticleCtx(const Particle& p) const {
    EvalCtx c;
    c.looped = (desc_->flags & 0x400u) == 0;
    c.time = p.age;
    c.period = p.life;
    c.outro = stopping_;
    c.outroWeight = c.outroT = outroFraction_;
    c.vec = attach_.inputScale;
    c.spawn1 = attach_.scalar.x;
    c.spawn2 = attach_.scalar.y;
    return c;
}

EvalCtx Emitter::TexCtx(const Particle& p) const {
    EvalCtx c;
    c.looped = desc_->texAnimLooped;
    c.time = p.texAge;
    c.period = p.texLife;
    c.vec = attach_.inputScale;
    c.spawn1 = attach_.scalar.x;
    c.spawn2 = attach_.scalar.y;
    return c;
}

void Emitter::StartSystem() {
    const EmitterDesc& d = *desc_;
    started_ = true;
    rng_ = MwcRng::Seed(baseSeed_);
    seed_ = rng_.Next();
    age_ = 0.0f;
    values_ = MaterialAnim(d.materialValues, seed_, nullptr);
    stopping_ = done_ = false;
    outroDuration_ = d.outroDuration;
    outroElapsed_ = outroFraction_ = 0.0f;
    spawnAcc_ = 0.0f;
    chainAwake_ = d.simulated;
    birthCounter_ = 0;
    // `sub_1407DBCC0`: the first sub-object of the emitter's name.
    surfacePart_ = surfaceSub_ = -1;
    if (d.shape.kind == ShapeKind::SubObject && d.shape.subObject != 0 && surface_.mesh)
        for (const EmitMesh::Named& n : surface_.mesh->names)
            if (n.hash == d.shape.subObject) {
                surfacePart_ = n.part;
                surfaceSub_ = n.sub;
                break;
            }
    // `sub_1407D4720`: only a path that moves makes one.
    attracted_ = AnyNonZero(d.attractorVel, 1) || AnyNonZero(d.attractorPos, 1) || AnyNonZero(d.attractorOri, 1);
    attractor_ = {.pos = pos_,
                  .volume = attach_.target.volume,
                  .radius = attach_.target.radius,
                  .height = attach_.target.height};
    // The accumulator starts at a random phase (`ParticleSystem_Init`).
    const f32 rate = DrawFloat(d.spawnRate, 41, seed_, SystemCtx(), 0.0f);
    if (rate > 0.000001f && !(d.flagsEx & 0x40000u)) {
        const f32 u = rng_.NextUnit();
        spawnAcc_ = rate >= 1.0f ? u / rate : u * rate;
    }
    // The vector field's pool entry (`ParticleSystem_Init`, 0x1407D8C38).
    hasField_ = d.vectorField != nullptr;
    if (hasField_) {
        const auto atLeast = [](f32 v) { return v > 0.01f ? v : 0.01f; }; // maxss
        field_ = {};
        field_.centre = {0, 0, (d.flagsEx & 0x20u) ? d.vectorFieldDim.z * 0.5f : 0.0f};
        field_.size = {atLeast(d.vectorFieldDim.x), atLeast(d.vectorFieldDim.y), atLeast(d.vectorFieldDim.z)};
        field_.mode = d.vectorFieldAddressMode;
        field_.scrollSpeed = d.vectorFieldScrollSpeed;
        PlaceField();
    }
}

void Emitter::Stop() {
    if (!started_) {
        started_ = done_ = true;
        return;
    }
    // `sub_1407DBB40`: a one-shot's outro fits in the time it has left, and one
    // whose time is up gets none.
    const EmitterDesc& d = *desc_;
    const f32 left = d.duration - age_;
    if (d.Looped()) {
        stopping_ = true;
        outroDuration_ = d.outroDuration;
    } else if (left > 1.1920929e-7f) {
        stopping_ = true;
        outroDuration_ = std::fmin(d.outroDuration, left);
    }
}

void Emitter::PlaceField() {
    const EmitterDesc& d = *desc_;
    Quat turn;
    if (!d.vectorFieldRotation.Empty()) {
        constexpr f32 kDegToRad = 0.017453292f;
        const Vector3f e = DrawVec3(d.vectorFieldRotation, 67, seed_, SystemCtx(), {0, 0, 0});
        turn = QuatFromEuler(e.x * kDegToRad, e.y * kDegToRad, e.z * kDegToRad);
    }
    field_.quat = QuatMul(quat_, turn);
    field_.pos = pos_;
}

void Emitter::PlaceAttractor(bool prepump) {
    if (!attracted_)
        return;
    if (desc_->flags & 0x20000u) {
        attractor_.quat = view_.camera;
        attractor_.pos = eye_;
    }
    // The link's comes after the camera's and holds over it (`sub_1407DB750`).
    // The main thread's prepump runs before the system is given one.
    if (attach_.target.linked && (!prepump || desc_->RunsInJob())) {
        attractor_.quat = targetQuat_;
        attractor_.pos = targetPos_;
    }
}

void Emitter::UpdateSystem(f32 dt) {
    const EmitterDesc& d = *desc_;
    age_ += dt;
    if (AdvanceSystemTime(age_, d.duration, d.Looped(), stopping_, outroDuration_, dt, outroElapsed_, outroFraction_))
        done_ = true;
    // `ParticleSystem_Update`'s system paths.
    const EvalCtx c = SystemCtx();
    sysScale_ = DrawFloat(d.systemScale, 44, seed_, c, 1.0f);
    sysAlpha_ = DrawFloat(d.systemAlpha, 45, seed_, c, 1.0f);
    sysAlphaAux_ = DrawFloat(d.systemAlphaAux, 46, seed_, c, 1.0f);
    // With its flagsEx bit and no path, 63 and 65 are 0 and 64 is 1.
    sysIntensity_ = DrawFloat(d.intensity, 63, seed_, c, 0.0f);
    sysDistortion_ = DrawFloat(d.distortion, 64, seed_, c, 1.0f);
    sysExtra_ = DrawFloat(d.extra6, 65, seed_, c, 0.0f);
    values_.Evaluate(c);
    // The system's own noise, which a particle reads under the flagsEx bits.
    if (d.flagsEx & 0x2000000u)
        noiseFreq_ = DrawFloat(d.noiseFrequency, 33, seed_, c, 1.0f);
    if (d.flagsEx & 0x4000000u)
        noiseSmooth_ = DrawFloat(d.noiseSmoothness, 34, seed_, c, 1.0f);
    if (d.flagsEx & 0x8000000u)
        noiseAmp_ = DrawFloat(d.noiseAmplitude, 35, seed_, c, 0.0f);
    if ((d.flagsEx & 0x10000000u) && !d.noiseRange.Empty())
        EvalLanes3(d.noiseRange, c, noiseLo_, noiseHi_);
    // Without a rotation path the field stays where the system started.
    if (hasField_ && !d.vectorFieldRotation.Empty())
        PlaceField();
}

i32 Emitter::SpawnCount(f32 dt) {
    const EmitterDesc& d = *desc_;
    EvalCtx c = SystemCtx();
    c.outroWeight = 1.0f;
    const f32 rate = DrawFloat(d.spawnRate, 41, seed_, c, 0.0f);
    const f32 speedRate = DrawFloat(d.speedSpawnRate, 42, seed_, c, 0.0f);
    return SpawnFromRate(rate, speedRate, pos_, prevPos_, dt, spawnAcc_);
}

i32 SpawnFromRate(f32 rate, f32 speedRate, const Vector3f& pos, const Vector3f& prev, f32 dt, f32& acc) {
    acc = rate * dt + acc;
    if (speedRate > 0.000001f) {
        const f32 k = 1.0f / dt;
        const f32 vy = (pos.y - prev.y) * k, vx = (pos.x - prev.x) * k, vz = (pos.z - prev.z) * k;
        const f32 len = std::sqrt((vy * vy + vx * vx) + vz * vz);
        const f32 speed = len >= 0.0f ? std::fmin(len, 20.0f) : 0.0f;
        acc = ((speedRate * dt) * speed) * dt + acc;
    }
    if (acc > 10000.0f) {
        acc = 0.0f;
        return 0;
    }
    if (acc < 1.0f)
        return 0;
    const i32 n = static_cast<i32>(acc);
    acc = acc - std::trunc(acc);
    return n;
}

PrepumpPlan PlanPrepump(f32 prepump, f32 duration, u32 flags) {
    constexpr f32 kStep = 0.016666668f;
    f32 t = prepump;
    if (!(flags & 1u))
        t = std::fmin(duration - kStep, t);
    PrepumpPlan p;
    p.total = t >= kStep ? std::fmin(t, 60.0f) : kStep;
    p.step = (flags & 0x2000u) ? p.total : kStep;
    return p;
}

bool AdvanceSystemTime(f32 age, f32 duration, bool looped, bool stopping, f32 outroDuration, f32 dt,
                       f32& outroElapsed, f32& outroFraction) {
    if (!stopping) {
        outroFraction = 0.0f;
        return !looped && duration <= age;
    }
    outroElapsed = dt + outroElapsed;
    const f32 v = outroElapsed / outroDuration;
    outroFraction = v >= 0.0f ? std::fmin(v, 1.0f) : 0.0f;
    return outroDuration <= outroElapsed;
}

void Emitter::Spawn(f32 dt) {
    const EmitterDesc& d = *desc_;
    dt = ClampStep(dt);
    i32 rate = SpawnCount(dt);
    const i32 floor = DrawInt(d.systemCount, 40, seed_, SystemCtx(), 1);
    // The burst draws from the game's process-wide stream, not the system's.
    i32 burst = 0;
    if (!d.systemBurst.Empty() && EvalBurst(d.systemBurst, global_, SystemCtx(), dt, outroDuration_, burst))
        rate += burst;
    const i32 live = static_cast<i32>(particles_.size());
    const i32 n = std::min(std::max(rate, floor - live), kMaxParticles - live);
    if (n < 1)
        return;
    if (!d.speedFraction.Empty()) {
        EvalCtx c = SystemCtx();
        c.outroWeight = 1.0f;
        speedFraction_ = DrawFloat(d.speedFraction, 43, seed_, c, 0.0f);
    }
    EmitterParams params = BuildParams();
    for (i32 i = 0; i < n; ++i) {
        if (params.sequential)
            params.counter = birthCounter_++;
        Birth(params, i, n, dt);
    }
}

Vector3f Emitter::InitialVelocity(const Particle& p) {
    // `Particle_ComputeInitialVelocity` (0x1407E1EC0).
    const EmitterDesc& d = *desc_;
    const EvalCtx c = SystemCtx();
    Vector3f v = DrawVec3(d.sourceVelocity, 49, p.seed, c, {0, 0, 0});
    const f32 spread = DrawFloat(d.spread, 50, seed_, c, 0.0f);
    if (spread != 0.0f && Length(v) > 0.000001f)
        v = SpreadTurn(v, spread, static_cast<f32>(rng_.Next()) * kTwoPiPerWord);
    v = QuatRotate(quat_, v);
    const Vector3f w = DrawVec3(d.worldVelocity, 51, p.seed, c, {0, 0, 0});
    v = {w.x + v.x, w.y + v.y, w.z + v.z};
    if (d.caps & kCapNormalVelocity) {
        const f32 nv = DrawFloat(d.normalVelocity, 55, p.seed, c, 0.0f);
        v = {nv * p.normal.x + v.x, p.normal.y * nv + v.y, p.normal.z * nv + v.z};
    }
    if (speedFraction_ > 0.000001f) {
        v.x = (pos_.x - prevPos_.x) * speedFraction_ + v.x;
        v.y = (pos_.y - prevPos_.y) * speedFraction_ + v.y;
        v.z = (pos_.z - prevPos_.z) * speedFraction_ + v.z;
    }
    return v;
}

bool Emitter::Birth(EmitterParams& params, i32 index, i32 count, f32 dt) {
    const EmitterDesc& d = *desc_;
    // A mesh system births nothing without its model.
    if (d.Meshes() && d.meshSno < 0)
        return false;
    Particle p;
    // `ParticleSystem_CreatePointMass`.
    p.seed = rng_.Next();
    Vector3f base = pos_;
    if (!(d.flags & 0x100u)) {
        const f32 u = rng_.NextUnit();
        base = {(pos_.x - prevPos_.x) * u + prevPos_.x, (pos_.y - prevPos_.y) * u + prevPos_.y,
                (pos_.z - prevPos_.z) * u + prevPos_.z};
    }
    p.birthQuat = quat_;
    p.rng = rng_;
    params.offset = base;
    params.quat = quat_;
    if (!SampleEmitter(rng_, params, count, index, params.evenPhase, p.pos, p.normal))
        return false;
    if (params.kind != ShapeKind::SubObject)
        p.local = QuatRotate({-quat_.x, -quat_.y, -quat_.z, quat_.w},
                             {p.pos.x - base.x, p.pos.y - base.y, p.pos.z - base.z});
    p.birthIndex = index;
    p.birthCount = count;
    p.evenPhase = params.evenPhase;
    p.counter = params.counter;
    if (attracted_)
        p.attractOff = AttractorOffset(attractor_, rng_);
    if (d.PointMasses()) {
        p.mass = {.invMass = 1.0f / std::fmax(d.mass, 0.000001f), .pos = p.pos, .prev = p.pos, .vel = InitialVelocity(p)};
    } else if (speedFraction_ > 0.000001f) {
        // A billboard is born with the system's speed alone.
        const f32 k = 1.0f / (dt <= 0.000001f ? 1.0f : dt);
        p.vel = {k * ((pos_.x - prevPos_.x) * speedFraction_), k * ((pos_.y - prevPos_.y) * speedFraction_),
                 k * ((pos_.z - prevPos_.z) * speedFraction_)};
    }
    if (d.Meshes()) {
        // No texture animations, no U draw and no flips: the state, then the model.
        InitState(p, dt);
        MeshBirth(p, dt);
        return true;
    }
    // sub_1407E4B20: every texture's animation off one word.
    const u32 texSeed = rng_.Next();
    p.texLife = d.texAnimLife;
    const EvalCtx tc = TexCtx(p);
    for (usize i = 0; i < std::min(d.texAnims.size(), kMaxTexAnims); ++i)
        TexAnimInit(d.texAnims[i], texSeed, global_, p.tex[i], &tc);
    p.unitU = rng_.NextUnit();
    // `Particle_PickUVFlip` on the system's stream.
    switch (d.uvFlipping) {
    case 1: p.flipU = p.flipV = true; break;
    case 2: p.flipU = true; break;
    case 3: p.flipV = true; break;
    case 4: p.flipU = p.flipV = (rng_.Next() & 1u) != 0; break;
    case 5: p.flipU = (rng_.Next() & 1u) != 0; break;
    case 6: p.flipV = (rng_.Next() & 1u) != 0; break;
    case 7:
        p.flipU = (rng_.Next() & 1u) != 0;
        p.flipV = (rng_.Next() & 1u) != 0;
        break;
    default: break;
    }
    // `ParticleSystem_UpdateBillboards` sets its state and updates it with the
    // rest; def flag 0x80000000 puts it first.
    p.pending = true;
    if (d.flags & 0x80000000u)
        particles_.insert(particles_.begin(), p);
    else
        particles_.push_back(p);
    return true;
}

bool Emitter::StepTexAnims(Particle& p, f32 dt) {
    const EmitterDesc& d = *desc_;
    u32 out = 0;
    const EvalCtx tc = TexCtx(p);
    for (usize i = 0; i < std::min(d.texAnims.size(), kMaxTexAnims); ++i)
        out |= TexAnimStep(d.texAnims[i], p.tex[i], dt, p.texAge, p.texLife, &tc);
    return (out & 1u) != 0;
}

void Emitter::InitState(Particle& p, f32 dt) {
    // `Particle_InitState` (0x1407E2A00).
    const EmitterDesc& d = *desc_;
    p.age = 0.0f;
    const EvalCtx sc = SystemCtx();
    p.initScale = DrawFloat(d.initialScale, 37, p.seed, sc, 1.0f);
    p.life = DrawFloat(d.particleDuration, 38, p.seed, sc, 1.0f);
    if ((d.flags & 0x2000u) && d.prepump > 0.0f)
        p.life = dt + p.life;
    if (d.caps & kCapNoise) {
        p.noise.timer = 3.4028235e38f;
        p.noise.period = 0.0f;
        NoiseRegen(MotionFrame(), ParticleCtx(p), p.seed, p.noise);
        p.noise.prev = p.noise.target;
    }
    // The system's speed shortens the life.
    const f32 factor = DrawFloat(d.speedDurationFactor, 39, p.seed, sc, 0.0f);
    if (factor > 0.000001f) {
        const f32 k = 1.0f / dt;
        const f32 vz = (pos_.z - prevPos_.z) * k, vy = (pos_.y - prevPos_.y) * k, vx = (pos_.x - prevPos_.x) * k;
        const f32 u = 1.0f - ((std::sqrt((vy * vy + vx * vx) + vz * vz) * factor) * dt);
        p.life = std::fmax((u >= 0.0f ? std::fmin(u, 1.0f) : 0.0f) * p.life, 0.016666668f);
    }
    if (d.caps & kCapOrientation) {
        p.axis = RandomOnSphere(p.rng, 1.0f);
        if (d.flagsEx & 0x800u)
            p.axis2 = RandomOnSphere(p.rng, 1.0f);
    }
    if (d.caps & kCapCylinder) {
        f32 s = 0.0f, c = 1.0f;
        SinCos(static_cast<f32>(p.rng.Next()) * kTwoPiPerWord, s, c);
        p.cylDir = {c, s};
    }
    p.birthSysPos = pos_;
    p.dir = QuatRotate(quat_, {1, 0, 0});
    p.birthDir = p.dir;
    if (d.flags & 0x1000u)
        p.roll = static_cast<f32>(p.rng.Next()) * kTwoPiPerWord;
    // The spin starts at the identity (`ParticleSystem_CreatePointMass`); a
    // turning billboard starts facing the eye along its direction.
    p.orient2 = {};
    p.orient = d.facing == 1 ? Quat{} : quat_;
    if ((d.caps & kCapOrientation) && d.type != 1 && d.type != 3 && d.type != 4)
        p.orient = PlaneFacing(FacingActorFrame(d), {-view_.forward.x, -view_.forward.y, -view_.forward.z}, p.dir,
                               p.orient2, p.orient);
}

void Emitter::Update(f32 elapsed, f32 /*emissionScaler*/) {
    if (elapsed <= 0.0f || !placed_)
        return;
    const EmitterDesc& d = *desc_;
    if (!started_) {
        StartSystem();
        // The prepump, run before the first frame (a billboard system's
        // deferred to it): each step ages the system by the step itself.
        const PrepumpPlan pp = PlanPrepump(d.prepump, d.duration, d.flags);
        for (f32 left = pp.total;;) {
            Frame(pp.step, ClampStep(pp.step), true);
            left = left - pp.step;
            if (!(left > 0.0f) || Finished())
                break;
        }
    }
    const f32 dt = ClampStep(elapsed);
    lastDt_ = dt;
    // The world's pass over the field pool (0x140736CF3) scrolls a wrapped
    // field once a frame, before the systems run [inferred], not in a prepump.
    if (hasField_ && field_.mode == 1 && (field_.scrollSpeed < 0.0f || field_.scrollSpeed > 0.0f))
        field_.scroll = field_.scrollSpeed * dt + field_.scroll;
    // The job ages its systems by the frame's own time; the main thread
    // (`sub_1407DEEB0`) the rest by the clamped.
    Frame(d.RunsInJob() ? elapsed : dt, dt, false);
    if (restart_ && (Finished() || Outlives()))
        ResetParticles();
}

void Emitter::Frame(f32 sysDt, f32 dt, bool prepump) {
    const EmitterDesc& d = *desc_;
    UpdateSystem(sysDt);
    PlaceAttractor(prepump);
    if (d.Billboards()) {
        // The births wait for the particle pass, which runs after the system's.
        if (!done_)
            Spawn(dt);
        StepChain(dt);
        // The job's prepump keeps its dead, which still count against the
        // system's count, until the first frame ends; the main thread's
        // (`ParticleSystem_Init`) removes each at once.
        StepBillboards(dt, prepump && !d.RunsInJob());
        if (!prepump)
            RemoveDead();
    } else {
        // `ParticleSystem_Update` steps the models, then births them, each
        // updated at once.
        StepModels(dt);
        if (!done_ && d.Meshes())
            Spawn(dt);
        StepChain(dt);
    }
    // Def flag 0x1000000: an ended system goes at once, its particles with it.
    if (done_ && (d.flags & 0x1000000u)) {
        for (Particle& p : particles_)
            EndChild(p);
        particles_.clear();
    }
    prevPos_ = pos_;
}

void Emitter::StepChain(f32 dt) {
    const EmitterDesc& d = *desc_;
    if (!d.PointMasses() || !chainAwake_)
        return;
    masses_.clear();
    for (const Particle& p : particles_)
        masses_.push_back(p.mass);
    const f32 w = d.windFactor;
    chainAwake_ = ChainStep(masses_, {}, d.physics,
                            {.wind = {wind_.x * w, wind_.y * w, wind_.z * w},
                             .collides = d.Collides(),
                             .radius = d.collisionRadius,
                             .rng = &global_},
                            dt);
    for (usize i = 0; i < masses_.size(); ++i)
        particles_[i].mass = masses_[i];
}

void Emitter::StepBillboards(f32 dt, bool atOnce) {
    for (usize i = 0; i < particles_.size();) {
        Particle& p = particles_[i];
        if (!p.dead) {
            if (p.pending) {
                p.pending = false;
                InitState(p, dt);
                if (p.texLife < 0.0f)
                    p.texLife = p.life;
            }
            p.dead = !UpdateParticle(p, dt, false);
        }
        if (p.dead && atOnce)
            Remove(i);
        else
            ++i;
    }
}

void Emitter::RemoveDead() {
    for (usize i = 0; i < particles_.size();) {
        if (particles_[i].dead)
            Remove(i);
        else
            ++i;
    }
}

void Emitter::Remove(usize at) {
    if (at + 1 != particles_.size())
        particles_[at] = std::move(particles_.back());
    particles_.pop_back();
}

void Emitter::StepModels(f32 dt) {
    // A type 1 model is placed again after its update (`sub_1407F34D0`); a
    // type 3 one only follows the particle. Type 9's instances are taken to
    // follow type 1 [inferred].
    const bool place = desc_->type == 1 || desc_->type == 9;
    std::erase_if(particles_, [&](Particle& p) {
        if (UpdateParticle(p, dt, false)) {
            if (place) {
                PlaceMesh(p);
            } else if (p.mass.touching) {
                p.spin = {0, 0, 0};
            } else {
                const f32 h = dt * 0.5f;
                p.meshQuat = QuatNormalize(QuatMul({p.spin.x * h, p.spin.y * h, p.spin.z * h, 1.0f}, p.meshQuat));
            }
            return false;
        }
        EndChild(p);
        return true;
    });
}

bool Emitter::UpdateParticle(Particle& p, f32 dt, bool first) {
    const EmitterDesc& d = *desc_;
    // `ParticleSystem_UpdateBillboards` steps the texture animations first;
    // under flag 0x200 one that ends or wraps ends the particle. A model's
    // update (`sub_1407F34D0`) has no such step.
    if (!d.Meshes() && StepTexAnims(p, dt) && (d.flags & 0x200u))
        return false;
    // `Particle_Update` (0x140FE70C0), in its order.
    if (!first)
        p.age += dt;
    if (d.flags & 0x400u) {
        if (p.life <= p.age)
            return false;
    } else if (stopping_ && outroFraction_ >= 1.0f) {
        return false;
    }
    const EvalCtx c = ParticleCtx(p);
    Vector3f disp{p.vel.x * dt, p.vel.y * dt, p.vel.z * dt};
    if (!d.PointMasses() && (d.flags & 2u) && Restick(p, c, dt, disp)) {
        // On a surface, that was its motion.
    } else if (d.PointMasses()) {
        // The chain moves these, and only the vector field pushes them, through
        // the mass's velocity, which stands for the displacement. The place is
        // still the last frame's; the mass's is taken at the end.
        MotionVectorField(MotionFrame(), c, p.seed, p.pos, p.fieldSample, p.mass.vel, dt);
        disp = p.mass.vel;
    } else {
        if (d.flagsEx & 4u) {
            disp = {disp.x + p.explosion.x * dt, disp.y + p.explosion.y * dt, disp.z + p.explosion.z * dt};
            const f32 k = 1.0f - dt * 59.999996f * d.explosionFriction;
            p.explosion = {p.explosion.x * k, p.explosion.y * k, p.explosion.z * k};
        }
        if (Motion(p, c, dt, disp))
            return false;
        p.pos = {p.pos.x + disp.x, p.pos.y + disp.y, p.pos.z + disp.z};
    }
    // Flag 0x80 keeps the first update's direction; facing 17's is the
    // system's heading, and leaves the displacement as it was.
    if (!(d.flags & 0x80u) || !p.moved) {
        if (d.facing == 17) {
            f32 s = 0.0f, k = 1.0f;
            SinCos(sysAngle_, s, k);
            p.dir = {k, s, 0.0f};
        } else {
            p.disp = disp;
            const f32 d2 = (disp.y * disp.y + disp.x * disp.x) + disp.z * disp.z;
            if (d2 > 1e-12f) {
                const f32 k = 1.0f / std::sqrt(d2);
                p.dir = {k * disp.x, k * disp.y, k * disp.z};
            }
        }
    }
    p.moved = true;
    if (d.flags & 0x4000000u) {
        const f32 x = p.pos.x - pos_.x, y = p.pos.y - pos_.y, z = p.pos.z - pos_.z;
        if ((y * y + x * x) + z * z > d.boundingRadius * d.boundingRadius)
            return false;
    }
    Roll(p, c, dt);
    // A system faded out skips the rest, its orientation too.
    if (first || sysAlpha_ >= 0.000001f) {
        Appearance(p, c);
        Orientation(p, c, dt);
    } else {
        p.alpha = 0.0f;
    }
    if (d.PointMasses())
        p.pos = p.mass.pos;
    // The quad's build (`sub_140FEBEE0`) hands the animations its age.
    p.texAge = p.age;
    return true;
}

void Emitter::Appearance(Particle& p, const EvalCtx& c) {
    const EmitterDesc& d = *desc_;
    p.color = DrawColor(d.color, 3, p.seed, c);
    p.intensity = (d.flagsEx & 0x8000u) ? sysIntensity_ : DrawFloat(d.intensity, 4, p.seed, c, 1.0f);
    p.distortion = (d.flagsEx & 0x10000u) ? sysDistortion_ : DrawFloat(d.distortion, 5, p.seed, c, 1.0f);
    p.extra6 = (d.flagsEx & 0x20000u) ? sysExtra_ : DrawFloat(d.extra6, 6, p.seed, c, 1.0f);
    p.alpha = DrawFloat(d.alpha, 8, p.seed, c, 1.0f) * sysAlpha_;
    p.alphaAux = DrawFloat(d.alphaAux, 9, p.seed, c, 1.0f) * sysAlphaAux_;
    p.scale = sysScale_ * p.initScale * DrawFloat(d.scale, 1, p.seed, c, 1.0f);
    p.axisScale = DrawVec3(d.axisScale, 2, p.seed, c, {1, 1, 1});
    if (d.caps & kCapScaleClamp)
        p.scale = std::clamp(p.scale, 0.0001f, 999.0f);
}

bool Emitter::MeshBirth(Particle& p, f32 dt) {
    const EmitterDesc& d = *desc_;
    if (d.type != 9) {
        // sub_1407D0810 on the system stream: the actor's scale range, its
        // start alone when the span is 0 (or NaN), then its limit.
        f32 k = d.actorScale.x;
        if (d.actorScale.y < 0.0f || d.actorScale.y > 0.0f)
            k = rng_.NextUnit() * d.actorScale.y + d.actorScale.x;
        if (d.actorScaleLimited) {
            const f32 hi = d.actorScaleLimit.y + d.actorScaleLimit.x;
            if (!(k >= d.actorScaleLimit.x))
                k = d.actorScaleLimit.x;
            else if (k > hi)
                k = hi;
        }
        p.initScale = k * p.initScale;
    }
    // dwFlagsEx2 1's ground test is not run: nothing here has ground to test.
    if (!UpdateParticle(p, dt, true))
        return false;
    if (d.type != 9) {
        // The facing's turn, at birth against the up axis for a normal.
        FacingInput fi;
        fi.actor = FacingActorFrame(d);
        fi.sysPos = pos_;
        fi.spin = p.orient2;
        fi.a = p.disp;
        fi.b = p.dir;
        fi.quat = p.birthQuat;
        fi.pos = p.pos;
        p.orient = ApplyFacing(d.facing, fi, view_, p.orient);
        if (d.type == 3) // `sub_1407E3490`: its body is thrown with this and the mass's velocity
            p.spin = DrawVec3(d.initialAngularVelocity, 62, p.seed, SystemCtx(), {0, 0, 0});
        // A turn about X on the system stream, after the facing's.
        if (d.flags & 0x1000u) {
            f32 s = 0.0f, c = 1.0f;
            SinCos(static_cast<f32>(rng_.Next()) * kPiPerWord, s, c);
            p.orient = QuatMul(p.orient, {s * 1.0f, s * 0.0f, s * 0.0f, c});
        }
    }
    // The model starts at the particle, turned as it is and scaled by its
    // size alone.
    p.meshQuat = p.orient;
    p.meshScale = {p.scale, p.scale, p.scale};
    p.actorPos = p.pos;
    if (const u32 h = children_.Mint()) {
        ChildModelEvent ev = children_.Addressed(ChildModelEvent::Kind::Birth, h);
        ev.route = ChildModelEvent::Route::D4Actor;
        ev.snoActor = d.meshSno;
        ev.transform = MeshTransform(p);
        MeshValues(p, ev);
        childEvents_.push_back(ev);
        p.child = h;
    }
    particles_.push_back(p);
    return true;
}

void Emitter::PlaceMesh(Particle& p) {
    const EmitterDesc& d = *desc_;
    // The update moved the model's place; the offset comes off it again
    // before the turn. Facing 8 holds the model where it was.
    Vector3f a = d.facing == 8 ? p.actorPos : p.pos;
    a = {a.x + p.alignOff.x, a.y + p.alignOff.y, a.z + p.alignOff.z};
    FacingInput fi;
    fi.actor = FacingActorFrame(d);
    fi.sysPos = pos_;
    fi.spin = p.orient2;
    fi.a = p.disp;
    fi.b = p.dir;
    fi.quat = p.birthQuat;
    fi.normal = p.surfaceNormal;
    fi.pos = a;
    p.orient = ApplyFacing(d.facing, fi, view_, p.orient);
    p.meshQuat = p.orient;
    if (d.facing != 8) {
        p.meshScale = {std::clamp(p.scale * p.axisScale.x, 1e-6f, 1000.0f),
                       std::clamp(p.scale * p.axisScale.y, 1e-6f, 1000.0f),
                       std::clamp(p.scale * p.axisScale.z, 1e-6f, 1000.0f)};
    }
    // The offset in the actor's half extents, turned with it. A NaN reads
    // as 0, as the game's compare does.
    const Vector3f& o = d.alignmentOffset;
    const auto zero = [](f32 v) { return !(v < 0.0f || v > 0.0f); };
    Vector3f off{0.0f, 0.0f, 0.0f};
    if (!(zero(o.x) && zero(o.y) && zero(o.z))) {
        const Vector3f b{d.actorExtent.x * p.meshScale.x, d.actorExtent.y * p.meshScale.y,
                         d.actorExtent.z * p.meshScale.z};
        const Vector3f r = QuatRotate(p.meshQuat, {0.0f - o.x * b.x, 0.0f - o.y * b.y, 0.0f - o.z * b.z});
        off = {0.0f + r.x, 0.0f + r.y, 0.0f + r.z};
    }
    a = {a.x - off.x, a.y - off.y, a.z - off.z};
    p.alignOff = off;
    p.actorPos = a;
    // The next update moves the model's place, not the particle's.
    p.pos = a;
}

Matrix44f Emitter::MeshTransform(const Particle& p) const {
    const f32 u = UnitScale();
    // Types 1 and 3 draw off the camera offset (`sub_1407E9FD0`, `sub_1407EA3C0`).
    const EmitterDesc& d = *desc_;
    const Vector3f at = d.type == 1 || d.type == 3 ? CameraOffset(p, eye_, view_.forward) : p.pos;
    return animation::ComposePivotSRT({at.x * u, at.y * u, at.z * u},
                                      Quaternion{p.meshQuat.x, p.meshQuat.y, p.meshQuat.z, p.meshQuat.w},
                                      {p.meshScale.x * u, p.meshScale.y * u, p.meshScale.z * u}, {0.0f, 0.0f, 0.0f});
}

void Emitter::MeshValues(const Particle& p, ChildModelEvent& ev) const {
    // Types 1 and 9 draw in a model group, whose instance rows sub_140DB1D40
    // builds; type 3's actor carries the same values in its ActorGfx. Row 16's
    // w is a random per instance: [my call] 0, as FillD4GameActor's.
    ev.d4Values = {p.intensity, p.distortion, p.extra6, 0.0f};
    // P+339: the aux alpha's byte, rounded, its low byte kept (Particle_Update).
    const u8 aux = static_cast<u8>(static_cast<i32>(std::nearbyint(p.alphaAux * 255.0f)));
    const f32 t = p.age / p.life;
    // Type 3's fade is its draw item's [inferred: the alpha ActorGfx+504 holds].
    if (desc_->type == 3)
        ev.d4Fade = {RoundedUnit(p.alpha), 1.0f, aux / 255.0f, RoundedUnit(t)};
    else
        ev.d4Fade = {TruncatedUnit(p.alpha), 1.0f, aux / 255.0f, TruncatedUnit(t)};
}

void Emitter::EndChild(Particle& p) {
    if (p.child == 0)
        return;
    ChildModelEvent ev = children_.Addressed(ChildModelEvent::Kind::Death, p.child);
    ev.route = ChildModelEvent::Route::D4Actor;
    childEvents_.push_back(ev);
    p.child = 0;
}

void Emitter::CollectOutputEvents(std::vector<ChildModelEvent>& out) {
    for (ChildModelEvent& ev : childEvents_)
        out.push_back(std::move(ev));
    childEvents_.clear();
    if (!desc_->Meshes())
        return;
    for (const Particle& p : particles_) {
        if (p.child == 0)
            continue;
        ChildModelEvent ev = children_.Addressed(ChildModelEvent::Kind::Transform, p.child);
        ev.route = ChildModelEvent::Route::D4Actor;
        ev.transform = MeshTransform(p);
        MeshValues(p, ev);
        out.push_back(ev);
    }
}

} // namespace whiteout::flakes::renderer::particle::d4

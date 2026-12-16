#include "renderer/particle/d4/d4_emitter.h"

#include "renderer/animation/anim_math.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::particle::d4 {

namespace {

constexpr i32 kMaxParticles = 4096;
constexpr f32 kTwoPiPerWord = 1.4629179e-9f; // 2π / 2^32
constexpr f32 kPiPerWord = 7.3145895e-10f;   // π / 2^32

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

// `sub_14182A320`: a direction uniform on the sphere off two draws.
Vector3f RandomUnit(MwcRng& rng) {
    const f32 z = rng.NextUnit() * 2.0f - 1.0f;
    const f32 phi = static_cast<f32>(rng.Next()) * kTwoPiPerWord;
    const f32 r = std::sqrt(std::max(0.0f, 1.0f - z * z));
    return {r * std::cos(phi), r * std::sin(phi), z};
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
}

void Emitter::SetPlacement(const Vector3f& pos, const Quat& q) {
    if (!placed_)
        prevPos_ = pos;
    placed_ = true;
    pos_ = pos;
    quat_ = q;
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
    c.spawn1 = attach_.scalar.x;
    c.spawn2 = attach_.scalar.y;
    return c;
}

EvalCtx Emitter::TexCtx(const Particle& p) const {
    EvalCtx c;
    c.looped = desc_->texAnimLooped;
    c.time = p.texAge;
    c.period = p.texLife;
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
    stopping_ = done_ = false;
    outroElapsed_ = outroFraction_ = 0.0f;
    spawnAcc_ = 0.0f;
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
    if (!stopping_ && !done_) {
        stopping_ = true;
        outroElapsed_ = 0.0f;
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

void Emitter::UpdateSystem(f32 dt) {
    const EmitterDesc& d = *desc_;
    // `ParticleSystem_AdvanceTime`.
    age_ += dt;
    if (stopping_) {
        outroElapsed_ += dt;
        outroFraction_ = d.outroDuration > 0.0f ? std::min(outroElapsed_ / d.outroDuration, 1.0f) : 1.0f;
        if (outroFraction_ >= 1.0f)
            done_ = true;
    } else if (!d.Looped() && age_ >= d.duration) {
        done_ = true;
    }
    // `ParticleSystem_Update`'s system paths.
    const EvalCtx c = SystemCtx();
    sysScale_ = DrawFloat(d.systemScale, 44, seed_, c, 1.0f);
    sysAlpha_ = DrawFloat(d.systemAlpha, 45, seed_, c, 1.0f);
    sysAlphaAux_ = DrawFloat(d.systemAlphaAux, 46, seed_, c, 1.0f);
    sysIntensity_ = DrawFloat(d.intensity, 63, seed_, c, 1.0f);
    sysDistortion_ = DrawFloat(d.distortion, 64, seed_, c, 1.0f);
    sysExtra_ = DrawFloat(d.extra6, 65, seed_, c, 1.0f);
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
    spawnAcc_ += rate * dt;
    const f32 speedRate = DrawFloat(d.speedSpawnRate, 42, seed_, c, 0.0f);
    if (speedRate > 0.000001f) {
        const Vector3f mv{pos_.x - prevPos_.x, pos_.y - prevPos_.y, pos_.z - prevPos_.z};
        spawnAcc_ += speedRate * dt * std::min(Length(mv) / dt, 20.0f) * dt;
    }
    if (spawnAcc_ > 10000.0f)
        spawnAcc_ = 0.0f;
    if (spawnAcc_ < 1.0f)
        return 0;
    const i32 n = static_cast<i32>(spawnAcc_);
    spawnAcc_ -= std::trunc(spawnAcc_);
    return n;
}

void Emitter::Spawn(f32 dt) {
    const EmitterDesc& d = *desc_;
    dt = dt >= 0.0013888889f ? std::min(dt, 0.1f) : 0.0013888889f;
    i32 rate = SpawnCount(dt);
    const i32 floor = DrawInt(d.systemCount, 40, seed_, SystemCtx(), 1);
    // The burst draws from the game's process-wide stream, not the system's.
    i32 burst = 0;
    if (!d.systemBurst.Empty() && EvalBurst(d.systemBurst, global_, SystemCtx(), dt, d.outroDuration, burst))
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
    for (i32 i = 0; i < n; ++i)
        Birth(params, i, n, dt);
}

Vector3f Emitter::InitialVelocity(const Particle& p) {
    // `Particle_ComputeInitialVelocity` (0x1407E1EC0).
    const EmitterDesc& d = *desc_;
    const EvalCtx c = SystemCtx();
    Vector3f v = DrawVec3(d.sourceVelocity, 49, p.seed, c, {0, 0, 0});
    const f32 spread = DrawFloat(d.spread, 50, seed_, c, 0.0f);
    if (spread != 0.0f && Length(v) > 0.000001f) {
        // sub_1407F7790: tilt by the spread about a perpendicular, then spin
        // about the direction by a random turn.
        const f32 twist = static_cast<f32>(rng_.Next()) * kTwoPiPerWord;
        const f32 l = Length(v);
        const Vector3f dir{v.x / l, v.y / l, v.z / l};
        Vector3f perp{0.0f, dir.z, -dir.y}; // dir × X
        if (Length(perp) <= 0.000001f)
            perp = {-dir.z, 0.0f, dir.x}; // dir × Y
        const f32 pl = Length(perp);
        perp = {perp.x / pl, perp.y / pl, perp.z / pl};
        const f32 h = spread * 0.5f, k = twist * 0.5f;
        const Quat tilt{perp.x * std::sin(h), perp.y * std::sin(h), perp.z * std::sin(h), std::cos(h)};
        const Quat spin{dir.x * std::sin(k), dir.y * std::sin(k), dir.z * std::sin(k), std::cos(k)};
        v = QuatRotate(QuatMul(spin, tilt), v);
    }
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
    if (d.type == 2) {
        // A physics billboard's point mass; its Verlet step is not run yet.
        p.vel = InitialVelocity(p);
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
    InitState(p, dt);
    if (p.texLife < 0.0f)
        p.texLife = p.life;
    if (UpdateParticle(p, dt, true))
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
        p.axis = RandomUnit(p.rng);
        if (d.flagsEx & 0x800u)
            p.axis2 = RandomUnit(p.rng);
    }
    if (d.caps & kCapCylinder) {
        f32 s = 0.0f, c = 1.0f;
        SinCos(static_cast<f32>(p.rng.Next()) * kTwoPiPerWord, s, c);
        p.cylDir = {c, s};
    }
    p.birthSysPos = pos_;
    p.dir = QuatRotate(quat_, {1, 0, 0});
    if (d.flags & 0x1000u)
        p.roll = static_cast<f32>(p.rng.Next()) * kTwoPiPerWord;
    p.orient = d.facing == 1 ? Quat{} : quat_;
    p.orient2 = {};
}

void Emitter::Update(f32 elapsed, f32 /*emissionScaler*/) {
    if (elapsed <= 0.0f || !placed_)
        return;
    const EmitterDesc& d = *desc_;
    if (!started_) {
        StartSystem();
        // The prepump runs the system ahead before its first frame.
        for (f32 t = 0.0f; t < d.prepump; t += 1.0f / 30.0f) {
            UpdateSystem(1.0f / 30.0f);
            StepParticles(1.0f / 30.0f);
            if (!done_)
                Spawn(1.0f / 30.0f);
        }
    }
    const f32 dt = std::min(elapsed, 0.1f);
    lastDt_ = dt;
    // The world's pass over the field pool (0x140736CF3) scrolls a wrapped
    // field once a frame, before the systems run [inferred], not in a prepump.
    if (hasField_ && field_.mode == 1 && (field_.scrollSpeed < 0.0f || field_.scrollSpeed > 0.0f))
        field_.scroll = field_.scrollSpeed * dt + field_.scroll;
    UpdateSystem(dt);
    StepParticles(dt);
    if (!done_ && (d.Billboards() || d.Meshes()))
        Spawn(dt);
    prevPos_ = pos_;
    if (done_ && particles_.empty() && restart_)
        started_ = false;
}

void Emitter::StepParticles(f32 dt) {
    // A type 1 model is placed again after its update (`sub_1407F34D0`); a
    // type 3 one only follows the particle. Type 9's instances are taken to
    // follow type 1 [inferred].
    const bool place = desc_->type == 1 || desc_->type == 9;
    particles_.erase(std::remove_if(particles_.begin(), particles_.end(),
                                    [&](Particle& p) {
                                        if (UpdateParticle(p, dt, false)) {
                                            if (place)
                                                PlaceMesh(p);
                                            return false;
                                        }
                                        EndChild(p);
                                        return true;
                                    }),
                     particles_.end());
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
    } else if (done_ || (stopping_ && outroFraction_ >= 1.0f)) {
        return false;
    }
    const EvalCtx c = ParticleCtx(p);
    Vector3f disp{p.vel.x * dt, p.vel.y * dt, p.vel.z * dt};
    if (d.flagsEx & 4u) {
        disp = {disp.x + p.explosion.x * dt, disp.y + p.explosion.y * dt, disp.z + p.explosion.z * dt};
        const f32 k = 1.0f - dt * 59.999996f * d.explosionFriction;
        p.explosion = {p.explosion.x * k, p.explosion.y * k, p.explosion.z * k};
    }
    Motion(p, c, dt, disp);
    p.pos = {p.pos.x + disp.x, p.pos.y + disp.y, p.pos.z + disp.z};
    p.disp = disp;
    const f32 d2 = disp.x * disp.x + disp.y * disp.y + disp.z * disp.z;
    if (d2 > 1e-12f) {
        const f32 l = std::sqrt(d2);
        p.dir = {disp.x / l, disp.y / l, disp.z / l};
    }
    if ((d.flags & 0x4000000u) && d.boundingRadius > 0.0f) {
        const Vector3f o{p.pos.x - pos_.x, p.pos.y - pos_.y, p.pos.z - pos_.z};
        if (Length(o) > d.boundingRadius)
            return false;
    }
    Appearance(p, c, first);
    Orientation(p, c, dt);
    // The quad's build (`sub_140FEBEE0`) hands the animations its age.
    p.texAge = p.age;
    return true;
}

void Emitter::Appearance(Particle& p, const EvalCtx& c, bool first) {
    const EmitterDesc& d = *desc_;
    if (!first && sysAlpha_ < 0.000001f) {
        p.alpha = 0.0f;
        return;
    }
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
    return animation::ComposePivotSRT({p.pos.x * u, p.pos.y * u, p.pos.z * u},
                                      Quaternion{p.meshQuat.x, p.meshQuat.y, p.meshQuat.z, p.meshQuat.w},
                                      {p.meshScale.x * u, p.meshScale.y * u, p.meshScale.z * u}, {0.0f, 0.0f, 0.0f});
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
        out.push_back(ev);
    }
}

} // namespace whiteout::flakes::renderer::particle::d4
